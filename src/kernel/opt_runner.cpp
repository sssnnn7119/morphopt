#include "opt_runner.h"

#include "optcore/task_parser.h"
#include "optcore/logging.h"
#include "optcore/python_variable.h"

#include <logging.h>
#include <ATen/Parallel.h>
#include <cstdlib>

#include <charconv>
#include <chrono>
#include <fstream>
#include <dirent.h>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <sys/file.h>

namespace morphopt
{
    namespace fs = std::filesystem;

    namespace
    {
        const fs::path definition = "scripts/MAIN_SCRIPT_FOR_RESTART.morph";

        /// Read integer arguments without accepting trailing junk.
        ///
        /// @param[in] p_text CLI argument.
        /// @return Positive integer.
        int number(std::string_view p_text)
        {
            int value = 0;
            auto end = p_text.data() + p_text.size();
            auto result = std::from_chars(p_text.data(), end, value);
            detail::require(result.ec == std::errc() && result.ptr == end && value > 0,
                            "Expected a positive iteration count");
            return value;
        }

        /// Protect every file component derived from the task.
        ///
        /// @param[in] p_name Label, part or step identifier.
        void check_name(const std::string &p_name)
        {
            detail::require(p_name != "." && p_name != ".." && p_name.find_first_of("/\\\r\n") == std::string::npos &&
                                p_name.find('\0') == std::string::npos,
                            "Invalid archive identifier");
        }

        /// Validate names before using them as path components in the archive.
        ///
        /// @param[in] p_task Loaded optimization configuration.
        void validate_task(const Controller &p_task)
        {
            check_name(p_task.m_label);
            detail::require(p_task.m_params.m_geometry.interfaces().size() == 1,
                            "Bending optimization requires one boundary part");
            const auto &part = *p_task.m_params.m_geometry.interfaces().front();
            check_name(part.m_name);
            detail::require(part.m_exterior_surface == "surface_0_All", "Expected exterior surface zero");
            for (const auto &name : p_task.m_params.m_feamodel.m_steps)
            {
                check_name(name);
            }
        }

        /// Create a timestamped result directory with the executable for manual resume.
        ///
        /// @param[in] p_task Effective settings.
        /// @param[in] p_binary Current CLI executable.
        /// @return New run directory.
        fs::path create_run(const Controller &p_task, const fs::path &p_binary)
        {
            auto now = std::time(nullptr);
            std::ostringstream stamp;
            stamp << std::put_time(std::localtime(&now), "%Y%m%d_%H%M%S");
            const auto root = fs::absolute(p_task.m_result_folder) / (p_task.m_label + "_T" + stamp.str());
            detail::require(fs::create_directories(root), "Output directory already exists: " + root.string());
            for (auto dir : {"cache", "fea", "scripts/morphopt", "log/params", "log/materials", "log/views",
                             "log/femodel&results", "log/geometry", "log/geometryupdater"})
            {
                fs::create_directories(root / dir);
            }
            fs::copy_file(p_binary, root / "scripts/morphopt/morphopt");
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
            std::ofstream(root / "Open MorphOpt.desktop") << R"DESKTOP([Desktop Entry]
Type=Application
Name=Open MorphOpt result
Name[zh_CN]=打开 MorphOpt 优化结果
Terminal=false
Exec=sh -c "if command -v morphopt-ui >/dev/null; then exec morphopt-ui --result \\"\\$1\\"; fi; while IFS= read -r prefix || [ -n \\"\\$prefix\\" ]; do if [ -x \\"\\$prefix/bin/morphopt-ui\\" ]; then export PATH=\\"\\$prefix/bin:\\$PATH\\"; exec \\"\\$prefix/bin/morphopt-ui\\" --result \\"\\$1\\"; fi; done < \\"\\$HOME/.conda/environments.txt\\"; notify-send MorphOpt \\"MorphOpt UI was not found on PATH or in the registered Conda environments.\\"; exit 1" morphopt %k
)DESKTOP";
            fs::permissions(root / "Open MorphOpt.desktop", fs::perms::owner_exec, fs::perm_options::add);
            return root;
        }

        /// Keep an exclusive directory lock until optimization exits, including on exceptions.
        struct RunLock
        {
            DIR *m_directory;

            /// Lock the result directory before opening logs.
            ///
            /// @param[in] p_root Existing result directory.
            explicit RunLock(const fs::path &p_root) : m_directory(opendir(p_root.c_str()))
            {
                if (!m_directory || flock(dirfd(m_directory), LOCK_EX | LOCK_NB) != 0)
                {
                    if (m_directory)
                    {
                        closedir(m_directory);
                    }
                    throw std::runtime_error("Cannot lock output directory");
                }
            }
            RunLock(const RunLock &) = delete;
            RunLock &operator=(const RunLock &) = delete;
            ~RunLock() { closedir(m_directory); }
        };
    }

    Controller load_task(const fs::path &p_path)
    {
        return TaskParser(p_path).parse();
    }

    int optimize(int p_argc, char **p_argv, std::optional<Controller> p_task)
    {
        using namespace detail;
        require(p_argc >= 2, "Expected run or resume");
        const std::string command = p_argv[1];
        require(command == "run" || command == "resume", "Expected run or resume");
        const bool fresh = command == "run";
        const bool compiled = p_task.has_value();
        const bool need_path = !fresh || !compiled;
        require(!need_path || p_argc >= 3, "Missing task or result path");
        fs::path root;
        if (need_path)
        {
            root = fs::absolute(p_argv[2]);
        }
        std::string device, output;
        int count = 0;
        for (int i = need_path ? 3 : 2; i < p_argc; i += 2)
        {
            require(i + 1 < p_argc, "Missing option value");
            std::string option = p_argv[i], value = p_argv[i + 1];
            require(!value.empty(), "Empty option value");
            if (option == "--iterations")
            {
                count = number(value);
            }
            else if (option == "--device")
            {
                device = value;
            }
            else if (option == "--output" && fresh)
            {
                output = value;
            }
            else
            {
                throw std::invalid_argument("Unsupported option: " + option);
            }
        }

        const fs::path native_settings = "scripts/native_task.txt";
        std::optional<TaskParser> parser;
        if (!compiled)
        {
            parser.emplace(fresh ? root : root / definition);
            parser->override_execution(device, output);
            p_task.emplace(parser->parse());
        }
        else
        {
            if (!fresh)
            {
                std::ifstream input(root / native_settings);
                std::string label, saved_device;
                require(std::getline(input, label) && std::getline(input, saved_device) && label == p_task->m_label,
                        "Expected a matching compiled task archive");
                if (device.empty())
                {
                    device = saved_device;
                }
            }
            if (!device.empty())
            {
                p_task->m_device = p_task->m_updater.m_device = device;
                p_task->m_solver.m_process_devices = {device};
            }
            if (!output.empty())
            {
                p_task->m_result_folder = output;
            }
        }
        auto &task = *p_task;
        validate_task(task);
        PythonVariables::check(task.m_objfun);
        if (fresh)
        {
            root = create_run(task, fs::canonical("/proc/self/exe"));
            if (parser)
            {
                parser->save(root / definition);
            }
            else
            {
                std::ofstream settings(root / native_settings);
                settings.exceptions(std::ios::badbit | std::ios::failbit);
                settings << task.m_label << '\n' << device << '\n';
                settings.close();
            }
        }
        parser.reset();
        RunLock lock(root);
        std::cout << "Result: " << root.string() << std::endl;
        setenv("MKL_THREADING_LAYER", "GNU", 0);
        if (!std::getenv("OMP_NUM_THREADS"))
        {
            setenv("OMP_NUM_THREADS", "4", 0);
            at::set_num_threads(4);
        }
#ifdef MORPHOPT_MKL
        setenv("PYPARDISO_MKL_RT", MORPHOPT_MKL, 0);
#endif
#ifdef MORPHOPT_GMSH
        setenv("TORCHFEA_GMSH_LIBRARY", MORPHOPT_GMSH, 0);
#endif
        const auto log = root / "log";
        open_log(log / "morphopt.log");
        try
        {
            torchfea::enable_logging(torchfea::LogLevel::info, log / "torchfea.log", torchfea::LogLevel::debug);
            task.opt_loop(root, count);
        }
        catch (const std::exception &error)
        {
            log_message("opt_runner", error.what(), "ERROR");
            throw;
        }
        return 0;
    }
}
