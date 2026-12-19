#pragma once

#include "optcore/modelparams/baseparam.h"
#include "optcore/modelparams/fea/base_component.h"

#include <assembly/work_condition.h>

namespace morphopt
{
    class GeometryParams;

    /// FEA components and independent load cases.
    class FEAParams : public BaseParams<BaseFEAComponent>
    {
    public:
        std::vector<std::string> m_steps;                                 ///< Load cases in registration order.
        std::map<std::string, torchfea::WorkCondition> m_work_conditions; ///< Native inputs by case name.

        /// Register a component before defining the load cases.
        ///
        /// @param[in] p_component Owned FEA definition.
        void add_component(std::unique_ptr<BaseFEAComponent> p_component);

        /// Resolve geometry targets and coupling references after all components are registered.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        void validate(const GeometryParams &p_geometry) const;

        /// Register a native work condition and supply defaults for omitted loads.
        ///
        /// @param[in] p_step Named TorchFEA load parameters in solver order.
        void add_step(torchfea::WorkCondition p_step);

        /// Attach the registered definitions to the current mesh.
        ///
        /// @param[in,out] p_assembly Geometry and instances of the current design.
        void add_to_assembly(torchfea::AssemblyDefinition &p_assembly) const;
    };
}
