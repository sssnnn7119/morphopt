#include "cli/command.h"

#include "optcore/python_variable.h"
#include "optcore/task_parser.h"
#include "utils/platform.h"
#include "utils/validation.h"

#include <c10/core/impl/DeviceGuardImplInterface.h>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <dlfcn.h>
#endif

namespace
{
    /// Read a one-based step or a positive iteration budget.
    ///
    /// @param[in] p_text CLI argument.
    /// @return Positive integer.
    int number(std::string_view p_text)
    {
        int value = 0;
        auto end = p_text.data() + p_text.size();
        auto result = std::from_chars(p_text.data(), end, value);
        morphopt::detail::require(result.ec == std::errc() && result.ptr == end && value > 0,
                                  "Expected a positive step or iteration count");
        return value;
    }
}

int morphopt::run_cli(int p_argc, char **p_argv, Controller (*p_define_task)())
{
    const bool compiled = p_define_task != nullptr;
    using morphopt::detail::require;
    namespace fs = std::filesystem;
    const std::string_view command = p_argc > 1 ? p_argv[1] : "";
    const bool check = command == "check";
    const bool mesh = !compiled && command == "mesh";
    const bool resume = command == "resume";
    const bool help = command == "--help" || command == "-h";
    const bool need_path = resume || !compiled;
    const int first_option = need_path ? 3 : 2;
    if ((!check && !mesh && !resume && command != "run") || p_argc < first_option ||
        (check && p_argc != first_option) || (mesh && p_argc != 4))
    {
        const auto input = compiled ? "" : " TASK.morph";
        auto &out = help ? std::cout : std::cerr;
        out << "Usage: " << p_argv[0] << " check" << input << " | run" << input
            << " [--output DIR] | resume RUN [--start-step N] [--keep-original]\n"
            << "  run/resume: --device DEVICE [--solver-devices D1,D2,...] [--iterations N]\n";
        if (!compiled)
        {
            out << "       " << p_argv[0] << " mesh PART.json OUTPUT.tfea\n";
        }
        return help ? 0 : 2;
    }
    try
    {
        if (mesh)
        {
            // The editor can inspect an isolated part before materials and loads are defined.
            std::ifstream input(p_argv[2]);
            require(input.is_open(), "Cannot open part definition");
            const auto request = Json::parse(input);
            auto part = TaskParser::parse_part(request.at("part"), request.value("geometry", Json::array()));
            const auto output = fs::absolute(p_argv[3]);
            part->reinitialize(output.parent_path(), 0);
            GeometryParams geometry;
            geometry.add_part(std::move(part));
            torchfea::api::FEAController(geometry.generate()).save_model(morphopt::detail::utf8(output));
            return 0;
        }
        std::string device, output;
        std::vector<std::string> workers;
        int count = 0, start_step = 0;
        bool keep_original = false;
        for (int i = first_option; i < p_argc; ++i)
        {
            const std::string_view option = p_argv[i];
            if (resume && option == "--keep-original")
            {
                keep_original = true;
                continue;
            }
            require(++i < p_argc, "Missing option value");
            const std::string value = p_argv[i];
            require(!value.empty(), "Empty option value");
            if (option == "--iterations")
            {
                count = number(value);
            }
            else if (option == "--device")
            {
                device = value;
            }
            else if (option == "--solver-devices")
            {
                std::size_t begin = 0;
                while (true)
                {
                    const auto end = value.find(',', begin);
                    const auto worker = value.substr(begin, end - begin);
                    require(!worker.empty(), "Empty solver device");
                    workers.push_back(worker);
                    if (end == std::string::npos)
                    {
                        break;
                    }
                    begin = end + 1;
                }
            }
            else if (resume && option == "--start-step")
            {
                start_step = number(value);
            }
            else if (!resume && option == "--output")
            {
                output = value;
            }
            else
            {
                throw std::invalid_argument("Unsupported option: " + std::string(option));
            }
        }
        require(check || !device.empty(), "Specify --device for run or resume");

#if defined(_WIN32) || defined(__linux__)
        // CPU-built wheels share the installed PyTorch libraries. Register CUDA before ATen caches its hooks.
        const auto cuda = [](std::string_view p_name) { return p_name == "cuda" || p_name.starts_with("cuda:"); };
        if ((cuda(device) || std::any_of(workers.begin(), workers.end(), cuda)) &&
            !c10::impl::hasDeviceGuardImpl(c10::DeviceType::CUDA))
        {
            // The registrations outlive the optimization, so keep the library loaded until process exit.
#ifdef _WIN32
            // Resolve the backend beside the loaded torch_cpu.dll, independent of the working directory.
            std::wstring path(32768, L'\0');
            const auto cpu = GetModuleHandleW(L"torch_cpu.dll");
            const auto size = cpu ? GetModuleFileNameW(cpu, path.data(), static_cast<DWORD>(path.size())) : 0;
            require(size && size < path.size(), "Cannot locate torch_cpu.dll");
            path.resize(size);
            const auto library = fs::path(path).parent_path() / L"torch_cuda.dll";
            if (!LoadLibraryExW(library.c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS))
            {
                throw std::runtime_error("Cannot load torch_cuda.dll. Check the CUDA-enabled PyTorch installation "
                                         "(Windows error " +
                                         std::to_string(GetLastError()) + ")");
            }
#else
            if (!dlopen("libtorch_cuda.so", RTLD_NOW | RTLD_GLOBAL))
            {
                const auto *error = dlerror();
                throw std::runtime_error(std::string("Cannot load the PyTorch CUDA backend: ") +
                                         (error ? error : "libtorch_cuda.so"));
            }
#endif
            require(c10::impl::hasDeviceGuardImpl(c10::DeviceType::CUDA), "PyTorch did not register its CUDA backend");
        }
#endif
        auto task = compiled ? p_define_task() : (resume ? Controller::load(p_argv[2]) : TaskParser(p_argv[2]).parse());
        if (compiled && resume)
        {
            task.m_run_dir = fs::canonical(p_argv[2]);
        }
        if (!check)
        {
            if (!output.empty())
            {
                task.m_result_folder = output;
            }
            task.m_solver.set_devices(std::move(workers));
            task.optimize(device, count, start_step, keep_original);
            return 0;
        }
        PythonVariables::check(task.m_objfun);
        std::cout << "Task: " << task.m_label << '\n';
        for (const auto &part : task.m_params.m_geometry.interfaces())
        {
            std::cout << "Part: " << part->m_name << " (" << part->m_surface_sets.size() << " surfaces)\n";
        }
        std::cout << "Groups: " << Json(task.m_solver.m_task_step_list).dump()
                  << "\nObjective: " << task.m_objfun.m_expression
                  << "\nConfiguration checked. No user code or optimization was run.\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        if (need_path)
        {
            std::cerr << p_argv[2] << ": ";
        }
        std::cerr << error.what() << '\n';
        return 1;
    }
}
