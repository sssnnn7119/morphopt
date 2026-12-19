#pragma once

#include "optcore/modelparams/base_model_component.h"

#include <cstddef>
#include <vector>

#include <pybind11/pytypes.h>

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
        virtual void modify_fea(const pybind11::object &p_fe) const = 0;

        /// Build load parameters for a single step.
        ///
        /// @param[in] p_values Component amplitudes for the current step.
        /// @return TorchFEA parameters or None for a component without a load.
        virtual pybind11::object load_parameters(const std::vector<double> &) const { return pybind11::none(); }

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
