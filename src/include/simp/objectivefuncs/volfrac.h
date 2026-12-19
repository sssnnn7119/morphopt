#pragma once

#include "simp/objectivefuncs/basefuncs.h"
#include "simp/simpmaterial.h"

namespace morphopt
{
    /// Bounds on volume-averaged density before stiffness penalization.
    class VolFrac final : public MaterialConstraint
    {
    public:
        /// Configure the allowable volume range.
        ///
        /// @param[in] p_min Minimum volume fraction.
        /// @param[in] p_max Maximum volume fraction.
        /// @param[in] p_elementname Target element block.
        /// @param[in] p_penalty Quadratic penalty scale.
        VolFrac(double p_min, double p_max, std::string p_elementname, double p_penalty);

        /// Freeze the native integration rule for this subproblem.
        ///
        /// @param[in] p_material Material sampled on the current mesh.
        /// @param[in] p_device Trial evaluation device.
        void initialize(const SIMP_BSPFieldMaterials &p_material, const at::Device &p_device) override;

        /// Evaluate violations of the volume limits.
        ///
        /// @param[in] p_cps Flattened control logits.
        /// @return Quadratic penalty on the integrated density.
        [[nodiscard]] at::Tensor evaluate(const at::Tensor &p_cps) const override;

    private:
        double m_min;                              ///< Minimum volume fraction.
        double m_max;                              ///< Maximum volume fraction.
        std::string m_elementname;                 ///< Target block.
        double m_penalty;                          ///< Penalty per squared unit of excess volume fraction.
        SIMP_BSPFieldMaterials::Samples m_samples; ///< Fixed quadrature on the updater device.
    };
}
