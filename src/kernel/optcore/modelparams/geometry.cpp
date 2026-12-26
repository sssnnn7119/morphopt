#include "optcore/modelparams/geometry.h"

#include "utils/validation.h"

namespace morphopt
{
    void GeometryParams::add_part(std::shared_ptr<Part> p_part)
    {
        detail::require(p_part != nullptr, "Missing part");
        p_part->initialize();
        detail::require(p_part->m_surface_sets.contains(p_part->m_exterior_surface), "Unknown exterior_surface");
        for (const auto &instance : p_part->instances())
        {
            detail::require(!m_instance_parts.contains(instance.m_name), "Duplicate instance: " + instance.m_name);
        }
        const auto &name = add_interface(std::move(p_part));
        for (const auto &instance : interface(name).instances())
        {
            m_instance_parts.emplace(instance.m_name, name);
        }
    }

    const Part &GeometryParams::part_for_instance(const std::string &p_instance) const
    {
        const auto it = this->m_instance_parts.find(p_instance);
        detail::require(it != this->m_instance_parts.end(), "Unknown instance: " + p_instance);
        return this->interface(it->second);
    }

    torchfea::api::AssemblyDefinition GeometryParams::generate()
    {
        torchfea::api::AssemblyDefinition assembly;
        for (const auto &part : this->interfaces())
        {
            assembly.set_part(part->m_name, part->build_part());
            for (const auto &instance : part->instances())
            {
                const torchfea::api::Tensor translation(instance.m_translation, {3});
                const torchfea::api::Tensor rotation(instance.m_rotation, {3});
                assembly.set_instance(instance.m_name,
                                      torchfea::api::InstanceDefinition(part->m_name, &translation, &rotation));
            }
        }
        return assembly;
    }
}
