#include "scene.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QVector3D>
#include <QXmlStreamReader>

#include <vtkAppendPolyData.h>
#include <vtkArrowSource.h>
#include <vtkBoundingBox.h>
#include <vtkCellArray.h>
#include <vtkCubeSource.h>
#include <vtkCleanPolyData.h>
#include <vtkCylinderSource.h>
#include <vtkDataSetSurfaceFilter.h>
#include <vtkDoubleArray.h>
#include <vtkFeatureEdges.h>
#include <vtkImageData.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkSTLReader.h>
#include <vtkSphereSource.h>
#include <vtkThreshold.h>
#include <vtkTubeFilter.h>
#include <vtkTransform.h>
#include <vtkTransformFilter.h>
#include <vtkXMLImageDataReader.h>
#include <vtkXMLPolyDataReader.h>
#include <vtkXMLUnstructuredGridReader.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

namespace morphopt::ui
{
    namespace
    {
        using Mesh = vtkSmartPointer<vtkPolyData>;
        constexpr double shellOpacity = .28;
        const QStringList colors{"#71899a", "#a77b6d", "#6f8e83", "#887e9d",
                                 "#aa905f", "#82916a", "#a47787", "#718397"};

        QVector3D vector(const QJsonValue &value)
        {
            const auto xyz = value.toArray();
            return QVector3D(xyz.at(0).toDouble(), xyz.at(1).toDouble(), xyz.at(2).toDouble());
        }

        QList<QJsonObject> children(const QJsonObject &object, const QString &kind)
        {
            QList<QJsonObject> result;
            for (const QJsonValue node : object["children"].toArray())
            {
                if (node["kind"].toString() == kind)
                {
                    result.append(node.toObject());
                }
            }
            return result;
        }

        QJsonObject group(const QJsonObject &root, const QString &kind)
        {
            return children(root, kind).value(0);
        }

        Mesh transformed(vtkPolyData *input, const QVector3D &translation, const QVector3D &rotation = {},
                         double scale = 1.)
        {
            vtkNew<vtkTransform> transform;
            transform->Translate(translation.x(), translation.y(), translation.z());
            if (!rotation.isNull())
            {
                const auto axis = rotation.normalized();
                transform->RotateWXYZ(rotation.length() * 180. / std::numbers::pi, axis.x(), axis.y(), axis.z());
            }
            transform->Scale(scale, scale, scale);
            vtkNew<vtkTransformFilter> filter;
            filter->SetTransform(transform);
            filter->SetInputData(input);
            filter->Update();
            return vtkPolyData::SafeDownCast(filter->GetOutput());
        }

        Mesh ball(const QVector3D &center, double radius)
        {
            vtkNew<vtkSphereSource> source;
            source->SetRadius(radius);
            source->SetThetaResolution(48);
            source->SetPhiResolution(48);
            source->SetCenter(center.x(), center.y(), center.z());
            source->Update();
            return source->GetOutput();
        }

        Mesh readPoly(const QString &file, const QString &loadCase = {})
        {
            if (!QFileInfo(file).isFile())
            {
                return {};
            }
            if (file.endsWith(".stl", Qt::CaseInsensitive))
            {
                vtkNew<vtkSTLReader> reader;
                reader->SetFileName(file.toUtf8().constData());
                reader->Update();
                return reader->GetOutput();
            }
            if (file.endsWith(".vtu", Qt::CaseInsensitive))
            {
                vtkNew<vtkXMLUnstructuredGridReader> reader;
                reader->SetFileName(file.toUtf8().constData());
                vtkNew<vtkDataSetSurfaceFilter> filter;
                filter->SetInputConnection(reader->GetOutputPort());
                filter->Update();
                return filter->GetOutput();
            }
            vtkNew<vtkXMLPolyDataReader> reader;
            reader->SetFileName(file.toUtf8().constData());
            if (!loadCase.isEmpty())
            {
                reader->UpdateInformation();
                const auto field = ("U_" + loadCase).toUtf8();
                for (int i = 0; i < reader->GetNumberOfPointArrays(); ++i)
                {
                    const auto *key = reader->GetPointArrayName(i);
                    reader->SetPointArrayStatus(key, field == key);
                }
            }
            reader->Update();
            return reader->GetOutput();
        }

        Layer boundarySurface(const QJsonObject &params, const QString &directory, int index)
        {
            Layer layer;
            layer.name = "surface_" + QString::number(index);
            const auto type = params["type"].toString();
            const auto point = vector(params["init_location"]);
            const double radius = params["r0"].toDouble();
            if (type == "mesh_surface")
            {
                layer.mesh = readPoly(QDir(directory).absoluteFilePath(params["path_stl"].toString()));
            }
            else if (radius > 0 && type == "cpgeo_sphere")
            {
                layer.mesh = ball(point, radius);
            }
            else if (radius > 0 && type.endsWith("_cylinder") && params["length"].toDouble() > 0.)
            {
                vtkNew<vtkCylinderSource> cylinder;
                const double length = params["length"].toDouble();
                cylinder->SetRadius(radius);
                cylinder->SetHeight(length);
                cylinder->SetResolution(64);
                cylinder->Update();
                layer.mesh = transformed(cylinder->GetOutput(), point + QVector3D(0., 0., length * .5),
                                         QVector3D(std::numbers::pi * .5, 0., 0.));
                if (type == "bsp_cylinder" || params["fix_end_caps"].toBool(true))
                {
                    for (vtkIdType i = 0; i < layer.mesh->GetNumberOfCells(); ++i)
                    {
                        double bounds[6];
                        layer.mesh->GetCellBounds(i, bounds);
                        const auto cap = bounds[5] - bounds[4] <= length * 1e-6;
                        layer.cellNames.append(
                            layer.name + (cap ? (bounds[4] > point.z() + length * .5 ? "_Head" : "_Bottom") : "_All"));
                    }
                }
            }
            return layer;
        }

        QList<Layer> localGeometry(const QJsonObject &part, const QJsonArray &updates, const QString &base,
                                   const QMap<QString, Layer> &previews)
        {
            const auto name = part["name"].toString();
            const auto params = part["params"].toObject();
            const auto type = params["type"].toString();
            if (type == "CADPart" || type == "INPPart")
            {
                return previews.contains(name) ? QList<Layer>{previews[name]} : QList<Layer>{};
            }
            if (type == "BoxPart")
            {
                vtkNew<vtkCubeSource> box;
                box->SetBounds(0, params["length"].toDouble(), 0, params["height"].toDouble(), 0,
                               params["depth"].toDouble());
                box->Update();
                const auto exterior = params["exterior_surface"].toString();
                Layer layer{exterior.isEmpty() ? QString("extern") : exterior, box->GetOutput()};
                layer.cellNames = {"surface_xmin", "surface_xmax", "surface_ymin",
                                   "surface_ymax", "surface_zmin", "surface_zmax"};
                return {layer};
            }
            QMap<int, QJsonObject> relations;
            for (const QJsonValue update : updates)
            {
                if (update["part_name"].toString() != name)
                {
                    continue;
                }
                for (const QJsonValue rule : update["symmetry_constraints"].toArray())
                {
                    if (rule["type"].toString().endsWith("Relation"))
                    {
                        relations.insert(rule["related_surface_index"].toInt(), rule.toObject());
                    }
                }
            }
            const auto surfaces = children(part, "surface");
            QList<Layer> layers;
            for (int i = 0; i < surfaces.size(); ++i)
            {
                int source = i;
                QList<QJsonArray> poses;
                while (relations.contains(source) && poses.size() < relations.size())
                {
                    const auto rule = relations.value(source);
                    poses.prepend(rule["params"]["pose"].toArray());
                    source = rule["surface_index"].toInt();
                }
                if (relations.contains(source) || source < 0 || source >= surfaces.size())
                {
                    continue;
                }
                auto layer = boundarySurface(surfaces[source]["params"].toObject(), base, i);
                if (!layer.mesh || !layer.mesh->GetNumberOfPoints())
                {
                    continue;
                }
                for (const auto &pose : poses)
                {
                    layer.mesh =
                        transformed(layer.mesh, vector(pose), vector(QJsonArray{pose.at(3), pose.at(4), pose.at(5)}));
                }
                layer.opacity = (i == 0 && surfaces.size() > 1) ? shellOpacity : 1.;
                layers.append(layer);
            }
            return layers;
        }

        QVector3D point(const double *v)
        {
            return QVector3D(v[0], v[1], v[2]);
        }

        Mesh arrow(const QVector3D &start, const QVector3D &direction, double scale)
        {
            vtkNew<vtkArrowSource> glyph;
            glyph->SetTipResolution(20);
            glyph->SetTipLength(.25);
            glyph->SetTipRadius(.055);
            glyph->SetShaftRadius(.015);
            glyph->SetShaftResolution(20);
            glyph->Update();
            auto axis = QVector3D::crossProduct({1, 0, 0}, direction).normalized();
            if (axis.isNull())
            {
                axis = {0, 0, 1};
            }
            return transformed(glyph->GetOutput(), start,
                               axis * std::acos(std::clamp(direction.normalized().x(), -1.f, 1.f)), scale);
        }

        Mesh lines(const QList<QVector3D> &vertices, double radius = 0.)
        {
            vtkNew<vtkPoints> points;
            vtkNew<vtkCellArray> cells;
            cells->InsertNextCell(vertices.size());
            for (const auto &p : vertices)
            {
                cells->InsertCellPoint(points->InsertNextPoint(p.x(), p.y(), p.z()));
            }
            Mesh mesh = Mesh::New();
            mesh->SetPoints(points);
            mesh->SetLines(cells);
            if (radius <= 0.)
            {
                return mesh;
            }
            vtkNew<vtkTubeFilter> tube;
            tube->SetInputData(mesh);
            tube->SetRadius(radius);
            tube->SetNumberOfSides(20);
            tube->CappingOn();
            tube->Update();
            return tube->GetOutput();
        }

        void addLoads(Scene &scene, const QJsonObject &root, const QJsonObject &values)
        {
            const auto components = children(group(root, "loads"), "fea_component");
            QMap<QString, QVector3D> references;
            for (const auto &node : components)
            {
                const auto params = node["params"].toObject();
                if (params["type"] == "ReferencePoint")
                {
                    references.insert(node["name"].toString(), vector(params["rp_location"]));
                }
            }
            // Scale symbols by a typical part width so long, slender assemblies stay legible.
            const auto median = [](QList<double> &values)
            {
                std::ranges::sort(values);
                return .5 * (values[values.size() / 2] + values[(values.size() - 1) / 2]);
            };
            vtkBoundingBox bounds;
            QList<double> widths;
            for (const auto &layer : scene.layers)
            {
                if (layer.kind != LayerKind::Surface)
                {
                    continue;
                }
                const auto *box = layer.mesh->GetBounds();
                bounds.AddBounds(box);
                QList<double> extents;
                for (int j = 0; j < 6; j += 2)
                {
                    if (box[j + 1] > box[j])
                    {
                        extents << box[j + 1] - box[j];
                    }
                }
                if (!extents.empty())
                {
                    widths << median(extents);
                }
            }
            const double diagonal = bounds.IsValid() ? bounds.GetDiagonalLength() : 1.;
            const double length = widths.empty() ? diagonal : std::min(diagonal, 4. * median(widths));
            const double scale = std::max(1e-6, length * .04);
            auto targetMesh = [&](const QJsonObject &params) -> Mesh
            {
                auto set = params["set_nodes_name"].toString(params["surface_name"].toString());
                if (set.startsWith("face_") && set.endsWith("_nodes"))
                {
                    set.chop(6);
                }
                if (set.startsWith("nodes_"))
                {
                    set.replace(0, 6, "surface_");
                }
                for (const auto &layer : std::as_const(scene.layers))
                {
                    if (layer.kind != LayerKind::Surface || layer.instance != params["instance_name"].toString())
                    {
                        continue;
                    }
                    if (set.isEmpty() || set == "extern" || set == "all" || set == layer.name + "_All")
                    {
                        return layer.mesh;
                    }
                    if (layer.cellNames.contains(set))
                    {
                        return faceMesh(layer, set);
                    }
                }
                return {};
            };
            for (const auto &node : components)
            {
                const auto name = node["name"].toString();
                const auto params = node["params"].toObject();
                const auto type = params["type"].toString();
                const auto rp = params["rp_name"].toString(params["obj_name"].toString());
                const auto center = references.value(rp);
                const auto args = values[name].toArray();
                const auto direction = vector(values[name]);
                Layer layer{name, {}, LayerKind::Load, QColor("#ffbe57")};
                layer.load = params;
                layer.load.insert("values", args);
                layer.label = name;
                if (type == "ReferencePoint")
                {
                    layer.color = QColor("#dfad62");
                    layer.mesh = ball(references[name], length * .01);
                    vtkNew<vtkAppendPolyData> cross;
                    for (int i = 0; i < 3; ++i)
                    {
                        QVector3D axis;
                        axis[i] = length * .018;
                        cross->AddInputData(lines({references[name] - axis, references[name] + axis}));
                    }
                    cross->Update();
                    layer.accent = cross->GetOutput();
                }
                else if (type == "BoundaryCondition" || type == "Couple")
                {
                    auto surface = targetMesh(params);
                    if (!surface || !surface->GetNumberOfPoints())
                    {
                        continue;
                    }
                    layer.color = QColor(type == "Couple" ? "#dcae67" : "#398bd0");
                    layer.opacity = type == "Couple" ? .46 : .6;
                    layer.mesh = surface;
                    vtkNew<vtkFeatureEdges> border;
                    border->SetInputData(surface);
                    border->FeatureEdgesOff();
                    border->ManifoldEdgesOff();
                    border->NonManifoldEdgesOff();
                    border->BoundaryEdgesOn();
                    border->Update();
                    layer.accent = border->GetOutput();
                    if (type == "Couple" && references.contains(rp))
                    {
                        vtkNew<vtkAppendPolyData> links;
                        links->AddInputData(layer.accent);
                        // Farthest-point sampling avoids bunching spokes on locally refined meshes.
                        const auto count = surface->GetNumberOfPoints();
                        std::vector<double> distances(count, std::numeric_limits<double>::max());
                        double target[3];
                        surface->GetCenter(target);
                        for (int spoke = 0; spoke < 8 && spoke < count; ++spoke)
                        {
                            for (vtkIdType i = 0; i < count; ++i)
                            {
                                const auto squared = vtkMath::Distance2BetweenPoints(surface->GetPoint(i), target);
                                distances[i] = std::min(squared, distances[i]);
                            }
                            const auto farthest = std::ranges::max_element(distances);
                            if (*farthest <= 0.)
                            {
                                break;
                            }
                            surface->GetPoint(farthest - distances.begin(), target);
                            links->AddInputData(lines({center, point(target)}));
                            if (spoke == 0)
                            {
                                std::ranges::fill(distances, std::numeric_limits<double>::max());
                            }
                        }
                        links->Update();
                        layer.accent = links->GetOutput();
                    }
                }
                else if (type == "BoundaryConditionRP")
                {
                    layer.color = QColor("#4aa3df");
                    layer.mesh = ball(center, length * .008);
                }
                else if (type.endsWith("Joint"))
                {
                    layer.mesh =
                        lines({references[params["rp_name1"].toString()], references[params["rp_name2"].toString()]});
                }
                else if (args.isEmpty())
                {
                    continue;
                }
                else if (type == "Pressure" && args.first().toDouble() != 0.)
                {
                    const auto mesh = targetMesh(params);
                    if (!mesh || mesh->GetNumberOfCells() == 0)
                    {
                        continue;
                    }
                    layer.color = QColor("#38c7ce");
                    layer.opacity = .9;
                    layer.mesh = mesh;
                    layer.label += "  " + QString::number(args.first().toDouble(), 'g', 4);
                    vtkNew<vtkAppendPolyData> arrows;
                    const auto count = std::min<vtkIdType>(3, mesh->GetNumberOfCells());
                    for (vtkIdType sample = 0; sample < count; ++sample)
                    {
                        const auto i = sample * (mesh->GetNumberOfCells() - 1) / std::max<vtkIdType>(1, count - 1);
                        vtkIdType n = 0;
                        const vtkIdType *ids = nullptr;
                        mesh->GetCellPoints(i, n, ids);
                        if (n < 3)
                        {
                            continue;
                        }
                        const auto a = point(mesh->GetPoint(ids[0]));
                        const auto b = point(mesh->GetPoint(ids[1]));
                        const auto c = point(mesh->GetPoint(ids[2]));
                        const auto d = QVector3D::normal(a, b, c) * float(args.first().toDouble() > 0 ? 1. : -1.);
                        if (!d.isNull())
                        {
                            QVector3D middle;
                            for (vtkIdType k = 0; k < n; ++k)
                            {
                                middle += point(mesh->GetPoint(ids[k]));
                            }
                            arrows->AddInputData(arrow(middle / float(n), d, length * .04));
                        }
                    }
                    if (arrows->GetNumberOfInputConnections(0) == 0)
                    {
                        continue;
                    }
                    arrows->Update();
                    layer.accent = arrows->GetOutput();
                }
                else if (type.startsWith("Spring"))
                {
                    auto start = type == "SpringToGround" ? center : references[params["rp_name1"].toString()];
                    auto end = type == "SpringToGround" ? vector(QJsonArray{args.at(2), args.at(3), args.at(4)})
                                                        : references[params["rp_name2"].toString()];
                    const auto axis = end - start;
                    if (axis.isNull())
                    {
                        continue;
                    }
                    layer.color = QColor("#c084fc");
                    const auto side = QVector3D::normal(
                        axis, std::abs(axis.normalized().z()) < .85f ? QVector3D(0, 0, 1) : QVector3D(0, 1, 0));
                    const double amplitude = std::min(length * .015, axis.length() * .04);
                    QList<QVector3D> points;
                    for (int i = 0; i < 64; ++i)
                    {
                        const float t = i / 63.f;
                        points << start + axis * t + side * float(amplitude * std::sin(t * 12. * std::numbers::pi));
                    }
                    layer.mesh = lines(points, std::min(length * .0025, axis.length() * .01));
                }
                else if (type == "PenaltyDoF" && args.size() >= 2)
                {
                    layer.color = QColor("#ec4899");
                    layer.mesh = ball(center, length * .008);
                }
                else if (type == "ConcentratedMoment" && !direction.isNull())
                {
                    const auto axis = direction.normalized();
                    const auto first =
                        QVector3D::normal(axis, std::abs(axis.x()) < .85f ? QVector3D(1, 0, 0) : QVector3D(0, 1, 0));
                    const auto second = QVector3D::crossProduct(axis, first);
                    const double end = 1.65 * std::numbers::pi;
                    QList<QVector3D> points;
                    for (int i = 0; i < 48; ++i)
                    {
                        const double t = end * i / 47.;
                        points << center +
                                      (first * float(std::cos(t)) + second * float(std::sin(t))) * float(length * .045);
                    }
                    const auto tangent = second * float(std::cos(end)) - first * float(std::sin(end));
                    layer.color = QColor("#f1c40f");
                    layer.mesh = lines(points, length * .0025);
                    layer.accent = arrow(points.last(), tangent, scale * .45);
                }
                else if ((type == "ConcentratedForce" || type == "Bodyforce") && !direction.isNull())
                {
                    const auto target = type == "Bodyforce" ? targetMesh(params) : Mesh{};
                    layer.color = QColor(type == "Bodyforce" ? "#ff8c42" : "#e74c3c");
                    layer.mesh = arrow(target ? point(target->GetCenter()) : center, direction, scale);
                }
                if (layer.mesh)
                {
                    scene.layers.append(layer);
                }
            }
        }

        Mesh densitySurface(const QString &path, double cutoff)
        {
            vtkNew<vtkXMLImageDataReader> reader;
            reader->SetFileName(path.toUtf8().constData());
            reader->Update();
            const auto *name = "density";
            auto *grid = reader->GetOutput();
            const auto values = grid->GetPointData()->GetArray(name);
            if (!values || !values->GetNumberOfTuples())
            {
                return {};
            }
            auto *limit = grid->GetFieldData()->GetArray("density_max");
            const double maximum = limit && limit->GetNumberOfTuples() ? limit->GetTuple1(0) : values->GetRange()[1];
            vtkNew<vtkThreshold> filter;
            filter->SetInputData(grid);
            filter->SetInputArrayToProcess(0, 0, 0, vtkDataObject::FIELD_ASSOCIATION_POINTS, name);
            filter->SetUpperThreshold(cutoff * maximum);
            filter->AllScalarsOff();
            filter->SetThresholdFunction(vtkThreshold::THRESHOLD_UPPER);
            vtkNew<vtkDataSetSurfaceFilter> surface;
            surface->SetInputConnection(filter->GetOutputPort());
            surface->Update();
            return surface->GetOutput();
        }

        Mesh warp(Mesh mesh, const QString &name, double scale)
        {
            auto *field = mesh->GetPointData()->GetArray(name.isEmpty() ? "U" : ("U_" + name).toUtf8().constData());
            if (!field || field->GetNumberOfComponents() != 3 ||
                field->GetNumberOfTuples() != mesh->GetNumberOfPoints())
            {
                return {};
            }
            vtkNew<vtkDoubleArray> norm;
            if (!name.isEmpty())
            {
                norm->SetName("|U|");
                norm->SetNumberOfValues(mesh->GetNumberOfPoints());
            }
            for (vtkIdType i = 0; i < mesh->GetNumberOfPoints(); ++i)
            {
                double x[3], u[3];
                mesh->GetPoint(i, x);
                field->GetTuple(i, u);
                if (!name.isEmpty())
                {
                    norm->SetValue(i, vtkMath::Norm(u));
                }
                for (int j = 0; j < 3; ++j)
                {
                    x[j] += scale * u[j];
                }
                mesh->GetPoints()->SetPoint(i, x);
            }
            mesh->GetPoints()->Modified();
            if (!name.isEmpty())
            {
                mesh->GetPointData()->AddArray(norm);
            }
            return mesh;
        }
    }

    Layer previewMesh(const QJsonObject &preview)
    {
        Layer layer;
        layer.name = "extern";
        const auto vertices = preview["vertices"].toArray();
        const auto faces = preview["triangles"].toArray();
        const auto tags = preview["tags"].toArray();
        vtkNew<vtkPoints> points;
        points->SetDataTypeToDouble();
        for (const auto &v : vertices)
        {
            const auto coord = v.toArray();
            points->InsertNextPoint(coord.at(0).toDouble(), coord.at(1).toDouble(), coord.at(2).toDouble());
        }
        // Keep adjacent CAD patches separate for sharp normals and visible face boundaries.
        const bool cad = !tags.empty() && tags.first().isDouble();
        // Gmsh entity tags can start at one and contain gaps. FEA names follow sorted entity order.
        QMap<int, QString> faceNames;
        if (cad)
        {
            for (const auto &tag : tags)
            {
                faceNames.insert(tag.toInt(), {});
            }
            for (auto &name : faceNames)
            {
                name = "face_" + QString::number(layer.cadFaceCount++);
            }
        }
        vtkNew<vtkPoints> patches;
        patches->SetDataTypeToDouble();
        QHash<std::pair<int, vtkIdType>, vtkIdType> indices;
        vtkNew<vtkCellArray> cells;
        for (qsizetype i = 0; i < faces.size(); ++i)
        {
            const auto face = faces[i].toArray();
            vtkIdType ids[] = {face.at(0).toInt(-1), face.at(1).toInt(-1), face.at(2).toInt(-1)};
            if (std::ranges::any_of(ids, [&](auto id) { return id < 0 || id >= points->GetNumberOfPoints(); }))
            {
                continue;
            }
            const auto tag = tags.at(i);
            if (cad)
            {
                for (auto &id : ids)
                {
                    const auto key = std::pair{tag.toInt(), id};
                    if (!indices.contains(key))
                    {
                        indices.insert(key, patches->InsertNextPoint(points->GetPoint(id)));
                    }
                    id = indices.value(key);
                }
            }
            cells->InsertNextCell(3, ids);
            layer.cellNames << (tag.isString()   ? tag.toString()
                                : tag.isDouble() ? faceNames.value(tag.toInt())
                                                 : "extern");
        }
        layer.mesh = Mesh::New();
        layer.mesh->SetPoints(cad ? patches.GetPointer() : points.GetPointer());
        layer.mesh->SetPolys(cells);
        if (cad)
        {
            vtkNew<vtkFeatureEdges> borders;
            borders->SetInputData(layer.mesh);
            borders->BoundaryEdgesOn();
            borders->FeatureEdgesOff();
            borders->NonManifoldEdgesOff();
            borders->ManifoldEdgesOff();
            borders->Update();
            layer.accent = borders->GetOutput();
        }
        return layer;
    }

    Mesh faceMesh(const Layer &layer, const QString &name)
    {
        if (layer.cellNames.isEmpty())
        {
            return layer.mesh;
        }
        Mesh mesh = Mesh::New();
        mesh->SetPoints(layer.mesh->GetPoints());
        vtkNew<vtkCellArray> cells;
        for (qsizetype i = 0; i < layer.cellNames.size(); ++i)
        {
            if (layer.cellNames[i] != name)
            {
                continue;
            }
            vtkIdType n = 0;
            const vtkIdType *ids = nullptr;
            layer.mesh->GetCellPoints(i, n, ids);
            cells->InsertNextCell(n, ids);
        }
        mesh->SetPolys(cells);
        vtkNew<vtkCleanPolyData> clean;
        clean->SetInputData(mesh);
        clean->Update();
        return clean->GetOutput();
    }

    Scene definitionScene(const QJsonObject &document, const QString &baseDirectory,
                          const QMap<QString, Layer> &previews, const QString &loadCase, const QString &partName)
    {
        Scene scene;
        const auto root = document["root"].toObject();
        const auto steps = group(root, "steps").value("params")["step_values"].toObject();
        scene.cases = steps.keys();
        const auto updates = group(root, "updater").value("params")["geometry"].toArray();
        const auto parts = children(group(root, "geometry"), "part");
        const auto materials = children(group(root, "materials"), "material");
        int index = 0;
        for (const auto &part : parts)
        {
            const auto name = part["name"].toString();
            if (!partName.isEmpty() && partName != name)
            {
                continue;
            }
            auto geometry = localGeometry(part, updates, baseDirectory, previews);
            if (geometry.empty())
            {
                continue;
            }
            for (const auto &material : materials)
            {
                const auto params = material["params"].toObject();
                const auto bounds = params["bounding_box"].toArray();
                if (params["part_name"] != name || bounds.size() != 6)
                {
                    continue;
                }
                vtkNew<vtkCubeSource> box;
                box->SetBounds(bounds.at(0).toDouble(), bounds.at(1).toDouble(), bounds.at(2).toDouble(),
                               bounds.at(3).toDouble(), bounds.at(4).toDouble(), bounds.at(5).toDouble());
                box->Update();
                geometry.append(
                    {material["name"].toString(), box->GetOutput(), LayerKind::MaterialRegion, QColor("#7f8c8d"), .6});
            }
            auto instances = children(part, "instance");
            if (instances.empty() || !partName.isEmpty())
            {
                instances = QList<QJsonObject>{QJsonObject{}};
            }
            for (const auto &instance : instances)
            {
                const auto params = instance["params"].toObject();
                for (auto layer : geometry)
                {
                    if (!layer.mesh || !layer.mesh->GetNumberOfCells())
                    {
                        continue;
                    }
                    layer.part = name;
                    layer.instance = instance["name"].toString(name);
                    if (!instance.isEmpty())
                    {
                        layer.mesh = transformed(layer.mesh, vector(params["translation"]), vector(params["rotation"]));
                        if (layer.accent)
                        {
                            layer.accent =
                                transformed(layer.accent, vector(params["translation"]), vector(params["rotation"]));
                        }
                    }
                    if (layer.kind == LayerKind::Surface)
                    {
                        layer.color = instance.isEmpty() ? QColor("#77838c") : QColor(colors[index % colors.size()]);
                    }
                    scene.layers.append(layer);
                }
                ++index;
            }
        }
        if (partName.isEmpty() && !scene.layers.empty())
        {
            addLoads(scene, root, steps[loadCase].toObject());
        }
        return scene;
    }

    Scene meshScene(const QString &filePath, const QString &scalarName, double scale)
    {
        Scene scene;
        auto mesh = readPoly(filePath);
        if (mesh && scale != 0. && mesh->GetPointData()->HasArray("U"))
        {
            mesh = warp(mesh, {}, scale);
        }
        if (!mesh || !mesh->GetNumberOfPoints())
        {
            scene.errors << filePath;
            return scene;
        }
        Layer layer{QFileInfo(filePath).fileName(), mesh};
        layer.field = scalarName;
        if (!scalarName.isEmpty())
        {
            layer.kind = LayerKind::Field;
        }
        scene.layers.append(layer);
        return scene;
    }

    Scene resultScene(const QString &runDirectory, int iteration, const QString &loadCase, double deformationScale,
                      double densityThreshold, const QString &component)
    {
        Scene scene;
        const auto folder = QDir(runDirectory + "/log/views");
        const auto stem = QString("iteration_%1").arg(iteration, 6, 10, QLatin1Char('0'));
        QFile index(folder.filePath(stem + ".vtm"));
        if (!index.open(QIODevice::ReadOnly))
        {
            scene.errors << index.errorString() + " · " + index.fileName();
            return scene;
        }
        QFile cases(folder.filePath(stem + "/load_cases.json"));
        if (cases.open(QIODevice::ReadOnly))
        {
            scene.cases = QJsonDocument::fromJson(cases.readAll()).object().keys();
        }
        QXmlStreamReader xml(&index);
        QStringList groups;
        while (!xml.atEnd())
        {
            xml.readNext();
            if (xml.isEndElement() && xml.name() == u"Block" && !groups.empty())
            {
                groups.removeLast();
            }
            if (!xml.isStartElement())
            {
                continue;
            }
            if (xml.name() == u"Block")
            {
                groups.append(xml.attributes().value("name").toString());
            }
            if (xml.name() != u"DataSet" || groups.isEmpty())
            {
                continue;
            }
            const auto name = xml.attributes().value("name").toString();
            const auto file = xml.attributes().value("file").toString();
            if (file.isEmpty())
            {
                continue;
            }
            const auto path = folder.filePath(file);
            const auto category = groups.first();
            const bool displacement = category == "Displacement";
            if (displacement == loadCase.isEmpty() || (!component.isEmpty() && groups.value(1) != component))
            {
                continue;
            }
            Layer layer;
            layer.name = name;
            layer.part = groups.value(1);
            layer.color = QColor("#77838c");
            if (!QFileInfo(path).isFile())
            {
                scene.errors.append(path);
                continue;
            }
            if (category == "Material")
            {
                scene.hasDensity = true;
                layer.mesh = densitySurface(path, densityThreshold);
                layer.kind = LayerKind::Field;
                layer.field = "density";
                layer.name = layer.part;
            }
            else
            {
                layer.mesh = readPoly(path, loadCase);
                if (layer.mesh && displacement)
                {
                    layer.mesh = warp(layer.mesh, loadCase, deformationScale);
                    layer.kind = LayerKind::Field;
                    layer.field = "|U|";
                    layer.instance = name;
                }
                else if (name.startsWith("net_"))
                {
                    layer.kind = LayerKind::Net;
                    layer.color = QColor("#f2b84b");
                }
                else if (name.startsWith("surface_"))
                {
                    const int surface = name.sliced(8).toInt();
                    layer.color = QColor(colors[std::max(0, surface) % colors.size()]);
                }
            }
            if (layer.mesh && (layer.mesh->GetNumberOfPoints() || category == "Material"))
            {
                scene.layers.append(layer);
            }
            else if (category != "Displacement" && category != "Material")
            {
                scene.errors.append(path);
            }
        }
        if (xml.hasError())
        {
            scene.errors.append(xml.errorString());
        }
        for (auto &layer : scene.layers)
        {
            if (layer.name == "surface_0" &&
                std::ranges::any_of(scene.layers, [&](const Layer &other)
                                    { return other.part == layer.part && other.name == "surface_1"; }))
            {
                layer.opacity = shellOpacity;
            }
        }
        return scene;
    }
}
