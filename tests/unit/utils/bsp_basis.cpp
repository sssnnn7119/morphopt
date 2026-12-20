#include "utils/bsp_basis.h"

#include <array>
#include <stdexcept>
#include <vector>

/// Check physical derivatives and periodic wrapping with one reusable basis.
///
/// @return Zero when the clamped coefficients and both ends of the periodic span agree.
int main()
{
    morphopt::BspBasis basis;
    // Midpoint of the second span of the quadratic knot vector [2, 2, 2, 4, 6, 6, 6].
    basis.evaluate(5., 2., 6., 4, 2);
    if (basis.m_first != 1 || basis.m_values != std::vector{.125, .625, .25} ||
        basis.m_slopes != std::vector{-.25, -.25, .5} || basis.m_curvatures != std::vector{.25, -.75, .5})
    {
        throw std::runtime_error("Incorrect clamped B-spline coefficients in physical coordinates");
    }

    // Compare cubic coefficients in control order since the two endpoint spans differ.
    const auto periodic = [&](double p_coordinate)
    {
        std::array<std::array<double, 3>, 6> controls{};
        basis.evaluate(p_coordinate, 2., 6., controls.size(), 3, true);
        for (std::size_t i = 0; i < basis.m_values.size(); ++i)
        {
            controls[(basis.m_first + i) % controls.size()] = {basis.m_values[i], basis.m_slopes[i],
                                                               basis.m_curvatures[i]};
        }
        return controls;
    };
    const auto start = periodic(2.);
    if (periodic(6.) != start)
    {
        throw std::runtime_error("Periodic B-spline coefficients differ at the seam");
    }
}
