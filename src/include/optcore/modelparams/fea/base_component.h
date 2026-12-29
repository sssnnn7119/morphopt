#pragma once

#include "optcore/modelparams/baseparam.h"

#include <torchfea.hpp>

#include <concepts>
#include <optional>
#include <span>

namespace morphopt
{
    class GeometryParams;
    class FEAParams;

    /// Named interface between a MorphOpt task and a TorchFEA assembly.
    class BaseFEAComponent : public BaseModelComponent
    {
    public:
        const std::size_t m_parameter_count; ///< Number of adjustable columns in a task file.
        std::optional<torchfea::api::LoadParameters> m_default_parameters; ///< Native inputs for omitted loads.

        /// Resolve geometry and reference point targets after registration.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered components and load cases.
        virtual void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const;

        /// Attach the component to the assembly for the current mesh.
        ///
        /// @param[in] p_assembly Definition receiving the registered component.
        /// @return Assembly with the registered FEA definitions.
        [[nodiscard]] virtual torchfea::api::AssemblyDefinition add_to_assembly(
            torchfea::api::AssemblyDefinition p_assembly) const = 0;

        /// Pack adjustable task amplitudes in native Jacobian order.
        ///
        /// @param[in] p_values One amplitude for each adjustable column.
        /// @return Native load inputs for the current case.
        [[nodiscard]] virtual torchfea::api::LoadParameters load_parameters(std::span<const double> p_values) const;

    protected:
        using LoadBuilder = torchfea::api::LoadParameters (*)(std::span<const double>);

        /// Record a component's endpoints and task parameter layout.
        ///
        /// @param[in] p_name Unique component name.
        /// @param[in] p_points Reference points required by the definition.
        /// @param[in] p_defaults Default amplitudes for adjustable loads.
        /// @param[in] p_builder Native parameter factory for adjustable loads.
        BaseFEAComponent(std::string p_name, std::vector<std::string> p_points, const std::vector<double> &p_defaults,
                         LoadBuilder p_builder);

    private:
        std::vector<std::string> m_points; ///< Endpoints resolved after all components are registered.
        LoadBuilder m_builder;             ///< Absent for components without adjustable amplitudes.
    };

    /// Share one immutable TorchFEA definition across successive meshes.
    ///
    /// @tparam Definition Reference point, boundary, constraint or load definition.
    template <typename Definition> class FEAComponent : public BaseFEAComponent
    {
    public:
        const Definition m_definition; ///< Native target and topology.

        /// Attach the same definition to the appropriate assembly collection.
        ///
        /// @param[in] p_assembly Definition of the current design.
        /// @return Assembly with the registered FEA definitions.
        [[nodiscard]] torchfea::api::AssemblyDefinition add_to_assembly(
            torchfea::api::AssemblyDefinition p_assembly) const override
        {
            if constexpr (std::same_as<Definition, torchfea::api::LoadDefinition>)
            {
                p_assembly.set_load(this->m_name, this->m_definition);
            }
            else if constexpr (std::same_as<Definition, torchfea::api::BoundaryDefinition>)
            {
                p_assembly.set_boundary(this->m_name, this->m_definition);
            }
            else if constexpr (std::same_as<Definition, torchfea::api::ConstraintDefinition>)
            {
                p_assembly.set_constraint(this->m_name, this->m_definition);
            }
            else
            {
                p_assembly.set_reference_point(this->m_name, this->m_definition);
            }
            return p_assembly;
        }

    protected:
        /// Retain the native definition and its task parameter layout.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_definition Native definition owned by the component.
        /// @param[in] p_points Required reference point names.
        /// @param[in] p_defaults Adjustable task amplitudes, empty for fixed components.
        /// @param[in] p_builder Native parameter factory for adjustable loads.
        FEAComponent(std::string p_name, Definition p_definition, std::vector<std::string> p_points = {},
                     const std::vector<double> &p_defaults = {}, LoadBuilder p_builder = nullptr)
            : BaseFEAComponent(std::move(p_name), std::move(p_points), p_defaults, p_builder),
              m_definition(std::move(p_definition))
        {
        }
    };
}
