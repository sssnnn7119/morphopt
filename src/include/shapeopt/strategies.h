#pragma once

#include "optcore/strategies.h"
#include "utils/json.h"

#include <filesystem>

#include <map>
#include <utility>
#include <vector>

namespace morphopt
{
    class UpdaterBoundaryPart;
    struct ShapeSamples;

    /// Integrate local penalties against the nearest control sensitivity.
    struct SensitivityShapeUpdate : FixedUpdate
    {
        /// Scale the boundary quadrature by the local physical sensitivities.
        void prepare_constraints(BaseUpdater &p_updater) const override;

        /// Freeze the local factors before constraints cache their integration weights.
        ///
        /// @param[in] p_blocks Current surfaces, controls and physical derivatives.
        /// @return Samples with weighted integration areas and quadrature.
        [[nodiscard]] virtual std::vector<ShapeSamples> weight_samples(std::vector<ShapeSamples> p_blocks) const;
    };

    /// Tolerance schedule and penalty limits for the shape subproblem.
    struct AdaptiveShapeUpdate : UpdateStrategy
    {
        /// Calibration retained while local overload surcharges reset at each outer iteration.
        struct Penalty
        {
            double m_initial_weight;                 ///< Calibrated base coefficient.
            double m_reference_design_gradient_norm; ///< Projected physical norm at activation.
            double m_violation;                      ///< Peak transition coordinate at the current design.
        };

        double m_tolerance = 0;                     ///< Current geometric relaxation.
        bool m_started = false;                     ///< Whether the initial schedule has been applied.
        double m_design_gradient_norm = 0;          ///< Last nonzero projected gradient norm.
        std::map<std::string, Penalty> m_penalties; ///< Calibrated constraints.
        int m_max_solves;                           ///< Maximum subproblem solves in one update.
        double m_initial_tolerance;                 ///< Starting constraint tolerance.
        double m_final_tolerance;                   ///< Tightest permitted tolerance.
        double m_tightening_increment;              ///< Reduction per tightening step.
        double m_violation_tolerance;               ///< Allowed excess over the current tolerance.
        double m_weight_change_limit;               ///< Bound on each penalty weight change.

        /// Configure the adaptive shape penalty schedule.
        ///
        /// @param[in] p_max_solves Maximum solves per update.
        /// @param[in] p_initial_tolerance Starting constraint relaxation.
        /// @param[in] p_final_tolerance Smallest relaxation.
        /// @param[in] p_tightening_increment Relaxation decrement.
        /// @param[in] p_violation_tolerance Allowed excess over the current tolerance.
        /// @param[in] p_weight_change_limit Maximum weight ratio per change.
        AdaptiveShapeUpdate(int p_max_solves, double p_initial_tolerance, double p_final_tolerance,
                            double p_tightening_increment, double p_violation_tolerance, double p_weight_change_limit);

        /// Schedule repair, ordinary solves and local penalty retries.
        ///
        /// @param[in,out] p_updater Initialized boundary updater.
        /// @param[in] p_origin Zero increment at the start of this update.
        /// @return Accepted design increment.
        at::Tensor solve_update(BaseUpdater &p_updater, const at::Tensor &p_origin) override;

        /// Describe the initial violations for the current update.
        ///
        /// @return Tolerance and penalty peaks for history.
        [[nodiscard]] Json history_data() const override;

        /// Restore calibration from a committed checkpoint.
        ///
        /// @param[in] p_folder Strategy archive directory.
        /// @param[in] p_step Last committed iteration.
        void load(const std::filesystem::path &p_folder, int p_step) override;

        /// Save the persistent policy state.
        ///
        /// @param[in] p_folder Strategy archive directory.
        /// @param[in] p_step Completed iteration.
        void save(const std::filesystem::path &p_folder, int p_step) const override;

    protected:
        std::vector<std::pair<std::string, double>> m_peaks; ///< Initial violations in registration order.

        /// Calibrate new constraints against the projected physical derivative.
        ///
        /// @param[in,out] p_updater Subproblem used to evaluate calibration probes.
        /// @param[in] p_physical Design gradient in control coordinates.
        virtual void calibrate_constraints(UpdaterBoundaryPart &p_updater, const at::Tensor &p_physical);
    };
}
