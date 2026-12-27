#include "inp.h"

#include "solid.h"

#include <QFile>
#include <QJsonArray>
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace morphopt::gui
{
    namespace
    {
        using namespace fea;

        struct Selection
        {
            std::set<qint64> labels;
            QStringList references;
            std::vector<std::array<qint64, 3>> ranges;
            bool active = false;
        };

        /// Expand nested and generated sets after reading the part so forward references work.
        const std::set<qint64> &members(Named<Selection> &sets, const QString &name, size_t limit)
        {
            auto &set = sets.at(name);
            if (set.active)
            {
                throw std::runtime_error("Cyclic INP set: " + name.toStdString());
            }
            set.active = true;
            for (const auto &reference : set.references)
            {
                const auto &nested = members(sets, reference, limit);
                set.labels.insert(nested.begin(), nested.end());
            }
            for (const auto &[first, last, step] : set.ranges)
            {
                if (first <= 0 || last < first || step <= 0 || size_t((last - first) / step) >= limit)
                {
                    throw std::runtime_error("Invalid generated INP set: " + name.toStdString());
                }
                for (qint64 i = first;; i += step)
                {
                    set.labels.insert(i);
                    if (last - i < step)
                    {
                        break;
                    }
                }
            }
            set.active = false;
            set.ranges.clear();
            set.references.clear();
            return set.labels;
        }

        Part readPart(const QJsonObject &params)
        {
            QFile source(params["mesh_file"].toString());
            if (!source.open(QIODevice::ReadOnly | QIODevice::Text))
            {
                throw std::runtime_error(source.errorString().toStdString());
            }
            const auto name = params["inp_part_name"].toString();
            bool selected = false, found = false;
            QString keyword, setName, type;
            QStringList pending;
            bool generate = false;
            Part part{};
            std::map<qint64, qint64> nodes;
            Named<Selection> nodeSets, elementSets;
            std::map<qint64, std::pair<QString, Indices>> elements;
            Named<std::vector<std::pair<QString, int>>> surfaces;
            while (!source.atEnd())
            {
                const auto line = QString::fromUtf8(source.readLine()).trimmed();
                if (line.isEmpty() || line.startsWith("**"))
                {
                    continue;
                }
                auto fields = line.split(',', Qt::SkipEmptyParts);
                for (auto &field : fields)
                {
                    field = field.trimmed().remove('"');
                }
                if (line.startsWith('*'))
                {
                    if (!pending.empty())
                    {
                        throw std::runtime_error("Incomplete INP connectivity.");
                    }
                    keyword = fields.takeFirst().toUpper();
                    const auto attr = [&](const QString &key)
                    {
                        for (const auto &field : fields)
                        {
                            if (field.section('=', 0, 0).trimmed().compare(key, Qt::CaseInsensitive) == 0)
                            {
                                return field.section('=', 1).trimmed();
                            }
                        }
                        return QString{};
                    };
                    if (keyword == "*PART")
                    {
                        selected = name.isEmpty() || attr("name") == name;
                        if (selected && found)
                        {
                            throw std::runtime_error("Specify inp_part_name for a deck containing multiple parts.");
                        }
                        found |= selected;
                    }
                    else if (keyword == "*END PART")
                    {
                        selected = false;
                    }
                    type = attr("type").toUpper();
                    generate = fields.contains("generate", Qt::CaseInsensitive);
                    setName = attr(keyword == "*SURFACE"                      ? "name"
                                   : keyword == "*NODE" || keyword == "*NSET" ? "nset"
                                                                              : "elset");
                    continue;
                }
                if (!selected || fields.empty())
                {
                    continue;
                }
                if (keyword == "*NODE")
                {
                    const auto label = fields.first().toLongLong();
                    if (fields.size() != 4 || label <= 0 || !nodes.emplace(label, part.nodes.size()).second)
                    {
                        throw std::runtime_error("Invalid INP node.");
                    }
                    Point point;
                    for (int i = 0; i < 3; ++i)
                    {
                        bool ok;
                        point[i] = fields[i + 1].replace('D', 'E', Qt::CaseInsensitive).toDouble(&ok);
                        if (!ok || !std::isfinite(point[i]))
                        {
                            throw std::runtime_error("Invalid INP coordinate.");
                        }
                    }
                    part.nodes.push_back(point);
                    if (!setName.isEmpty())
                    {
                        nodeSets[setName].labels.insert(label);
                    }
                }
                else if (keyword == "*ELEMENT")
                {
                    static const Named<int> sizes{{"C3D4", 4},   {"C3D6", 6},   {"C3D8", 8},
                                                  {"C3D10", 10}, {"C3D15", 15}, {"C3D20", 20}};
                    const auto width = sizes.find(type);
                    if (width == sizes.end())
                    {
                        throw std::runtime_error("Unsupported INP element: " + type.toStdString());
                    }
                    pending.append(fields);
                    if (pending.size() < width->second + 1)
                    {
                        continue;
                    }
                    const auto label = pending.takeFirst().toLongLong();
                    if (pending.size() != width->second || label <= 0 || elements.contains(label))
                    {
                        throw std::runtime_error("Invalid INP element.");
                    }
                    auto &[block, connectivity] = elements[label];
                    block = type;
                    for (const auto &node : pending)
                    {
                        connectivity.push_back(node.toLongLong());
                    }
                    pending.clear();
                    if (!setName.isEmpty())
                    {
                        elementSets[setName].labels.insert(label);
                    }
                }
                else if (keyword == "*NSET" || keyword == "*ELSET")
                {
                    auto &set = (keyword == "*NSET" ? nodeSets : elementSets)[setName];
                    if (generate)
                    {
                        if (fields.size() % 3 != 0)
                        {
                            throw std::runtime_error("Incomplete INP set range.");
                        }
                        for (int i = 0; i < fields.size(); i += 3)
                        {
                            set.ranges.push_back(
                                {fields[i].toLongLong(), fields[i + 1].toLongLong(), fields[i + 2].toLongLong()});
                        }
                        continue;
                    }
                    for (const auto &field : fields)
                    {
                        bool ok;
                        const auto number = field.toLongLong(&ok);
                        if (ok)
                        {
                            set.labels.insert(number);
                        }
                        else
                        {
                            set.references.append(field);
                        }
                    }
                }
                else if (keyword == "*SURFACE" && (type.isEmpty() || type == "ELEMENT"))
                {
                    const auto face = fields.value(1);
                    if (!face.startsWith('S', Qt::CaseInsensitive) || face.mid(1).toInt() < 1)
                    {
                        throw std::runtime_error("Invalid INP face selection.");
                    }
                    surfaces[setName].emplace_back(fields.first(), face.mid(1).toInt() - 1);
                }
            }
            if (!found || elements.empty() || !pending.empty())
            {
                throw std::runtime_error("Missing or incomplete INP solid part.");
            }
            for (const auto &[id, selection] : nodeSets)
            {
                for (const auto label : members(nodeSets, id, nodes.size()))
                {
                    part.sets[id].push_back(nodes.at(label));
                }
            }
            std::map<qint64, std::pair<QString, qint64>> locations;
            for (auto &[label, element] : elements)
            {
                auto &[id, row] = element;
                auto &block = part.blocks[id];
                block.type = id;
                for (auto &node : row)
                {
                    node = nodes.at(node);
                }
                locations.emplace(label, std::pair{id, block.rows.size()});
                block.rows.push_back(std::move(row));
            }
            for (const auto &[id, entries] : surfaces)
            {
                for (const auto &[target, face] : entries)
                {
                    Named<Indices> byBlock;
                    const auto add = [&](qint64 label)
                    {
                        const auto &[block, row] = locations.at(label);
                        byBlock[block].push_back(row);
                    };
                    bool ok;
                    const auto number = target.toLongLong(&ok);
                    if (ok)
                    {
                        add(number);
                    }
                    else
                    {
                        for (const auto label : members(elementSets, target, elements.size()))
                        {
                            add(label);
                        }
                    }
                    for (auto &[block, rows] : byBlock)
                    {
                        part.surfaces[id].push_back({block, std::move(rows), face});
                    }
                }
            }
            return part;
        }
    }

    QJsonObject inpPreview(const QJsonObject &params, bool sets)
    {
        const auto part = readPart(params);
        QJsonArray vertices;
        for (const auto &[x, y, z] : part.nodes)
        {
            vertices.append(QJsonArray{x, y, z});
        }
        QJsonObject nodes, surfaces;
        std::map<Triangle, QStringList> labels;
        for (const auto &[name, groups] : part.surfaces)
        {
            QJsonArray cells;
            for (auto triangle : triangles(part, groups))
            {
                if (sets)
                {
                    cells.append(QJsonArray{triangle[0], triangle[1], triangle[2]});
                }
                else
                {
                    std::sort(triangle.begin(), triangle.end());
                    auto &names = labels[triangle];
                    if (!names.contains(name))
                    {
                        names.append(name);
                    }
                }
            }
            if (sets)
            {
                surfaces[name] = cells;
            }
        }
        QJsonArray faces, tags;
        for (auto triangle : exterior(part))
        {
            faces.append(QJsonArray{triangle[0], triangle[1], triangle[2]});
            if (!sets)
            {
                std::sort(triangle.begin(), triangle.end());
                const auto it = labels.find(triangle);
                if (it != labels.end() && it->second.size() > 1)
                {
                    tags.append(QJsonArray::fromStringList(it->second));
                }
                else
                {
                    tags.append(it == labels.end() ? QString("part_extern") : it->second.first());
                }
            }
        }
        if (!sets)
        {
            return {{"vertices", vertices}, {"triangles", faces}, {"tags", tags}};
        }
        surfaces["part_extern"] = faces;
        for (const auto &[name, rows] : part.sets)
        {
            QJsonArray ids;
            for (const auto row : rows)
            {
                ids.append(row);
            }
            nodes[name] = ids;
        }
        return {{"vertices", vertices}, {"node_sets", nodes}, {"surfaces", surfaces}};
    }
}
