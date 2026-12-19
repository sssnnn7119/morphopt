#include "optcore/modelparams/parts/base_part.h"

#include <set>
#include <string_view>
#include <utility>

namespace morphopt
{
    Part::Part(std::string p_name, std::string p_exterior, std::vector<Instance> p_instances)
        : BaseModelComponent(std::move(p_name)), m_exterior_surface(std::move(p_exterior)),
          m_instances(std::move(p_instances))
    {
        if (this->m_instances.empty())
        {
            this->m_instances.push_back({this->m_name, {}, {}});
            return;
        }
        std::set<std::string_view> names;
        for (const auto &instance : this->m_instances)
        {
            detail::require(!instance.m_name.empty(), "Missing instance name");
            detail::require(names.insert(instance.m_name).second, "Duplicate instance: " + instance.m_name);
        }
    }

    void Part::add_to_assembly(torchfea::AssemblyDefinition &p_assembly)
    {
        p_assembly.add_part(this->build_part(), this->m_name);
        for (const auto &instance : this->instances())
        {
            torchfea::InstanceParameters pose(at::tensor(instance.m_translation, at::kDouble),
                                              at::tensor(instance.m_rotation, at::kDouble));
            p_assembly.add_instance(torchfea::InstanceDefinition(this->m_name, std::move(pose)), instance.m_name);
        }
    }
}
