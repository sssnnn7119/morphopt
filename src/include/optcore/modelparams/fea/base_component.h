#pragma once

#include "optcore/modelparams/base_model_component.h"

#include <cstddef>
#include <vector>

#include <controller.h>

namespace morphopt
{
    /// Named FEA component with default amplitudes for new load cases.
    class BaseFEAComponent : public BaseModelComponent
    {
    public:
        std::vector<double> m_values; ///< Default load parameters in TorchFEA order.

        /// Register this component on an editable TorchFEA controller.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        virtual void modify_fea(torchfea::FEAController &p_fe) const = 0;

        /// Build load parameters for a single step.
        ///
        /// @param[in] p_values Component amplitudes for the current step.
        /// @return TorchFEA parameters or nullptr for a component without a load.
        virtual std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            [[maybe_unused]] const std::vector<double> &p_values) const
        {
            return {};
        }

    protected:
        /// Initialize one zero amplitude per independent load parameter.
        ///
        /// @param[in] p_node FEA component definition.
        /// @param[in] p_count Number of scalar load parameters.
        explicit BaseFEAComponent(const Json &p_node, std::size_t p_count = 0)
            : BaseModelComponent(p_node), m_values(p_count)
        {
        }
    };
}
