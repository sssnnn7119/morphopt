#include "optcore/modelparams/parts/base_part.h"

#include "utils/validation.h"

#include <set>
#include <string_view>
#include <utility>

namespace morphopt
{
    Part::Part(std::string p_name, std::string p_exterior, std::vector<Instance> p_instances)
        : BaseModelComponent(std::move(p_name)), m_exterior_surface(std::move(p_exterior))
    {
        set_instances(std::move(p_instances));
    }

    void Part::set_instances(std::vector<Instance> p_instances)
    {
        m_instances = std::move(p_instances);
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
}
