#include "optcore/modelparams/parts/fixed_part.h"

namespace morphopt
{
    FixedPart::FixedPart(std::string p_name, std::string p_exterior, std::vector<Instance> p_instances,
                         torchfea::api::PartDefinition p_mesh)
        : Part(std::move(p_name), std::move(p_exterior), std::move(p_instances))
    {
        set_mesh(std::move(p_mesh));
    }

    void FixedPart::set_mesh(torchfea::api::PartDefinition p_mesh)
    {
        this->m_source.set_part(this->m_name, p_mesh);
        for (std::size_t i = 0; i < p_mesh.get_node_set_count(); ++i)
        {
            this->m_node_sets.insert(p_mesh.get_node_set_name(i));
        }
        for (std::size_t i = 0; i < p_mesh.get_surface_count(); ++i)
        {
            this->m_surface_sets.insert(p_mesh.get_surface_name(i));
        }
        // TorchFEA generates this surface when it resolves element interpolation order.
        this->m_surface_sets.insert(Part::m_exterior_name);
    }
}
