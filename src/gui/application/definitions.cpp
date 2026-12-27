#include "application/definitions.h"
#include "model/definition.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QRegularExpression>
#include "utils/json.h"
#include <QCryptographicHash>
#include <stdexcept>

namespace morphopt::gui
{
    namespace
    {
        // Resolve directory aliases before counting ".." segments (e.g. /var on macOS).
        QDir assetDirectory(const QString &path)
        {
            const QDir directory(path);
            const auto resolved = directory.canonicalPath();
            return resolved.isEmpty() ? directory : QDir(resolved);
        }

        QJsonValue visitFiles(QJsonValue value, const auto &convert, bool extract, const QString &key = {},
                              QJsonObject owner = {}, QString part = {})
        {
            if (value.isArray())
            {
                auto array = value.toArray();
                int surface = 0;
                for (qsizetype i = 0; i < array.size(); ++i)
                {
                    const auto index = array.at(i)["kind"] == "surface" ? QString::number(surface++) : QString();
                    array[i] = visitFiles(array.at(i), convert, extract, index, owner, part);
                }
                return array;
            }
            if (!value.isObject())
            {
                return value;
            }
            auto object = value.toObject();
            if (object.contains("kind") && object.contains("params"))
            {
                owner = object;
                if (object.value("kind") == "part")
                {
                    part = object.value("name").toString();
                }
                else if (object.value("kind") == "surface")
                {
                    part += "/surface_" + key;
                }
            }
            const auto add = [&](const QString &name, const QByteArray &content = {})
            {
                auto reference = owner["name"].toString();
                if (object.value("type") == "python")
                {
                    reference = key;
                }
                else if (object.value("operation_type") == "StepImport")
                {
                    reference = part + "/" + object.value("operation_id").toString(reference);
                }
                else if (owner.value("kind") == "surface")
                {
                    reference = part;
                }
                return convert(name, content, reference, owner);
            };
            for (auto it = object.begin(); it != object.end(); ++it)
            {
                const auto name = it.key();
                const QJsonValue field = it.value();
                if ((name == "file" || name == "mesh_file" || name == "path_stl") && field.isString() &&
                    !field.toString().isEmpty())
                {
                    it.value() = add(field.toString());
                }
                else if (field.isArray() || field.isObject())
                {
                    it.value() = visitFiles(field, convert, extract, name, owner, part);
                }
            }
            if (extract && object.value("operation_type") == "StepImport" && object.contains("data"))
            {
                const auto bytes = QByteArray::fromBase64Encoding(object.take("data").toString().toLatin1(),
                                                                  QByteArray::AbortOnBase64DecodingErrors);
                if (!bytes || bytes.decoded.isEmpty() || object.contains("file"))
                {
                    throw std::runtime_error("Invalid embedded STEP model");
                }
                auto file = object.take("filename").toString();
                if (file.isEmpty())
                {
                    file = object["operation_id"].toString() + ".step";
                }
                object["file"] = add(file, bytes.decoded);
            }
            if (extract && object.value("type") == "python" && object.contains("source"))
            {
                auto bytes = object.take("source").toString().toUtf8();
                if (bytes.isEmpty() || object.contains("file"))
                {
                    throw std::runtime_error("Invalid embedded Python variable");
                }
                object["file"] = add(key + ".py", bytes);
            }
            return object;
        }
    }

    TaskFile readTask(const QString &path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
        {
            throw std::runtime_error((path + " — " + file.errorString()).toStdString());
        }
        QJsonParseError error;
        const auto source = file.readAll();
        const auto doc = QJsonDocument::fromJson(source, &error);
        if (error.error != QJsonParseError::NoError)
        {
            throw std::runtime_error(QString("%1 (%2)").arg(error.errorString()).arg(error.offset).toStdString());
        }
        const auto object = doc.object();
        if (!doc.isObject() || (!object.contains("label") && !object.contains("root")))
        {
            throw std::runtime_error("Invalid MorphOpt task");
        }
        return {path, source, object};
    }

    QJsonObject relocate(QJsonObject document, const QString &base, const QString &destination)
    {
        const auto source = assetDirectory(base);
        const auto target = assetDirectory(destination);
        return visitFiles(
                   document,
                   [&](const QString &file, const auto &...)
                   {
                       const auto absolute = QDir::cleanPath(source.absoluteFilePath(file));
                       return destination.isEmpty() ? absolute : target.relativeFilePath(absolute);
                   },
                   false)
            .toObject();
    }

    QByteArray taskSource(const QJsonObject &document, const QByteArray &original, const QStringList &steps,
                          const QString &previewDirectory)
    {
        // QJsonObject sorts keys and erases the distinction between 1 and 1.0.
        const Json previous = original.isEmpty() ? Json() : Json::parse(original.begin(), original.end());
        const auto order = [&](const auto &self, const Json &value, const Json &prior, const std::string &field) -> Json
        {
            if (value.is_array())
            {
                auto array = Json::array();
                for (size_t i = 0; i < value.size(); ++i)
                {
                    const auto &entry = value[i];
                    const Json *old = prior.is_array() && i < prior.size() ? &prior[i] : nullptr;
                    if (prior.is_array() && entry.contains("kind") &&
                        (!old || !old->is_object() || old->value("kind", "") != entry.value("kind", "") ||
                         old->value("name", "") != entry.value("name", "")))
                    {
                        for (const auto &node : prior)
                        {
                            if (node.contains("kind") && node["kind"] == entry["kind"] &&
                                node.value("name", "") == entry.value("name", ""))
                            {
                                old = &node;
                                break;
                            }
                        }
                    }
                    array.push_back(self(self, entry, old ? *old : Json(), {}));
                }
                return array;
            }
            if (!value.is_object())
            {
                return value.is_number_integer() && prior.is_number_float() ? Json(value.get<double>()) : value;
            }
            auto result = Json::object();
            const auto append = [&](const std::string &key)
            {
                if (value.contains(key) && !result.contains(key))
                {
                    result[key] = self(self, value[key], prior.contains(key) ? prior[key] : Json(), key);
                }
            };
            if (field == "step_values")
            {
                for (const auto &step : steps)
                {
                    append(step.toStdString());
                }
            }
            if (prior.is_object())
            {
                for (auto it = prior.begin(); it != prior.end(); ++it)
                {
                    append(it.key());
                }
            }
            for (const auto &key : {"label", "result_folder", "root", "kind", "name", "params", "children", "type"})
            {
                append(key);
            }
            for (auto it = value.begin(); it != value.end(); ++it)
            {
                append(it.key());
            }
            return result;
        };
        const auto input = previewDirectory.isEmpty() ? document : relocate(document, previewDirectory);
        const auto json = QJsonDocument(input).toJson(QJsonDocument::Compact);
        auto result = order(order, Json::parse(json.begin(), json.end()), previous, {});
        if (!previewDirectory.isEmpty())
        {
            // The read-only view exposes the full parameter model, including inactive material coefficients.
            for (auto &section : result.at("root").at("children"))
            {
                const auto kind = section.value("kind", "");
                if (kind == "steps" && !section.at("params").contains("generated_by"))
                {
                    section["params"] =
                        Json{{"generated_by", Json::object()}, {"step_values", section.at("params").at("step_values")}};
                }
                if (kind != "materials" && kind != "loads")
                {
                    continue;
                }
                for (auto &entry : section.at("children"))
                {
                    auto &params = entry.at("params");
                    if (!params.contains("type"))
                    {
                        continue;
                    }
                    const auto schema = definition::spec(QString::fromStdString(entry.at("kind").get<std::string>()),
                                                         QString::fromStdString(params.at("type").get<std::string>()));
                    Json expanded{{"type", params["type"]}};
                    for (const QJsonValue field : schema.value("fields").toArray())
                    {
                        const auto key = field["key"].toString().toStdString();
                        if (params.contains(key))
                        {
                            expanded[key] = params[key];
                        }
                        else
                        {
                            const auto value = field["default"];
                            if (value.isDouble())
                            {
                                expanded[key] = value.toDouble();
                            }
                            else if (value.isBool())
                            {
                                expanded[key] = value.toBool();
                            }
                            else if (value.isArray())
                            {
                                expanded[key] = Json::array();
                                for (auto number : value.toArray())
                                {
                                    expanded[key].push_back(number.toDouble());
                                }
                            }
                        }
                    }
                    expanded.update(params);
                    params = std::move(expanded);
                }
            }
        }
        return QByteArray::fromStdString(result.dump(2)) + '\n';
    }

    void writeJson(const QString &path, const QJsonObject &document, const QByteArray &original,
                   const QStringList &steps)
    {
        QSaveFile file(path);
        const auto data = taskSource(document, original, steps);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        {
            throw std::runtime_error((path + " — " + file.errorString()).toStdString());
        }
    }

    TaskBundle collectAssets(const QJsonObject &document, const QString &base, const QString &destination,
                             AssetScope scope)
    {
        const auto directory = assetDirectory(base);
        const auto targetDirectory = assetDirectory(destination);
        TaskBundle bundle;
        QHash<QString, qsizetype> entries;
        const auto add = [&](QString name, QByteArray content, const QString &reference, const QJsonObject &node)
        {
            QString source;
            if (content.isNull())
            {
                source = QDir::cleanPath(directory.absoluteFilePath(name));
                // Normal saves own initial designs. Existing mesh and script links remain relative.
                if (scope == AssetScope::InitialDesign &&
                    !((node["kind"] == "surface" || node["kind"] == "material") && node["params"]["file"].isString()))
                {
                    return targetDirectory.relativeFilePath(source);
                }
                QFile asset(source);
                if (!asset.open(QIODevice::ReadOnly))
                {
                    throw std::runtime_error((source + " — " + asset.errorString()).toStdString());
                }
                content = asset.readAll();
                if (asset.error() != QFile::NoError)
                {
                    throw std::runtime_error(asset.errorString().toStdString());
                }
            }
            name =
                QFileInfo(name.replace('\\', '/')).fileName().replace(QRegularExpression(R"([<>:"|?*\x00-\x1f])"), "_");
            name.remove(QRegularExpression("[. ]+$"));
            if (name.isEmpty())
            {
                throw std::runtime_error("Invalid asset name");
            }
            if (name.contains(QRegularExpression("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\\.|$)",
                                                 QRegularExpression::CaseInsensitiveOption)))
            {
                name.prepend('_');
            }
            const QFileInfo file(name);
            for (int attempt = 0;; ++attempt)
            {
                const auto key = name.toCaseFolded();
                if (entries.contains(key))
                {
                    auto &asset = bundle.assets[entries[key]];
                    if (asset.content == content)
                    {
                        asset.references.append(reference);
                        return asset.relativePath();
                    }
                }
                else
                {
                    QFile target(QDir(destination).filePath("morphopt_assets/" + name));
                    if (destination.isEmpty() || !target.exists() ||
                        (target.open(QIODevice::ReadOnly) && target.readAll() == content &&
                         target.error() == QFile::NoError))
                    {
                        entries[key] = bundle.assets.size();
                        bundle.assets.append({name, source, file.suffix().toLower(), content, {reference}, node});
                        return bundle.assets.last().relativePath();
                    }
                }
                const auto digest = QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex().left(16);
                name = file.completeBaseName() + "_" + digest;
                if (attempt)
                {
                    name += "_" + QString::number(attempt);
                }
                if (!file.suffix().isEmpty())
                {
                    name += "." + file.suffix();
                }
            }
        };
        bundle.document = visitFiles(document, add, scope == AssetScope::All).toObject();
        return bundle;
    }

    QJsonObject exportTask(const QString &path, const QJsonObject &document, const QString &base,
                           const QByteArray &original, const QStringList &steps, AssetScope scope)
    {
        const auto folder = QFileInfo(path).absoluteDir();
        const auto bundle = collectAssets(document, base, folder.absolutePath(), scope);
        if (!bundle.assets.isEmpty() && !folder.mkpath("morphopt_assets"))
        {
            throw std::runtime_error("Cannot create asset directory");
        }
        QStringList created;
        try
        {
            for (const auto &asset : bundle.assets)
            {
                QFile file(folder.filePath(asset.relativePath()));
                if (file.exists())
                {
                    continue;
                }
                if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                {
                    throw std::runtime_error(file.errorString().toStdString());
                }
                created.append(file.fileName());
                if (file.write(asset.content) != asset.content.size() || !file.flush())
                {
                    throw std::runtime_error(file.errorString().toStdString());
                }
            }
            writeJson(path, bundle.document, original, steps);
        }
        catch (...)
        {
            for (const auto &target : created)
            {
                QFile::remove(target);
            }
            throw;
        }
        return bundle.document;
    }
}
