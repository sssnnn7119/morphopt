#include "shapeopt/objectivefuncs/shapederivative.h"
#include "shapeopt/objectivefuncs/volumemaximization.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/update_boundary_part.h"
#include "shapeopt/strategies.h"

#include <ATen/ops/ones.h>
#include <iostream>

namespace
{
    /// A quadratic whose first normalized step reaches its exact minimum.
    struct QuadraticUpdater final : morphopt::UpdaterBoundaryPart
    {
        using UpdaterBoundaryPart::UpdaterBoundaryPart;

        /// Evaluate the unpenalized quadratic.
        ///
        /// @param[in] p_x Trial increment.
        /// @return Scalar squared norm as the sole objective.
        std::vector<at::Tensor> closure(const at::Tensor &p_x, bool, bool) override { return {p_x.square().sum()}; }
    };
}

/// Verify line search acceptance, rejection and updater lifetime.
///
/// @return Zero if the last accepted point and target ownership are preserved.
int main()
{
    using namespace morphopt;
    // A detached updater must neither extend the model's lifetime nor dereference an expired target.
    std::weak_ptr<morphopt::Part> observed;
    std::unique_ptr<morphopt::BaseUpdater> detached;
    {
        GeometryParams geometry;
        auto part = std::make_shared<BoundaryPart>("actuator", "surface_0_All", 1., 1);
        part->add_surface(CPGEOSurface::initialize_cylinder("surface_0", true, 4., 10., 1., {}, -1., true));
        geometry.add_part(std::move(part));
        const auto &owner = geometry.interface_ptr("actuator");
        observed = owner;
        QuadraticUpdater quadratic(std::static_pointer_cast<BoundaryPart>(owner), 20, 1.,
                                   std::make_unique<FixedUpdate>());
        const auto origin = at::ones({1}, at::kDouble);
        const auto minimum = quadratic.solve_subproblem(origin);
        // One accepted step followed by eleven rejections of the stationary trial.
        if (minimum.item<double>() != 0 || origin.item<double>() != 1 ||
            quadratic.history_data().at("iterations") != 12 || !quadratic.solve_subproblem(minimum).is_same(minimum))
        {
            throw std::runtime_error("Rejected trials changed the accepted point or stopping rule");
        }

        detached =
            std::make_unique<UpdaterBoundaryPart>(std::static_pointer_cast<BoundaryPart>(owner), 2, .1,
                                                  std::make_unique<AdaptiveShapeUpdate>(2, .05, .01, .01, .02, 5.));

        auto &update = static_cast<UpdaterBoundaryPart &>(*detached);
        for (int i = 0; i < 2; ++i)
        {
            update.add_objective(std::make_unique<ShapeDerivative>());
            update.add_constraint(std::make_unique<VolumeMaximization>(0));
        }
        if (update.m_objective_name != "ShapeDerivative_0 + ShapeDerivative_1" ||
            update.m_constraints_funcs[1]->m_barrier.m_name != "VolumeMaximization_1" ||
            update.m_constraint_weights[1].m_name != "VolumeMaximization_1")
        {
            throw std::runtime_error("Repeated terms need distinct history keys");
        }
        if (owner.use_count() != 1 || detached->target() != owner)
        {
            std::cerr << "Unexpected ownership of the updater target\n";
            return 1;
        }
    }
    if (!observed.expired())
    {
        std::cerr << "Updater kept the part alive after controller destruction\n";
        return 1;
    }
    try
    {
        (void)detached->target();
        std::cerr << "Expired updater target was accepted\n";
        return 1;
    }
    catch (const std::runtime_error &error)
    {
        if (std::string_view(error.what()) != "Updater target expired: actuator")
        {
            throw;
        }
    }

    return 0;
}
