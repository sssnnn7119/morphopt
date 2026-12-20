#include "utils/platform.h"

#include "utils/validation.h"

#include <fstream>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <vector>
#endif

namespace morphopt::detail
{
    namespace fs = std::filesystem;

    std::string utf8(const std::filesystem::path &p_path)
    {
        const auto bytes = p_path.u8string();
        return {bytes.begin(), bytes.end()};
    }

    std::tm local_time(std::time_t p_time)
    {
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &p_time);
#else
        localtime_r(&p_time, &local);
#endif
        return local;
    }

    fs::path executable()
    {
#ifdef _WIN32
        std::wstring path(512, L'\0');
        for (;;)
        {
            const auto size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
            require(size != 0, "Cannot locate running executable");
            if (size < path.size())
            {
                path.resize(size);
                return path;
            }
            path.resize(path.size() * 2);
        }
#elif defined(__APPLE__)
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::vector<char> path(size);
        require(_NSGetExecutablePath(path.data(), &size) == 0, "Cannot locate running executable");
        return fs::canonical(path.data());
#else
        return fs::canonical("/proc/self/exe");
#endif
    }

    void publish(const fs::path &p_path, const std::string &p_content)
    {
        auto temporary = p_path;
        temporary += ".tmp";
        std::ofstream output;
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.open(temporary, std::ios::binary);
        output << p_content;
        output.close();
        fs::rename(temporary, p_path);
    }
}
