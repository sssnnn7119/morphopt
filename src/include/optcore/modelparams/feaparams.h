#pragma once

#include "optcore/modelparams/baseparam.h"
#include "optcore/modelparams/fea/base_component.h"

#include <torchfea.hpp>

namespace morphopt
{
    class GeometryParams;

    /// Read the native amplitudes in Jacobian column order, omitting inferred rest lengths.
    ///
    /// @param[in] p_parameters Native load parameters from a work condition.
    /// @return One-dimensional tensor of the supplied amplitudes.
    [[nodiscard]] at::Tensor load_parameter_values(const torchfea::api::LoadParameters &p_parameters);

    /// FEA components and independent load cases.
    class FEAParams : public BaseParams<BaseFEAComponent>
    {
    public:
        /// Register work conditions after all load names are available.
        virtual void define_steps() {}

        std::vector<std::string> m_steps;                                      ///< Load cases in registration order.
        std::map<std::string, torchfea::api::WorkCondition> m_work_conditions; ///< Native inputs by case name.

        /// Register a component before defining the load cases.
        ///
        /// @param[in] p_component Owned FEA definition.
        virtual void add_component(std::unique_ptr<BaseFEAComponent> p_component);

        /// Resolve geometry targets and coupling references after all components are registered.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        virtual void validate(const GeometryParams &p_geometry) const;

        /// Register a native work condition and supply defaults for omitted loads.
        ///
        /// @param[in] p_step Named TorchFEA load parameters in solver order.
        virtual void add_step(torchfea::api::WorkCondition p_step);

        /// Attach the registered definitions to the current mesh.
        ///
        /// @param[in] p_assembly Geometry and instances of the current design.
        /// @return Assembly with the registered FEA definitions.
        [[nodiscard]] virtual torchfea::api::AssemblyDefinition add_to_assembly(
            torchfea::api::AssemblyDefinition p_assembly) const;
    };
}
