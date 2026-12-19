#pragma once

#include "optcore/task.h"

#include <filesystem>
#include <string>

namespace morphopt
{
    /// History rows are committed only after all per-step artifacts are durable.
    struct History
    {
        int m_iteration = 0; ///< Last committed step.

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

    namespace detail
    {
        /// Encode an ordered JSON value using the archive's Python formatting.
        ///
        /// @param[in] p_value History cell or checkpoint.
        /// @return Text preserving Python number formatting.
        std::string encode(const Json &p_value);

        /// Atomically publish a complete result file.
        ///
        /// @param[in] p_path Destination file.
        /// @param[in] p_content Complete contents.
        void publish(const std::filesystem::path &p_path, const std::string &p_content);
    }
}
