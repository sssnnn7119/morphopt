#include "optcore/modelparams/params.h"

namespace morphopt
{
    namespace fs = std::filesystem;

    void Params::reinitialize(const fs::path &p_log, int p_step)
    {
        for (auto &part : this->m_geometry.interfaces())
        {
            part->reinitialize(p_log / "geometry" / part->m_name, p_step);
        }
        m_materials.reinitialize(p_log / "materials", p_step);
    }

    std::unique_ptr<torchfea::FEAController> Params::create_feamodel()
    {
        auto fe = this->m_feamodel.create_fea(this->m_geometry.generate());
        this->m_materials.set_materials(*fe);
        fe->initialize();
        this->m_num_elements = 0;
        this->m_num_nodes = 0;
        for (const auto &part : this->m_geometry.interfaces())
        {
            const auto &definition = *fe->get_definition().get_parts().at(part->m_name);
            for (const auto &[name, block] : definition.get_elements())
            {
                m_num_elements += block->m_elems.size() * part->instances().size();
            }
            for (const auto &instance : part->instances())
            {
                m_num_nodes += fe->get_assembly().get_instance(instance.m_name).get_part().get_node_count();
            }
        }
        return fe;
    }

    DesignVariables Params::obtain_design_sensitivity_vars() const
    {
        DesignVariables design;
        auto collect = [&](const std::string &prefix, const auto &collection)
        {
            for (const auto &component : collection.interfaces())
            {
                auto value = component->obtain_design_sensitivity_vars();
                if (value.defined() && value.numel())
                {
                    design.insert(prefix + component->m_name, value.detach());
                }
            }
        };
        collect("geometry/", m_geometry);
        collect("feamodel/", m_feamodel);
        collect("materials/", m_materials);
        return design;
    }

    void Params::modify_assembly(const DesignVariables &p_design, torchfea::AssemblyDefinition &p_model) const
    {
        size_t applied = 0;
        auto bind = [&](const std::string &prefix, const auto &collection)
        {
            for (const auto &component : collection.interfaces())
            {
                if (const auto *value = p_design.find(prefix + component->m_name))
                {
                    component->modify_assembly(*value, p_model);
                    ++applied;
                }
            }
        };
        bind("geometry/", m_geometry);
        bind("feamodel/", m_feamodel);
        bind("materials/", m_materials);
        detail::require(applied == p_design.size(), "Unbound design variable");
    }

    void Params::save(const fs::path &p_log, int p_step) const
    {
        for (const auto &part : this->m_geometry.interfaces())
        {
            part->save(p_log / "geometry" / part->m_name, p_step);
        }
        m_materials.save(p_log / "materials", p_step);
    }
}
