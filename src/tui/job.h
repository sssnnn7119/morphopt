#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace morphopt::tui
{
    /// A non-blocking CLI invocation owned by the terminal session.
    class Job
    {
    public:
        explicit Job(const std::vector<std::string> &p_arguments);
        ~Job();
        Job(const Job &) = delete;
        Job &operator=(const Job &) = delete;

        /// Interrupt the engine and its workers without waiting for a checkpoint.
        void stop();

        /// Read newly written lines and report the exit code once the command finishes.
        std::optional<int> poll(std::string &p_output);

    private:
#ifdef _WIN32
        void *m_group = nullptr;
        void *m_process = nullptr;
        void *m_reader = nullptr;
#else
        std::optional<std::chrono::steady_clock::time_point> m_kill_at;
        int m_pid = -1;
        int m_reader = -1;
#endif
    };
}
