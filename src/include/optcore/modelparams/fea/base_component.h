#pragma once

#include "optcore/modelparams/base_model_component.h"

#include <cstddef>
#include <vector>

#include <controller.h>

namespace morphopt
{
    class GeometryParams;
    class FEAParams;

    /// Named FEA component with default amplitudes for new load cases.
    class BaseFEAComponent : public BaseModelComponent
    {
    public:
        std::vector<double> m_values; ///< Default load parameters in task order.

        /// Resolve geometry sets and reference points after registration.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered FEA components and steps.
        virtual void validate([[maybe_unused]] const GeometryParams &p_geometry,
                              [[maybe_unused]] const FEAParams &p_fea) const
        {
        }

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
        /// @param[in] p_name Component name.
        /// @param[in] p_count Number of scalar load parameters.
        explicit BaseFEAComponent(std::string p_name, std::size_t p_count = 0)
            : BaseModelComponent(std::move(p_name)), m_values(p_count)
        {
        }
    };

    /// Component acting on a single registered reference point.
    class ReferencePointComponent : public BaseFEAComponent
    {
    public:
        std::string m_rp_name; ///< Target reference point.

        /// Check that the target is a registered reference point.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered FEA components and steps.
        void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const override;

    protected:
        /// Bind a reference point by name before the full assembly is available.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name Target reference point.
        /// @param[in] p_count Scalar amplitudes per step.
        ReferencePointComponent(std::string p_name, std::string p_rp_name, std::size_t p_count = 0)
            : BaseFEAComponent(std::move(p_name), p_count), m_rp_name(std::move(p_rp_name))
        {
        }
    };

    /// Component connecting two registered reference points.
    class ReferencePointPair : public BaseFEAComponent
    {
    public:
        std::string m_rp_name1; ///< First reference point.
        std::string m_rp_name2; ///< Second reference point.

        /// Check both reference points against the assembly definitions.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered FEA components and steps.
        void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const override;

    protected:
        /// Bind both endpoints before the full assembly is available.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name1 First reference point.
        /// @param[in] p_rp_name2 Second reference point.
        /// @param[in] p_values Default scalar amplitudes per step.
        ReferencePointPair(std::string p_name, std::string p_rp_name1, std::string p_rp_name2,
                           std::vector<double> p_values)
            : BaseFEAComponent(std::move(p_name)), m_rp_name1(std::move(p_rp_name1)), m_rp_name2(std::move(p_rp_name2))
        {
            this->m_values = std::move(p_values);
        }
    };
}
