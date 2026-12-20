#include "utils/logging.h"

#include "utils/platform.h"

#include <torchfea/controller.hpp>

#include <chrono>
#include <ctime>
#include <format>
#include <fstream>
#include <iostream>

namespace morphopt
{
    namespace
    {
        std::ofstream output;
    }

    void open_log(const std::filesystem::path &p_log)
    {
        if (output.is_open())
        {
            output.close();
        }
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.open(p_log / "morphopt.log", std::ios::app);
        torchfea::api::enable_logging(TORCHFEA_LOG_INFO, detail::utf8(p_log / "torchfea.log").c_str(),
                                      TORCHFEA_LOG_DEBUG);
    }

    void log_message(std::string_view p_component, std::string_view p_message, std::string_view p_level)
    {
        const auto now = std::chrono::system_clock::now();
        const auto local = detail::local_time(std::chrono::system_clock::to_time_t(now));
        char buffer[24];
        const auto length = std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &local);
        const std::string_view time(buffer, length);
        if (output.is_open())
        {
            output << std::format(
                          "{},{:03} | {:7} | morphopt.{} | {}\n", time,
                          std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000,
                          p_level, p_component, p_message)
                   << std::flush;
        }
        if (p_level != "DEBUG")
        {
            std::clog << std::format("{} | {:7} | {}\n", time, p_level, p_message) << std::flush;
        }
    }
}
