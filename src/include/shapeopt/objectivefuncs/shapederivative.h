#pragma once

#include "optcore/quadratichistory.h"
#include "shapeopt/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// First-order approximation based on the current shape sensitivity.
    struct ShapeDerivative : BaseObjective
    {
        /// Register a first-order shape approximation.
        ShapeDerivative() { m_name = "ShapeDerivative"; }

        /// Contract the control displacement with the projected physical sensitivity.
        ///
        /// @param[in] p_values Trial controls and reference geometry.
        /// @return First-order physical change.
        at::Tensor operator()(const GeometryValues &p_values) const override;
    };

    /// Limited-memory signed SR1 model on the active controls.
    struct QuadraticShapeDerivative final : ShapeDerivative
    {
        QuadraticHistory m_history; ///< Secants across consecutive designs with identical layouts.

        /// Construct a quadratic approximation.
        ///
        /// @param[in] p_memory_size Maximum number of retained secants.
        explicit QuadraticShapeDerivative(int p_memory_size = 10) : m_history(p_memory_size)
        {
            m_name = "QuadraticShapeDerivative";
        }

        /// Observe the layout, coordinates and physical gradient of the current design.
        ///
        /// @param[in] p_blocks Frozen sampling blocks.
        void initialize(const std::vector<ShapeSamples> &p_blocks) override;

        /// Evaluate the retained approximation at the projected controls.
        ///
        /// @param[in] p_values Trial surface fields.
        /// @return Estimated physical change.
        at::Tensor operator()(const GeometryValues &p_values) const override;

        /// Persist observed control differences.
        ///
        /// @param[in] p_folder Objective directory.
        /// @param[in] p_step Completed outer step.
        void save(const std::filesystem::path &p_folder, int p_step) const override
        {
            m_history.save(p_folder, p_step);
        }

        /// Restore control differences on resume.
        ///
        /// @param[in] p_folder Objective directory.
        /// @param[in] p_step Completed outer step.
        void load(const std::filesystem::path &p_folder, int p_step) override { m_history.load(p_folder, p_step); }
    };
}
