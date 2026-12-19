#pragma once

#include "codesign/offset_boundary_part.h"
#include "shapeopt/update_boundary_part.h"

namespace morphopt
{
    /// Shape updater restricted to a part with cavity liners.
    class UpdaterOffsetBoundaryPart : public UpdaterBoundaryPart
    {
    public:
        /// Bind a shell-compatible updater to one registered part.
        ///
        /// @param[in] p_part Lined boundary part owned by the geometry collection.
        /// @param[in] p_iterations Iteration budget per shape solve.
        /// @param[in] p_length Maximum displacement in model units.
        /// @param[in] p_strategy Subproblem schedule.
        UpdaterOffsetBoundaryPart(const std::shared_ptr<OffsetBoundaryPart> &p_part, int p_iterations, double p_length,
                                  std::unique_ptr<UpdateStrategy> p_strategy)
            : UpdaterBoundaryPart(p_part, p_iterations, p_length, std::move(p_strategy))
        {
        }
    };
}
