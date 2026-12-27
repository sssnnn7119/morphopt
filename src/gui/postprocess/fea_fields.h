#pragma once

#include "fea_archive.h"

#include <iosfwd>

namespace morphopt::gui::fea
{
    inline constexpr std::array contours{"S_Mises", "S11", "S22", "S33", "S12", "S13", "S23",
                                         "E11",     "E22", "E33", "E12", "E13", "E23", "strain_energy_density"};
    using Components = std::array<double, contours.size()>;

    /// Export integration-point data and return the corresponding volume-weighted nodal contours.
    std::vector<Components> project(const QString &name, const Part &part, const std::vector<Point> &nodes,
                                    const std::vector<Point> &displacements, std::ofstream &elements);
}
