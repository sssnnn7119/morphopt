#include "optcore/modelparams/geometry.h"

#include "shapeopt/boundary_part.h"

namespace morphopt
{
    GeometryParams::GeometryParams(const Json &p_geometry)
    {
        using namespace detail;
        for (const auto &node : p_geometry.at("children"))
        {
            require(text(node, "kind") == "part", "Expected part");
            const auto type = text(node.at("params"), "type");
            require(type == "BoundaryPart", "Unsupported part: " + type);
            const auto &name = this->add_interface(std::make_unique<BoundaryPart>(node));
            for (const auto &instance : this->interface(name).instances())
            {
                require(this->m_instance_parts.emplace(instance.m_name, name).second,
                        "Duplicate instance: " + instance.m_name);
            }
        }
        require(!this->interfaces().empty(), "Missing geometry parts");
    }

    const Part &GeometryParams::part_for_instance(const std::string &p_instance) const
    {
        const auto it = this->m_instance_parts.find(p_instance);
        detail::require(it != this->m_instance_parts.end(), "Unknown instance: " + p_instance);
        return this->interface(it->second);
    }

    pybind11::object GeometryParams::generate(const std::filesystem::path &p_cache)
    {
        auto assembly = pybind11::module_::import("torchfea").attr("AssemblyDefinition")();
        for (auto &part : this->interfaces())
        {
            part->add_to_assembly(assembly, p_cache);
        }
        return assembly;
    }
}
