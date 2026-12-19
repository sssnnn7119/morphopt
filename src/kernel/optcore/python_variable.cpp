#include "optcore/python_variable.h"
#include "objective_script.h"
#include "optcore/modelparams/fea/spring.h"
#include "optcore/objfunc.h"
#include "shapeopt/surfaces/npz.h"

#include <assembly/loads/spring_rp_point.h>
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
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <numeric>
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
                                         const torchfea::AssemblyDefinition &p_model,
                                         const torchfea::WorkCondition &p_condition, const DesignVariables &p_design,
                                         const at::Tensor &p_leaf, std::map<std::string, double> &p_values)
    {
        const auto number = std::to_string(p_step);
        Json request = {{"model", (p_folder / ("femodel_" + number + ".tfea")).string()},
                        {"fields", Json::array()},
                        {"steps", p_objective.m_steps},
                        {"layouts", Json::object()},
                        {"displacements", Json::object()}};
        for (const auto &step : p_objective.m_steps)
        {
            request["results"].push_back((p_folder / ("result_" + step + "_iter_" + number + ".tres")).string());
        }
        auto &layouts = request["layouts"];
        for (const auto &[name, callback] : p_objective.m_python)
        {
            for (const auto &[load, index] : callback.m_loads)
            {
                if (layouts.contains(load))
                {
                    continue;
                }
                const auto &parameters = p_condition.m_load_parameters.at(load);
                if (parameters->get_type() == torchfea::SpringRpPointDefinition::m_type)
                {
                    layouts[load] = SpringToGround::m_jacobian_columns;
                }
                else
                {
                    std::vector<int64_t> order(parameters->m_values.numel());
                    std::iota(order.begin(), order.end(), int64_t{0});
                    layouts[load] = std::move(order);
                }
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
