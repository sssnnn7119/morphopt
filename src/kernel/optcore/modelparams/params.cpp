#include "optcore/modelparams/params.h"

namespace morphopt
{
    namespace fs = std::filesystem;

    namespace
    {
        /// Visit design mappings in the same order for collection and assembly.
        ///
        /// @param[in] p_params Registered model components.
        /// @param[in] p_visit Callback receiving the design key and its mapping.
        void for_each_design_component(const Params &p_params, const auto &p_visit)
        {
            const auto visit = [&](const std::string &prefix, const auto &collection)
            {
                for (const auto &component : collection.interfaces())
                {
                    if (const auto *mapping = dynamic_cast<const DesignMapping *>(component.get()))
                    {
                        p_visit(prefix + component->m_name, *mapping);
                    }
                }
            };
            visit("geometry/", p_params.m_geometry);
            visit("feamodel/", p_params.m_feamodel);
            visit("materials/", p_params.m_materials);
        }
    }

    void Params::reinitialize(const fs::path &p_log, int p_step)
    {
        for (auto &part : this->m_geometry.interfaces())
        {
            part->reinitialize(p_log / "geometry" / part->m_name, p_step);
        }
        this->m_materials.reinitialize(p_log / "materials", p_step);
    }

    std::unique_ptr<torchfea::FEAController> Params::create_feamodel()
    {
        auto assembly = this->m_geometry.generate();
        this->m_feamodel.add_to_assembly(assembly);
        this->m_materials.set_materials(assembly);
        auto fe = std::make_unique<torchfea::FEAController>(std::move(assembly));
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
        for_each_design_component(*this,
                                  [&](const std::string &key, const DesignMapping &mapping)
                                  {
                                      auto value = mapping.obtain_design_sensitivity_vars();
                                      if (value.defined() && value.numel())
                                      {
                                          design.insert(key, value.detach());
                                      }
                                  });
        return design;
    }

    void Params::modify_assembly(const DesignVariables &p_design, torchfea::AssemblyDefinition &p_model) const
    {
        std::size_t applied = 0;
        for_each_design_component(*this,
                                  [&](const std::string &key, const DesignMapping &mapping)
                                  {
                                      if (const auto *value = p_design.find(key))
                                      {
                                          mapping.modify_assembly(*value, p_model);
                                          ++applied;
                                      }
                                  });
        detail::require(applied == p_design.size(), "Unbound design variable");
    }

    void Params::save(const fs::path &p_log, int p_step) const
    {
        for (const auto &part : this->m_geometry.interfaces())
        {
            part->save(p_log / "geometry" / part->m_name, p_step);
        }
        this->m_materials.save(p_log / "materials", p_step);
    }
}
