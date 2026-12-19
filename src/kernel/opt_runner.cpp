#include "opt_runner.h"

#include "optcore/history.h"
#include "optcore/logging.h"

#include <pybind11/embed.h>
#include <pybind11/stl.h>

#include <charconv>
#include <chrono>
#include <fstream>
#include <fcntl.h>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <sys/file.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <thread>
#include <unistd.h>

namespace morphopt
{
    namespace fs = std::filesystem;
    namespace py = pybind11;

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

        /// Create the traditional timestamped folder with a frozen task and restart launcher.
        ///
        /// @param[in] p_task Effective settings.
        /// @param[in] p_document Task document including execution overrides.
        /// @param[in] p_binary Current CLI executable.
        /// @return New run directory.
        fs::path create_run(const Controller &p_task, const Json &p_document, const fs::path &p_binary)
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
            fs::copy_file(p_binary.parent_path() / "libmorphopt.so", root / "scripts/morphopt/libmorphopt.so");
            std::ofstream(root / definition) << p_document.dump(2) << '\n';
            std::ofstream(root / "scripts/MAIN_SCRIPT_FOR_RESTART.py")
                << R"PY("""Resume the archived C++ task using the installed Python dependencies."""
import os
from pathlib import Path
import sys

if __name__ == "__main__":
    scripts = Path(__file__).resolve().parent
    program = scripts / "morphopt" / "morphopt"
    os.execv(program, [str(program), "resume", str(scripts.parent), *sys.argv[1:]])
)PY";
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

        /// Execute consecutive updates inside a fresh embedded interpreter.
        ///
        /// @param[in] p_root Result directory.
        /// @param[in] p_count Number of additional updates.
        /// @param[in] p_device Optional solver and updater override.
        void worker(const fs::path &p_root, int p_count, const std::string &p_device)
        {
            const auto log = p_root / "log";
            setenv("MKL_THREADING_LAYER", "GNU", 1);
            setenv("OMP_NUM_THREADS", "4", 0);
            setenv("PYTHONDONTWRITEBYTECODE", "1", 1);
            py::scoped_interpreter interpreter(false, 0, nullptr, false);
            try
            {
                auto task = load_task(p_root / definition);
                validate_task(task);
                if (!p_device.empty())
                {
                    task.m_device = task.m_updater.m_device = p_device;
                    task.m_solver.m_process_devices = {p_device};
                }
                auto logging = py::module_::import("logging");
                auto root = logging.attr("getLogger")("morphopt");
                root.attr("setLevel")(10);
                root.attr("handlers").attr("clear")();
                root.attr("propagate") = false;
                auto console = logging.attr("StreamHandler")();
                console.attr("setLevel")(20);
                console.attr("setFormatter")(logging.attr("Formatter")("%(asctime)s | %(levelname)-7s | %(message)s",
                                                                       py::arg("datefmt") = "%Y-%m-%d %H:%M:%S"));
                root.attr("addHandler")(console);
                auto file = logging.attr("FileHandler")((log / "morphopt.log").string(), py::arg("encoding") = "utf-8");
                file.attr("setLevel")(10);
                file.attr("setFormatter")(
                    logging.attr("Formatter")("%(asctime)s | %(levelname)-7s | %(name)s | %(message)s"));
                root.attr("addHandler")(file);
                auto torchfea = py::module_::import("torchfea");
                auto torch = py::module_::import("torch");
                torch.attr("set_default_dtype")(torch.attr("float64"));
                for (const auto &device : task.m_solver.m_process_devices)
                {
                    torch.attr("empty")(0, py::arg("device") = device);
                }
                torch.attr("empty")(0, py::arg("device") = task.m_updater.m_device);
                torchfea.attr("enable_logging")(py::arg("log_file") = (log / "torchfea.log").string(),
                                                py::arg("file_log_level") = 10);
                task.opt_loop(p_root, p_count);
            }
            catch (const std::exception &error)
            {
                logger("opt_runner")
                    .attr("error")("Optimization worker failed; result folder: %s\n%s", p_root.string(), error.what());
                throw std::runtime_error(error.what());
            }
        }
    }

    Controller load_task(const std::filesystem::path &p_path)
    {
        std::ifstream stream(p_path);
        if (!stream)
        {
            throw std::runtime_error("Cannot open task: " + p_path.string());
        }
        return Controller(Json::parse(stream));
    }

    int optimize(int p_argc, char **p_argv)
    {
        using namespace detail;
        std::string command = p_argv[1];
        if (command == "_worker")
        {
            require(p_argc == 5, "Invalid worker arguments");
            worker(p_argv[2], number(p_argv[3]), p_argv[4]);
            return 0;
        }
        require(command == "run" || command == "resume", "Expected check, run or resume");
        const bool fresh = command == "run";
        fs::path root = fs::absolute(p_argv[2]);
        const auto binary = fs::canonical("/proc/self/exe");
        std::string device;
        int count = 0;
        std::ifstream input(fresh ? root : root / definition);
        require(input.good(), "Missing task definition");
        Json document = Json::parse(input);
        for (int i = 3; i < p_argc; i += 2)
        {
            require(i + 1 < p_argc, "Missing option value");
            std::string option = p_argv[i], value = p_argv[i + 1];
            if (option == "--iterations")
            {
                count = number(value);
            }
            else if (option == "--device")
            {
                device = value;
                document["device"] = device;
                for (auto &node : document.at("root").at("children"))
                {
                    if (node.at("kind") == "solver")
                    {
                        node.at("params")["num_process"] = 1;
                        node.at("params")["process_devices"] = Json::array({device});
                    }
                    if (node.at("kind") == "updater")
                    {
                        node.at("params")["device"] = device;
                    }
                }
            }
            else if (option == "--output" && fresh)
            {
                document["result_folder"] = value;
            }
            else
            {
                throw std::invalid_argument("Unsupported option: " + option);
            }
        }
        const Controller task(document);
        validate_task(task);
        if (fresh)
        {
            root = create_run(task, document, binary);
        }
        std::cout << "Result: " << root.string() << std::endl;
        int lock = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        require(lock >= 0 && flock(lock, LOCK_EX | LOCK_NB) == 0, "Cannot lock output directory");
        const auto supervisor = getpid();
        const int initial = History::committed(root);
        int current = initial, retries = 0;
        while (!count || current - initial < count)
        {
            const int interval = static_cast<int>(task.m_restart_per_iteration);
            // The Python loop yields at iteration two and one iteration before each period.
            int budget = interval - (current + 1) % interval;
            if (current < 2)
            {
                budget = std::min(budget, 2 - current);
            }
            if (count)
            {
                budget = std::min(budget, count - (current - initial));
            }
            const auto amount = std::to_string(budget);
            auto pid = fork();
            require(pid >= 0, "Cannot create worker");
            if (pid == 0)
            {
                // Do not leave a GPU worker running when its supervisor is stopped.
                if (prctl(PR_SET_PDEATHSIG, SIGTERM) < 0 || getppid() != supervisor)
                {
                    _exit(126);
                }
                execl(binary.c_str(), binary.c_str(), "_worker", root.c_str(), amount.c_str(), device.c_str(), nullptr);
                _exit(127);
            }
            int status = 0;
            while (waitpid(pid, &status, 0) < 0)
            {
                if (errno != EINTR)
                {
                    throw std::runtime_error("Cannot wait for worker");
                }
            }
            int before = current;
            current = History::committed(root);
            if (current > before)
            {
                retries = 0;
            }
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
            {
                require(current == before + budget, "Worker stopped without a complete checkpoint");
                continue;
            }
            if (WIFSIGNALED(status) && (WTERMSIG(status) == SIGINT || WTERMSIG(status) == SIGTERM))
            {
                return 130;
            }
            require(current > 0, "Optimization failed before the first checkpoint");
            ++retries;
            if (retries > 1)
            {
                std::this_thread::sleep_for(std::chrono::seconds(std::min(30, retries)));
            }
            int code = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
            std::cout << "Worker exited with code " << code << ". Restarting from checkpoint " << current << " in "
                      << root.string() << "." << std::endl;
        }
        close(lock);
        return 0;
    }
}
