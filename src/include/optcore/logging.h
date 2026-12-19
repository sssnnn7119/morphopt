#pragma once
#include <filesystem>
#include <format>
#include <string_view>

namespace morphopt
{
    /// Open MorphOpt and TorchFEA logs in the current run.
    ///
    /// @param[in] p_log Directory containing both log files.
    void open_log(const std::filesystem::path &p_log);

    /// Emit a diagnostic with a stable component name.
    /// @param[in] p_component Component emitting this message.
    /// @param[in] p_message Formatted text.
    /// @param[in] p_level Log severity.
    void log_message(std::string_view p_component, std::string_view p_message, std::string_view p_level = "INFO");
}
