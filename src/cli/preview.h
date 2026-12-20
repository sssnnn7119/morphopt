#pragma once
#include "utils/json.h"

namespace morphopt
{
    /// Return part-local vertices, oriented triangles and face labels for a desktop preview.
    /// @param[in] p_request Editable part definition with resolved file paths.
    /// @return CPU arrays in the original part frame.
    Json preview(const Json &p_request);
}
