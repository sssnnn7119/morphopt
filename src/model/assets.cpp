#include "assets.h"
#include "utils/platform.h"
#include "utils/validation.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <regex>

namespace morphopt::model
{
    namespace fs = std::filesystem;
    using detail::require;
    using detail::utf8;

    std::string read_asset(const fs::path &file, const std::string &kind)
    {
        require(fs::is_regular_file(file), "Missing " + kind + ": " + utf8(file));
        std::ifstream stream(file, std::ios::binary);
        require(stream.is_open(), "Cannot open " + kind + ": " + utf8(file));
        std::string bytes(std::istreambuf_iterator<char>(stream), {});
        require(!bytes.empty(), "Empty " + kind + ": " + utf8(file));
        return bytes;
    }

    std::string Asset::bytes() const
    {
        return source.empty() ? embedded : read_asset(source, "asset");
    }

    std::string decode_step(std::string_view data)
    {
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

    namespace
    {
        /// Follow node ownership even inside feature histories and named objective variables.
        void visit(const Json &value, const Path &path, Path owner, std::string part, const std::string &key,
                   bool extract, const std::function<void(const Path &, const Path &, const std::string &)> &add)
        {
            if (value.is_array())
            {
                int index = 0;
                for (const auto &[i, item] : value.items())
                {
                    const bool surface = item.contains("kind") && item.at("kind") == "surface";
                    visit(item, path / i, owner, part, surface ? std::to_string(index++) : "", extract, add);
                }
                return;
            }
            if (!value.is_object())
            {
                return;
            }
            if (value.contains("kind") && value.contains("params"))
            {
                owner = path;
                if (value.at("kind") == "part")
                {
                    part = value.value("name", "");
                }
                else if (value.at("kind") == "surface")
                {
                    part += "/surface_" + key;
                }
            }
            const bool step = value.contains("operation_type") && value.at("operation_type") == "StepImport";
            const bool python = value.contains("type") && value.at("type") == "python";
            for (const auto &[field, item] : value.items())
            {
                if (item.is_structured())
                {
                    visit(item, path / field, owner, part, field, extract, add);
                }
                else if ((asset_field(field) && item.is_string() && item != "") ||
                         (extract && ((step && field == "data") || (python && field == "source"))))
                {
                    add(path / field, owner, python ? key : step ? part + "/" + value.value("operation_id", "") : part);
                }
            }
        }

        fs::path native_path(const std::string &text)
        {
            return std::u8string(text.begin(), text.end());
        }

        fs::path directory(const fs::path &dir)
        {
            return fs::weakly_canonical(dir.empty() ? fs::current_path() : fs::absolute(dir));
        }

        std::string portable(const fs::path &path)
        {
            const auto text = path.generic_u8string();
            return {text.begin(), text.end()};
        }

        std::string filename(std::string name)
        {
            name.erase(0, name.find_last_of("/\\") + 1);
            for (char &c : name)
            {
                if (static_cast<unsigned char>(c) < 32 ||
                    std::string_view("<>:\"|?*").find(c) != std::string_view::npos)
                {
                    c = '_';
                }
            }
            name.erase(name.find_last_not_of(". ") + 1);
            require(!name.empty(), "Invalid asset name");
            static const std::regex reserved(R"(^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\.|$))", std::regex::icase);
            return std::regex_search(name, reserved) ? "_" + name : name;
        }

    }

    std::vector<Path> assets(const Json &doc)
    {
        std::vector<Path> paths;
        visit(doc, Path(), Path(), {}, {}, false, [&](const Path &path, const auto &...) { paths.push_back(path); });
        return paths;
    }

    void relocate(Json &doc, const fs::path &base, const fs::path &destination)
    {
        const auto source = directory(base), target = directory(destination);
        for (const auto &path : assets(doc))
        {
            auto &field = doc.at(path);
            const auto absolute = (source / native_path(field.get_ref<const std::string &>())).lexically_normal();
            field = portable(destination.empty() ? absolute : absolute.lexically_proximate(target));
        }
    }

    Bundle collect_assets(Json doc, const fs::path &base, const fs::path &destination, AssetScope scope)
    {
        const auto source = directory(base), target = directory(destination);
        const std::string folder = "morphopt_assets/";
        Bundle bundle;
        std::map<std::string, size_t> entries;
        auto add = [&](Asset asset)
        {
            const auto file = native_path(filename(asset.name));
            auto name = utf8(file);
            for (int suffix = 2;; ++suffix)
            {
                auto key = name;
                std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return std::tolower(c); });
                const auto path = target / native_path(folder + name);
                if (const auto it = entries.find(key); it != entries.end())
                {
                    auto &prior = bundle.assets[it->second];
                    if ((!asset.source.empty() && prior.source == asset.source) || prior.bytes() == asset.bytes())
                    {
                        prior.references.push_back(asset.references.front());
                        return folder + prior.name;
                    }
                }
                else if (destination.empty() || !fs::exists(path) ||
                         (fs::is_regular_file(path) && ((!asset.source.empty() && fs::equivalent(asset.source, path)) ||
                                                        read_asset(path, "asset") == asset.bytes())))
                {
                    entries.emplace(key, bundle.assets.size());
                    asset.name = name;
                    bundle.assets.push_back(std::move(asset));
                    return folder + name;
                }
                name = utf8(file.stem()) + "_" + std::to_string(suffix) + utf8(file.extension());
            }
        };

        // Replacing embedded fields changes ordered_json iterators. Defer those edits until after traversal.
        std::vector<std::pair<Path, std::string>> embedded;
        visit(doc, Path(), Path(), {}, {}, scope == AssetScope::All,
              [&](const Path &path, const Path &owner, std::string ref)
              {
                  const auto &node = doc.at(owner);
                  const auto &parent = doc.at(path.parent_pointer());
                  const auto &key = path.back();
                  auto &value = doc.at(path);
                  if (!parent.contains("operation_type") && parent.value("type", "") != "python" &&
                      node.value("kind", "") != "surface")
                  {
                      ref = node.value("name", "");
                  }
                  Asset asset{{}, {}, {}, {ref}, owner};
                  if (key == "data" || key == "source")
                  {
                      const bool step = key == "data";
                      require(!parent.contains("file") && value.is_string() && value != "",
                              "Invalid embedded asset: " + ref);
                      asset.name = parent.value("filename", step ? "" : ref + ".py");
                      if (asset.name.empty())
                      {
                          asset.name = parent.value("operation_id", "") + ".step";
                      }
                      const auto &text = value.get_ref<const std::string &>();
                      asset.embedded = step ? decode_step(text) : text;
                      embedded.emplace_back(path, add(std::move(asset)));
                      return;
                  }
                  asset.source = (source / native_path(value.get_ref<const std::string &>())).lexically_normal();
                  if (scope == AssetScope::InitialDesign &&
                      !(key == "file" && (node.value("kind", "") == "surface" || node.value("kind", "") == "material")))
                  {
                      value = portable(asset.source.lexically_proximate(target));
                      return;
                  }
                  asset.name = utf8(asset.source.filename());
                  require(fs::is_regular_file(asset.source), "Missing asset: " + utf8(asset.source));
                  value = add(std::move(asset));
              });
        for (const auto &[path, name] : embedded)
        {
            auto &parent = doc.at(path.parent_pointer());
            parent.erase(path.back());
            parent.erase("filename");
            parent["file"] = name;
        }
        bundle.document = std::move(doc);
        return bundle;
    }
}
