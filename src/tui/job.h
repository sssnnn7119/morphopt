#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace morphopt::tui
{
    /// One non-blocking CLI invocation. The optimizer owns its run directory and survives detachment.
    class Job
    {
    public:
        explicit Job(const std::vector<std::string> &p_arguments, std::filesystem::path program = {});
        ~Job();
        Job(const Job &) = delete;
        Job &operator=(const Job &) = delete;

        /// Read newly written lines and report the exit code once the command finishes.
        std::optional<int> poll(std::string &p_output);

    private:
#ifdef _WIN32
        void *m_process = nullptr;
        void *m_reader = nullptr;
#else
        int m_pid = -1;
        int m_reader = -1;
#endif
    };
}
