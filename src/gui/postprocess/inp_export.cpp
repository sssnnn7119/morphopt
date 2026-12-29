#include "inp_export.h"
#include "fea_archive.h"
#include "visualization/solid.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>
#include <stdexcept>

namespace morphopt::gui
{
    namespace
    {
        using namespace fea;

        void require(bool valid, const QString &message)
        {
            if (!valid)
            {
                throw std::runtime_error(message.toStdString());
            }
        }

        /// Split long sets and element connectivity according to the Abaqus row limit.
        void members(QTextStream &out, const Indices &rows, qint64 element = 0)
        {
            if (element)
            {
                out << element;
            }
            for (size_t i = 0; i < rows.size(); ++i)
            {
                const auto column = i + (element != 0);
                if (column)
                {
                    out << (column % 16 ? ", " : element ? ",\n" : "\n");
                }
                out << rows[i] + 1;
            }
            out << '\n';
        }

        void nodes(QTextStream &out, const std::vector<Point> &positions)
        {
            if (!positions.empty())
            {
                out << "*NODE\n";
                qint64 i = 0;
                for (const auto &[x, y, z] : positions)
                {
                    out << ++i << ", " << x << ", " << y << ", " << z << '\n';
                }
            }
        }

        /// Abaqus sections require a single value throughout each element.
        double elementValue(const Values &input, size_t row, size_t count)
        {
            if (input.size() == 1)
            {
                return input.front();
            }
            require(!input.empty() && input.size() % count == 0, "Invalid element material field");
            const auto width = input.size() / count;
            const auto first = input.begin() + row * width;
            require(std::all_of(first, first + width, [&](double x) { return x == *first; }),
                    "Abaqus requires uniform material constants within an element.");
            return *first;
        }

        /// Convert the energy parameters into Abaqus coefficients and bulk compliance.
        void material(QTextStream &out, const QString &type, Values c)
        {
            if (type == "LinearElastic")
            {
                out << "*ELASTIC\n" << c.at(0) << ", " << c.at(1) << '\n';
                return;
            }
            require(!c.empty() && c.back() > 0., "Invalid bulk modulus");
            out << "*HYPERELASTIC, ";
            if (type == "NeoHookeanLnJ" || type == "Gent")
            {
                out << "user, type=COMPRESSIBLE, properties=" << c.size();
            }
            else
            {
                c.back() = 2. / c.back();
                if (type == "NeoHookean")
                {
                    out << "neo hooke";
                    c.at(0) /= 2.;
                }
                else if (type == "Yeoh")
                {
                    out << "yeoh";
                    c.resize(6, 0.);
                }
                else if (type == "MooneyRivlin")
                {
                    out << "mooney-rivlin";
                }
                else if (type == "Ogden")
                {
                    const auto n = c.size() / 2;
                    out << "ogden, n=" << n;
                    c.resize(3 * n, 0.);
                }
                else if (type == "ArrudaBoyceAbaqus")
                {
                    out << "arruda-boyce";
                    c.at(1) = std::sqrt(c.at(1));
                }
                else if (type == "ArrudaBoyce")
                {
                    // Expand the five-term chain potential about I1 = 3.
                    out << "reduced polynomial, n=5";
                    const auto mu = c.at(0), n = c.at(1);
                    require(mu > 0 && n > 0, "Invalid Arruda-Boyce constants");
                    const auto a2 = mu / (20. * n), a3 = 11. * mu / (1050. * std::pow(n, 2)),
                               a4 = 19. * mu / (7000. * std::pow(n, 3)), a5 = 519. * mu / (673750. * std::pow(n, 4));
                    c = {mu / 2 + 6 * a2 + 27 * a3 + 108 * a4 + 405 * a5,
                         a2 + 9 * a3 + 54 * a4 + 270 * a5,
                         a3 + 12 * a4 + 90 * a5,
                         a4 + 15 * a5,
                         a5,
                         c.back(),
                         0.,
                         0.,
                         0.,
                         0.};
                }
                else
                {
                    throw std::runtime_error(("Unsupported material " + type).toStdString());
                }
            }
            for (size_t i = 0; i < c.size(); ++i)
            {
                out << (i % 8 ? ", " : "\n") << c[i];
            }
            out << '\n';
        }

        /// Abaqus applies translation before rotation. Use the inverse rotation for the translation row.
        void instance(QTextStream &out, const QString &name, const Instance &data)
        {
            const auto &t = data.translation;
            const auto &r = data.rotation;
            const auto angle = std::hypot(r[0], r[1], r[2]);
            out << "*INSTANCE, name=" << name << ", part=" << data.part << '\n';
            if (angle == 0)
            {
                out << t[0] << ", " << t[1] << ", " << t[2] << '\n';
            }
            else
            {
                const Point axis{r[0] / angle, r[1] / angle, r[2] / angle};
                const auto dot = axis[0] * t[0] + axis[1] * t[1] + axis[2] * t[2];
                for (int i = 0; i < 3; ++i)
                {
                    const int j = (i + 1) % 3, k = (i + 2) % 3;
                    const auto cross = axis[j] * t[k] - axis[k] * t[j];
                    out << t[i] * std::cos(angle) - cross * std::sin(angle) + axis[i] * dot * (1. - std::cos(angle))
                        << (i == 2 ? "\n" : ", ");
                }
                out << "0, 0, 0, " << axis[0] << ", " << axis[1] << ", " << axis[2] << ", "
                    << angle * 180. / std::numbers::pi << '\n';
            }
            out << "*End Instance\n";
        }

        /// Preserve the part-local numbering used by the saved model and its loads.
        struct Deck
        {
            QTextStream &out;
            const Model &model;
            bool selectedCase;
            bool linear;
            int counter = 0;
            Named<Named<qint64>> offsets;
            Named<qint64> labels;
            Named<std::pair<QString, qint64>> penalties;
            std::set<QString> names;
            std::set<std::pair<QString, QString>> contacts;
            std::map<std::pair<QString, Values>, QString> sections;
            QStringList materials;
            bool userLaw = false;

            QString next(const QString &prefix)
            {
                QString name;
                do
                {
                    name = "TF_" + prefix + "_" + QString::number(++counter);
                } while (!names.insert(name).second);
                return name;
            }

            void regions(const Block &block, qint64 offset)
            {
                std::vector<bool> assigned(block.rows.size(), false);
                for (const auto &[name, law] : block.materials)
                {
                    const auto region = block.regions.find(name);
                    const bool whole = region == block.regions.end();
                    const auto count = whole ? block.rows.size() : region->second.size();
                    const auto type = selectedCase && law.type == "NeoHookeanLnJ" ? QString("NeoHookean")
                                      : law.abaqusVolume                          ? QString("ArrudaBoyceAbaqus")
                                                                                  : law.type;
                    std::map<Values, Indices> sets;
                    for (size_t i = 0; i < count; ++i)
                    {
                        const auto index = whole ? qint64(i) : region->second[i];
                        require(!assigned.at(index), "Cannot superpose multiple materials on an Abaqus element.");
                        assigned[index] = true;
                        const auto weight = law.weights.empty() ? 1. : elementValue(law.weights, i, count);
                        Values values;
                        if (type == "Ogden")
                        {
                            const auto &mu = law.parameters.at(0), &alpha = law.parameters.at(1);
                            require(mu.size() == alpha.size() && !mu.empty() && mu.size() <= 6,
                                    "Invalid Ogden parameters");
                            for (size_t j = 0; j < mu.size(); ++j)
                            {
                                values.insert(values.end(), {weight * mu[j], alpha[j]});
                            }
                            values.push_back(weight * elementValue(law.parameters.at(2), i, count));
                        }
                        else
                        {
                            for (const auto &field : law.parameters)
                            {
                                const bool dimensionless =
                                    values.size() == 1 &&
                                    (type == "LinearElastic" || type == "Gent" || type.startsWith("ArrudaBoyce"));
                                values.push_back(elementValue(field, i, count) * (dimensionless ? 1. : weight));
                            }
                        }
                        require(std::ranges::all_of(values, [](double v) { return std::isfinite(v); }),
                                "Non-finite material constants");
                        sets[values].push_back(index + offset - 1);
                    }
                    for (const auto &[values, indices] : sets)
                    {
                        const auto section = next("Section");
                        auto [it, added] = sections.try_emplace({type, values});
                        if (added)
                        {
                            it->second = next(type);
                            userLaw |= type == "Gent" || type == "NeoHookeanLnJ";
                            QString text;
                            QTextStream stream(&text);
                            stream.setRealNumberPrecision(16);
                            stream << "*MATERIAL, name=" << it->second << '\n';
                            material(stream, type, values);
                            stream.flush();
                            materials.append(text);
                        }
                        out << "*ELSET, elset=" << section << '\n';
                        members(out, indices);
                        out << "*SOLID SECTION, elset=" << section << ", material=" << it->second << "\n,\n";
                    }
                }
            }

            void part(const QString &name, const Part &part)
            {
                out << "*PART, name=" << name << '\n';
                nodes(out, part.nodes);
                for (const auto &[key, rows] : part.sets)
                {
                    names.insert(key);
                    out << "*NSET, nset=" << key << '\n';
                    members(out, rows);
                }
                qint64 offset = 1;
                for (const auto &[key, block] : part.blocks)
                {
                    if (block.rows.empty())
                    {
                        continue;
                    }
                    out << "*ELEMENT, type=" << block.type << '\n';
                    offsets[name][key] = offset;
                    for (size_t i = 0; i < block.rows.size(); ++i)
                    {
                        members(out, block.rows[i], offset + i);
                    }
                    regions(block, offset);
                    offset += block.rows.size();
                }
                for (const auto &[key, groups] : part.surfaces)
                {
                    out << "*SURFACE, type=ELEMENT, name=" << key << '\n';
                    for (const auto &[block, rows, face] : groups)
                    {
                        const auto first = offsets.at(name).at(block);
                        for (const auto row : rows)
                        {
                            require(size_t(row) < part.blocks.at(block).rows.size(), "Invalid element surface");
                            out << first + row << ", S" << face + 1 << '\n';
                        }
                    }
                }
                out << "*End Part\n";
            }

            void assembly()
            {
                out << "*ASSEMBLY, name=Assembly\n";
                for (const auto &[name, placement] : model.instances)
                {
                    instance(out, name, placement);
                }
                std::vector<Point> points;
                for (const auto &[name, point] : model.points)
                {
                    names.insert(name);
                    points.push_back(point);
                    labels[name] = points.size();
                }

                QString links, conditions;
                QTextStream springs(&links), fixed(&conditions);
                springs.setRealNumberPrecision(16);
                int link = 0;
                for (const auto &[name, load] : model.loads)
                {
                    const auto &target = load.targets;
                    if (load.type.startsWith("Contact"))
                    {
                        const auto first = target[0] + "." + target[1];
                        const auto second = load.type == "Contact" ? target[2] + "." + target[3] : first;
                        contacts.emplace(std::min(first, second), std::max(first, second));
                        continue;
                    }
                    if (!load.type.startsWith("Spring") && load.type != "PenaltyDof")
                    {
                        continue;
                    }
                    const auto &values = model.steps.front().loads.at(name);
                    require(values.at(0) > 0., "Expected positive spring stiffness");
                    for (const auto &step : model.steps)
                    {
                        const auto &current = step.loads.at(name);
                        require(current.at(0) == values[0] && (load.type == "PenaltyDof" || current == values),
                                "Abaqus spring geometry and stiffness must be constant across steps.");
                    }
                    if (load.type == "PenaltyDof")
                    {
                        const auto set = next("PENALTY");
                        const bool rp = labels.contains(target[0]);
                        require(load.dof >= 0 &&
                                    (rp ? load.dof < 6
                                        : size_t(load.dof / 3) <
                                              model.parts.at(model.instances.at(target[0]).part).nodes.size()),
                                "Invalid penalty coordinate");
                        const auto node = rp ? QString::number(labels.at(target[0]))
                                             : target[0] + "." + QString::number(load.dof / 3 + 1);
                        const auto dof = rp ? load.dof + 1 : load.dof % 3 + 1;
                        penalties.emplace(name, std::pair{node, dof});
                        springs << "*ELEMENT, type=SPRING1, elset=" << set << '\n'
                                << ++link << ", " << node << "\n*SPRING, elset=" << set << '\n'
                                << dof << '\n'
                                << values[0] << '\n';
                        continue;
                    }

                    const bool pair = load.type == "SpringRpRp";
                    const auto a = labels.at(target[0]);
                    const auto b = pair ? labels.at(target[1]) : qint64(points.size() + 1);
                    if (!pair)
                    {
                        require(values.size() == 4 || values.size() == 5, "Invalid spring endpoint");
                        const auto end = values.end();
                        points.push_back({end[-3], end[-2], end[-1]});
                        fixed << b << ", 1, 3, 0\n";
                    }
                    const auto &u = points.at(a - 1), &v = points.at(b - 1);
                    const auto length = std::hypot(v[0] - u[0], v[1] - u[1], v[2] - u[2]);
                    const auto rest = values.size() == (pair ? 2 : 5) ? values[1] : length;
                    require(length > 0 && (rest < 0 || std::abs(rest - length) <= 1e-12 + 1e-10 * length),
                            "SPRINGA requires a nonzero, initially stress-free spring.");
                    const auto set = next(pair ? "SPRING" : "SPRING_POINT");
                    springs << "*ELEMENT, type=SPRINGA, elset=" << set << '\n'
                            << ++link << ", " << a << ", " << b << "\n*SPRING, elset=" << set << "\n\n"
                            << values[0] << '\n';
                }

                nodes(out, points);
                for (const auto &[name, label] : labels)
                {
                    out << "*NSET, nset=" << name << '\n' << label << '\n';
                }
                for (const auto &[name, couple] : model.couples)
                {
                    const auto surface = next("CouplingSurface");
                    out << "*SURFACE, type=NODE, name=" << surface << '\n'
                        << couple.instance << '.' << couple.set << ", 1.\n*COUPLING, constraint name=" << name
                        << ", ref node=" << couple.rp << ", surface=" << surface << "\n*KINEMATIC\n1, 3\n";
                }
                springs.flush();
                out << links << "*End Assembly\n";
                for (const auto &[name, bc] : model.boundaries)
                {
                    const auto target = bc.rp.isEmpty() ? bc.instance + "." + bc.set : bc.rp;
                    for (const auto axis : bc.components)
                    {
                        fixed << target << ", " << axis + 1 << ", " << axis + 1 << ", 0\n";
                    }
                }
                fixed.flush();
                if (!conditions.isEmpty())
                {
                    out << "*BOUNDARY\n" << conditions;
                }
                if (userLaw)
                {
                    out << "** Use Abaqus/Standard with user=torchfea_uhyper.for for USER hyperelasticity.\n";
                }
                if (!contacts.empty())
                {
                    const auto property = next("CONTACT_PROPERTY");
                    out << "** Frictionless hard contact omits penalty parameters and initial self-contact "
                           "exclusions.\n"
                        << "*SURFACE INTERACTION, name=" << property
                        << "\n*SURFACE BEHAVIOR, pressure-overclosure=HARD\n*CONTACT\n*CONTACT INCLUSIONS\n";
                    for (const auto &[a, b] : contacts)
                    {
                        out << a << ", " << b << '\n';
                    }
                    out << "*CONTACT PROPERTY ASSIGNMENT\n";
                    for (const auto &[a, b] : contacts)
                    {
                        out << a << ", " << b << ", " << property << '\n';
                    }
                }
            }

            void step(const Step &step)
            {
                out << "*STEP, name=" << step.name << ", nlgeom=" << (linear ? "NO" : "YES")
                    << ", inc=1000\n*STATIC\n0.1, 1, 1e-06, 0.1\n";
                std::map<std::pair<QString, qint64>, double> concentrated;
                std::map<std::pair<QString, QString>, double> distributed;
                Named<double> pressures;
                for (const auto &[name, load] : model.loads)
                {
                    require(step.loads.contains(name), "Missing parameters for " + name + " in case " + step.name);
                    const auto &values = step.loads.at(name);
                    const auto &target = load.targets;
                    if (load.type == "Pressure")
                    {
                        require(values.size() == 1, "Abaqus export requires a uniform pressure.");
                        pressures[target[0] + "." + target[1]] += values.front();
                    }
                    else if (load.type == "ConcentrateForce" || load.type == "Moment")
                    {
                        const auto node = QString::number(labels.at(target[0]));
                        for (int i = 0; i < 3; ++i)
                        {
                            concentrated[{node, i + (load.type == "Moment" ? 4 : 1)}] += values.at(i);
                        }
                    }
                    else if (load.type == "BodyForce")
                    {
                        const auto &partName = model.instances.at(target[0]).part;
                        const auto offset = offsets.at(partName).at(target[1]);
                        const auto &rows = model.parts.at(partName).blocks.at(target[1]).rows;
                        for (size_t i = 0; i < rows.size(); ++i)
                        {
                            const auto node = target[0] + "." + QString::number(offset + i);
                            constexpr const char *axis[]{"BX", "BY", "BZ"};
                            for (int j = 0; j < 3; ++j)
                            {
                                distributed[{node, axis[j]}] += values.at(j);
                            }
                        }
                    }
                    else if (load.type == "PenaltyDof")
                    {
                        concentrated[penalties.at(name)] += values.at(0) * values.at(1);
                    }
                    else
                    {
                        require(load.type.startsWith("Contact") || load.type.startsWith("Spring"),
                                "Unsupported Abaqus interaction " + load.type);
                    }
                }
                if (!concentrated.empty())
                {
                    out << "*CLOAD\n";
                    for (const auto &[key, value] : concentrated)
                    {
                        out << key.first << ", " << key.second << ", " << value << '\n';
                    }
                }
                if (!distributed.empty())
                {
                    out << "*DLOAD\n";
                    for (const auto &[key, value] : distributed)
                    {
                        out << key.first << ", " << key.second << ", " << value << '\n';
                    }
                }
                if (!pressures.empty())
                {
                    out << "*DSLOAD\n";
                    for (const auto &[surface, value] : pressures)
                    {
                        out << surface << ", P, " << value << '\n';
                    }
                }
                out << "*OUTPUT, field\n*NODE OUTPUT\nU, RF\n*End Step\n";
            }
        };
    }

    void exportInp(const QString &path, const QString &destination, const QString &selection, bool linear)
    {
        const QFileInfo input(path), output(destination);
        require(input != output, "Cannot overwrite the source model.");
        const bool parts = selection == "--parts";
        auto model = readModel(path);
        if (!parts && !selection.isEmpty())
        {
            const auto match = QRegularExpression("^femodel_([0-9]+)$").match(input.completeBaseName());
            require(match.hasMatch() && !selection.startsWith("--") && !selection.contains('/') &&
                        !selection.contains('\\'),
                    "Invalid archived load case.");
            const auto result = input.dir().filePath("result_" + selection + "_iter_" + match.captured(1) + ".tres");
            require(output != QFileInfo(result), "Cannot overwrite the source result.");
            auto step = readStep(result, model.hash);
            require(step.name == selection, "The saved result does not match the selected load case.");
            model.steps = {std::move(step)};
        }
        if (!parts)
        {
            if (model.steps.empty())
            {
                require(model.loads.empty(), "No saved load case.");
                model.steps.push_back({"Static", {}, {}});
            }
            for (const auto &[name, load] : model.loads)
            {
                if (load.type == "Pressure" || load.type.startsWith("Contact"))
                {
                    for (int i = 0; i < load.targets.size(); i += 2)
                    {
                        if (load.targets[i + 1] == "part_extern")
                        {
                            auto &part = model.parts.at(model.instances.at(load.targets[i]).part);
                            if (!part.surfaces.contains("part_extern"))
                            {
                                part.surfaces["part_extern"] = exteriorGroups(part);
                            }
                        }
                    }
                }
            }
        }

        QSaveFile file(destination);
        require(file.open(QIODevice::WriteOnly), file.errorString());
        QTextStream out(&file);
        out.setRealNumberPrecision(16);
        out << (parts ? "*Heading\nMorphOpt part meshes\n"
                      : "*Heading\nTorchFEA static analysis\n** Coordinates and constants use the model's original "
                        "units.\n"
                        "*Preprint,echo=NO,model=NO,history=NO,contact=NO\n");
        Deck deck{out, model, !parts && !selection.isEmpty(), linear};
        for (const auto &[name, part] : model.parts)
        {
            deck.part(name, part);
        }
        if (!parts)
        {
            for (const auto &law : deck.materials)
            {
                out << law;
            }
            deck.assembly();
            QString previous;
            for (const auto &step : model.steps)
            {
                require(step.parent == previous, "Independent load cases must be exported separately.");
                deck.step(step);
                previous = step.name;
            }
        }
        out.flush();
        require(out.status() == QTextStream::Ok && file.commit(), "Cannot save Abaqus input file.");
    }
}
