#pragma once

#include <stdexcept>
#include <string>

namespace morphopt::detail
{
    /// Check a configuration or runtime invariant.
    ///
    /// @param[in] p_valid Condition expected by the consuming component.
    /// @param[in] p_message Diagnostic on failure.
    inline void require(bool p_valid, const std::string &p_message)
    {
        if (!p_valid)
        {
            throw std::invalid_argument(p_message);
        }
    }
}
