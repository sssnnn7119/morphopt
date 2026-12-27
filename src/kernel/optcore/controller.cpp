#include "optcore/controller.h"

#include "optcore/task_parser.h"
#include "postprocess/snapshots.h"
#include "utils/logging.h"
#include "utils/platform.h"
#include "utils/validation.h"

#include <ATen/Context.h>
#include <ATen/Parallel.h>

#include <chrono>
#include <cstdlib>
#include <format>
#include <iostream>
#include <optional>

namespace morphopt
{
    namespace fs = std::filesystem;

    namespace
    {
        /// Supply native library defaults without overriding launch-time settings.
        bool set_default(const char *p_name, const char *p_value)
        {
            if (std::getenv(p_name))
            {
                return false;
            }
#ifdef _WIN32
            return _putenv_s(p_name, p_value) == 0;
#else
            return setenv(p_name, p_value, 0) == 0;
#endif
        }

        /// Check the requested backend before replacing any committed result.
        ///
        /// @param[in] p_name Main or worker device selected at launch.
        void check_device(const std::string &p_name)
        {
            const at::Device device(p_name);
            detail::require(
                device.is_cpu() ||
                    (device.is_cuda() && static_cast<std::size_t>(std::max<int>(0, device.index())) < at::getNumGPUs()),
                "Unavailable execution device: " + p_name);
        }

        /// Protect every file component derived from the task.
        ///
        /// @param[in] p_name Label, part or step identifier.
        void check_name(const std::string &p_name)
        {
            detail::require(!p_name.empty() && p_name != "." && p_name != ".." &&
                                p_name.find_first_of("/\\\r\n") == std::string::npos &&
                                p_name.find('\0') == std::string::npos,
                            "Invalid archive identifier");
#ifdef _WIN32
            detail::require(p_name.find_first_of("<>:\"|?*") == std::string::npos && !p_name.ends_with('.') &&
                                !p_name.ends_with(' '),
                            "Invalid Windows archive identifier: " + p_name);
#endif
        }
    }

    Controller::Controller(std::string p_label, std::string p_result_folder, std::unique_ptr<Params> p_params,
                           std::unique_ptr<Solver> p_solver, std::unique_ptr<Updaters> p_updater,
                           std::unique_ptr<ObjectiveFunction> p_objective)
        : m_label(std::move(p_label)), m_result_folder(std::move(p_result_folder)), m_params(std::move(p_params)),
          m_solver(std::move(p_solver)), m_updater(std::move(p_updater)), m_objfun(std::move(p_objective))
    {
        detail::require(!m_result_folder.empty(), "Invalid execution settings");
        check_name(m_label);
        detail::require(m_params && m_solver && m_updater && m_objfun, "Incomplete controller definition");
        m_params->initialize();
        detail::require(!m_params->m_geometry->interfaces().empty(), "Missing geometry parts");
        m_params->m_feamodel->validate(*m_params->m_geometry);
        m_params->m_materials->validate(*m_params->m_geometry);
        m_solver->configure(*m_params->m_feamodel);
        m_updater->define_updater(*m_params);
        detail::require(!m_updater->m_updaters.empty(), "Missing updater");
        for (const auto &[name, updater] : m_updater->m_updaters)
        {
            const auto matches = [&](const auto &collection)
            { return collection.has_interface(name) && collection.interface_ptr(name) == updater->target(); };
            detail::require(updater->m_kind == BaseUpdater::Kind::Geometry ? matches(*m_params->m_geometry)
                                                                           : matches(*m_params->m_materials),
                            "Unknown updater target: " + name);
        }
        m_objfun->validate(*m_params->m_feamodel);
        for (const auto &part : m_params->m_geometry->interfaces())
        {
            check_name(part->m_name);
        }
        for (const auto &material : m_params->m_materials->interfaces())
        {
            check_name(material->m_name);
        }
        for (const auto &name : m_params->m_feamodel->m_steps)
        {
            check_name(name);
        }
    }

    Controller Controller::load(const fs::path &p_root)
    {
        auto task = TaskParser(p_root / History::task_file).parse();
        task.m_run_dir = fs::canonical(p_root);
        return task;
    }

    fs::path Controller::optimize(const std::string &p_device, int p_count, int p_start_step, bool p_keep_original)
    {
        detail::require(p_count >= 0 && p_start_step >= 0, "Negative iteration count or start step");
        check_device(p_device);
        const auto workers = m_solver->devices(p_device);
        for (const auto &worker : workers)
        {
            if (worker != p_device)
            {
                check_device(worker);
            }
        }
        // Apply native runtime defaults for direct C++ calls as well as command-line runs.
#ifdef __linux__
        set_default("MKL_THREADING_LAYER", "GNU");
#endif
        if (set_default("OMP_NUM_THREADS", "4"))
        {
            at::set_num_threads(4);
        }

        m_objfun->check_callbacks();
        std::optional<History::RunLock> lock;
        bool prepared = false;
        if (!m_run_dir.empty())
        {
            lock.emplace(m_run_dir);
            const auto last = History::committed(m_run_dir);
            detail::require(p_start_step <= last + 1, "Start step exceeds the last available checkpoint");
            const int previous = p_start_step ? p_start_step - 1 : last;
            detail::require(!m_history.m_iteration || m_history.m_iteration == previous,
                            "Load a fresh controller before switching to a different checkpoint");
            if (previous > 0)
            {
                const auto source = m_run_dir / "log";
                m_updater->load(source, previous);
                // Read the selected design before discarding any later results.
                if (previous < last)
                {
                    m_params->reinitialize(source, previous + 1);
                    prepared = true;
                }
            }
        }
        const auto root = m_history.open(m_result_folder, m_label, m_run_dir, p_start_step, p_keep_original);
        if (root != m_run_dir)
        {
            lock.emplace(root);
            m_run_dir = root;
        }
        const auto log = root / "log";
        // Clear stale requests under the run lock before announcing this session.
        const auto stop = log / ".stop-after-step";
        fs::remove(stop);
        std::cout << "Result: " << detail::utf8(root) << std::endl;
        open_log(log);
        try
        {
            log_message("optcore.controller", std::format("Start step: {}, device: {}, solver devices: {}",
                                                          m_history.m_iteration + 1, p_device, Json(workers).dump()));
            for (int n = 0; p_count == 0 || n < p_count; ++n)
            {
                m_objfun->m_fe.reset();
                save(log, step(p_device, prepared && n == 0));
                if (fs::remove(stop))
                {
                    log_message("optcore.controller", "Stopped after checkpoint.");
                    break;
                }
            }
        }
        catch (const std::exception &error)
        {
            log_message("optcore.controller", error.what(), "ERROR");
            throw;
        }
        return root;
    }

    Json Controller::step(const std::string &p_device, bool p_prepared)
    {
        using Clock = std::chrono::steady_clock;
        const int index = m_history.m_iteration;
        auto info = [](const std::string &message) { log_message("optcore.controller", message); };
        auto t0 = Clock::now();
        info(std::format("\n{}\nStarting optimization step {}...\n{}", std::string(50, '='), index,
                         std::string(50, '=')));
        if (!p_prepared)
        {
            m_params->reinitialize(m_run_dir / "log", index + 1);
        }
        info(std::format("Creating FEA model for iteration {}...", index));
        auto model = m_params->create_feamodel();
        auto t1 = Clock::now();
        info(std::format("Performing FEA for iteration {}...", index));
        m_objfun->m_fe = m_solver->solve(std::move(model), *m_params->m_feamodel, p_device);
        auto t2 = Clock::now();
        info(std::format("Performing sensitivity analysis for iteration {}...", index));
        const auto folder = m_run_dir / "log/femodel&results";
        m_objfun->save(folder, index + 1, m_params->m_feamodel->m_steps);
        const auto gradients = m_objfun->sensitivity_analysis(*m_params, folder, index + 1);
        const auto sensitivity_done = Clock::now();
        save_snapshot(*m_params, *m_objfun, m_run_dir / "log", index + 1);
        auto t3 = Clock::now();
        info(std::format("Updating surfaces for iteration {}...", index));
        m_updater->update(gradients, p_device);
        m_updater->update_variables();
        auto t4 = Clock::now();
        using Seconds = std::chrono::duration<double>;
        const auto init_time = Seconds(t1 - t0).count();
        const auto fea_time = Seconds(t2 - t1).count();
        const auto sens_time = Seconds(sensitivity_done - t2).count();
        const auto update_time = Seconds(t4 - t3).count();
        info(std::format("Iteration: {}", index + 1));
        info(std::format("Loss: {:.6f}", m_objfun->m_value));
        info("Time Breakdown:");
        info(std::format("  Initialization Time: {:.2f} seconds", init_time));
        info(std::format("  FEA Time: {:.2f} seconds", fea_time));
        info(std::format("  Sensitivity Time: {:.2f} seconds", sens_time));
        info(std::format("  Update Time: {:.2f} seconds", update_time));
        info(std::format("  Total Time: {:.2f} seconds", Seconds((sensitivity_done - t0) + (t4 - t3)).count()));
        info(std::string(50, '-'));
        return {{"iteration", index + 1},
                {"objective", m_objfun->m_value},
                {"metrics", m_objfun->m_metrics},
                {"time", {{"init", init_time}, {"fea", fea_time}, {"sens", sens_time}, {"update", update_time}}},
                {"num_elements", m_params->m_num_elements},
                {"num_nodes", m_params->m_num_nodes},
                {"optimizers", m_updater->history_data()}};
    }

    void Controller::save(const fs::path &p_log, const Json &p_record)
    {
        const int step = this->m_history.m_iteration + 1;
        m_params->save(p_log, step);
        m_updater->save(p_log, step);
        this->m_history.save(p_log, p_record);
    }
}
