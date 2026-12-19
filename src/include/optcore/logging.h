#pragma once
#include <filesystem>
#include <format>
#include <string_view>

namespace morphopt
{
    /// Open the log for this worker in append mode.
    /// @param[in] p_path Log file in the run folder.
    void open_log(const std::filesystem::path &p_path);

    /// Emit a diagnostic with a stable component name.
    /// @param[in] p_component Component emitting this message.
    /// @param[in] p_message Formatted text.
    /// @param[in] p_level Log severity.
    void log_message(std::string_view p_component, std::string_view p_message, std::string_view p_level = "INFO");
}
