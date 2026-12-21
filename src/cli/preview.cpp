#include "cli/preview.h"
#include "optcore/modelparams/materials/base_material.h"
#include "optcore/task_parser.h"

#include <array>
#include <map>
#include <algorithm>

namespace morphopt
{
    namespace
    {
        template <class T> Json triples(const std::vector<T> &p_values)
        {
            auto rows = Json::array();
            for (size_t i = 0; i + 2 < p_values.size(); i += 3)
            {
                rows.push_back({p_values[i], p_values[i + 1], p_values[i + 2]});
            }
            return rows;
        }
    }

    Json preview(const Json &p_request)
    {
        using namespace torchfea::api;
        const auto &part = p_request.at("part");
        const bool sets = p_request.value("sets", false);
        if (!sets && part.at("params").at("type") == "CADPart")
        {
            auto [nodes, triangles, tags] = TaskParser::parse_cad(part).preview();
            return {{"vertices", triples(nodes.copy_to_cpu())},
                    {"triangles", triples(triangles.copy_indices_to_cpu())},
                    {"tags", tags.copy_indices_to_cpu()}};
        }
        const auto input = TaskParser::parse_part(part, p_request.value("geometry", Json::array()));
        input->reinitialize(std::filesystem::current_path(), 0);
        auto mesh = input->build_part();
        // Imported parts can be previewed before material assignment.
        for (size_t i = 0; i < mesh.get_element_count(); ++i)
        {
            const auto name = mesh.get_element_name(i);
            const auto source = mesh.get_element(name);
            if (!source.get_material_count())
            {
                auto element = BaseMaterial::copy_mesh(source);
                element.add_material(MaterialDefinition::linear_elastic(Tensor::scalar(1.), Tensor::scalar(.3)),
                                     "preview");
                mesh.set_element(name, element);
            }
        }
        AssemblyDefinition model;
        model.set_part("mesh", mesh);
        FEAController controller(model);
        controller.initialize();
        auto assembly = controller.get_assembly();
        assembly.prepare();
        const auto shape = assembly.get_part("mesh");
        const auto faces = shape.get_surface(morphopt::Part::m_exterior_name).get_triangle_mesh().copy_indices_to_cpu();
        Json output{{"vertices", triples(shape.get_nodes().copy_to_cpu())}};
        if (sets)
        {
            auto &nodes = output["node_sets"] = Json::object();
            for (size_t i = 0; i < mesh.get_node_set_count(); ++i)
            {
                const auto name = mesh.get_node_set_name(i);
                nodes[name] = mesh.get_node_set(name).copy_indices_to_cpu();
            }
            auto &surfaces = output["surfaces"] = Json::object();
            surfaces[morphopt::Part::m_exterior_name] = triples(faces);
            for (size_t i = 0; i < mesh.get_surface_count(); ++i)
            {
                const auto name = mesh.get_surface_name(i);
                surfaces[name] = triples(shape.get_surface(name).get_triangle_mesh().copy_indices_to_cpu());
            }
            return output;
        }
        const auto faceKey = [](const auto &data, size_t i)
        {
            std::array<int64_t, 3> key{data[i], data[i + 1], data[i + 2]};
            std::sort(key.begin(), key.end());
            return key;
        };
        std::map<std::array<int64_t, 3>, std::string> labels;
        for (size_t i = 0; i < mesh.get_surface_count(); ++i)
        {
            const auto name = mesh.get_surface_name(i);
            const auto cells = shape.get_surface(name).get_triangle_mesh().copy_indices_to_cpu();
            for (size_t j = 0; j + 2 < cells.size(); j += 3)
            {
                labels.emplace(faceKey(cells, j), name);
            }
        }
        Json tags = Json::array();
        for (size_t i = 0; i + 2 < faces.size(); i += 3)
        {
            const auto it = labels.find(faceKey(faces, i));
            tags.push_back(it == labels.end() ? morphopt::Part::m_exterior_name : it->second);
        }
        output["triangles"] = triples(faces);
        output["tags"] = std::move(tags);
        return output;
    }
}
