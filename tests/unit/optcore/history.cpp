#include "optcore/history.h"

#include <fstream>
#include <random>

/// Verify exclusive access, selective rewind and contiguous history commits.
///
/// @return Zero when an interrupted save and malformed history are handled safely.
int main()
{
    namespace fs = std::filesystem;
    using namespace morphopt;
    const auto parent = fs::temp_directory_path() / ("morphopt-history-" + std::to_string(std::random_device{}()));
    History history;
    const auto root = history.open(parent, "example", {});
    const auto log = root / "log";
    {
        History::RunLock lock(root);
        try
        {
            History::RunLock concurrent(root);
            return 1;
        }
        catch (const std::runtime_error &)
        {
        }
    }
    History restored;
    if (restored.open({}, "example", root) != root)
    {
        return 1;
    }
    History::RunLock resumed(root);
    for (int step = 1; step <= 2; ++step)
    {
        std::ofstream(log / "history_record.csv.tmp") << "partial";
        if (History::committed(root) != step - 1)
        {
            return 1;
        }
        history.save(log, {{"iteration", step},
                           {"objective", -1.},
                           {"metrics", {{"a,b", 1.5}}},
                           {"time", Json::object()},
                           {"num_elements", 5},
                           {"num_nodes", 8},
                           {"optimizers", Json::object()}});
        if (fs::exists(log / "history_record.csv.tmp") || History::committed(root) != step)
        {
            return 1;
        }
    }
    std::ofstream(log / "params/1.jpg") << "keep";
    std::ofstream(log / "params/2.jpg") << "replace";
    std::ofstream(log / "params/note_2.jpg") << "user file";
    const auto branch = restored.open({}, "example", root, 2, true);
    if (branch == root || History::committed(root) != 2 || History::committed(branch) != 1 ||
        !fs::exists(branch / "log/params/1.jpg") || fs::exists(branch / "log/params/2.jpg"))
    {
        return 1;
    }
    if (restored.open({}, "example", root, 2) != root || History::committed(root) != 1 ||
        !fs::exists(log / "params/1.jpg") || fs::exists(log / "params/2.jpg") || !fs::exists(log / "params/note_2.jpg"))
    {
        return 1;
    }
    std::ofstream(log / "history_record.csv", std::ios::app) << "4,0,{}, {},5,8,{}\n";
    try
    {
        (void)History::committed(root);
        return 1;
    }
    catch (const std::invalid_argument &)
    {
        fs::remove_all(parent);
        return 0;
    }
}
