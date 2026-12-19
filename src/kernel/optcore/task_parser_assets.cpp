#include "optcore/task_parser.h"

#include <fstream>
#include <iterator>
#include <string_view>

namespace morphopt
{
    namespace fs = std::filesystem;
    using detail::require;

    namespace
    {
        /// Read a script or STEP model without modifying line endings.
        /// @param[in] p_path Resolved input path.
        /// @param[in] p_kind File type for diagnostics.
        /// @return Original file bytes.
        std::string read_asset(const fs::path &p_path, const std::string &p_kind)
        {
            require(fs::is_regular_file(p_path), "Missing " + p_kind + " file: " + p_path.string());
            std::ifstream stream(p_path, std::ios::binary);
            require(stream.is_open(), "Cannot open " + p_kind + " file: " + p_path.string());
            std::string content(std::istreambuf_iterator<char>(stream), {});
            require(!content.empty(), "Empty " + p_kind + " file: " + p_path.string());
            return content;
        }
    }

    std::string TaskParser::read_step(const Json &p_params)
    {
        require(p_params.contains("file") != p_params.contains("data"),
                "StepImport requires exactly one of file or data");
        if (p_params.contains("file"))
        {
            return read_asset(text(p_params, "file"), "STEP");
        }
        std::string_view data = p_params.at("data").get_ref<const std::string &>();
        constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        require(!data.empty() && data.size() % 4 == 0, "Invalid embedded STEP size");
        data.remove_suffix(data.ends_with("==") ? 2 : data.ends_with("=") ? 1 : 0);
        std::string result;
        result.reserve(data.size() * 3 / 4);
        unsigned int bits = 0, pending = 0;
        for (const char c : data)
        {
            const auto index = alphabet.find(c);
            if (index == std::string_view::npos)
            {
                throw std::invalid_argument("Invalid embedded STEP character");
            }
            bits = (bits << 6) | static_cast<unsigned int>(index);
            pending += 6;
            if (pending >= 8)
            {
                pending -= 8;
                result.push_back(static_cast<char>((bits >> pending) & 255));
            }
        }
        return result;
    }

    void TaskParser::prepare_assets(Json &p_node, Json &p_archive, History &p_history) const
    {
        if (p_node.at("kind") == "objective")
        {
            auto &params = p_node.at("params");
            if (!params.contains("objective_function"))
            {
                return;
            }
            auto &archived = p_archive.at("params").at("objective_function").at("variables");
            for (auto &[name, variable] : params.at("objective_function").at("variables").items())
            {
                if (variable.at("type") != "python")
                {
                    continue;
                }
                require(variable.contains("file") != variable.contains("source"),
                        "Python variable " + name + " requires exactly one of file or source");
                fs::path filename = name + ".py";
                if (variable.contains("file"))
                {
                    filename = m_directory / text(variable, "file");
                    variable.erase("file");
                    variable["source"] = read_asset(filename, "Python");
                }
                auto &saved = archived.at(name);
                saved.erase("source");
                saved["file"] = p_history.add_asset(filename, text(variable, "source"));
            }
            return;
        }

        // Keep the model readers on the original inputs and give the restart task portable names.
        auto file = [&](Json &params, Json &saved, const char *key)
        {
            const auto path = (m_directory / text(params, key)).lexically_normal();
            params[key] = path.string();
            saved[key] = p_history.add_asset(path, path);
        };
        auto &parts = p_node.at("children");
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            auto &part = parts.at(i);
            auto &copy = p_archive.at("children").at(i);
            if (part.at("params").at("type") == "INPPart")
            {
                file(part.at("params"), copy.at("params"), "mesh_file");
            }
            auto &children = part.at("children");
            for (std::size_t j = 0; j < children.size(); ++j)
            {
                auto &child = children.at(j);
                auto &params = child.at("params");
                auto &saved = copy.at("children").at(j).at("params");
                if (child.at("kind") == "surface" && params.at("type") == "mesh_surface")
                {
                    file(params, saved, "path_stl");
                }
                else if (child.at("kind") == "cad_operation" && params.at("operation_type") == "StepImport")
                {
                    saved.erase("filename");
                    if (params.contains("file"))
                    {
                        file(params, saved, "file");
                    }
                    else
                    {
                        auto name = params.value("filename", "");
                        if (name.empty())
                        {
                            name = text(params, "operation_id") + ".step";
                        }
                        saved.erase("data");
                        saved["file"] = p_history.add_asset(name, read_step(params));
                    }
                }
            }
        }
    }
}
