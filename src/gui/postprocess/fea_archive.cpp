#include "fea_archive.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <zip.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <memory>
#include <set>
#include <stdexcept>

namespace morphopt::gui::fea
{
    QStringList savedCases(const QString &folder, int iteration)
    {
        QStringList names;
        QFile list(folder + "/load_cases.json");
        if (list.open(QIODevice::ReadOnly))
        {
            const auto cases = QJsonDocument::fromJson(list.readAll()).array();
            for (const auto &entry : cases)
            {
                const auto name = entry.toString();
                if (QFileInfo(folder + "/result_" + name + "_iter_" + QString::number(iteration) + ".tres").isFile())
                {
                    names << name;
                }
            }
        }
        return names;
    }

    QString sourceStamp(const QJsonObject &request)
    {
        QStringList stamp{request["case"].toString()};
        for (const auto key : {"model", "result"})
        {
            const auto path = request[key].toString();
            if (!path.isEmpty())
            {
                const QFileInfo file(path);
                stamp << file.absoluteFilePath() << QString::number(file.size())
                      << QString::number(file.lastModified().toMSecsSinceEpoch());
            }
        }
        return stamp.join(QChar::Null);
    }

    namespace
    {
        void check(bool condition, const QString &message = "Invalid TorchFEA archive")
        {
            if (!condition)
            {
                throw std::runtime_error(message.toStdString());
            }
        }

        /// Read a ZIP member without extracting paths or trusting the advertised uncompressed size.
        class Archive
        {
            std::unique_ptr<zip_t, decltype(&zip_discard)> file;

        public:
            Archive(const QString &path, const char *format)
                : file(zip_open(path.toUtf8().constData(), ZIP_RDONLY | ZIP_CHECKCONS, nullptr), zip_discard)
            {
                check(file != nullptr, "Cannot open " + path);
                check(member("format") == format, "Unsupported TorchFEA archive format in " + path);
            }

            QByteArray member(const char *name) const
            {
                std::unique_ptr<zip_file_t, decltype(&zip_fclose)> entry(zip_fopen(file.get(), name, 0), zip_fclose);
                check(entry != nullptr, QString("Missing archive member %1").arg(name));
                QByteArray data;
                char buffer[65536];
                while (const auto n = zip_fread(entry.get(), buffer, sizeof(buffer)))
                {
                    check(n > 0);
                    data.append(buffer, n);
                }
                return data;
            }
        };

        /// TorchFEA stores length-prefixed names, arrays and contiguous little-endian tensors.
        class Reader
        {
            static_assert(std::endian::native == std::endian::little);
            QByteArrayView remaining;

            QByteArrayView take(qsizetype n)
            {
                check(n >= 0 && n <= remaining.size());
                const auto bytes = remaining.first(n);
                remaining = remaining.sliced(n);
                return bytes;
            }

        public:
            explicit Reader(QByteArrayView data) : remaining(data) {}
            void finish() const { check(remaining.empty()); }

            qint64 integer()
            {
                qint64 value;
                std::memcpy(&value, take(sizeof(value)).data(), sizeof(value));
                return value;
            }

            qsizetype count()
            {
                const auto n = integer();
                check(n >= 0 && n <= remaining.size());
                return n;
            }

            QString text() { return QString::fromUtf8(take(count())); }

            template <class T> std::vector<T> array(qsizetype n)
            {
                check(n <= remaining.size() / qsizetype(sizeof(T)));
                std::vector<T> values(n);
                if (n)
                {
                    std::memcpy(values.data(), take(n * sizeof(T)).data(), n * sizeof(T));
                }
                return values;
            }

            Indices indices() { return array<qint64>(count()); }

            Values tensor()
            {
                const auto tag = text();
                if (tag == "None")
                {
                    return {};
                }
                qsizetype n = 1;
                for (const auto d : indices())
                {
                    check(d >= 0 && (!d || n <= remaining.size() / d));
                    n *= d;
                }
                if (tag == "float32")
                {
                    const auto values = array<float>(n);
                    return {values.begin(), values.end()};
                }
                check(tag == "float64", "Unsupported floating type " + tag);
                return array<double>(n);
            }

            Point point(bool optional = false)
            {
                const auto v = tensor();
                if (optional && v.empty())
                {
                    return {};
                }
                check(v.size() == 3);
                return {v[0], v[1], v[2]};
            }

            template <typename T> Named<T> named(auto read)
            {
                Named<T> values;
                for (auto n = count(); n; --n)
                {
                    auto name = text();
                    check(!name.isEmpty() && values.emplace(name, read()).second);
                }
                return values;
            }

            Step step()
            {
                Step result;
                result.name = text();
                result.loads = named<Values>(
                    [&]
                    {
                        text(); // Load type, also present in the model definition.
                        return tensor();
                    });
                return result;
            }

            Material material()
            {
                Material value;
                value.type = text();
                if (value.type == "WeightedMaterial")
                {
                    value.weights = tensor();
                    value.type = text();
                }
                static const Named<int> counts{{"LinearElastic", 2}, {"NeoHookean", 2}, {"NeoHookeanLnJ", 2},
                                               {"MooneyRivlin", 3},  {"Gent", 3},       {"ArrudaBoyce", 3},
                                               {"Ogden", 3},         {"Yeoh", 4}};
                check(counts.contains(value.type), "Unknown material " + value.type);
                for (int i = counts.at(value.type); i; --i)
                {
                    value.parameters.push_back(tensor());
                }
                if (value.type == "ArrudaBoyce")
                {
                    value.abaqusVolume = integer() != 0;
                }
                return value;
            }

            Part part()
            {
                Part part;
                const auto xyz = tensor();
                check(!xyz.empty() && xyz.size() % 3 == 0);
                part.nodes.reserve(xyz.size() / 3);
                for (size_t i = 0; i < xyz.size(); i += 3)
                {
                    part.nodes.push_back({xyz[i], xyz[i + 1], xyz[i + 2]});
                }
                part.order = int(integer());
                const auto validNode = [&](qint64 id) { return id >= 0 && size_t(id) < part.nodes.size(); };
                part.blocks = named<Block>(
                    [&]
                    {
                        Block block;
                        block.type = text();
                        const int width = block.type.mid(3).toInt();
                        check(block.type.startsWith("C3D") &&
                                  (width == 4 || width == 6 || width == 8 || width == 10 || width == 15 || width == 20),
                              "Unsupported element " + block.type);
                        for (auto n = count(); n; --n)
                        {
                            const auto &row = block.rows.emplace_back(indices());
                            check(row.size() == size_t(width) && std::ranges::all_of(row, validNode));
                        }
                        block.materials = named<Material>([&] { return material(); });
                        block.regions = named<Indices>([&] { return indices(); });
                        // Additional stabilization energies are excluded from constitutive fields.
                        for (auto n = count(); n; --n)
                        {
                            text();
                            check(text() == "FSkewPenalty", "Unknown stabilization energy");
                            tensor();
                        }
                        return block;
                    });
                part.sets = named<Indices>(
                    [&]
                    {
                        auto members = indices();
                        check(std::ranges::all_of(members, validNode));
                        return members;
                    });
                part.surfaces = named<std::vector<FaceGroup>>(
                    [&]
                    {
                        std::vector<FaceGroup> groups;
                        for (auto n = count(); n; --n)
                        {
                            groups.push_back({text(), indices(), integer()});
                        }
                        return groups;
                    });
                return part;
            }

            Load load()
            {
                Load load;
                load.type = text();
                static const Named<int> targets{{"Pressure", 2},         {"BodyForce", 2},      {"Moment", 1},
                                                {"ConcentrateForce", 1}, {"SpringRpPoint", 1},  {"SpringRpRp", 2},
                                                {"SphericalJoint", 2},   {"SingleDoFJoint", 2}, {"Contact", 4},
                                                {"ContactSelf", 2},      {"PenaltyDof", 1}};
                check(targets.contains(load.type), "Unknown load " + load.type);
                for (int i = targets.at(load.type); i; --i)
                {
                    load.targets << text();
                }
                if (load.type == "Contact" || load.type == "ContactSelf")
                {
                    take((load.type == "Contact" ? 2 : 5) * 8);
                }
                else if (load.type == "PenaltyDof")
                {
                    load.dof = integer();
                    load.targets << text();
                }
                return load;
            }
        };

        using Edge = std::pair<qint64, qint64>;

        /// Assign shared midside nodes in TorchFEA's lexicographic endpoint order.
        void promotePart(Part &part)
        {
            static const std::map<int, std::vector<Edge>> edges{
                {4, {{0, 1}, {1, 2}, {0, 2}, {0, 3}, {1, 3}, {2, 3}}},
                {6, {{0, 1}, {1, 2}, {0, 2}, {3, 4}, {4, 5}, {3, 5}, {0, 3}, {1, 4}, {2, 5}}},
                {8, {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}}}};
            std::map<Edge, qint64> midpoints;
            for (const auto &[name, block] : part.blocks)
            {
                const auto width = block.type.mid(3).toInt();
                if (edges.contains(width))
                {
                    for (const auto &row : block.rows)
                    {
                        for (const auto &[a, b] : edges.at(width))
                        {
                            midpoints.try_emplace(std::minmax(row[a], row[b]), -1);
                        }
                    }
                }
            }
            if (midpoints.empty())
            {
                return;
            }
            for (const auto &[name, block] : part.blocks)
            {
                const auto width = block.type.mid(3).toInt();
                if (width >= 10)
                {
                    const int corners = width * 2 / 5;
                    for (const auto &row : block.rows)
                    {
                        int index = corners;
                        for (const auto &[a, b] : edges.at(corners))
                        {
                            auto it = midpoints.find(std::minmax(row[a], row[b]));
                            if (it != midpoints.end())
                            {
                                it->second = row[index];
                            }
                            ++index;
                        }
                    }
                }
            }
            for (auto &[edge, id] : midpoints)
            {
                if (id < 0)
                {
                    id = qint64(part.nodes.size());
                    Point xyz;
                    for (int i = 0; i < 3; ++i)
                    {
                        xyz[i] = .5 * (part.nodes[edge.first][i] + part.nodes[edge.second][i]);
                    }
                    part.nodes.push_back(xyz);
                }
            }
            for (auto &[name, block] : part.blocks)
            {
                const auto width = block.type.mid(3).toInt();
                if (edges.contains(width))
                {
                    for (auto &row : block.rows)
                    {
                        for (const auto &[a, b] : edges.at(width))
                        {
                            row.push_back(midpoints.at(std::minmax(row[a], row[b])));
                        }
                    }
                    block.type = "C3D" + QString::number(width + edges.at(width).size());
                }
            }
            for (auto &[name, members] : part.sets)
            {
                std::set<qint64> original(members.begin(), members.end());
                for (const auto &[edge, id] : midpoints)
                {
                    if (original.contains(edge.first) && original.contains(edge.second))
                    {
                        members.push_back(id);
                    }
                }
            }
        }
    }

    Model readModel(const QString &path, bool promote)
    {
        Archive archive(path, "TorchFEA.Model.4");
        Model model;
        model.hash = archive.member("model_hash");
        const auto definition = archive.member("definition");
        quint64 hash = 14695981039346656037ULL;
        for (const unsigned char ch : definition)
        {
            hash = (hash ^ ch) * 1099511628211ULL;
        }
        check(QByteArray::number(hash, 16).rightJustified(16, '0') == model.hash, "Model hash mismatch");
        Reader input(definition);
        model.parts = input.named<Part>(
            [&]
            {
                auto part = input.part();
                if (promote && part.order > 1)
                {
                    promotePart(part);
                }
                return part;
            });
        model.instances =
            input.named<Instance>([&] { return Instance{input.text(), input.point(true), input.point(true)}; });
        model.points = input.named<Point>([&] { return input.point(); });
        model.loads = input.named<Load>([&] { return input.load(); });
        model.couples = input.named<Couple>(
            [&]
            {
                check(input.text() == "Couple", "Unsupported model constraint");
                return Couple{input.text(), input.text(), input.text()};
            });
        model.boundaries = input.named<Boundary>(
            [&]
            {
                const auto type = input.text();
                if (type == "BoundaryCondition")
                {
                    return Boundary{input.text(), input.text(), {}, input.indices()};
                }
                check(type == "BoundaryConditionRp", "Unsupported boundary condition");
                return Boundary{{}, {}, input.text(), input.indices()};
            });
        input.finish();

        const auto solver = archive.member("solver");
        Reader settings(solver);
        for (int i = 0; i < 9; ++i)
        {
            settings.integer(); // Limits and tolerances use nine 64-bit values.
        }
        for (auto n = settings.count(); n; --n)
        {
            settings.text();
        }
        for (auto n = settings.count(); n; --n)
        {
            auto &step = model.steps.emplace_back(settings.step());
            step.parent = settings.text();
        }
        settings.finish();
        return model;
    }

    static Step condition(const Archive &archive, const QByteArray &hash)
    {
        check(archive.member("model_hash") == hash, "The result does not belong to this finite-element model");
        const auto data = archive.member("work_condition");
        Reader reader(data);
        auto step = reader.step();
        reader.finish();
        return step;
    }

    Step readStep(const QString &result, const QByteArray &hash)
    {
        return condition(Archive(result, "TorchFEA.StaticResult.2"), hash);
    }

    Equilibrium readEquilibrium(const QString &result, const QByteArray &hash)
    {
        Archive archive(result, "TorchFEA.StaticResult.2");
        auto step = condition(archive, hash);
        const auto data = archive.member("gc");
        Reader reader(data);
        auto gc = reader.tensor();
        reader.finish();
        return {std::move(step), std::move(gc)};
    }
}
