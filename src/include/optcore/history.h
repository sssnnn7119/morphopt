#pragma once

#include "model/assets.h"

namespace morphopt
{
    /// History rows are committed only after all per-step artifacts are durable.
    struct History
    {
        static constexpr auto task_file = model::restart_file;
        int m_iteration = 0;  ///< Last committed step.
        model::Bundle m_task; ///< Portable task and inputs, empty for compiled tasks.

        /// Create a new archive or prepare an existing one for the selected step.
        ///
        /// @param[in] p_parent Parent directory for new results.
        /// @param[in] p_label Task identifier used in the directory name.
        /// @param[in] p_resume Existing result directory, empty for a new run.
        /// @param[in] p_start_step First one-based step to execute, zero for the next uncommitted step.
        /// @param[in] p_keep_original Copy prior results to a separate run instead of replacing later steps.
        /// @return Absolute path to the run directory.
        std::filesystem::path open(const std::filesystem::path &p_parent, const std::string &p_label,
                                   const std::filesystem::path &p_resume, int p_start_step = 0,
                                   bool p_keep_original = false);

        /// Hold an exclusive directory lock for the duration of an optimization.
        struct RunLock
        {
            /// Acquire the lock before writing the first log message.
            ///
            /// @param[in] p_root Existing result directory.
            explicit RunLock(const std::filesystem::path &p_root);
            RunLock(const RunLock &) = delete;
            RunLock &operator=(const RunLock &) = delete;
            ~RunLock();

        private:
#ifdef _WIN32
            void *m_handle; ///< Exclusive temporary lock file, deleted on close.
#else
            int m_fd; ///< Open directory descriptor.
#endif
        };

        /// Validate the saved rows and count contiguous completed steps.
        ///
        /// @param[in] p_root Run directory.
        /// @return Number of committed steps.
        [[nodiscard]] static int committed(const std::filesystem::path &p_root);

        /// Commit the next row by replacing the history file atomically.
        ///
        /// @param[in] p_log Run log directory.
        /// @param[in] p_record Component observations in CSV column order.
        void save(const std::filesystem::path &p_log, const Json &p_record);
    };
}
