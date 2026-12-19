#include "optcore/modelparams/parts/base_part.h"

#include <algorithm>
#include <utility>

#include <pybind11/stl.h>

namespace morphopt
{
    Part::Part(const Json &p_part, const std::string &p_geometry_kind)
        : BaseModelComponent(p_part), m_exterior_surface(p_part.at("params").value("exterior_surface", ""))
    {
        using namespace detail;
        for (const auto &child : p_part.at("children"))
        {
            const auto kind = text(child, "kind");
            if (kind == "instance")
            {
                const auto &params = child.at("params");
                this->add_instance({text(child, "name"), xyz(params, "translation"), xyz(params, "rotation")});
            }
            else
            {
                require(kind == p_geometry_kind, "Unknown part child: " + kind);
            }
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

    void Part::add_to_assembly(const pybind11::object &p_assembly, const std::filesystem::path &p_cache)
    {
        const auto torchfea = pybind11::module_::import("torchfea");
        p_assembly.attr("add_part")(this->build_part(p_cache / this->m_name), this->m_name);
        for (const auto &instance : this->instances())
        {
            auto pose = torchfea.attr("InstanceParameters")(instance.m_translation, instance.m_rotation);
            p_assembly.attr("add_instance")(torchfea.attr("InstanceDefinition")(this->m_name, pose), instance.m_name);
        }
    }
}
