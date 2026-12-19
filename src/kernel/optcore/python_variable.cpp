#include "optcore/python_variable.h"
#include "objective_script.h"
#include "optcore/objfunc.h"
#include "shapeopt/surfaces/npz.h"

#include <part/elements/materials/neo_hookean_lnj.h>
#include <torch/csrc/autograd/autograd.h>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <unistd.h>

namespace morphopt
{
    namespace fs = std::filesystem;

    PythonVariables::PythonVariables()
    {
        auto name = (fs::temp_directory_path() / "morphopt-XXXXXX").string();
        detail::require(mkdtemp(name.data()) != nullptr, "Cannot create Python exchange directory");
        m_folder = name;
    }

    PythonVariables::~PythonVariables()
    {
        stop();
        std::error_code error;
        fs::remove_all(m_folder, error);
    }

    void PythonVariables::start()
    {
        const char *python = std::getenv("MORPHOPT_PYTHON");
        if (!python || !*python)
        {
            python = "python3";
        }
        const auto diagnostic = m_folder / "error.log";
        // An eventfd can be signalled even if the helper has already died (no SIGPIPE).
        // Reading the reply pipe then reports EOF instead of waiting for a dead process.
        m_request = eventfd(0, EFD_CLOEXEC);
        detail::require(m_request >= 0, "Cannot create Python request event");
        int reply[2];
        detail::require(pipe2(reply, O_CLOEXEC) == 0, "Cannot create Python reply pipe");
        m_reply = reply[0];
        const auto request_fd = std::to_string(m_request);
        const auto reply_fd = std::to_string(reply[1]);
        const auto parent = getpid();
        m_child = fork();
        if (m_child == 0)
        {
            close(m_reply);
            if (prctl(PR_SET_PDEATHSIG, SIGKILL) < 0 || getppid() != parent || fcntl(m_request, F_SETFD, 0) < 0 ||
                fcntl(reply[1], F_SETFD, 0) < 0)
            {
                _exit(126);
            }
            int fd = open(diagnostic.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
            if (fd < 0 || dup2(fd, STDERR_FILENO) < 0)
            {
                _exit(126);
            }
            if (fd != STDERR_FILENO)
            {
                close(fd);
            }
            execlp(python, python, "-B", "-c", objective_script, m_folder.c_str(), request_fd.c_str(), reply_fd.c_str(),
                   nullptr);
            _exit(127);
        }
        close(reply[1]);
        detail::require(m_child > 0, "Cannot create Python worker");
    }

    int PythonVariables::stop() noexcept
    {
        if (m_request >= 0)
        {
            while (eventfd_write(m_request, 2) < 0 && errno == EINTR)
            {
            }
            close(m_request);
            m_request = -1;
        }
        if (m_reply >= 0)
        {
            close(m_reply);
            m_reply = -1;
        }
        if (m_child <= 0)
        {
            return -1;
        }
        int status = 0;
        pid_t result;
        do
        {
            result = waitpid(m_child, &status, 0);
        } while (result < 0 && errno == EINTR);
        m_child = -1;
        return result > 0 ? status : -1;
    }

    void PythonVariables::run(const ObjectiveFunction &p_objective, Json p_request)
    {
        for (const auto &[name, variable] : p_objective.m_python)
        {
            p_request["python"][name] = {
                {"source", variable.m_source}, {"function", variable.m_function}, {"steps", variable.m_steps}};
        }
        fs::remove(m_folder / "values.json");
        fs::remove(m_folder / "gradient.npz");
        std::ofstream stream(m_folder / "request.json");
        stream << p_request.dump();
        stream.close();
        detail::require(bool(stream), "Cannot write Python objective request");
        if (m_child < 0)
        {
            start();
        }

        // Only one request can be outstanding. Never read a response before the matching acknowledgement.
        ssize_t count;
        do
        {
            count = eventfd_write(m_request, 1);
        } while (count < 0 && errno == EINTR);
        if (count == 0)
        {
            char reply;
            do
            {
                count = read(m_reply, &reply, 1);
            } while (count < 0 && errno == EINTR);
            if (count == 1 && reply == 'K')
            {
                return;
            }
        }
        const int status = stop();
        if (status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == 127)
        {
            throw std::runtime_error(
                "Python variable requires an interpreter. Set MORPHOPT_PYTHON to its executable path.");
        }
        if (status >= 0 && WIFSIGNALED(status))
        {
            throw std::runtime_error("Python objective terminated by signal " + std::to_string(WTERMSIG(status)));
        }
        std::ifstream errors(m_folder / "error.log");
        std::string message((std::istreambuf_iterator<char>(errors)), {});
        throw std::runtime_error("Python objective failed: " + (message.empty() ? "worker disconnected" : message));
    }

    void PythonVariables::check(const ObjectiveFunction &p_objective)
    {
        if (!p_objective.m_python.empty())
        {
            PythonVariables{}.run(p_objective);
        }
    }

    at::Tensor PythonVariables::evaluate(const ObjectiveFunction &p_objective, const fs::path &p_folder, int p_step,
                                         const torchfea::AssemblyDefinition &p_model, const DesignVariables &p_design,
                                         const at::Tensor &p_leaf, std::map<std::string, double> &p_values)
    {
        const auto number = std::to_string(p_step);
        Json request = {{"model", (p_folder / ("femodel_" + number + ".tfea")).string()},
                        {"fields", Json::array()},
                        {"steps", p_objective.m_steps},
                        {"loads", p_objective.m_loads},
                        {"displacements", Json::object()}};
        for (const auto &step : p_objective.m_steps)
        {
            request["results"].push_back((p_folder / ("result_" + step + "_iter_" + number + ".tres")).string());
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
                for (const auto &[law, material] : element->get_materials())
                {
                    if (const auto *rubber = dynamic_cast<const torchfea::NeoHookeanLnJDefinition *>(material.get()))
                    {
                        field(rubber->m_parameters.m_mu, {"mu", name, block, law});
                        field(rubber->m_parameters.m_kappa, {"kappa", name, block, law});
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
