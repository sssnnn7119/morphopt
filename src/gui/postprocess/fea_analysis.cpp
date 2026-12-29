#include "fea_archive.h"
#include "fea_fields.h"
#include "application/definitions.h"
#include "visualization/solid.h"

#include <QFileInfo>
#include <QJsonArray>

#include <vtkCellArray.h>
#include <vtkDoubleArray.h>
#include <vtkMath.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkXMLPolyDataWriter.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace morphopt::gui::fea
{
    namespace
    {
        /// Exponential map of a rotation vector in radians.
        struct Rotation
        {
            double matrix[3][3];

            explicit Rotation(const Point &v)
            {
                const auto angle = vtkMath::Norm(v.data());
                const auto scale = angle ? std::sin(angle / 2) / angle : .5;
                const double q[]{std::cos(angle / 2), scale * v[0], scale * v[1], scale * v[2]};
                vtkMath::QuaternionToMatrix3x3(q, matrix);
            }

            Point operator()(const Point &p) const
            {
                Point result;
                vtkMath::Multiply3x3(matrix, p.data(), result.data());
                return result;
            }
        };

        Point operator+(const Point &a, const Point &b)
        {
            return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
        }

        Point operator-(const Point &a, const Point &b)
        {
            return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
        }

        struct InstanceState
        {
            std::vector<Point> nodes, displacements;
        };

        struct Motion
        {
            Point translation, rotation;
        };

        struct Assembly
        {
            Named<InstanceState> instances;
            Named<Motion> motions;
        };

        /// Restore the full coordinates in the same order as Assembly::initialize and gc_to_rgc.
        Assembly assemble(const Model &model, const Values &gc, bool solved)
        {
            Assembly state;
            using Mask = std::vector<std::array<bool, 3>>;
            Named<Mask> free;
            Named<std::array<bool, 6>> enabled;
            for (const auto &[name, instance] : model.instances)
            {
                const auto &part = model.parts.at(instance.part);
                const Rotation rotation(instance.rotation);
                auto &view = state.instances[name];
                view.nodes.reserve(part.nodes.size());
                view.displacements.resize(part.nodes.size());
                for (const auto &node : part.nodes)
                {
                    view.nodes.push_back(rotation(node) + instance.translation);
                }
                if (solved)
                {
                    auto &active = free[name];
                    active.resize(part.nodes.size());
                    for (const auto &[key, block] : part.blocks)
                    {
                        for (const auto &row : block.rows)
                        {
                            for (const auto id : row)
                            {
                                active.at(id).fill(true);
                            }
                        }
                    }
                }
            }
            if (!solved)
            {
                return state;
            }
            for (const auto &[name, point] : model.points)
            {
                enabled[name].fill(false);
            }
            for (const auto &[key, load] : model.loads)
            {
                if (load.type == "ConcentrateForce" || load.type == "SpringRpPoint" || load.type == "SpringRpRp")
                {
                    for (const auto &target : load.targets)
                    {
                        std::fill_n(enabled.at(target).begin(), 3, true);
                    }
                }
                else if (load.type == "Moment")
                {
                    std::fill_n(enabled.at(load.targets[0]).begin() + 3, 3, true);
                }
                else if (load.type == "SingleDoFJoint" || load.type == "SphericalJoint")
                {
                    for (const auto &target : load.targets)
                    {
                        enabled.at(target).fill(true);
                    }
                }
                else if (load.type == "PenaltyDof")
                {
                    const auto &name = load.targets[0];
                    if (load.targets[1] == "rp" || (load.targets[1] == "auto" && !free.contains(name)))
                    {
                        enabled.at(name).at(load.dof) = true;
                    }
                    else
                    {
                        free.at(name).at(load.dof / 3).at(load.dof % 3) = true;
                    }
                }
            }
            const auto members = [&](const auto &selection) -> const Indices &
            { return model.parts.at(model.instances.at(selection.instance).part).sets.at(selection.set); };
            for (const auto &[key, couple] : model.couples)
            {
                enabled.at(couple.rp).fill(true);
                auto &active = free.at(couple.instance);
                for (const auto id : members(couple))
                {
                    active.at(id).fill(false);
                }
            }
            for (const auto &[key, boundary] : model.boundaries)
            {
                if (!boundary.rp.isEmpty())
                {
                    for (const auto axis : boundary.components)
                    {
                        enabled.at(boundary.rp).at(axis) = false;
                    }
                }
                else
                {
                    auto &active = free.at(boundary.instance);
                    for (const auto id : members(boundary))
                    {
                        for (const auto axis : boundary.components)
                        {
                            active.at(id).at(axis) = false;
                        }
                    }
                }
            }
            size_t next = 0;
            for (auto &[name, view] : state.instances)
            {
                const auto &active = free.at(name);
                for (size_t i = 0; i < active.size(); ++i)
                {
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        if (active[i][axis])
                        {
                            view.displacements[i][axis] = gc.at(next++);
                        }
                    }
                }
            }
            for (const auto &[name, active] : enabled)
            {
                auto &motion = state.motions[name];
                for (int axis = 0; axis < 6; ++axis)
                {
                    if (active[axis])
                    {
                        (axis < 3 ? motion.translation : motion.rotation)[axis % 3] = gc.at(next++);
                    }
                }
            }
            if (next != gc.size())
            {
                throw std::runtime_error("Equilibrium size differs from the model's free coordinates");
            }
            for (const auto &[key, couple] : model.couples)
            {
                auto &view = state.instances.at(couple.instance);
                const auto &motion = state.motions.at(couple.rp);
                const Rotation rotation(motion.rotation);
                for (const auto id : members(couple))
                {
                    const auto offset = view.nodes[id] - model.points.at(couple.rp);
                    view.displacements[id] = rotation(offset) - offset + motion.translation;
                }
            }
            // A fixed coordinate can also be a dependent node of a rigid couple.
            for (const auto &[key, boundary] : model.boundaries)
            {
                if (boundary.rp.isEmpty())
                {
                    auto &u = state.instances.at(boundary.instance).displacements;
                    for (const auto id : members(boundary))
                    {
                        for (const auto axis : boundary.components)
                        {
                            u[id][axis] = 0;
                        }
                    }
                }
            }
            return state;
        }

        std::ofstream table(const QString &path)
        {
            std::ofstream out;
            out.exceptions(std::ios::badbit | std::ios::failbit);
            out.open(QFileInfo(path).filesystemFilePath());
            out.precision(std::numeric_limits<double>::max_digits10);
            return out;
        }

        std::ostream &operator<<(std::ostream &out, const Point &p)
        {
            return out << ',' << p[0] << ',' << p[1] << ',' << p[2];
        }

        std::string quoted(QString name)
        {
            return ('"' + name.replace("\"", "\"\"") + '"').toStdString();
        }

        /// Keep load targets and names identical to the independent analysis editor.
        QJsonArray loadTable(const Model &model, const Step &step)
        {
            QJsonArray result;
            for (const auto &[name, values] : step.loads)
            {
                const auto &load = model.loads.at(name);
                const auto &t = load.targets;
                const QString target = load.type == "Contact"      ? t[0] + " · " + t[2] + " / " + t[1] + " · " + t[3]
                                       : load.type == "PenaltyDof" ? t[0]
                                                                   : t.join(" · ");
                QJsonArray numbers;
                for (double x : values)
                {
                    numbers.append(x);
                }
                result.append(QJsonObject{
                    {"name", name}, {"type", load.type}, {"target", target}, {"values", numbers}, {"enabled", true}});
            }
            return result;
        }
    }

    void analyze(const QJsonObject &request, const QString &prefix)
    {
        if (request.contains("loads"))
        {
            throw std::runtime_error("Solving a new load condition requires the optimization kernel");
        }
        const auto path = request["result"].toString();
        const bool solved = !path.isEmpty();
        const bool preview = request["mesh_only"].toBool();
        const auto stamp = preview && solved ? sourceStamp(request) : QString();
        const auto model = readModel(request["model"].toString());
        Equilibrium result;
        if (solved)
        {
            result = readEquilibrium(path, model.hash);
            const auto expected = request["case"].toString();
            const auto numeric = [](const QString &x)
            { return !x.isEmpty() && std::ranges::all_of(x, [](QChar c) { return c.isDigit(); }); };
            if (result.step.name != expected &&
                !(numeric(result.step.name) && numeric(expected) &&
                  QFileInfo(path).fileName().startsWith("result_" + expected + "_iter_")))
            {
                throw std::runtime_error("Expected a converged result for " + expected.toStdString());
            }
        }
        else
        {
            result.step = model.steps.empty() ? Step{"analysis", {}, {}} : model.steps.front();
        }
        const auto state = assemble(model, result.gc, solved);
        // A deferred export needs only its selected table. Ordinary analysis still emits all three.
        const auto location = request["table"].toString();
        const auto wants = [&](const char *key)
        { return solved && !preview && (location.isEmpty() || location == key); };
        if (wants("reference_points"))
        {
            auto references = table(prefix + ".reference_points.csv");
            references << "reference_point_id,reference_point,X,Y,Z,U1,U2,U3,U,UR1,UR2,UR3,UR,x,y,z\n";
            size_t serial = 0;
            for (const auto &[name, motion] : state.motions)
            {
                const auto x = model.points.at(name);
                const auto &[u, r] = motion;
                references << ++serial << ',' << quoted(name) << x << u << ',' << vtkMath::Norm(u.data()) << r << ','
                           << vtkMath::Norm(r.data()) << (x + u) << '\n';
            }
            references.close();
            if (!location.isEmpty())
            {
                return;
            }
        }
        vtkNew<vtkPolyData> mesh;
        vtkNew<vtkPoints> points;
        points->SetDataTypeToDouble();
        vtkNew<vtkCellArray> triangles;
        vtkNew<vtkDoubleArray> displacements;
        displacements->SetName("U");
        displacements->SetNumberOfComponents(3);
        QJsonArray fields;
        std::vector<vtkSmartPointer<vtkDoubleArray>> arrays;
        std::ofstream nodes, elements;
        double maximum = 0;
        bool hasElements = false;
        if (wants("elements"))
        {
            elements = table(prefix + ".elements.csv");
            elements << "instance,element_block,element_id,integration_point,CX,CY,CZ,X,Y,Z,"
                        "strain_energy_density,reference_volume,strain_energy,S11,S22,S33,S12,S13,S23,"
                        "S_Mises,E11,E22,E33,E12,E13,E23\n";
        }
        if (wants("nodes"))
        {
            nodes = table(prefix + ".csv");
            nodes << "instance,node_id,X,Y,Z,U1,U2,U3,U,x,y,z";
            for (const auto *name : contours)
            {
                nodes << ',' << name;
            }
            nodes << '\n';
        }
        if (solved)
        {
            const auto field = [&](const char *name)
            {
                fields.append(name);
                auto &array = arrays.emplace_back(vtkSmartPointer<vtkDoubleArray>::New());
                array->SetName(name);
                mesh->GetPointData()->AddArray(array);
            };
            for (const auto *name : {"U_mag", "U1", "U2", "U3"})
            {
                field(name);
            }
            for (const auto *name : contours)
            {
                field(name);
            }
        }
        for (const auto &[name, view] : state.instances)
        {
            const auto &part = model.parts.at(model.instances.at(name).part);
            hasElements |=
                std::ranges::any_of(part.blocks, [](const auto &entry) { return !entry.second.rows.empty(); });
            const auto offset = points->GetNumberOfPoints();
            for (const auto &face : exterior(part))
            {
                const vtkIdType ids[]{vtkIdType(offset + face[0]), vtkIdType(offset + face[1]),
                                      vtkIdType(offset + face[2])};
                triangles->InsertNextCell(3, ids);
            }
            const auto values =
                solved ? project(name, part, view.nodes, view.displacements, elements) : std::vector<Components>();
            const auto label = quoted(name);
            for (size_t index = 0; index < view.nodes.size(); ++index)
            {
                const auto &x = view.nodes[index], &u = view.displacements[index];
                points->InsertNextPoint(x.data());
                displacements->InsertNextTuple(u.data());
                if (!solved)
                {
                    continue;
                }
                const auto magnitude = std::hypot(u[0], u[1], u[2]);
                maximum = std::max(maximum, magnitude);
                arrays[0]->InsertNextValue(magnitude);
                for (int i = 0; i < 3; ++i)
                {
                    arrays[1 + i]->InsertNextValue(u[i]);
                }
                for (size_t k = 0; k < contours.size(); ++k)
                {
                    arrays[k + 4]->InsertNextValue(values[index][k]);
                }
                if (nodes.is_open())
                {
                    nodes << label << ',' << index + 1 << x << u << ',' << magnitude << (x + u);
                    for (double v : values[index])
                    {
                        nodes << ',' << v;
                    }
                    nodes << '\n';
                }
            }
        }
        if (nodes.is_open())
        {
            nodes.close();
        }
        if (elements.is_open())
        {
            elements.close();
        }
        if (!location.isEmpty())
        {
            return;
        }
        mesh->SetPoints(points);
        mesh->SetPolys(triangles);
        mesh->GetPointData()->AddArray(displacements);
        vtkNew<vtkXMLPolyDataWriter> writer;
        writer->SetInputData(mesh);
        if (preview)
        {
            // Temporary meshes are read locally as soon as the worker exits.
            writer->SetDataModeToAppended();
            writer->EncodeAppendedDataOff();
            writer->SetCompressorTypeToNone();
        }
        writer->SetFileName((prefix + ".vtp").toUtf8().constData());
        if (!writer->Write())
        {
            throw std::runtime_error("Cannot write the analysis mesh");
        }
        const auto summary = solved ? QString("%1  ·  %2 nodes  ·  %3 reference points\nmax |U| = %4")
                                          .arg(result.step.name)
                                          .arg(points->GetNumberOfPoints())
                                          .arg(model.points.size())
                                          .arg(maximum, 0, 'g', 8)
                                    : QString("%1 nodes").arg(points->GetNumberOfPoints());
        QJsonObject report{{"case", solved ? request["case"].toString() : result.step.name},
                           {"fields", fields},
                           {"loads", loadTable(model, result.step)},
                           {"summary", summary}};
        if (preview && solved)
        {
            report["archive"] = QJsonObject{{"model", request["model"]},
                                            {"result", path},
                                            {"case", request["case"]},
                                            {"stamp", stamp},
                                            {"nodes", points->GetNumberOfPoints() > 0},
                                            {"reference_points", !state.motions.empty()},
                                            {"elements", hasElements}};
        }
        writeJson(prefix + ".json", report);
    }
}
