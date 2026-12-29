#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace morphopt::model
{
    /// Hardware belongs to the run, independently of the portable .morph definition.
    struct RunDevices
    {
        std::string main = "cpu";
        /// An empty list follows the main device. Repeated entries are distinct threads.
        std::vector<std::string> workers;

        static constexpr int max_workers = 4096;
        static constexpr bool valid_count(int count) { return count >= 1 && count <= max_workers; }
        static bool valid(std::string_view device);
        static std::optional<RunDevices> from_log(const std::filesystem::path &directory);
        int count() const { return workers.empty() ? 1 : int(workers.size()); }
        const std::string &worker(int index) const { return workers.empty() ? main : workers.at(index); }
        std::string &edit_worker(int index);
        bool resize(std::string_view count);
        bool set_workers(const std::string &list);
        std::string worker_list() const;
    };
}
