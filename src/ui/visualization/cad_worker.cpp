#include "cad.h"

#include "inp.h"
#include "scene.h"
#include "utils/gmsh.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryFile>

#include <vtkCleanPolyData.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPolyDataNormals.h>
#include <vtkTriangleFilter.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <set>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace morphopt::ui
{
    namespace
    {
        using gmsh::call;

        // The Gmsh C API allocates every output vector, including the nested boolean maps.
        template <class T> struct Buffer
        {
            T *data = nullptr;
            size_t size = 0;
            Buffer() = default;
            Buffer(const Buffer &) = delete;
            Buffer &operator=(const Buffer &) = delete;
            ~Buffer()
            {
                if (data)
                {
                    if constexpr (std::is_pointer_v<T>)
                    {
                        for (const auto entry : std::span(data, size))
                        {
                            gmshFree(entry);
                        }
                    }
                    gmshFree(data);
                }
            }
        };

        QByteArray readFile(const QString &path)
        {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
            {
                throw std::runtime_error((path + ": " + file.errorString()).toStdString());
            }
            const auto bytes = file.readAll();
            if (file.error() != QFileDevice::NoError || bytes.isEmpty())
            {
                throw std::runtime_error("Cannot read " + path.toStdString());
            }
            return bytes;
        }

        std::vector<int> solids(const Buffer<int> &tags)
        {
            std::vector<int> result;
            for (size_t i = 0; i + 1 < tags.size; i += 2)
            {
                if (tags.data[i] == 3)
                {
                    result.insert(result.end(), {3, tags.data[i + 1]});
                }
            }
            return result;
        }

        /// Replay the ordered feature tree. Inputs to booleans and transforms are consumed.
        void replay(const QJsonArray &children)
        {
            constexpr double pi = std::numbers::pi;
            QSet<QString> ids;
            QMap<QString, std::vector<int>> current;
            for (const QJsonValue node : children)
            {
                if (node["kind"] != "cad_operation")
                {
                    continue;
                }
                const auto p = node["params"].toObject();
                const auto type = p["operation_type"].toString();
                const auto id = p["operation_id"].toString();
                if (id.isEmpty() || ids.contains(id))
                {
                    throw std::runtime_error("Missing or duplicate CAD feature id: " + id.toStdString());
                }
                ids.insert(id);
                const auto value = [&](const char *key)
                {
                    if (!p[key].isDouble())
                    {
                        throw std::runtime_error("Expected CAD parameter " + id.toStdString() + "." + key);
                    }
                    return p[key].toDouble();
                };
                const auto take = [&](const char *key)
                {
                    const auto input = p[key].toString();
                    if (!current.contains(input))
                    {
                        throw std::runtime_error("Unknown or consumed CAD input: " + input.toStdString());
                    }
                    return current.take(input);
                };
                std::vector<int> result;
                if (type == "Box")
                {
                    result = {3, call(gmshModelOccAddBox, value("x"), value("y"), value("z"), value("dx"), value("dy"),
                                      value("dz"), -1)};
                }
                else if (type == "Wedge")
                {
                    result = {3, call(gmshModelOccAddWedge, value("x"), value("y"), value("z"), value("dx"),
                                      value("dy"), value("dz"), -1, value("ltx"), nullptr, 0)};
                }
                else if (type == "Sphere")
                {
                    result = {3, call(gmshModelOccAddSphere, value("x"), value("y"), value("z"), value("radius"), -1,
                                      -pi / 2, pi / 2, 2 * pi)};
                }
                else if (type == "Cylinder")
                {
                    result = {3, call(gmshModelOccAddCylinder, value("x"), value("y"), value("z"), value("dx"),
                                      value("dy"), value("dz"), value("radius"), -1, 2 * pi)};
                }
                else if (type == "Cone")
                {
                    result = {3, call(gmshModelOccAddCone, value("x"), value("y"), value("z"), value("dx"), value("dy"),
                                      value("dz"), value("radius1"), value("radius2"), -1, 2 * pi)};
                }
                else if (type == "Torus")
                {
                    result = {3, call(gmshModelOccAddTorus, value("x"), value("y"), value("z"), value("major_radius"),
                                      value("minor_radius"), -1, 2 * pi, nullptr, 0)};
                }
                else if (type == "StepImport")
                {
                    if (p.contains("file") == p.contains("data"))
                    {
                        throw std::runtime_error("StepImport requires exactly one of file or data.");
                    }
                    const auto bytes = p.contains("file")
                                           ? readFile(p["file"].toString())
                                           : QByteArray::fromBase64(p["data"].toString().toLatin1(),
                                                                    QByteArray::AbortOnBase64DecodingErrors);
                    QTemporaryFile step(QDir::temp().filePath("morphopt-XXXXXX.step"));
                    if (bytes.isEmpty() || !step.open() || step.write(bytes) != bytes.size() || !step.flush())
                    {
                        throw std::runtime_error("Cannot prepare STEP import.");
                    }
                    step.close();
                    Buffer<int> imported;
                    call(gmshModelOccImportShapes, step.fileName().toUtf8().constData(), &imported.data, &imported.size,
                         1, "step");
                    result = solids(imported);
                }
                else if (type == "Fuse" || type == "Cut" || type == "Intersect" || type == "Fragment")
                {
                    const auto object = take("object_id");
                    const auto tool = take("tool_id");
                    Buffer<int> out;
                    Buffer<int *> mapping;
                    Buffer<size_t> lengths;
                    const auto operation = type == "Fuse"        ? gmshModelOccFuse
                                           : type == "Cut"       ? gmshModelOccCut
                                           : type == "Intersect" ? gmshModelOccIntersect
                                                                 : gmshModelOccFragment;
                    call(operation, object.data(), object.size(), tool.data(), tool.size(), &out.data, &out.size,
                         &mapping.data, &lengths.data, &mapping.size, -1, 1, 1);
                    result = solids(out);
                }
                else
                {
                    result = take("input_id");
                    const int *entities = result.data();
                    const auto count = result.size();
                    if (type == "Translate")
                    {
                        call(gmshModelOccTranslate, entities, count, value("dx"), value("dy"), value("dz"));
                    }
                    else if (type == "Rotate")
                    {
                        call(gmshModelOccRotate, entities, count, value("x"), value("y"), value("z"), value("ax"),
                             value("ay"), value("az"), value("angle"));
                    }
                    else if (type == "Mirror")
                    {
                        call(gmshModelOccMirror, entities, count, value("a"), value("b"), value("c"), value("d"));
                    }
                    else if (type == "Dilate")
                    {
                        call(gmshModelOccDilate, entities, count, value("x"), value("y"), value("z"), value("sx"),
                             value("sy"), value("sz"));
                    }
                    else
                    {
                        throw std::runtime_error("Unknown CAD operation: " + type.toStdString());
                    }
                }
                if (result.empty())
                {
                    throw std::runtime_error("CAD operation produced no solid: " + id.toStdString());
                }
                current.insert(id, std::move(result));
            }
            if (current.empty())
            {
                throw std::runtime_error("No CAD features.");
            }
            call(gmshModelOccSynchronize);
        }

        QJsonArray indices(const std::set<qint64> &ids)
        {
            QJsonArray result;
            for (const auto row : ids)
            {
                result.append(row);
            }
            return result;
        }

        /// Use sorted OCC entity tags for face names, independently of the node numbering.
        QJsonObject cadPreview(const QJsonObject &params, bool sets)
        {
            const double size = params["mesh_size"].toDouble();
            if (!(size > 0))
            {
                throw std::runtime_error("Invalid CAD mesh size.");
            }
            call(gmshOptionSetNumber, "Mesh.MeshSizeMin", size);
            call(gmshOptionSetNumber, "Mesh.MeshSizeMax", size);
            call(gmshModelMeshGenerate, sets ? 3 : 2);
            Buffer<size_t> nodes;
            Buffer<double> coordinates, parameters;
            call(gmshModelMeshGetNodes, &nodes.data, &nodes.size, &coordinates.data, &coordinates.size,
                 &parameters.data, &parameters.size, -1, -1, 0, 0);
            if (coordinates.size != nodes.size * 3 || !nodes.size)
            {
                throw std::runtime_error("No CAD mesh nodes.");
            }
            QJsonArray vertices, all;
            std::unordered_map<size_t, qint64> rows;
            rows.reserve(nodes.size);
            for (size_t i = 0; i < nodes.size; ++i)
            {
                rows.emplace(nodes.data[i], i);
                const auto *point = coordinates.data + i * 3;
                vertices.append(QJsonArray{point[0], point[1], point[2]});
                if (sets)
                {
                    all.append(static_cast<qint64>(i));
                }
            }
            std::set<int> external;
            if (sets)
            {
                // A surface shared by two fragments belongs to both volumes, not their combined boundary.
                Buffer<int> volumes, boundary;
                call(gmshModelGetEntities, &volumes.data, &volumes.size, 3);
                call(gmshModelGetBoundary, volumes.data, volumes.size, &boundary.data, &boundary.size, 1, 0, 0);
                for (size_t i = 1; i < boundary.size; i += 2)
                {
                    external.insert(boundary.data[i]);
                }
            }
            Buffer<int> entities;
            call(gmshModelGetEntities, &entities.data, &entities.size, 2);
            std::set<int> faces;
            for (size_t i = 1; i < entities.size; i += 2)
            {
                faces.insert(entities.data[i]);
            }
            QJsonArray triangles, tags;
            QJsonObject nodeSets, surfaces;
            std::set<qint64> surfaceNodes;
            int index = 0;
            for (const int tag : faces)
            {
                Buffer<size_t> elements, points;
                call(gmshModelMeshGetElementsByType, 2, &elements.data, &elements.size, &points.data, &points.size, tag,
                     0, 1);
                if (!elements.size)
                {
                    continue;
                }
                const bool outside = external.contains(tag);
                QJsonArray cells;
                std::set<qint64> selected;
                for (size_t i = 0; i + 2 < points.size; i += 3)
                {
                    const auto a = rows.at(points.data[i]);
                    const auto b = rows.at(points.data[i + 1]);
                    const auto c = rows.at(points.data[i + 2]);
                    const QJsonArray triangle{a, b, c};
                    if (!sets || outside)
                    {
                        triangles.append(triangle);
                    }
                    if (sets)
                    {
                        cells.append(triangle);
                        selected.insert({a, b, c});
                    }
                    else
                    {
                        tags.append(tag);
                    }
                }
                if (sets)
                {
                    const auto name = "face_" + QString::number(index++);
                    surfaces[name] = cells;
                    nodeSets[name + "_nodes"] = indices(selected);
                    if (outside)
                    {
                        surfaceNodes.merge(selected);
                    }
                }
            }
            if (triangles.isEmpty())
            {
                throw std::runtime_error("No CAD mesh triangles.");
            }
            if (!sets)
            {
                return {{"vertices", vertices}, {"triangles", triangles}, {"tags", tags}};
            }
            auto exterior = params["exterior_surface"].toString();
            surfaces[exterior.isEmpty() ? QString("extern") : exterior] = triangles;
            surfaces["part_extern"] = triangles;
            nodeSets["all"] = all;
            nodeSets["surface_all"] = indices(surfaceNodes);
            return {{"vertices", vertices}, {"surfaces", surfaces}, {"node_sets", nodeSets}};
        }

        /// Select the base C3D8 lattice before optional quadratic edge promotion.
        QJsonObject boxSet(const QJsonObject &params, const QString &name)
        {
            const auto size = params["mesh_size"].toDouble();
            const double lengths[]{params["length"].toDouble(), params["height"].toDouble(),
                                   params["depth"].toDouble()};
            int count[3], begin[]{0, 0, 0}, end[3];
            int remaining = std::numeric_limits<int>::max();
            constexpr const char *labels[]{"x", "y", "z"};
            for (int axis = 0; axis < 3; ++axis)
            {
                const double cells = std::ceil(lengths[axis] / size);
                if (!(size > 0 && cells > 0 && cells < std::numeric_limits<int>::max()))
                {
                    throw std::runtime_error("Invalid structured box mesh size.");
                }
                end[axis] = count[axis] = std::max(2, static_cast<int>(cells));
                const auto prefix = "nodes_" + QString(labels[axis]);
                if (name == prefix + "min")
                {
                    end[axis] = 0;
                }
                else if (name == prefix + "max")
                {
                    begin[axis] = end[axis];
                }
                // Selection rows are decoded as integer point indices by the viewport.
                remaining /= end[axis] - begin[axis] + 1;
                if (remaining == 0)
                {
                    throw std::runtime_error("Too many box nodes for the selected mesh size.");
                }
            }
            QJsonArray vertices, indices;
            for (int i = begin[0]; i <= end[0]; ++i)
            {
                for (int j = begin[1]; j <= end[1]; ++j)
                {
                    for (int k = begin[2]; k <= end[2]; ++k)
                    {
                        indices.append(static_cast<qint64>(vertices.size()));
                        vertices.append(QJsonArray{lengths[0] * i / count[0], lengths[1] * j / count[1],
                                                   lengths[2] * k / count[2]});
                    }
                }
            }
            return {{"vertices", vertices}, {"node_sets", QJsonObject{{name, indices}}}};
        }

        /// Insert the rendered, closed shells as discrete entities. Gmsh fills just the interior.
        QJsonArray volumeNodes(const QList<vtkSmartPointer<vtkPolyData>> &shells, double size)
        {
            const gmsh::Session session;
            call(gmshOptionSetNumber, "General.Terminal", 0.);
            call(gmshModelAdd, "MorphOpt");
            std::vector<int> loops;
            size_t first = 1;
            for (const auto &shell : shells)
            {
                const auto tag = call(gmshModelAddDiscreteEntity, 2, -1, nullptr, 0);
                std::vector<size_t> nodes(shell->GetNumberOfPoints());
                std::iota(nodes.begin(), nodes.end(), first);
                std::vector<double> coordinates(nodes.size() * 3);
                for (size_t i = 0; i < nodes.size(); ++i)
                {
                    shell->GetPoint(i, coordinates.data() + i * 3);
                }
                call(gmshModelMeshAddNodes, 2, tag, nodes.data(), nodes.size(), coordinates.data(), coordinates.size(),
                     nullptr, 0);
                std::vector<size_t> cells;
                for (vtkIdType i = 0; i < shell->GetNumberOfCells(); ++i)
                {
                    vtkIdType count;
                    const vtkIdType *ids;
                    shell->GetCellPoints(i, count, ids);
                    for (vtkIdType j = 0; j < count; ++j)
                    {
                        cells.push_back(first + ids[j]);
                    }
                }
                call(gmshModelMeshAddElementsByType, tag, 2, nullptr, 0, cells.data(), cells.size());
                loops.push_back(call(gmshModelGeoAddSurfaceLoop, &tag, 1, -1));
                first += nodes.size();
            }
            call(gmshModelGeoAddVolume, loops.data(), loops.size(), -1);
            call(gmshModelGeoSynchronize);
            call(gmshOptionSetNumber, "Mesh.MeshSizeMin", size);
            call(gmshOptionSetNumber, "Mesh.MeshSizeMax", size);
            call(gmshModelMeshGenerate, 3);
            Buffer<size_t> nodes;
            Buffer<double> xyz, parameters;
            call(gmshModelMeshGetNodes, &nodes.data, &nodes.size, &xyz.data, &xyz.size, &parameters.data,
                 &parameters.size, -1, -1, 0, 0);
            QJsonArray vertices;
            for (size_t i = 0; i + 2 < xyz.size; i += 3)
            {
                vertices.append(QJsonArray{xyz.data[i], xyz.data[i + 1], xyz.data[i + 2]});
            }
            return vertices;
        }

        /// Reuse the displayed shells, including transformed followers, for selection highlights.
        QJsonObject boundarySet(const QJsonObject &part, const QJsonArray &updates, const QString &name)
        {
            const auto params = part["params"].toObject();
            const QJsonObject geometry{{"kind", "geometry"}, {"children", QJsonArray{part}}};
            const QJsonObject updater{{"kind", "updater"}, {"params", QJsonObject{{"geometry", updates}}}};
            const QJsonObject document{{"root", QJsonObject{{"children", QJsonArray{geometry, updater}}}}};
            const auto scene = definitionScene(document, {}, {}, {}, part["name"].toString());
            QJsonArray vertices, faces;
            QList<vtkSmartPointer<vtkPolyData>> shells;
            for (const auto &layer : scene.layers)
            {
                auto mesh = layer.mesh;
                const auto offset = name == layer.name + "_offset";
                if (layer.cellNames.contains(name) && name != layer.name + "_All")
                {
                    mesh = faceMesh(layer, name);
                }
                else if (name != "all" && name != "surface_all" && name != "extern" && name != layer.name + "_All" &&
                         !offset)
                {
                    continue;
                }
                vtkNew<vtkCleanPolyData> clean;
                clean->SetInputData(mesh);
                vtkNew<vtkTriangleFilter> triangles;
                triangles->SetInputConnection(clean->GetOutputPort());
                triangles->PassLinesOff();
                triangles->PassVertsOff();
                triangles->Update();
                mesh = triangles->GetOutput();
                if (!mesh->GetNumberOfPolys())
                {
                    throw std::runtime_error("Empty boundary mesh: " + layer.name.toStdString());
                }
                if (name == "all")
                {
                    shells.append(mesh);
                    continue;
                }
                if (offset)
                {
                    vtkNew<vtkPolyDataNormals> normals;
                    normals->SetInputData(mesh);
                    normals->SplittingOff();
                    normals->AutoOrientNormalsOn();
                    normals->Update();
                    mesh = normals->GetOutput();
                    if (!mesh->GetPointData()->GetNormals())
                    {
                        throw std::runtime_error("Cannot offset a boundary without normals.");
                    }
                }
                const auto base = static_cast<qint64>(vertices.size());
                for (vtkIdType i = 0; i < mesh->GetNumberOfPoints(); ++i)
                {
                    double p[3];
                    mesh->GetPoint(i, p);
                    if (offset)
                    {
                        const auto *normal = mesh->GetPointData()->GetNormals()->GetTuple(i);
                        for (int d = 0; d < 3; ++d)
                        {
                            p[d] += normal[d] * params["shell_thickness"].toDouble();
                        }
                    }
                    vertices.append(QJsonArray{p[0], p[1], p[2]});
                }
                for (vtkIdType i = 0; i < mesh->GetNumberOfCells(); ++i)
                {
                    vtkIdType count;
                    const vtkIdType *ids;
                    mesh->GetCellPoints(i, count, ids);
                    if (count == 3)
                    {
                        faces.append(QJsonArray{base + ids[0], base + ids[1], base + ids[2]});
                    }
                }
            }
            if (!shells.empty())
            {
                vertices = volumeNodes(shells, params["fea_seed_size"].toDouble());
            }
            QJsonArray ids;
            for (qint64 i = 0; i < vertices.size(); ++i)
            {
                ids.append(i);
            }
            return {{"vertices", vertices},
                    {"node_sets", QJsonObject{{name, ids}}},
                    {"surfaces", QJsonObject{{name, faces}}}};
        }
    }

    void runCadWorker(const QString &command, const QString &input, const QString &output)
    {
        const auto request = QJsonDocument::fromJson(readFile(input)).object();
        const auto part = request["part"].toObject();
        const auto params = part["params"].toObject();
        const auto type = params["type"].toString();
        const auto sets = request["sets"].toBool();
        QByteArray data;
        if (type == "CADPart")
        {
            const gmsh::Session session;
            call(gmshOptionSetNumber, "General.Terminal", 0.);
            call(gmshModelAdd, "MorphOpt");
            replay(part["children"].toArray());
            if (command == "cad-step")
            {
                // Use a known suffix for OCC and only replace the destination after a complete write.
                QTemporaryFile step(QDir::temp().filePath("morphopt-XXXXXX.step"));
                if (!step.open())
                {
                    throw std::runtime_error(step.errorString().toStdString());
                }
                step.close();
                call(gmshWrite, step.fileName().toUtf8().constData());
                data = readFile(step.fileName());
            }
            else
            {
                data = QJsonDocument(cadPreview(params, sets)).toJson(QJsonDocument::Compact);
            }
        }
        else if (command == "preview" && type == "INPPart")
        {
            data = QJsonDocument(inpPreview(params, sets)).toJson(QJsonDocument::Compact);
        }
        else if (command == "preview" && sets && type == "BoxPart")
        {
            data = QJsonDocument(boxSet(params, request["selection"].toString())).toJson(QJsonDocument::Compact);
        }
        else if (command == "preview" && sets && (type == "BoundaryPart" || type == "OffsetBoundaryPart"))
        {
            data = QJsonDocument(boundarySet(part, request["geometry"].toArray(), request["selection"].toString()))
                       .toJson(QJsonDocument::Compact);
        }
        else
        {
            throw std::runtime_error("Unsupported preview geometry: " + type.toStdString());
        }
        QSaveFile destination(output);
        if (!destination.open(QIODevice::WriteOnly) || destination.write(data) != data.size() || !destination.commit())
        {
            throw std::runtime_error(destination.errorString().toStdString());
        }
    }
}
