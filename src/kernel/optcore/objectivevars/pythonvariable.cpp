#include "optcore/objectivevars/pythonvariable.h"

#include "objective_script.h"
#include "utils/npz.h"
#include "utils/tensor.h"
#include "utils/validation.h"

#include <ATen/ATen.h>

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

    void PythonVariable::validate(const FEAParams &p_fea) const
    {
        for (const auto &[load, index] : m_loads)
        {
            detail::require(p_fea.has_interface(load) && p_fea.interface(load).m_parameter_count > 0,
                            "Invalid load parameter: " + load);
            for (const auto &step : m_steps)
            {
                const auto parameters = p_fea.m_work_conditions.at(step).get_load_parameters(load);
                detail::require(index < static_cast<std::size_t>(load_parameter_values(parameters).numel()),
                                "Invalid load parameter: " + load);
            }
        }
    }

    void PythonVariable::bind(const std::string &p_name, Bindings &p_bindings) const
    {
        auto &spec = p_bindings.m_request["python"][p_name];
        spec = {{"source", m_source}, {"function", m_function}, {"steps", m_steps}, {"loads", Json::object()}};
        for (const auto &[load, index] : m_loads)
        {
            spec["loads"][load].push_back(index);
        }
        for (const auto &step : m_steps)
        {
            auto &jacobian = p_bindings.m_request["states"][step]["jacobian"];
            for (const auto &[load, index] : m_loads)
            {
                jacobian[load] = Json::object();
                p_bindings.m_columns[step][load].m_indices.insert(static_cast<int64_t>(index));
            }
        }
    }

    PythonVariable::Session::Session()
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

    PythonVariable::Session::~Session()
    {
        stop();
        std::error_code error;
        fs::remove_all(m_folder, error);
    }

    void PythonVariable::Session::start()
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

    int PythonVariable::Session::stop() noexcept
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

    void PythonVariable::Session::run(const Json &p_request)
    {
        fs::remove(m_folder / "values.json");
        fs::remove(m_folder / "partials.npz");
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

    /// Keep field paths and tensors in identical order for the Python-to-design vector-Jacobian product.
    static void collect_fields(const torchfea::api::AssemblyDefinition &assembly, Json &paths,
                               std::vector<at::Tensor> &outputs)
    {
        auto field = [&](const torchfea::api::Tensor &value, const Json &path)
        {
            if (value.requires_grad())
            {
                paths.push_back(path);
                outputs.push_back(to_aten(value));
            }
        };
        for (std::size_t i = 0; i < assembly.get_part_count(); ++i)
        {
            const auto name = assembly.get_part_name(i);
            const auto part = assembly.get_part(name);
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
                        throw std::invalid_argument("Unsupported Python callback material: " + type);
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
        for (std::size_t i = 0; i < assembly.get_reference_point_count(); ++i)
        {
            const auto name = assembly.get_reference_point_name(i);
            field(assembly.get_reference_point(name).get_node(), {"reference_point", name});
        }
    }

    Expression::Batch PythonVariable::Session::bind(const Bindings &p_bindings,
                                                    const torchfea::api::AssemblyDefinition &p_model,
                                                    const fs::path &p_path)
    {
        auto request = p_bindings.m_request;
        request["model"] = p_path;
        request["model_hash"] = p_model.get_model_hash();
        std::vector<at::Tensor> fields;
        request["fields"] = Json::array();
        collect_fields(p_model, request["fields"], fields);

        // Each shared block uses the union of columns requested by all callbacks and native variables.
        for (auto &[step, state] : request["states"].items())
        {
            for (auto &[load, layout] : state["jacobian"].items())
            {
                const auto &block = p_bindings.m_columns.at(step).at(load);
                layout = {{"indices", block.m_indices}, {"width", block.m_width}};
            }
        }

        return [this, request = std::move(request), fields = std::move(fields)](const States &states,
                                                                                const DesignVariables &design)
        {
            // Model fields already exist in the archive. Send only the remaining graph inputs.
            Json task = request;
            auto inputs = fields;
            Arrays arrays;
            auto add = [&](const at::Tensor &tensor)
            {
                const auto key = std::to_string(inputs.size());
                arrays.emplace(key, tensor.detach().cpu().to(at::kDouble));
                inputs.push_back(tensor);
                return key;
            };
            for (const auto &item : design)
            {
                task["blocks"][item.key()] = add(item.value());
            }
            for (auto &[step, data] : task["states"].items())
            {
                const auto &state = states.at(step);
                data["gc"] = add(to_aten(state.get_gc()));
                for (auto &[load, block] : data["jacobian"].items())
                {
                    block["key"] = add(to_aten(state.get_jacobian(load)));
                }
            }
            save_npz(m_folder / "inputs.npz", arrays);
            run(task);

            const auto response = Json::parse(std::ifstream(m_folder / "values.json"));
            const auto partials = load_npz(m_folder / "partials.npz");
            Expression::Values values;
            for (const auto &[name, scalar] : response.items())
            {
                auto value = at::scalar_tensor(scalar.at("value").get<double>(), at::kDouble);
                // Each difference is zero at the evaluation point and has identity derivative.
                // Thus the native expression applies its chain rule to this scalar exactly once.
                for (const auto &[index, key] : scalar.at("partials").items())
                {
                    const auto &x = inputs.at(std::stoull(index));
                    const auto &partial = partials.at(key.get<std::string>());
                    detail::require(partial.sizes() == x.sizes(), "Invalid Python partial for " + name);
                    value = value + ((x - x.detach()) * partial.to(x)).sum().cpu().to(at::kDouble);
                }
                values.emplace(name, std::move(value));
            }
            return values;
        };
    }
}
