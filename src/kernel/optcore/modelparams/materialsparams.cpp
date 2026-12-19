#include "optcore/modelparams/materialsparams.h"

#include "optcore/modelparams/geometry.h"

#include <set>

namespace morphopt
{
    void MaterialsParams::validate(const GeometryParams &p_geometry) const
    {
        using namespace detail;
        std::set<std::string> assigned;
        for (const auto &material : interfaces())
        {
            const auto &part = material->m_part_name;
            require(p_geometry.has_interface(part) && assigned.insert(part).second,
                    "Invalid material assignment: " + part);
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
