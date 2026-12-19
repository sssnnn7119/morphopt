#include "optcore/modelparams/parts/fixed_part.h"

namespace morphopt
{
    FixedPart::FixedPart(std::string p_name, std::string p_exterior, std::vector<Instance> p_instances,
                         torchfea::PartDefinition p_mesh)
        : Part(std::move(p_name), std::move(p_exterior), std::move(p_instances)), m_mesh(std::move(p_mesh))
    {
        for (const auto &[name, rows] : this->m_mesh.get_node_sets())
        {
            this->m_node_sets.insert(name);
        }
        for (const auto &[name, surface] : this->m_mesh.get_surfaces())
        {
            this->m_surface_sets.insert(name);
        }
        // TorchFEA generates this surface when it resolves element interpolation order.
        this->m_surface_sets.insert(torchfea::Part::m_exterior_name);
    }
}
