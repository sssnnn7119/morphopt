#include "optcore/controller.h"

#include "optcore/logging.h"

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
        const auto log = p_root / "log";
        this->m_history.m_iteration = History::committed(p_root);
        if (this->m_history.m_iteration > 0)
        {
            this->m_updater.load(log, this->m_history.m_iteration);
        }
        for (int n = 0; n < p_count; ++n)
        {
            m_objfun.m_fe.reset();
            auto record = step(p_root);
            save(log, record);
        }
    }

    Json Controller::step(const fs::path &p_root)
    {
        using Clock = std::chrono::steady_clock;
        const int index = m_history.m_iteration;
        auto info = [](const std::string &message) { log_message("optcore.controller", message); };
        auto t0 = Clock::now();
        info(std::format("\n{}\nStarting optimization step {}...\n{}", std::string(50, '='), index,
                         std::string(50, '=')));
        this->m_params.reinitialize(p_root / "log", index + 1);
        info(std::format("Creating FEA model for iteration {}...", index));
        this->m_objfun.m_fe = this->m_params.create_feamodel();
        auto t1 = Clock::now();
        info(std::format("Performing FEA for iteration {}...", index));
        this->m_solver.solve(*this->m_objfun.m_fe, this->m_params.m_feamodel);
        auto t2 = Clock::now();
        info(std::format("Performing sensitivity analysis for iteration {}...", index));
        const auto folder = p_root / "log/femodel&results";
        m_objfun.save(folder, index + 1, m_params.m_feamodel.m_steps);
        m_objfun.sensitivity_analysis(m_params, folder, index + 1);
        auto t3 = Clock::now();
        info(std::format("Updating surfaces for iteration {}...", index));
        this->m_updater.update();
        this->m_updater.update_variables();
        auto t4 = Clock::now();
        using Seconds = std::chrono::duration<double>;
        Json time = {{"init", Seconds(t1 - t0).count()},
                     {"fea", Seconds(t2 - t1).count()},
                     {"sens", Seconds(t3 - t2).count()},
                     {"update", Seconds(t4 - t3).count()}};
        info(std::format("Iteration: {}", index + 1));
        info(std::format("Loss: {:.6f}", this->m_objfun.m_value));
        info(std::format("Time Breakdown:"));
        info(std::format("  Initialization Time: {:.2f} seconds", Seconds(t1 - t0).count()));
        info(std::format("  FEA Time: {:.2f} seconds", Seconds(t2 - t1).count()));
        info(std::format("  Sensitivity Time: {:.2f} seconds", Seconds(t3 - t2).count()));
        info(std::format("  Update Time: {:.2f} seconds", Seconds(t4 - t3).count()));
        info(std::format("  Total Time: {:.2f} seconds", Seconds(t4 - t0).count()));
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

        save_snapshot(this->m_params, this->m_objfun, p_log, step);
        this->m_history.save(p_log, p_record);
    }
}
