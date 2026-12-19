#pragma once

#include <ctime>
#include <filesystem>
#include <string>

namespace morphopt::detail
{
    /// Encode native paths for libraries and protocols that expect UTF-8.
    inline std::string utf8(const std::filesystem::path &p_path)
    {
        const auto bytes = p_path.u8string();
        return {bytes.begin(), bytes.end()};
    }

    /// Convert a timestamp without using the process-wide localtime buffer.
    inline std::tm local_time(std::time_t p_time)
    {
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &p_time);
#else
        localtime_r(&p_time, &local);
#endif
        return local;
    }
}
