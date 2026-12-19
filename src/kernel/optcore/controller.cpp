#include "optcore/controller.h"

#include "optcore/logging.h"
#include "optcore/python_variable.h"
#include "postprocess/snapshots.h"

#include <chrono>
#include <set>

namespace
{
    /// Index the unique top-level task components.
    ///
    /// @param[in] p_root Problem node.
    /// @return Component nodes keyed by kind.
    morphopt::Json index_nodes(const morphopt::Json &p_root)
    {
        using namespace morphopt::detail;
        require(text(p_root, "kind") == "problem", "Expected problem root");
        const std::set<std::string> kinds{"geometry", "loads", "steps", "materials", "solver", "updater", "objective"};
        auto nodes = morphopt::Json::object();
        for (const auto &node : p_root.at("children"))
        {
            const auto kind = text(node, "kind");
            require(kinds.contains(kind) && !nodes.contains(kind), "Unknown or duplicate component: " + kind);
            nodes[kind] = node;
        }
        return nodes;
    }
}

namespace morphopt
{
    namespace py = pybind11;
    namespace fs = std::filesystem;
    Controller::Controller(const Json &p_task) : Controller(p_task, index_nodes(p_task.at("root")))
    {
    }

    Controller::Controller(const Json &p_task, const Json &p_nodes)
        : m_label(detail::text(p_task, "label")), m_result_folder(detail::text(p_task, "result_folder")),
          m_device(detail::text(p_task, "device")),
          m_restart_per_iteration(detail::count(p_task, "restart_per_iteration")), m_params(p_nodes),
          m_solver(p_nodes.at("solver").at("params"), m_params),
          m_updater(p_nodes.at("updater").at("params"), m_params),
          m_objfun(p_nodes.at("objective").at("params").at("objective_function"), m_params)
    {
        detail::require(!p_task.contains("updater_device"), "Set device in the updater node");
    }

    void Controller::opt_loop(const fs::path &p_root, int p_count)
    {
        PythonVariables::check(this->m_objfun);
        PythonVariables variables(this->m_objfun);
        const auto log = p_root / "log";
        this->m_history.m_iteration = History::committed(p_root);
        if (this->m_history.m_iteration > 0)
        {
            this->m_updater.load(log, this->m_history.m_iteration);
        }
        auto torch = py::module_::import("torch");
        for (int n = 0; n < p_count; ++n)
        {
            this->m_objfun.m_fe = py::none();
            this->m_objfun.m_fe_results = py::none();
            torch.attr("cuda").attr("empty_cache")();
            logger("optcore.controller")
                .attr("info")("Garbage collector: collected %d objects.", py::module_::import("gc").attr("collect")());
            auto record = this->step(p_root, variables);
            this->save(log, record);
            py::module_::import("sys").attr("stdout").attr("flush")();
        }
    }

    Json Controller::step(const fs::path &p_root, const PythonVariables &p_variables)
    {
        using Clock = std::chrono::steady_clock;
        const int index = this->m_history.m_iteration;
        auto info = logger("optcore.controller").attr("info");
        auto t0 = Clock::now();
        info("\n%s\nStarting optimization step %d...\n%s", std::string(50, '='), index, std::string(50, '='));
        this->m_params.reinitialize(p_root / "log", index + 1);
        info("Creating FEA model for iteration %d...", index);
        this->m_objfun.m_fe = this->m_params.create_feamodel(p_root / "cache");
        auto t1 = Clock::now();
        info("Performing FEA for iteration %d...", index);
        this->m_objfun.m_fe_results = this->m_solver.solve(this->m_objfun.m_fe, this->m_params.m_feamodel);
        auto t2 = Clock::now();
        info("Performing sensitivity analysis for iteration %d...", index);
        this->m_objfun.sensitivity_analysis(this->m_params, p_variables);
        auto t3 = Clock::now();
        info("Updating surfaces for iteration %d...", index);
        this->m_updater.update();
        this->m_updater.update_variables();
        auto t4 = Clock::now();
        using Seconds = std::chrono::duration<double>;
        Json time = {{"init", Seconds(t1 - t0).count()},
                     {"fea", Seconds(t2 - t1).count()},
                     {"sens", Seconds(t3 - t2).count()},
                     {"update", Seconds(t4 - t3).count()}};
        info("Iteration: %d", index + 1);
        info("Loss: %.6f", this->m_objfun.m_value);
        info("Time Breakdown:");
        info("  Initialization Time: %.2f seconds", Seconds(t1 - t0).count());
        info("  FEA Time: %.2f seconds", Seconds(t2 - t1).count());
        info("  Sensitivity Time: %.2f seconds", Seconds(t3 - t2).count());
        info("  Update Time: %.2f seconds", Seconds(t4 - t3).count());
        info("  Total Time: %.2f seconds", Seconds(t4 - t0).count());
        info(std::string(50, '-'));
        return {{"iteration", index + 1},
                {"objective", this->m_objfun.m_value},
                {"metrics", this->m_objfun.m_metrics},
                {"time", std::move(time)},
                {"num_elements", this->m_params.m_num_elements},
                {"num_nodes", this->m_params.m_num_nodes},
                {"optimizers", this->m_updater.history_data()}};
    }

    void Controller::save(const fs::path &p_log, const Json &p_record)
    {
        const int step = this->m_history.m_iteration + 1;
        this->m_params.save(p_log, step);
        this->m_updater.save(p_log, step);
        this->m_objfun.save(p_log / "femodel&results", step, this->m_params.m_feamodel.m_steps);
        save_snapshot(this->m_params, this->m_objfun, p_log, step);
        this->m_history.save(p_log, p_record);
    }
}
