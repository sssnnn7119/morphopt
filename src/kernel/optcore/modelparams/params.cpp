#include "optcore/modelparams/params.h"

#include "utils/validation.h"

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
            visit("geometry/", *p_params.m_geometry);
            visit("feamodel/", *p_params.m_feamodel);
            visit("materials/", *p_params.m_materials);
        }
    }

    Params::Params(std::unique_ptr<GeometryParams> p_geometry, std::unique_ptr<FEAParams> p_feamodel,
                   std::unique_ptr<MaterialsParams> p_materials)
        : m_geometry(std::move(p_geometry)), m_feamodel(std::move(p_feamodel)), m_materials(std::move(p_materials))
    {
        detail::require(m_geometry && m_feamodel && m_materials, "Incomplete model parameters");
    }

    void Params::initialize()
    {
        m_geometry->define_interface();
        m_feamodel->define_interface();
        m_feamodel->define_steps();
        m_materials->define_interface();
    }

    void Params::reinitialize(const fs::path &p_log, int p_step)
    {
        for (auto &part : this->m_geometry->interfaces())
        {
            part->reinitialize(p_log / "geometry" / part->m_name, p_step);
        }
        this->m_materials->reinitialize(p_log / "materials", p_step);
    }

    torchfea::api::FEAController Params::create_feamodel()
    {
        auto model = this->m_feamodel->add_to_assembly(this->m_geometry->generate());
        const auto assembly = this->m_materials->set_materials(std::move(model));
        torchfea::api::FEAController fe(assembly);
        fe.initialize();
        const auto solved = fe.get_assembly();
        this->m_num_elements = 0;
        this->m_num_nodes = 0;
        for (const auto &component : this->m_geometry->interfaces())
        {
            const auto definition = assembly.get_part(component->m_name);
            const auto part = solved.get_part(component->m_name);
            const auto count = component->instances().size();
            this->m_num_nodes += part.get_node_count() * count;
            for (std::size_t i = 0; i < definition.get_element_count(); ++i)
            {
                const auto block = part.get_element(definition.get_element_name(i));
                this->m_num_elements += block.get_num_elements() * count;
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

    torchfea::api::AssemblyDefinition Params::modify_assembly(const DesignVariables &p_design,
                                                              torchfea::api::AssemblyDefinition p_model) const
    {
        std::size_t applied = 0;
        for_each_design_component(*this,
                                  [&](const std::string &key, const DesignMapping &mapping)
                                  {
                                      if (const auto *value = p_design.find(key))
                                      {
                                          p_model = mapping.modify_assembly(*value, std::move(p_model));
                                          ++applied;
                                      }
                                  });
        detail::require(applied == p_design.size(), "Unbound design variable");
        return p_model;
    }

    void Params::save(const fs::path &p_log, int p_step) const
    {
        for (const auto &part : this->m_geometry->interfaces())
        {
            part->save(p_log / "geometry" / part->m_name, p_step);
        }
        this->m_materials->save(p_log / "materials", p_step);
    }
}
