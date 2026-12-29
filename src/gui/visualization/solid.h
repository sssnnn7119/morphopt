#pragma once

#include "postprocess/fea_archive.h"

namespace morphopt::gui::fea
{
    using Triangle = std::array<qint64, 3>;

    /// Convert the selected local solid faces to ordered, part-local triangles.
    std::vector<Triangle> triangles(const Part &part, const std::vector<FaceGroup> &groups);

    /// Keep only faces with one owning element in block-local order.
    std::vector<FaceGroup> exteriorGroups(const Part &part);

    /// Triangulate the outer boundary after removing faces shared across solid blocks.
    std::vector<Triangle> exterior(const Part &part);
}
