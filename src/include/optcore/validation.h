#pragma once

#include <stdexcept>
#include <string>

namespace morphopt::detail
{
    /// Check a configuration or runtime invariant.
    ///
    /// @param[in] p_valid Condition expected by the consuming component.
    /// @param[in] p_message Diagnostic on failure.
    void require(bool p_valid, const std::string &p_message);
}
