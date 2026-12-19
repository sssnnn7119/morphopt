#include "optcore/history.h"

#include "optcore/platform.h"
#include "optcore/validation.h"

#include <algorithm>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <regex>
#include <sstream>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace morphopt
{
    namespace fs = std::filesystem;

    namespace detail
    {
        /// Publish a complete file without exposing partial data.
        ///
        /// @param[in] p_path Destination in the current run.
        /// @param[in] p_content Serialized contents.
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

    History::RunLock::RunLock(const fs::path &p_root)
    {
#ifdef _WIN32
        m_handle = CreateFileW((p_root / ".morphopt.lock").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                               FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (m_handle != INVALID_HANDLE_VALUE)
        {
            return;
        }
#else
        m_fd = ::open(p_root.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC);
        if (m_fd >= 0)
        {
            if (flock(m_fd, LOCK_EX | LOCK_NB) == 0)
            {
                return;
            }
            ::close(m_fd);
        }
#endif
        throw std::runtime_error("Cannot lock output directory: " + detail::utf8(p_root));
    }

    History::RunLock::~RunLock()
    {
#ifdef _WIN32
        CloseHandle(m_handle);
#else
        ::close(m_fd);
#endif
    }

    namespace
    {
        /// Locate the running binary even when invoked via PATH or a symlink.
        fs::path executable()
        {
#ifdef _WIN32
            std::wstring path(512, L'\0');
            for (;;)
            {
                const auto size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
                detail::require(size != 0, "Cannot locate running executable");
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
            detail::require(_NSGetExecutablePath(path.data(), &size) == 0, "Cannot locate running executable");
            return fs::canonical(path.data());
#else
            return fs::canonical("/proc/self/exe");
#endif
        }

        /// Retain a committed prefix, either in place or in a separate archive.
        ///
        /// @param[in] p_source Locked run's log directory.
        /// @param[in] p_target Destination log directory.
        /// @param[in] p_last Last step to keep, zero for the initial design.
        void retain_steps(const fs::path &p_source, const fs::path &p_target, int p_last)
        {
            // Only match files produced by the kernel. Leave user files and diagnostic logs alone.
            static const std::regex artifacts[] = {
                std::regex(R"(geometry/[^/]+/Surface-\d+_iter-(\d+)\.npz)"),
                std::regex(R"(materials/[^/]+/simp_material_iter_(\d+)\.npz)"),
                std::regex(
                    R"((?:geometry|material)updater/[^/]+/(?:step_length_|objectives/[^/]+/surrogate_)(\d+)\.npz)"),
                std::regex(R"(geometryupdater/[^/]+/update_strategy/adaptive_weights_(\d+)\.json)"),
                std::regex(R"(femodel&results/femodel_(\d+)\.tfea)"),
                std::regex(R"(femodel&results/design_gradient_(\d+)\.npz)"),
                std::regex(R"(femodel&results/result_[^/]+_iter_(\d+)\.tres)"),
                std::regex(R"(views/iteration_(\d+)(?:\.vtm|/(?:iteration_\1_\d+\.vt[pi]|load_cases\.json)))")};
            const bool copy = p_source != p_target;
            std::vector<fs::path> discard;
            for (const auto &entry : fs::recursive_directory_iterator(p_source))
            {
                if (entry.is_symlink() || !entry.is_regular_file())
                {
                    continue;
                }
                const auto relative = entry.path().lexically_relative(p_source).generic_string();
                std::smatch match;
                if (std::ranges::none_of(artifacts, [&](const auto &pattern)
                                         { return std::regex_match(relative, match, pattern); }))
                {
                    continue;
                }
                const int step = std::stoi(match[1].str());
                if (copy && step <= p_last)
                {
                    const auto target = p_target / relative;
                    fs::create_directories(target.parent_path());
                    fs::copy_file(entry.path(), target);
                }
                else if (!copy && step > p_last)
                {
                    discard.push_back(entry.path());
                }
            }
            std::ifstream input(p_source / "history_record.csv", std::ios::binary);
            std::string prefix, line;
            if (p_last > 0 || input)
            {
                for (int i = 0; i <= p_last; ++i)
                {
                    detail::require(bool(std::getline(input, line)), "Incomplete history prefix");
                    prefix += line + '\n';
                }
                input.close();
                detail::publish(p_target / "history_record.csv", prefix);
            }
            for (const auto &path : discard)
            {
                fs::remove(path);
                const auto parent = path.parent_path();
                if (parent.parent_path() == p_source / "views" && fs::is_empty(parent))
                {
                    fs::remove(parent);
                }
            }
        }
    }

    std::string History::add_asset(const fs::path &p_name, Asset p_asset)
    {
        const auto name = p_name.filename();
        detail::require(!name.empty() && name != "." && name != ".." && name.string().find('\0') == std::string::npos,
                        "Invalid asset name: " + p_name.string());
        const fs::path folder = "morphopt_assets";
        auto path = folder / name;
        for (int suffix = 1;; ++suffix)
        {
            const auto [entry, inserted] = m_assets.try_emplace(path, std::move(p_asset));
            if (inserted || entry->second == p_asset)
            {
                return path.generic_string();
            }
            path = folder / (name.stem().string() + "_" + std::to_string(suffix) + name.extension().string());
        }
    }

    fs::path History::open(const fs::path &p_parent, const std::string &p_label, const fs::path &p_resume,
                           int p_start_step, bool p_keep_original)
    {
        constexpr auto native_settings = "scripts/native_task.txt";
        const int last = p_resume.empty() ? 0 : committed(p_resume);
        detail::require(p_start_step >= 0 && p_start_step <= last + 1, "Invalid start step");
        m_iteration = p_start_step ? p_start_step - 1 : last;
        if (!p_resume.empty())
        {
            if (m_definition.empty())
            {
                std::ifstream input(p_resume / native_settings);
                std::string label;
                detail::require(std::getline(input, label) && label == p_label,
                                "Expected a matching compiled task archive");
            }
            if (!p_keep_original)
            {
                if (m_iteration < last)
                {
                    retain_steps(p_resume / "log", p_resume / "log", m_iteration);
                }
                return p_resume;
            }
        }
        const auto local = detail::local_time(std::time(nullptr));
        std::ostringstream stamp;
        stamp << std::put_time(&local, "%Y%m%d_%H%M%S");
        const auto parent = p_resume.empty() ? fs::absolute(p_parent) : p_resume.parent_path();
        const auto name = p_label + "_T" + stamp.str();
        auto root = parent / name;
        for (int suffix = 1; !fs::create_directories(root); ++suffix)
        {
            root = parent / (name + "_" + std::to_string(suffix));
        }
        for (auto dir : {"cache", "scripts/morphopt", "log/materials", "log/views", "log/femodel&results",
                         "log/geometry", "log/geometryupdater", "log/materialupdater"})
        {
            fs::create_directories(root / dir);
        }
#ifdef _WIN32
        fs::copy_file(executable(), root / "scripts/morphopt/morphopt.exe");
#else
        fs::copy_file(executable(), root / "scripts/morphopt/morphopt");
#endif
        if (m_definition.empty())
        {
            detail::publish(root / native_settings, p_label + "\n");
        }
        else
        {
            const auto definition = root / task_file;
            for (auto &[relative, asset] : m_assets)
            {
                const auto target = definition.parent_path() / relative;
                fs::create_directories(target.parent_path());
                if (const auto *source = std::get_if<fs::path>(&asset))
                {
                    fs::copy_file(*source, target);
                }
                else
                {
                    detail::publish(target, std::get<std::string>(asset));
                }
                // A later fork on this controller must use the archived copy.
                asset = target;
            }
            detail::publish(definition, m_definition);
        }
        if (!p_resume.empty())
        {
            retain_steps(p_resume / "log", root / "log", m_iteration);
        }
        std::ofstream windows(root / "Open MorphOpt.cmd", std::ios::binary);
        for (char c : std::string_view(R"CMD(@echo off
setlocal DisableDelayedExpansion
for %%I in (morphopt-ui.exe) do if not "%%~$PATH:I"=="" (
    start "" "%%~$PATH:I" --result "%~dp0."
    exit /b
)
chcp 65001 >nul
if exist "%USERPROFILE%\.conda\environments.txt" (
    for /f "usebackq delims=" %%E in ("%USERPROFILE%\.conda\environments.txt") do (
        if exist "%%E\Scripts\morphopt-ui.exe" (
            set "PATH=%%E;%%E\Library\bin;%%E\Scripts;%PATH%"
            start "" "%%E\Scripts\morphopt-ui.exe" --result "%~dp0."
            exit /b
        )
    )
)
echo MorphOpt UI was not found on PATH or in the registered Conda environments.
pause
exit /b 1
)CMD"))
        {
            if (c == '\n')
            {
                windows << '\r';
            }
            windows << c;
        }
        std::ofstream(root / "Open MorphOpt.desktop", std::ios::binary) << R"DESKTOP([Desktop Entry]
Type=Application
Name=Open MorphOpt result
Name[zh_CN]=打开 MorphOpt 优化结果
Terminal=false
Exec=sh -c "if command -v morphopt-ui >/dev/null; then exec morphopt-ui --result \\"\\$1\\"; fi; while IFS= read -r prefix || [ -n \\"\\$prefix\\" ]; do if [ -x \\"\\$prefix/bin/morphopt-ui\\" ]; then export PATH=\\"\\$prefix/bin:\\$PATH\\"; exec \\"\\$prefix/bin/morphopt-ui\\" --result \\"\\$1\\"; fi; done < \\"\\$HOME/.conda/environments.txt\\"; notify-send MorphOpt \\"MorphOpt UI was not found on PATH or in the registered Conda environments.\\"; exit 1" morphopt %k
)DESKTOP";
        std::ofstream(root / "Open MorphOpt.command", std::ios::binary) << R"COMMAND(#!/bin/sh
root=$(dirname "$0")
if command -v morphopt-ui >/dev/null; then
    exec morphopt-ui --result "$root"
fi
if [ -f "$HOME/.conda/environments.txt" ]; then
    while IFS= read -r prefix || [ -n "$prefix" ]; do
        if [ -x "$prefix/bin/morphopt-ui" ]; then
            export PATH="$prefix/bin:$PATH"
            exec "$prefix/bin/morphopt-ui" --result "$root"
        fi
    done < "$HOME/.conda/environments.txt"
fi
echo "MorphOpt UI was not found on PATH or in the registered Conda environments." >&2
exit 1
)COMMAND";
#ifndef _WIN32
        fs::permissions(root / "Open MorphOpt.desktop", fs::perms::owner_exec, fs::perm_options::add);
        fs::permissions(root / "Open MorphOpt.command", fs::perms::owner_exec, fs::perm_options::add);
#endif
        return root;
    }

    int History::committed(const fs::path &p_root)
    {
        auto path = p_root / "log/history_record.csv";
        if (!fs::exists(path))
        {
            return 0;
        }
        std::ifstream stream(path);
        std::string line;
        std::getline(stream, line);
        if (line.ends_with('\r'))
        {
            line.pop_back();
        }
        detail::require(line == "iteration,objective,metrics,time,num_elements,num_nodes,optimizers",
                        "Invalid history header");
        int index = 0;
        while (std::getline(stream, line))
        {
            ++index;
            detail::require(line.starts_with(std::to_string(index) + ","), "Non-contiguous history");
        }
        detail::require(stream.eof(), "Cannot read history");
        return index;
    }

    void History::save(const fs::path &p_log, const Json &p_record)
    {
        // The CSV is the commit point. An interruption may leave uncommitted files at the next index.
        const auto path = p_log / "history_record.csv";
        std::ostringstream out;
        if (this->m_iteration == 0)
        {
            out << "iteration,objective,metrics,time,num_elements,num_nodes,optimizers\r\n";
        }
        else
        {
            std::ifstream previous(path, std::ios::binary);
            detail::require(previous.good(), "Missing history");
            out << previous.rdbuf();
        }
        bool first = true;
        for (const auto &value : p_record)
        {
            if (!first)
            {
                out << ',';
            }
            first = false;
            auto cell = value.dump();
            if (value.is_number())
            {
                out << cell;
            }
            else
            {
                out << '"';
                for (char c : cell)
                {
                    if (c == '"')
                    {
                        out << '"';
                    }
                    out << c;
                }
                out << '"';
            }
        }
        out << "\r\n";
        detail::publish(path, out.str());
        ++this->m_iteration;
    }
}
