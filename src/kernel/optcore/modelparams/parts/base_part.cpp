#include "optcore/modelparams/parts/base_part.h"

#include <algorithm>
#include <utility>

namespace morphopt
{
    Part::Part(std::string p_name, std::string p_exterior, std::vector<Instance> p_instances)
        : BaseModelComponent(std::move(p_name)), m_exterior_surface(std::move(p_exterior))
    {
        for (auto &instance : p_instances)
        {
            detail::require(!instance.m_name.empty(), "Missing instance name");
            this->add_instance(std::move(instance));
        }
        if (this->m_instances.empty())
        {
            this->add_instance({this->m_name, {}, {}});
        }
    }

    void Part::add_instance(Instance p_instance)
    {
        detail::require(std::ranges::find(this->m_instances, p_instance.m_name, &Instance::m_name) ==
                            this->m_instances.end(),
                        "Duplicate instance: " + p_instance.m_name);
        this->m_instances.push_back(std::move(p_instance));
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
