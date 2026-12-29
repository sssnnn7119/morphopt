#pragma once
#include <cmath>
#include <numbers>
#include <vector>
#include <array>
namespace morphopt::detail
{
    /// Visit workspace boundary samples in the same face and Gauss order as the adjoint.
    template <class Visit> void workspace_samples(int dimension, int order, Visit visit)
    {
        // Legendre roots on [0,1]. Only abscissas are needed to prepare load cases.
        std::vector<double> roots;
        for (int i = 0; i < order; ++i)
        {
            double x = -std::cos(std::numbers::pi * (i + .75) / (order + .5));
            for (int iter = 0; iter < 30; ++iter)
            {
                double p = 1., prev = 0.;
                for (int k = 1; k <= order; ++k)
                {
                    double next = ((2 * k - 1) * x * p - (k - 1) * prev) / k;
                    prev = p;
                    p = next;
                }
                const double delta = p * (x * x - 1.) / (order * (x * p - prev));
                x -= delta;
                if (std::abs(delta) < 1e-15)
                {
                    break;
                }
            }
            roots.push_back(.5 * (1. + x));
        }
        for (int axis = 0; axis < dimension; ++axis)
        {
            for (int side = 0; side < 2; ++side)
            {
                for (double x : roots)
                {
                    for (double y : (dimension == 2 ? std::vector<double>{0.} : roots))
                    {
                        std::array<double, 3> coords = {};
                        coords[axis] = side;
                        coords[(axis + 1) % dimension] = x;
                        if (dimension == 3)
                        {
                            coords[(axis + 2) % 3] = y;
                        }
                        visit(coords);
                    }
                }
            }
        }
    }
}
