#include "task_io.h"
#include "utils/platform.h"
#include "utils/validation.h"
#include <cstdio>

namespace morphopt::model
{
    namespace fs = std::filesystem;
    using detail::require;
    using detail::utf8;

    bool can_resume(const fs::path &root)
    {
        return fs::is_regular_file(root / restart_file);
    }

    fs::path archived_task(const fs::path &root)
    {
        if (can_resume(root))
        {
            return root / restart_file;
        }
        const auto file = root / fs::path(restart_file).filename();
        return fs::is_regular_file(file) ? file : fs::path{};
    }

    bool is_archive(const fs::path &root)
    {
        return fs::is_regular_file(root / "log/history_record.csv") || fs::is_regular_file(root / "log/morphopt.log") ||
               fs::is_directory(root / "log/views") || !archived_task(root).empty();
    }

    Json read(const fs::path &file, std::string *source)
    {
        auto bytes = read_asset(file, "task");
        auto doc = Json::parse(bytes);
        require(doc.is_object() && (doc.contains("label") || doc.contains("root")), "Invalid MorphOpt task");
        if (source)
        {
            *source = std::move(bytes);
        }
        return doc;
    }

    Json prepare_task(Json document, const fs::path &directory, Bundle *archive)
    {
        auto &root = document.at("root");
        require(text(root, "kind") == "problem", "Expected problem root");
        auto &children = root.at("children");
        std::set<std::string> remaining;
        for (const auto &section : sections)
        {
            remaining.insert(section.kind);
        }
        for (auto &section : children)
        {
            const auto kind = text(section, "kind");
            require(remaining.erase(kind) == 1, "Unknown or duplicate component: " + kind);
            if (!archive || kind != "objective")
            {
                continue;
            }
            auto &params = section.at("params");
            if (!field(params, "objective_function").contains("variables"))
            {
                continue;
            }
            // Freeze the exact script bytes consumed by the solver, keeping the original
            // basename for the portable copy just as for an embedded STEP import.
            for (auto &[name, variable] : params.at("objective_function").at("variables").items())
            {
                if (variable.at("type") != "python")
                {
                    continue;
                }
                require(variable.contains("file") != variable.contains("source"),
                        "Python variable " + name + " requires exactly one of file or source");
                if (variable.contains("file"))
                {
                    const auto &file = variable.at("file").get_ref<const std::string &>();
                    const auto path = directory / std::u8string(file.begin(), file.end());
                    variable.erase("file");
                    variable["source"] = read_asset(path, "Python file");
                    variable["filename"] = utf8(path.filename());
                }
            }
        }
        if (archive)
        {
            *archive = collect_assets(document, directory, {}, AssetScope::All);
            const auto result = text(document, "result_folder");
            if (fs::path(std::u8string(result.begin(), result.end())).is_absolute())
            {
                archive->document["result_folder"] = "outputs/" + text(document, "label");
            }
        }
        relocate(document, directory);
        auto nodes = Json::object();
        for (auto &node : children)
        {
            const auto kind = text(node, "kind");
            nodes[kind] = std::move(node);
        }
        return nodes;
    }

    std::vector<std::string> step_order(std::string_view original)
    {
        if (original.empty())
        {
            return {};
        }
        const auto doc = Json::parse(original, nullptr, false);
        std::vector<std::string> order;
        for (const auto &section : field(field(doc, "root"), "children"))
        {
            if (field(section, "kind") == "steps")
            {
                for (const auto &[name, _] : field(field(section, "params"), "step_values").items())
                {
                    order.push_back(name);
                }
            }
        }
        return order;
    }

    Json ordered_document(const Json &document, std::string_view original, const std::vector<std::string> &steps)
    {
        // QJsonObject sorts keys and erases the distinction between 1 and 1.0.
        const Json previous = original.empty() ? Json() : Json::parse(original.begin(), original.end());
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
                    append(step);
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
        return order(order, document, previous, {});
    }

    Json preview_document(Json doc, const fs::path &base)
    {
        relocate(doc, base);
        for (auto &section : doc.at("root").at("children"))
        {
            const auto kind = text(section, "kind");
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
                Json expanded{{"type", params.at("type")}};
                const auto fields = defaults(text(entry, "kind"), text(params, "type"));
                for (const auto &[key, value] : fields.items())
                {
                    if (params.contains(key))
                    {
                        expanded[key] = params.at(key);
                    }
                    else if (value.is_number() || value.is_boolean() || value.is_array())
                    {
                        expanded[key] = value;
                    }
                }
                expanded.update(params);
                params = std::move(expanded);
            }
        }
        return doc;
    }

    std::string serialize(const Json &doc)
    {
        return doc.dump(2) + "\n";
    }

    void write(const fs::path &file, const Json &doc)
    {
        detail::publish(file, serialize(doc));
    }

    namespace
    {
        /// Use exclusive creation so a concurrent save can never overwrite an unrelated asset.
        void write_asset(const fs::path &path, const std::string &bytes, std::vector<fs::path> &created)
        {
#ifdef _WIN32
            auto *file = _wfopen(path.c_str(), L"wbx");
#else
            auto *file = std::fopen(path.c_str(), "wbx");
#endif
            require(file != nullptr, "Cannot create asset: " + utf8(path));
            created.push_back(path);
            const auto count = std::fwrite(bytes.data(), 1, bytes.size(), file);
            require(std::fclose(file) == 0 && count == bytes.size(), "Cannot write asset: " + utf8(path));
        }
    }

    void publish(Bundle &bundle, const fs::path &file)
    {
        const auto dest = fs::absolute(file).parent_path();
        const auto folder = dest / "morphopt_assets";
        fs::create_directories(bundle.assets.empty() ? dest : folder);
        std::vector<fs::path> created;
        try
        {
            for (const auto &asset : bundle.assets)
            {
                const auto path = folder / std::u8string(asset.name.begin(), asset.name.end());
                if (!fs::exists(path))
                {
                    if (asset.source.empty())
                    {
                        write_asset(path, asset.embedded, created);
                    }
                    else
                    {
                        fs::copy_file(asset.source, path);
                        created.push_back(path);
                    }
                }
            }
            write(file, bundle.document);
        }
        catch (...)
        {
            for (const auto &path : created)
            {
                std::error_code ec;
                fs::remove(path, ec);
            }
            throw;
        }
        for (auto &asset : bundle.assets)
        {
            asset.source = folder / std::u8string(asset.name.begin(), asset.name.end());
            asset.embedded.clear();
        }
    }

    Json save(Json doc, const fs::path &base, const fs::path &file, AssetScope scope)
    {
        auto bundle = collect_assets(std::move(doc), base, fs::absolute(file).parent_path(), scope);
        publish(bundle, file);
        return std::move(bundle.document);
    }
}
