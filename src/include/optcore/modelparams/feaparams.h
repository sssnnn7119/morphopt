#pragma once

#include "optcore/modelparams/baseparam.h"
#include "optcore/modelparams/fea/base_component.h"

namespace morphopt
{
    class GeometryParams;

    /// FEA components and independent load cases.
    class FEAParams : public BaseParams<BaseFEAComponent>
    {
    public:
        using StepValues = std::map<std::string, std::vector<double>>;
        std::vector<std::string> m_steps;                     ///< Load cases in registration order.
        std::map<std::string, StepValues> m_fea_steps_params; ///< Step, component, amplitudes.

        /// Register a component before defining the load cases.
        ///
        /// @param[in] p_component Owned FEA definition.
        void add_component(std::unique_ptr<BaseFEAComponent> p_component);

        /// Resolve geometry targets and coupling references after all components are registered.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        void validate(const GeometryParams &p_geometry) const;

        /// Register a load case using component defaults for omitted values.
        ///
        /// @param[in] p_name Unique step name.
        /// @param[in] p_values Load amplitudes keyed by component name.
        void add_step(const std::string &p_name, const StepValues &p_values);

        /// Register definitions on a static TorchFEA controller.
        ///
        /// @param[in] p_assembly Geometry and instances for the current design.
        /// @return Controller ready for material assignment.
        std::unique_ptr<torchfea::FEAController> create_fea(torchfea::AssemblyDefinition p_assembly) const;

        /// Resolve load parameters for one named step.
        ///
        /// @param[in] p_step Registered load case.
        /// @return TorchFEA work condition for this case.
        torchfea::WorkCondition work_condition(const std::string &p_step) const;
    };
}
