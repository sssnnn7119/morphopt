#pragma once

#include <string>

namespace morphopt::detail
{
    /// Check a configuration or runtime invariant.
    ///
    /// @param[in] p_valid Condition expected by the consuming component.
    /// @param[in] p_message Diagnostic on failure.
    /// @throws std::invalid_argument If the condition is false.
    void require(bool p_valid, const std::string &p_message);
}
