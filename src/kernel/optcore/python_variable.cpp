#include "optcore/python_variable.h"
#include "objective_script.h"
#include "optcore/objfunc.h"
#include "shapeopt/surfaces/npz.h"

#include <part/elements/dimension3/element_3d.h>
#include <part/elements/materials/arruda_boyce.h>
#include <part/elements/materials/gent.h>
#include <part/elements/materials/linear_elastic.h>
#include <part/elements/materials/mooney_rivlin.h>
#include <part/elements/materials/neo_hookean.h>
#include <part/elements/materials/neo_hookean_lnj.h>
#include <part/elements/materials/ogden.h>
#include <part/elements/materials/yeoh.h>
#include <topology/fskew_penalty.h>
#include <topology/weighted_material.h>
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

    at::Tensor PythonVariables::evaluate(const ObjectiveFunction &p_objective, const fs::path &p_folder, int p_step,
                                         const torchfea::AssemblyDefinition &p_model,
                                         const std::vector<torchfea::StaticResult> &p_results,
                                         const DesignVariables &p_design, const at::Tensor &p_leaf,
                                         std::map<std::string, double> &p_values)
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
            const auto &condition = result.m_work_condition;
            for (const auto &[load, parameters] : condition.m_load_parameters)
            {
                request["widths"][condition.m_name][load] = parameters->m_values.numel();
            }
        }
        for (const auto &[op, name] : p_objective.m_terms)
        {
            request["terms"].push_back({op == '-' ? -1 : 1, name});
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
        auto field = [&](const at::Tensor &value, const Json &path)
        {
            if (value.requires_grad())
            {
                request["fields"].push_back(path);
                outputs.push_back(value);
            }
        };
        for (const auto &[name, part] : p_model.get_parts())
        {
            field(part->m_parameters.m_nodes, {"nodes", name});
            for (const auto &[block, element] : part->get_elements())
            {
                using namespace torchfea;
                for (const auto &[law, material] : element->get_materials())
                {
                    // Keep each independent multiplier and the wrapped law on the same adjoint leaf.
                    const auto *model = material.get();
                    int depth = 0;
                    auto parameter = [&](const char *key, const at::Tensor &value)
                    { field(value, {"material", name, block, law, depth, key}); };
                    while (const auto *weighted = dynamic_cast<const topology::WeightedMaterialDefinition *>(model))
                    {
                        parameter("material_ratio", weighted->m_parameters.m_material_ratio);
                        model = weighted->m_material_def.get();
                        ++depth;
                    }
                    if (const auto *p = dynamic_cast<const LinearElasticDefinition *>(model))
                    {
                        parameter("E", p->m_parameters.m_E);
                        parameter("nu", p->m_parameters.m_nu);
                    }
                    else if (const auto *p = dynamic_cast<const NeoHookeanLnJDefinition *>(model))
                    {
                        parameter("mu", p->m_parameters.m_mu);
                        parameter("kappa", p->m_parameters.m_kappa);
                    }
                    else if (const auto *p = dynamic_cast<const NeoHookeanDefinition *>(model))
                    {
                        parameter("mu", p->m_parameters.m_mu);
                        parameter("kappa", p->m_parameters.m_kappa);
                    }
                    else if (const auto *p = dynamic_cast<const MooneyRivlinDefinition *>(model))
                    {
                        parameter("c10", p->m_parameters.m_c10);
                        parameter("c01", p->m_parameters.m_c01);
                        parameter("kappa", p->m_parameters.m_kappa);
                    }
                    else if (const auto *p = dynamic_cast<const YeohDefinition *>(model))
                    {
                        parameter("c1", p->m_parameters.m_c1);
                        parameter("c2", p->m_parameters.m_c2);
                        parameter("c3", p->m_parameters.m_c3);
                        parameter("kappa", p->m_parameters.m_kappa);
                    }
                    else if (const auto *p = dynamic_cast<const GentDefinition *>(model))
                    {
                        parameter("mu", p->m_parameters.m_mu);
                        parameter("Jm", p->m_parameters.m_Jm);
                        parameter("kappa", p->m_parameters.m_kappa);
                    }
                    else if (const auto *p = dynamic_cast<const ArrudaBoyceDefinition *>(model))
                    {
                        parameter("mu", p->m_parameters.m_mu);
                        parameter("N", p->m_parameters.m_N);
                        parameter("kappa", p->m_parameters.m_kappa);
                    }
                    else if (const auto *p = dynamic_cast<const OgdenDefinition *>(model))
                    {
                        parameter("mu", p->m_parameters.m_mu);
                        parameter("alpha", p->m_parameters.m_alpha);
                        parameter("kappa", p->m_parameters.m_kappa);
                    }
                    else
                    {
                        throw std::invalid_argument("Unsupported Python adjoint material: " +
                                                    std::string(model->get_type()));
                    }
                }
                const auto *solid = dynamic_cast<const Element3DDefinition *>(element.get());
                if (!solid)
                {
                    continue;
                }
                for (const auto &[key, energy] : solid->get_energies())
                {
                    if (const auto *penalty = dynamic_cast<const topology::FSkewPenaltyDefinition *>(energy.get()))
                    {
                        field(penalty->m_parameters.m_penalty_factor, {"energy", name, block, key, "penalty_factor"});
                    }
                }
            }
        }
        for (const auto &[name, rp] : p_model.get_reference_points())
        {
            field(rp->m_parameters.m_node, {"reference_point", name});
        }
        run(p_objective, std::move(request));
        std::ifstream values(m_folder / "values.json");
        Json::parse(values).get_to(p_values);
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
        return torch::autograd::grad(outputs, {p_leaf}, derivatives).front();
    }
}
