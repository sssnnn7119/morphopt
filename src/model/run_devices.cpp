#include "run_devices.h"
#include "utils/json.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <sstream>

namespace morphopt::model
{
    bool RunDevices::valid(std::string_view device)
    {
        return device == "cpu" || device == "cuda" ||
               (device.starts_with("cuda:") && device.size() > 5 &&
                device.find_first_not_of("0123456789", 5) == device.npos);
    }

    std::string &RunDevices::edit_worker(int index)
    {
        if (workers.empty())
        {
            workers.push_back(main);
        }
        return workers.at(index);
    }

    bool RunDevices::resize(std::string_view value)
    {
        int size;
        const auto end = value.data() + value.size();
        const auto [p, error] = std::from_chars(value.data(), end, size);
        if (error != std::errc{} || p != end || !valid_count(size))
        {
            return false;
        }
        if (size != count())
        {
            if (workers.empty())
            {
                workers.push_back(main);
            }
            workers.resize(size, "cpu");
        }
        return true;
    }

    bool RunDevices::set_workers(const std::string &list)
    {
        if (list.empty() || list.back() == ',')
        {
            return false;
        }
        std::istringstream stream(list);
        std::vector<std::string> devices;
        for (std::string name; std::getline(stream, name, ',');)
        {
            if (!valid(name) || devices.size() >= max_workers)
            {
                return false;
            }
            devices.push_back(name);
        }
        workers = std::move(devices);
        return true;
    }

    std::string RunDevices::worker_list() const
    {
        std::string list;
        for (const auto &name : workers)
        {
            if (!list.empty())
            {
                list += ',';
            }
            list += name;
        }
        return list;
    }

    std::optional<RunDevices> RunDevices::from_log(const std::filesystem::path &directory)
    {
        std::ifstream log(directory / "log/morphopt.log");
        std::optional<RunDevices> last;
        constexpr std::string_view main_key = ", device: ", workers_key = ", solver devices: ";
        for (std::string line; std::getline(log, line);)
        {
            if (line.find("Start step: ") == line.npos)
            {
                continue;
            }
            const auto a = line.find(main_key), b = line.find(workers_key);
            if (a == line.npos || b == line.npos)
            {
                continue;
            }
            auto device = line.substr(a + main_key.size(), b - a - main_key.size());
            auto names = Json::parse(line.substr(b + workers_key.size()), nullptr, false);
            if (valid(device) && names.is_array() && names.size() <= max_workers &&
                std::ranges::all_of(names, [](const Json &v)
                                    { return v.is_string() && valid(v.get_ref<const std::string &>()); }))
            {
                last = RunDevices{std::move(device), names.get<std::vector<std::string>>()};
            }
        }
        return last;
    }
}
