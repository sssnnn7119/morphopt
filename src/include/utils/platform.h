#pragma once

#include <ctime>
#include <filesystem>
#include <string>

namespace morphopt::detail
{
    /// Encode a native path for libraries and protocols that expect UTF-8.
    ///
    /// @param[in] p_path Native filesystem path.
    /// @return UTF-8 path with native separators.
    [[nodiscard]] std::string utf8(const std::filesystem::path &p_path);

    /// Convert a timestamp without using the process-wide localtime buffer.
    ///
    /// @param[in] p_time Calendar time.
    /// @return Broken-down time in the local time zone.
    [[nodiscard]] std::tm local_time(std::time_t p_time);

    /// Locate the running binary even when invoked via PATH or a symlink.
    ///
    /// @return Path to the current executable.
    [[nodiscard]] std::filesystem::path executable();

    /// Atomically replace a file after writing its complete contents.
    ///
    /// @param[in] p_path Destination file.
    /// @param[in] p_content Serialized bytes.
    void publish(const std::filesystem::path &p_path, const std::string &p_content);
}
