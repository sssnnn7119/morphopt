#include "codesign/update_offset_boundary_part.h"

#include <utility>

namespace morphopt
{
    UpdaterOffsetBoundaryPart::UpdaterOffsetBoundaryPart(const std::shared_ptr<OffsetBoundaryPart> &p_part,
                                                         int p_iterations, double p_length,
                                                         std::unique_ptr<UpdateStrategy> p_strategy)
        : UpdaterBoundaryPart(p_part, p_iterations, p_length, std::move(p_strategy))
    {
    }
}
