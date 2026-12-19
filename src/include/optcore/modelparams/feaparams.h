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
        std::vector<std::string> m_steps; ///< Load cases in registration order.
        std::map<std::string, std::map<std::string, std::vector<double>>>
            m_fea_steps_params; ///< Step, component, amplitudes.

        /// Resolve FEA targets before defining load cases.
        ///
        /// @param[in] p_loads Component declarations.
        /// @param[in] p_steps Named load cases.
        /// @param[in] p_geometry Geometry containing the assembly instances.
        FEAParams(const Json &p_loads, const Json &p_steps, const GeometryParams &p_geometry);

        /// Register a load case using component defaults for omitted values.
        ///
        /// @param[in] p_name Unique step name.
        /// @param[in] p_values Load amplitudes keyed by component name.
        void add_step(const std::string &p_name, const Json &p_values);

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
