#include "model/task_io.h"
#include "model/validation.h"
#include "monitor.h"
#include "utils/platform.h"

#include <array>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <cstdlib>
#include <iomanip>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace morphopt::tui
{
    namespace fs = std::filesystem;
    using detail::utf8;
    using ftxui::Event;

    namespace
    {
        // Read the desktop's two native QSettings values without linking the terminal to Qt.
        model::RunDevices local_devices()
        {
            std::string device, workers;
#ifdef _WIN32
            auto setting = [](const char *key) -> std::string
            {
                char value[65536];
                DWORD bytes = sizeof(value);
                if (RegGetValueA(HKEY_CURRENT_USER, R"(Software\MorphOptUI\ui\run)", key, RRF_RT_REG_SZ, nullptr, value,
                                 &bytes) == ERROR_SUCCESS)
                {
                    return value;
                }
                return {};
            };
            device = setting("device");
            workers = setting("workers");
#elif defined(__APPLE__)
            auto setting = [](CFStringRef key) -> std::string
            {
                auto value = CFPreferencesCopyAppValue(key, CFSTR("com.MorphOptUI.ui"));
                if (!value)
                {
                    return {};
                }
                char text[65536]{};
                if (CFGetTypeID(value) == CFStringGetTypeID())
                {
                    CFStringGetCString(static_cast<CFStringRef>(value), text, sizeof(text), kCFStringEncodingUTF8);
                }
                CFRelease(value);
                return text;
            };
            device = setting(CFSTR("run.device"));
            workers = setting(CFSTR("run.workers"));
#else
            const auto config = std::getenv("XDG_CONFIG_HOME"), home = std::getenv("HOME");
            if ((!config || !*config) && !home)
            {
                return {};
            }
            const auto base = config && *config ? fs::path(config) : fs::path(home) / ".config";
            std::ifstream settings(base / "MorphOptUI/ui.conf");
            bool run = false;
            for (std::string line; std::getline(settings, line);)
            {
                if (line.starts_with('['))
                {
                    run = line == "[run]";
                }
                if (run && line.starts_with("device="))
                {
                    device = line.substr(7);
                }
                if (run && line.starts_with("workers="))
                {
                    std::istringstream(line.substr(8)) >> std::quoted(workers);
                }
            }
#endif
            model::RunDevices result;
            if (model::RunDevices::valid(device))
            {
                result.main = device;
            }
            result.set_workers(workers);
            return result;
        }
    }

    model::RunDevices Options::run_devices() const
    {
        if (!device.empty() && !model::RunDevices::valid(device))
        {
            throw std::invalid_argument("Use cpu, cuda or cuda:N");
        }
        auto result = device.empty() ? local_devices() : model::RunDevices{device, {}};
        if (!workers.empty() && !result.set_workers(workers))
        {
            throw std::invalid_argument("Invalid solver device list: " + workers);
        }
        return result;
    }

    void Monitor::edit_run(const Event &e)
    {
        auto &devices = m_run.devices;
        const auto key = e.is_character() ? e.character() : "";
        if (!m_result.empty() && (key == "f" || key == "F"))
        {
            m_fork = !m_fork;
            return;
        }
        if (e == Event::Tab || e == Event::TabReverse || e == Event::ArrowUp || e == Event::ArrowDown ||
            e == Event::Return)
        {
            if (!devices.resize(m_run.threads))
            {
                m_error = tr("工作线程数应为 1 至 4096 的整数", "Worker count must be 1 to 4096");
                m_edit = 2;
                m_replace = true;
                return;
            }
            const int count = m_run.path_row() + 1;
            const bool back = e == Event::ArrowUp || e == Event::TabReverse;
            m_replace = true;
            if (e != Event::Return)
            {
                m_edit = (m_edit + (back ? count - 1 : 1)) % count;
                return;
            }
            if (m_run.steps.empty())
            {
                m_edit = 0;
                m_error = tr("请填写步数，0 表示持续计算", "Enter steps, 0 for continuous");
                return;
            }
            for (int i = -1; i < devices.count(); ++i)
            {
                if (!model::RunDevices::valid(i < 0 ? devices.main : devices.worker(i)))
                {
                    m_edit = i < 0 ? 1 : i + 3;
                    m_error = tr("请填写 cpu、cuda 或 cuda:N", "Use cpu, cuda or cuda:N");
                    return;
                }
            }
            if (can_run())
            {
                start(false);
            }
            return;
        }

        const bool path = m_edit == m_run.path_row();
        const bool worker = m_edit >= 3 && !path;
        const bool digit = key.size() == 1 && std::isdigit(static_cast<unsigned char>(key[0]));
        const bool device = m_edit == 1 || worker;
        if (e != Event::Backspace &&
            !(e.is_character() &&
              ((path && m_result.empty()) || digit ||
               (device && key.size() == 1 && (std::isalpha(static_cast<unsigned char>(key[0])) || key == ":")))))
        {
            return;
        }

        std::array fields{&m_run.steps, &devices.main, &m_run.threads};
        auto &value = path ? m_run.path : worker ? devices.edit_worker(m_edit - 3) : *fields[m_edit];
        if (e == Event::Backspace)
        {
            if (!value.empty())
            {
                auto end = value.size() - 1;
                while (end && (value[end] & 0xc0) == 0x80)
                {
                    --end;
                }
                value.resize(end);
            }
        }
        else
        {
            if (m_replace || (m_edit == 0 && value == "0"))
            {
                value.clear();
            }
            if (path || value.size() < 9)
            {
                value += key;
            }
        }
        m_replace = false;
    }

    void Monitor::start(bool check)
    {
        if (!check && m_result.empty())
        {
            const auto [task, notices] = model::import_document(model::read(m_task), m_options.chinese);
            const auto errors = model::issues(task, m_task.parent_path(), m_options.chinese);
            if (!errors.empty())
            {
                m_panel = Panel::none;
                m_error = errors.front().message + "  " + errors.front().path.to_string();
                return;
            }
        }
        std::vector<std::string> args;
        if (check)
        {
            args = {"check", utf8(m_task)};
        }
        else
        {
            args = m_result.empty() ? std::vector<std::string>{"run", utf8(m_task)}
                                    : std::vector<std::string>{"resume", utf8(m_result)};
            args.insert(args.end(), {"--device", m_run.devices.main});
            if (!m_run.devices.workers.empty())
            {
                args.insert(args.end(), {"--solver-devices", m_run.devices.worker_list()});
            }
            if (m_run.steps != "0")
            {
                args.insert(args.end(), {"--iterations", m_run.steps});
            }
            if (!m_result.empty())
            {
                if (!m_run.path.empty())
                {
                    args.insert(args.end(), {"--start-step", m_run.path});
                }
                if (m_fork)
                {
                    args.push_back("--keep-original");
                }
            }
            else if (!m_run.path.empty())
            {
                args.insert(args.end(), {"--output", m_run.path});
            }
        }
        m_job = std::make_unique<Job>(args);
        if (!check)
        {
            m_devices = m_run.devices;
        }
        m_announced = false;
        m_panel = Panel::none;
        m_status = check ? Status::checking : Status::running;
        m_console.clear();
        m_follow = m_tail = true;
        m_log_source = check ? 2 : 0;
        select(check ? Page::logs : Page::overview);
    }
}
