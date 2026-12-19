#include "optcore/modelparams/materialsparams.h"

#include "optcore/modelparams/geometry.h"
#include "optcore/modelparams/materials/homogeneous_material.h"

#include <set>

namespace morphopt
{
    MaterialsParams::MaterialsParams(const Json &p_materials, const GeometryParams &p_geometry)
    {
        using namespace detail;
        std::set<std::string> assigned;
        for (const auto &node : p_materials.at("children"))
        {
            require(text(node, "kind") == "material", "Expected material");
            const auto type = text(node.at("params"), "type");
            require(type == "HomogeneousMaterial", "Unsupported material: " + type);
            auto material = std::make_unique<HomogeneousMaterial>(node);
            const auto &part = material->m_part_name;
            require(p_geometry.has_interface(part) && assigned.insert(part).second,
                    "Invalid material assignment: " + part);
            this->add_interface(std::move(material));
        }
        require(assigned.size() == p_geometry.interfaces().size(), "Missing material assignment");
    }

    void MaterialsParams::set_materials(torchfea::FEAController &p_fe) const
    {
        for (const auto &material : this->interfaces())
        {
            material->set_materials(p_fe);
        }
    }
}
