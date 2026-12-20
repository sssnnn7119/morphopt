#include "optcore/modelparams/materialsparams.h"

#include "optcore/modelparams/geometry.h"
#include "utils/validation.h"

#include <map>
#include <set>

namespace morphopt
{
    void MaterialsParams::reinitialize(const std::filesystem::path &p_folder, int p_step)
    {
        for (const auto &material : this->interfaces())
        {
            material->reinitialize(p_folder / material->m_name, p_step);
        }
    }

    void MaterialsParams::save(const std::filesystem::path &p_folder, int p_step) const
    {
        for (const auto &material : this->interfaces())
        {
            material->save(p_folder / material->m_name, p_step);
        }
    }

    void MaterialsParams::validate(const GeometryParams &p_geometry) const
    {
        using namespace detail;
        std::map<std::string, std::set<std::string>> assigned;
        for (const auto &material : interfaces())
        {
            const auto &part = material->m_part_name;
            auto &blocks = assigned[part];
            const auto &block = material->m_elementname;
            require(p_geometry.has_interface(part) && (blocks.empty() || (!block.empty() && !blocks.contains(""))) &&
                        blocks.insert(block).second,
                    "Invalid material assignment: " + part);
        }
        require(assigned.size() == p_geometry.interfaces().size(), "Missing material assignment");
    }

    torchfea::api::AssemblyDefinition MaterialsParams::set_materials(torchfea::api::AssemblyDefinition p_model) const
    {
        for (const auto &material : this->interfaces())
        {
            p_model = material->set_materials(std::move(p_model));
        }
        return p_model;
    }
}
