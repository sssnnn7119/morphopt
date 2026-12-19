#include "optcore/python_variable.h"
#include "objective_script.h"
#include "shapeopt/surfaces/npz.h"

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace morphopt
{
    namespace fs = std::filesystem;
    namespace
    {
        /// Keep request and response files private to one synchronous child.
        struct Exchange
        {
            fs::path m_folder;

            /// Create a distinct directory so failed jobs cannot return stale gradients.
            Exchange()
            {
                auto name = (fs::temp_directory_path() / "morphopt-XXXXXX").string();
                detail::require(mkdtemp(name.data()) != nullptr, "Cannot create Python exchange directory");
                m_folder = name;
            }

            /// Remove only the files belonging to this evaluation.
            ~Exchange()
            {
                std::error_code error;
                fs::remove_all(m_folder, error);
            }

            /// Execute the embedded helper using the selected Python executable.
            /// @param[in] p_objective Custom functions to validate or evaluate.
            /// @param[in] p_request Optional model and result paths.
            void run(const ObjectiveFunction &p_objective, Json p_request = Json::object()) const
            {
                for (const auto &[name, variable] : p_objective.m_python)
                {
                    p_request["python"][name] = {
                        {"source", variable.m_source}, {"function", variable.m_function}, {"steps", variable.m_steps}};
                }
                const auto input = m_folder / "request.json", diagnostic = m_folder / "error.log";
                std::ofstream stream(input);
                stream << p_request.dump();
                stream.close();
                detail::require(bool(stream), "Cannot write Python objective request");
                const char *python = std::getenv("MORPHOPT_PYTHON");
                if (!python || !*python)
                {
                    python = "python3";
                }
                const auto parent = getpid();
                const auto child = fork();
                detail::require(child >= 0, "Cannot create Python worker");
                if (child == 0)
                {
                    if (prctl(PR_SET_PDEATHSIG, SIGTERM) < 0 || getppid() != parent)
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
                    execlp(python, python, "-B", "-c", objective_script, m_folder.c_str(), nullptr);
                    _exit(127);
                }
                int status = 0;
                while (waitpid(child, &status, 0) < 0)
                {
                    if (errno != EINTR)
                    {
                        throw std::runtime_error("Cannot wait for Python worker");
                    }
                }
                if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
                {
                    return;
                }
                if (WIFEXITED(status) && WEXITSTATUS(status) == 127)
                {
                    throw std::runtime_error(
                        "Python variable requires an interpreter. Set MORPHOPT_PYTHON to its executable path.");
                }
                if (WIFSIGNALED(status))
                {
                    throw std::runtime_error("Python objective terminated by signal " +
                                             std::to_string(WTERMSIG(status)));
                }
                std::ifstream errors(diagnostic);
                std::string message((std::istreambuf_iterator<char>(errors)), {});
                throw std::runtime_error("Python objective failed: " + message);
            }
        };
    }

    void PythonVariables::check(const ObjectiveFunction &p_objective)
    {
        if (!p_objective.m_python.empty())
        {
            Exchange{}.run(p_objective);
        }
    }

    at::Tensor PythonVariables::evaluate(const ObjectiveFunction &p_objective, const fs::path &p_folder, int p_step,
                                         const std::string &p_part, std::map<std::string, double> &p_values)
    {
        Exchange files;
        const auto number = std::to_string(p_step);
        Json request = {{"model", (p_folder / ("femodel_" + number + ".tfea")).string()},
                        {"part", p_part},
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
        files.run(p_objective, std::move(request));
        std::ifstream values(files.m_folder / "values.json");
        Json::parse(values).get_to(p_values);
        return load_npz(files.m_folder / "gradient.npz").at("gradient");
    }
}
