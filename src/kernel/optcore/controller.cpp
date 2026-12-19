#include "optcore/controller.h"

#include "optcore/logging.h"

#include "postprocess/snapshots.h"

#include <chrono>

namespace morphopt
{
    namespace fs = std::filesystem;

    Controller::Controller(std::string p_label, std::string p_result_folder, std::string p_device, Params p_params,
                           Solver p_solver, Updaters p_updater, ObjectiveFunction p_objective)
        : m_label(std::move(p_label)), m_result_folder(std::move(p_result_folder)), m_device(std::move(p_device)),
          m_params(std::move(p_params)), m_solver(std::move(p_solver)), m_updater(std::move(p_updater)),
          m_objfun(std::move(p_objective))
    {
        detail::require(!m_label.empty() && !m_result_folder.empty() && !m_device.empty(),
                        "Invalid execution settings");
        detail::require(!m_params.m_geometry.interfaces().empty(), "Missing geometry parts");
        m_params.m_feamodel.validate(m_params.m_geometry);
        m_params.m_materials.validate(m_params.m_geometry);
        m_solver.configure(m_params.m_feamodel);
        detail::require(!m_updater.m_geometry.empty(), "Missing geometry updater");
        for (const auto &[name, updater] : m_updater.m_geometry)
        {
            detail::require(m_params.m_geometry.has_interface(name) &&
                                m_params.m_geometry.interface_ptr(name) == updater->target(),
                            "Unknown updater part: " + name);
        }
        m_objfun.validate(m_params.m_feamodel);
    }

    void Controller::opt_loop(const fs::path &p_root, int p_count)
    {
        const auto log = p_root / "log";
        this->m_history.m_iteration = History::committed(p_root);
        if (this->m_history.m_iteration > 0)
        {
            this->m_updater.load(log, this->m_history.m_iteration);
        }
        for (int n = 0; p_count == 0 || n < p_count; ++n)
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
        const auto gradients = m_objfun.sensitivity_analysis(m_params, folder, index + 1);
        auto t3 = Clock::now();
        info(std::format("Updating surfaces for iteration {}...", index));
        this->m_updater.update(gradients);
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
