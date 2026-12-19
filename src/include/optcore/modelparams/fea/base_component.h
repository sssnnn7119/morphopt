#pragma once

#include "optcore/modelparams/baseparam.h"

#include <assembly/assembly.h>

#include <concepts>

namespace morphopt
{
    class GeometryParams;
    class FEAParams;

    /// Named interface between a MorphOpt task and a TorchFEA assembly.
    class BaseFEAComponent : public BaseModelComponent
    {
    public:
        const std::size_t m_parameter_count; ///< Number of adjustable columns in a task file.
        std::shared_ptr<const torchfea::LoadParameters> m_default_parameters; ///< Native inputs for omitted loads.

        /// Resolve geometry and reference point targets after registration.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered components and load cases.
        virtual void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const = 0;

        /// Attach the component to the assembly for the current mesh.
        ///
        /// @param[in,out] p_assembly Definition receiving the registered component.
        virtual void add_to_assembly(torchfea::AssemblyDefinition &p_assembly) const = 0;

        /// Pack a flat array of amplitudes using the definition's native parameter type.
        ///
        /// @param[in] p_values Amplitudes in solver order.
        /// @return Native inputs, or nullptr for components without loads.
        virtual std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const = 0;

    protected:
        /// Record the component name and task parameter layout.
        ///
        /// @param[in] p_name Unique component name.
        /// @param[in] p_count Number of adjustable load amplitudes.
        BaseFEAComponent(std::string p_name, std::size_t p_count)
            : BaseModelComponent(std::move(p_name)), m_parameter_count(p_count)
        {
        }

        /// Check an endpoint against the complete component collection.
        ///
        /// @param[in] p_fea Registered components.
        /// @param[in] p_name Name of the required reference point.
        void require_reference_point(const FEAParams &p_fea, const std::string &p_name) const;
    };

    /// Share one immutable TorchFEA definition across successive meshes.
    ///
    /// @tparam Definition Concrete reference point, boundary, constraint or load definition.
    template <typename Definition> class FEAComponent : public BaseFEAComponent
    {
    public:
        const std::shared_ptr<const Definition> m_definition; ///< Native target and topology.

        /// Attach the same definition to the appropriate assembly collection.
        ///
        /// @param[in,out] p_assembly Definition of the current design.
        void add_to_assembly(torchfea::AssemblyDefinition &p_assembly) const final
        {
            if constexpr (std::derived_from<Definition, torchfea::LoadDefinition>)
            {
                p_assembly.set_load(this->m_definition, this->m_name);
            }
            else if constexpr (std::derived_from<Definition, torchfea::BoundaryDefinition>)
            {
                p_assembly.set_boundary(this->m_definition, this->m_name);
            }
            else if constexpr (std::derived_from<Definition, torchfea::ConstraintDefinition>)
            {
                p_assembly.set_constraint(this->m_definition, this->m_name);
            }
            else
            {
                p_assembly.set_reference_point(this->m_definition, this->m_name);
            }
        }

        /// Resolve the endpoints of reference point loads and constraints.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered components.
        void validate([[maybe_unused]] const GeometryParams &p_geometry, const FEAParams &p_fea) const override
        {
            if constexpr (requires { this->m_definition->m_rp_name; })
            {
                this->require_reference_point(p_fea, this->m_definition->m_rp_name);
            }
            else if constexpr (requires {
                                   this->m_definition->m_rp_name1;
                                   this->m_definition->m_rp_name2;
                               })
            {
                this->require_reference_point(p_fea, this->m_definition->m_rp_name1);
                this->require_reference_point(p_fea, this->m_definition->m_rp_name2);
            }
        }

        /// Use the parameter type declared by the load definition.
        ///
        /// @param[in] p_values Amplitudes in native Jacobian column order.
        /// @return Native inputs for a load, or nullptr for a structural component.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(const std::vector<double> &p_values) const final
        {
            if constexpr (std::derived_from<Definition, torchfea::LoadDefinition>)
            {
                auto parameters = std::make_shared<typename Definition::Parameters>();
                parameters->m_values = at::tensor(p_values, at::kDouble);
                return parameters;
            }
            return {};
        }

    protected:
        /// Construct the native definition once, before any mesh is generated.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_defaults Adjustable task amplitudes, empty for fixed components.
        /// @param[in] p_args Constructor arguments for the native definition.
        template <typename... Args>
        FEAComponent(std::string p_name, std::vector<double> p_defaults, Args &&...p_args)
            : BaseFEAComponent(std::move(p_name), p_defaults.size()),
              m_definition(std::make_shared<Definition>(std::forward<Args>(p_args)...))
        {
            if (!p_defaults.empty())
            {
                this->m_default_parameters = this->load_parameters(p_defaults);
            }
        }
    };
}
