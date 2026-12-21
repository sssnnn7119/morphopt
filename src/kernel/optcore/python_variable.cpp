#include "optcore/python_variable.h"

#include "objective_script.h"
#include "optcore/objfunc.h"
#include "utils/npz.h"
#include "utils/tensor.h"
#include "utils/validation.h"

#include <torch/csrc/autograd/autograd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <utility>

#ifdef _WIN32
#include <random>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#endif
#endif

namespace morphopt
{
    namespace fs = std::filesystem;

    namespace
    {
        constexpr auto missing_python =
            "Python variable requires an interpreter. Set MORPHOPT_PYTHON to its executable path.";

        /// Own both ends until the worker starts and the parent takes its handles.
        struct Pipe
        {
#ifdef _WIN32
            HANDLE m_read = nullptr;
            HANDLE m_write = nullptr;

            Pipe() { detail::require(CreatePipe(&m_read, &m_write, nullptr, 0), "Cannot create Python pipe"); }

            ~Pipe()
            {
                for (const auto handle : {m_read, m_write})
                {
                    if (handle)
                    {
                        CloseHandle(handle);
                    }
                }
            }
#else
            int m_read;
            int m_write;

            Pipe()
            {
                int ends[2];
#ifdef __APPLE__
                detail::require(pipe(ends) == 0, "Cannot create Python pipe");
                if (fcntl(ends[0], F_SETFD, FD_CLOEXEC) < 0 || fcntl(ends[1], F_SETFD, FD_CLOEXEC) < 0)
                {
                    close(ends[0]);
                    close(ends[1]);
                    throw std::runtime_error("Cannot configure Python pipe");
                }
#else
                detail::require(pipe2(ends, O_CLOEXEC) == 0, "Cannot create Python pipe");
#endif
                m_read = ends[0];
                m_write = ends[1];
            }

            ~Pipe()
            {
                for (const int fd : {m_read, m_write})
                {
                    if (fd >= 0)
                    {
                        close(fd);
                    }
                }
            }
#endif
            Pipe(const Pipe &) = delete;
            Pipe &operator=(const Pipe &) = delete;
        };
    }

    PythonVariables::PythonVariables()
    {
#ifdef _WIN32
        std::random_device random;
        m_folder = fs::temp_directory_path() /
                   ("morphopt-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(random()));
        detail::require(fs::create_directory(m_folder), "Cannot create Python exchange directory");
#else
        auto name = (fs::temp_directory_path() / "morphopt-XXXXXX").string();
        detail::require(mkdtemp(name.data()) != nullptr, "Cannot create Python exchange directory");
        m_folder = name;
#endif
    }

    PythonVariables::~PythonVariables()
    {
        stop();
        std::error_code error;
        fs::remove_all(m_folder, error);
    }

    void PythonVariables::start()
    {
        // Launch a file instead of passing arbitrary Python text through the Windows command line.
        const auto script = m_folder / "objective.py";
        std::ofstream source(script, std::ios::binary);
        source << objective_script;
        source.close();
        detail::require(bool(source), "Cannot write Python objective helper");
        Pipe request;
        Pipe reply;
#ifdef _WIN32
        HANDLE inherited[] = {request.m_read, reply.m_write};
        for (const auto handle : inherited)
        {
            detail::require(SetHandleInformation(handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT),
                            "Cannot pass pipe to Python");
        }
        const auto *python = _wgetenv(L"MORPHOPT_PYTHON");
        if (!python || !*python)
        {
            python = L"python.exe";
        }
        // Both quoted arguments are file names, with no embedded quotes or trailing backslashes.
        auto command = std::wstring(L"\"") + python + L"\" -B \"" + script.native() + L"\" " +
                       std::to_wstring(reinterpret_cast<std::uintptr_t>(request.m_read)) + L" " +
                       std::to_wstring(reinterpret_cast<std::uintptr_t>(reply.m_write));

        // Do not leak unrelated handles (including another worker's pipe) to this process.
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<std::byte> storage(bytes);
        startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        detail::require(InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes),
                        "Cannot initialize Python process attributes");
        PROCESS_INFORMATION process{};
        const bool started =
            UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                      sizeof(inherited), nullptr, nullptr) &&
            CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT, nullptr,
                           nullptr, &startup.StartupInfo, &process);
        DeleteProcThreadAttributeList(startup.lpAttributeList);
        detail::require(started, missing_python);
        CloseHandle(process.hThread);
        m_child = process.hProcess;
        m_request = std::exchange(request.m_write, nullptr);
        m_reply = std::exchange(reply.m_read, nullptr);
#else
        const auto *python = std::getenv("MORPHOPT_PYTHON");
        if (!python || !*python)
        {
            python = "python3";
        }
        std::string executable(python);
        std::string path = script.native();
        // Map each child endpoint onto the opposite descriptor in the child. All originals are close-on-exec.
        auto request_fd = std::to_string(request.m_write);
        auto reply_fd = std::to_string(reply.m_read);
        char flag[] = "-B";
        char *arguments[] = {executable.data(), flag, path.data(), request_fd.data(), reply_fd.data(), nullptr};
#ifdef __APPLE__
        auto environment = *_NSGetEnviron();
#else
        auto environment = environ;
#endif
        posix_spawn_file_actions_t actions;
        int error = posix_spawn_file_actions_init(&actions);
        if (!error)
        {
            error = posix_spawn_file_actions_adddup2(&actions, request.m_read, request.m_write);
            if (!error)
            {
                error = posix_spawn_file_actions_adddup2(&actions, reply.m_write, reply.m_read);
            }
            if (!error)
            {
                error = posix_spawnp(&m_child, python, &actions, nullptr, arguments, environment);
            }
            posix_spawn_file_actions_destroy(&actions);
        }
        if (error)
        {
            m_child = 0;
            throw std::runtime_error(error == ENOENT || error == EACCES ? missing_python
                                                                        : "Cannot create Python worker");
        }
        // One outstanding byte always fits the pipe. Keep a reader to prevent SIGPIPE on a dead worker;
        // the reply pipe still reports EOF because only the child retains its writer.
        m_guard = std::exchange(request.m_read, -1);
        m_request = std::exchange(request.m_write, -1);
        m_reply = std::exchange(reply.m_read, -1);
#endif
    }

    int PythonVariables::stop() noexcept
    {
        if (!m_child)
        {
            return -1;
        }
#ifdef _WIN32
        CloseHandle(m_request);
        CloseHandle(m_reply);
        DWORD status = 0;
        const bool exited =
            WaitForSingleObject(m_child, INFINITE) == WAIT_OBJECT_0 && GetExitCodeProcess(m_child, &status);
        CloseHandle(m_child);
        m_child = nullptr;
        return exited ? static_cast<int>(status) : -1;
#else
        close(m_request);
        close(m_guard);
        close(m_reply);
        int status = 0;
        pid_t result;
        do
        {
            result = waitpid(m_child, &status, 0);
        } while (result < 0 && errno == EINTR);
        m_child = 0;
        return result > 0 ? status : -1;
#endif
    }

    void PythonVariables::run(const ObjectiveFunction &p_objective, Json p_request)
    {
        for (const auto &[name, variable] : p_objective.m_python)
        {
            auto &spec = p_request["python"][name];
            spec = {{"source", variable.m_source},
                    {"function", variable.m_function},
                    {"steps", variable.m_steps},
                    {"loads", Json::object()}};
            for (const auto &[load, index] : variable.m_loads)
            {
                spec["loads"][load].push_back(index);
            }
        }
        fs::remove(m_folder / "values.json");
        fs::remove(m_folder / "gradient.npz");
        std::ofstream stream(m_folder / "request.json");
        stream << p_request.dump();
        stream.close();
        detail::require(bool(stream), "Cannot write Python objective request");
        if (!m_child)
        {
            start();
        }

        // Only read a response after the worker has closed its files and acknowledged this request.
        char reply = 0;
#ifdef _WIN32
        DWORD count = 0;
        const bool acknowledged = WriteFile(m_request, "R", 1, &count, nullptr) && count == 1 &&
                                  ReadFile(m_reply, &reply, 1, &count, nullptr) && count == 1;
#else
        ssize_t count;
        do
        {
            count = write(m_request, "R", 1);
        } while (count < 0 && errno == EINTR);
        if (count == 1)
        {
            do
            {
                count = read(m_reply, &reply, 1);
            } while (count < 0 && errno == EINTR);
        }
        const bool acknowledged = count == 1;
#endif
        if (acknowledged && reply == 'K')
        {
            return;
        }
        const int status = stop();
#ifndef _WIN32
        if (status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == 127)
        {
            throw std::runtime_error(missing_python);
        }
        if (status >= 0 && WIFSIGNALED(status))
        {
            throw std::runtime_error("Python objective terminated by signal " + std::to_string(WTERMSIG(status)));
        }
#endif
        std::ifstream errors(m_folder / "error.log");
        std::string message((std::istreambuf_iterator<char>(errors)), {});
        if (message.empty())
        {
#ifndef _WIN32
            const int code = status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#else
            const int code = status;
#endif
            message = "worker disconnected (exit " + std::to_string(code) + ")";
        }
        throw std::runtime_error("Python objective failed: " + message);
    }

    void PythonVariables::check(const ObjectiveFunction &p_objective)
    {
        if (!p_objective.m_python.empty())
        {
            PythonVariables{}.run(p_objective);
        }
    }

    PythonVariables::Result PythonVariables::evaluate(const ObjectiveFunction &p_objective, const fs::path &p_folder,
                                                      int p_step, const torchfea::api::AssemblyDefinition &p_model,
                                                      const std::vector<torchfea::api::StaticResult> &p_results,
                                                      const DesignVariables &p_design, const at::Tensor &p_leaf)
    {
        const auto number = std::to_string(p_step);
        Json request = {{"model", p_folder / ("femodel_" + number + ".tfea")},
                        {"fields", Json::array()},
                        {"steps", p_objective.m_steps},
                        {"widths", Json::object()},
                        {"displacements", Json::object()}};
        for (const auto &step : p_objective.m_steps)
        {
            request["results"].emplace_back(p_folder / ("result_" + step + "_iter_" + number + ".tres"));
        }
        for (const auto &result : p_results)
        {
            const auto condition = result.get_work_condition();
            const auto step = condition.get_name();
            for (std::size_t i = 0; i < condition.get_load_count(); ++i)
            {
                const auto load = condition.get_load_name(i);
                const auto parameters = condition.get_load_parameters(load);
                request["widths"][step][load] = load_parameter_values(parameters).numel();
            }
        }
        for (const auto &[op, name] : p_objective.m_terms)
        {
            if (p_objective.m_python.contains(name) || p_objective.m_displacements.contains(name))
            {
                request["terms"].push_back({op == '-' ? -1 : 1, name});
            }
        }
        for (const auto &[name, variable] : p_objective.m_displacements)
        {
            request["displacements"][name] = {variable.m_step, variable.m_reference_point, variable.m_component};
        }
        // Python differentiates the objective with respect to the design (direct terms)
        // and assembly fields (equilibrium terms). Keep the whole parameterization graph here.
        for (const auto &item : p_design)
        {
            const auto slash = item.key().find('/');
            detail::require(slash != std::string::npos && slash > 0 && slash + 1 < item.key().size(),
                            "Expected collection/component design key");
            request["blocks"].push_back({item.key(), item.value().sizes().vec()});
        }
        save_npz(m_folder / "design.npz", {{"design", p_leaf.detach()}});
        std::vector<at::Tensor> outputs{p_leaf};
        auto field = [&](const torchfea::api::Tensor &value, const Json &path)
        {
            if (value.requires_grad())
            {
                request["fields"].push_back(path);
                outputs.push_back(to_aten(value));
            }
        };
        for (std::size_t i = 0; i < p_model.get_part_count(); ++i)
        {
            const auto name = p_model.get_part_name(i);
            const auto part = p_model.get_part(name);
            field(part.get_nodes(), {"nodes", name});
            for (std::size_t j = 0; j < part.get_element_count(); ++j)
            {
                const auto block = part.get_element_name(j);
                const auto element = part.get_element(block);
                for (std::size_t k = 0; k < element.get_material_count(); ++k)
                {
                    const auto law = element.get_material_name(k);
                    auto model = element.get_material(law);
                    int depth = 0;
                    auto parameter = [&](const char *key, const torchfea::api::Tensor &value)
                    { field(value, {"material", name, block, law, depth, key}); };
                    // Independent multipliers and the wrapped law share one adjoint leaf.
                    while (model.get_type() == "WeightedMaterial")
                    {
                        parameter("material_ratio", model.get_material_ratio());
                        model = model.get_material();
                        ++depth;
                    }
                    const auto type = model.get_type();
                    if (type == "LinearElastic")
                    {
                        parameter("E", model.get_linear_elastic_young());
                        parameter("nu", model.get_linear_elastic_poisson());
                    }
                    else if (type == "NeoHookeanLnJ")
                    {
                        parameter("mu", model.get_neo_hookean_lnj_mu());
                        parameter("kappa", model.get_neo_hookean_lnj_kappa());
                    }
                    else if (type == "NeoHookean")
                    {
                        parameter("mu", model.get_neo_hookean_mu());
                        parameter("kappa", model.get_neo_hookean_kappa());
                    }
                    else if (type == "MooneyRivlin")
                    {
                        parameter("c10", model.get_mooney_rivlin_c10());
                        parameter("c01", model.get_mooney_rivlin_c01());
                        parameter("kappa", model.get_mooney_rivlin_kappa());
                    }
                    else if (type == "Yeoh")
                    {
                        parameter("c1", model.get_yeoh_c1());
                        parameter("c2", model.get_yeoh_c2());
                        parameter("c3", model.get_yeoh_c3());
                        parameter("kappa", model.get_yeoh_kappa());
                    }
                    else if (type == "Gent")
                    {
                        parameter("mu", model.get_gent_mu());
                        parameter("Jm", model.get_gent_jm());
                        parameter("kappa", model.get_gent_kappa());
                    }
                    else if (type == "ArrudaBoyce")
                    {
                        parameter("mu", model.get_arruda_boyce_mu());
                        parameter("N", model.get_arruda_boyce_n());
                        parameter("kappa", model.get_arruda_boyce_kappa());
                    }
                    else if (type == "Ogden")
                    {
                        parameter("mu", model.get_ogden_mu());
                        parameter("alpha", model.get_ogden_alpha());
                        parameter("kappa", model.get_ogden_kappa());
                    }
                    else
                    {
                        throw std::invalid_argument("Unsupported Python adjoint material: " + type);
                    }
                }
                for (std::size_t k = 0; k < element.get_energy_count(); ++k)
                {
                    const auto key = element.get_energy_name(k);
                    const auto energy = element.get_energy(key);
                    if (energy.get_type() == "FSkewPenalty")
                    {
                        field(energy.get_penalty_factor(), {"energy", name, block, key, "penalty_factor"});
                    }
                }
            }
        }
        for (std::size_t i = 0; i < p_model.get_reference_point_count(); ++i)
        {
            const auto name = p_model.get_reference_point_name(i);
            field(p_model.get_reference_point(name).get_node(), {"reference_point", name});
        }
        run(p_objective, std::move(request));
        auto values = Json::parse(std::ifstream(m_folder / "values.json")).get<std::map<std::string, double>>();
        const auto gradient = load_npz(m_folder / "gradient.npz").at("gradient");
        int64_t expected = 0;
        for (const auto &output : outputs)
        {
            expected += output.numel();
        }
        detail::require(gradient.dim() == 1 && gradient.numel() == expected && gradient.scalar_type() == at::kDouble &&
                            gradient.isfinite().all().item<bool>(),
                        "Invalid Python adjoint response");
        std::vector<at::Tensor> derivatives;
        int64_t offset = 0;
        for (const auto &output : outputs)
        {
            derivatives.push_back(gradient.narrow(0, offset, output.numel()).view_as(output));
            offset += output.numel();
        }
        return {std::move(values), torch::autograd::grad(outputs, {p_leaf}, derivatives).front()};
    }
}
