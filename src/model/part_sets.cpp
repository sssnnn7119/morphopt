#include "document.h"
#include <algorithm>
#include <map>
#include <fstream>
#include <sstream>
#include <cctype>

namespace morphopt::model
{
    std::string instance_field(const std::string &field)
    {
        if (field.starts_with("surface_name"))
        {
            return "instance_name" + field.substr(std::string_view("surface_name").size());
        }
        return field == "set_nodes_name" || field == "element_name" ? "instance_name" : "";
    }

    const std::vector<std::string> &PartSets::for_field(const std::string &key) const
    {
        return key == "set_nodes_name" ? nodes : key.starts_with("element") ? elements : surfaces;
    }

    std::vector<PartSets> inp_parts(const std::filesystem::path &file)
    {
        auto trim = [](std::string_view s)
        {
            constexpr auto space = " \t\r\n\"";
            s.remove_prefix(std::min(s.find_first_not_of(space), s.size()));
            return std::string(s.substr(0, s.find_last_not_of(space) + 1));
        };
        auto lower = [&](std::string_view s)
        {
            auto key = trim(s);
            std::ranges::transform(key, key.begin(), [](unsigned char c) { return std::tolower(c); });
            return key;
        };
        std::ifstream input(file);
        std::vector<PartSets> parts;
        PartSets *active = nullptr;
        for (std::string line; std::getline(input, line);)
        {
            const auto start = line.find_first_not_of(" \t");
            if (start == std::string::npos || line[start] != '*' || line[start + 1] == '*')
            {
                continue;
            }
            std::istringstream row(line);
            std::string token;
            std::getline(row, token, ',');
            const auto key = lower(token);
            std::map<std::string, std::string> attr;
            while (std::getline(row, token, ','))
            {
                if (const auto pos = token.find('='); pos != std::string::npos)
                {
                    attr[lower(token.substr(0, pos))] = trim(token.substr(pos + 1));
                }
            }
            if (key == "*part")
            {
                active = &parts.emplace_back();
                active->name = attr["name"];
            }
            else if (key == "*end part")
            {
                active = nullptr;
            }
            else if (active)
            {
                auto add = [](auto &sets, const std::string &name)
                {
                    if (!name.empty() && std::ranges::find(sets, name) == sets.end())
                    {
                        sets.push_back(name);
                    }
                };
                if (key == "*element")
                {
                    add(active->elements, attr["elset"].empty() ? attr["type"] : attr["elset"]);
                }
                else if (key == "*node" || key == "*nset")
                {
                    add(active->nodes, attr["nset"]);
                }
                else if (key == "*surface")
                {
                    add(active->surfaces, attr["name"]);
                }
            }
        }
        return parts;
    }

    std::vector<std::string> live_operations(const Json &children, size_t limit)
    {
        std::vector<std::string> ids;
        for (size_t i = 0; i < std::min(children.size(), limit); ++i)
        {
            const auto &node = children[i];
            if (field(node, "kind") == "cad_operation")
            {
                const auto &p = node.at("params");
                for (const auto &key : {"object_id", "tool_id", "input_id"})
                {
                    std::erase(ids, text(p, key));
                }
                ids.push_back(text(p, "operation_id"));
            }
        }
        return ids;
    }

    bool has_end_caps(const Json &surface, const CapReader &read_caps)
    {
        const auto kind = text(surface, "type");
        return kind == "bsp_cylinder" || (kind == "cpgeo_cylinder" && surface.value("fix_end_caps", true)) ||
               ((kind == "cpgeo_file" || kind == "bsp_file") && (!read_caps || read_caps(surface)));
    }

    PartSets part_sets(const Json &part, const Json &updates, int face_count, const CapReader &read_caps,
                       const std::filesystem::path &base)
    {
        PartSets sets;
        const auto &params = part.at("params");
        const auto type = params.value("type", "");
        if (type == "INPPart")
        {
            const auto file = text(params, "mesh_file");
            const auto name = text(params, "inp_part_name");
            auto parts = inp_parts(base / std::u8string(file.begin(), file.end()));
            for (auto &entry : parts)
            {
                if (entry.name == name || (name.empty() && parts.size() == 1))
                {
                    return std::move(entry);
                }
            }
            return {};
        }
        sets.name = text(part, "name");
        sets.elements.push_back(type == "BoxPart" ? "C3D8" : "C3D4");
        if (type == "BoxPart" || type == "CADPart")
        {
            auto exterior = params.value("exterior_surface", "");
            sets.nodes.push_back("all");
            sets.surfaces.push_back(exterior.empty() ? "extern" : exterior);
            if (exterior != "part_extern")
            {
                sets.surfaces.push_back("part_extern");
            }
            if (type == "BoxPart")
            {
                for (const std::string axis : {"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"})
                {
                    sets.nodes.push_back("nodes_" + axis);
                    sets.surfaces.push_back("surface_" + axis);
                }
            }
            else
            {
                sets.nodes.push_back("surface_all");
                for (int i = 0; i < face_count; ++i)
                {
                    const auto name = "face_" + std::to_string(i);
                    sets.surfaces.push_back(name);
                    sets.nodes.push_back(name + "_nodes");
                }
            }
            return sets;
        }
        const bool offset = type == "OffsetBoundaryPart";
        if (offset)
        {
            sets.elements.push_back("C3D6");
        }
        const auto boundaries = boundary_surfaces(part, updates);
        for (size_t i = 0; i < boundaries.size(); ++i)
        {
            auto prefix = "surface_" + std::to_string(i) + "_";
            sets.nodes.push_back(prefix + "All");
            sets.surfaces.push_back(prefix + "All");
            const auto &surface = boundaries[i].params;
            if (has_end_caps(surface, read_caps))
            {
                sets.nodes.push_back(prefix + "Bottom");
                sets.nodes.push_back(prefix + "Head");
            }
            if (i && offset)
            {
                sets.nodes.push_back(prefix + "offset");
                sets.surfaces.push_back(prefix + "offset");
            }
        }
        return sets;
    }

    std::vector<BoundarySurface> boundary_surfaces(const Json &part, const Json &updates)
    {
        std::map<int, const Json *> relations;
        for (const auto &update : updates)
        {
            if (update.at("part_name") != part.at("name") || !update.contains("symmetry_constraints"))
            {
                continue;
            }
            for (const auto &rule : update.at("symmetry_constraints"))
            {
                if (rule.value("type", "").ends_with("Relation") && rule.contains("related_surface_index") &&
                    rule.at("related_surface_index").is_number() && rule.at("surface_index").is_number())
                {
                    relations[rule.at("related_surface_index").get<int>()] = &rule;
                }
            }
        }
        std::vector<const Json *> surfaces;
        for (const auto &node : part.at("children"))
        {
            if (node.at("kind") == "surface")
            {
                surfaces.push_back(&node.at("params"));
            }
        }
        std::vector<BoundarySurface> resolved;
        for (int i = 0; i < int(surfaces.size()); ++i)
        {
            int source = i;
            auto &surface = resolved.emplace_back();
            while (relations.contains(source) && surface.poses.size() < relations.size())
            {
                const auto &rule = *relations.at(source);
                surface.poses.insert(surface.poses.begin(), rule.at("params").value("pose", Json::array()));
                source = rule.at("surface_index");
            }
            if (!relations.contains(source) && source >= 0 && source < int(surfaces.size()))
            {
                surface.params = *surfaces[source];
            }
        }
        return resolved;
    }
}
