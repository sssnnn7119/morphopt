#include "optcore/history.h"

#include <fstream>
#include <optional>
#include <random>

/// Verify exclusive access, selective rewind and contiguous history commits.
///
/// @return Zero when an interrupted save and malformed history are handled safely.
int main()
{
    namespace fs = std::filesystem;
    using namespace morphopt;
    const auto parent = fs::temp_directory_path() / ("morphopt-归档 " + std::to_string(std::random_device{}()));
    History history;
    const auto root = history.open(parent, "example", {});
    const auto log = root / "log";
#ifdef _WIN32
    const auto binary = root / "scripts/morphopt/morphopt.exe";
#else
    const auto binary = root / "scripts/morphopt/morphopt";
#endif
    if (!fs::is_regular_file(binary) || !fs::is_regular_file(root / "Open MorphOpt.cmd") ||
        !fs::is_regular_file(root / "Open MorphOpt.desktop") || !fs::is_regular_file(root / "Open MorphOpt.command"))
    {
        return 1;
    }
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
    std::optional<History::RunLock> resumed(std::in_place, root);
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
    if (fs::exists(log / "params"))
    {
        return 1;
    }
    const auto views = log / "views";
    std::ofstream(views / "iteration_000001.vtm") << "keep";
    std::ofstream(views / "iteration_000002.vtm") << "replace";
    std::ofstream(views / "note_2.vtm") << "user file";
    const fs::path first = "log/geometry/actuator/Surface-0_iter-1.cpgeo";
    const fs::path second = "log/geometry/actuator/Surface-0_iter-2.cpgeo";
    fs::create_directories(root / first.parent_path());
    std::ofstream(root / first) << "keep";
    std::ofstream(root / second) << "replace";
    const auto branch = restored.open({}, "example", root, 2, true);
    if (branch == root || History::committed(root) != 2 || History::committed(branch) != 1 ||
        !fs::exists(branch / first) || fs::exists(branch / second) || !fs::exists(root / second) ||
        !fs::exists(branch / "log/views/iteration_000001.vtm") ||
        fs::exists(branch / "log/views/iteration_000002.vtm") || fs::exists(branch / "log/views/note_2.vtm") ||
        fs::exists(branch / "log/params"))
    {
        return 1;
    }
    if (restored.open({}, "example", root, 2) != root || History::committed(root) != 1 || !fs::exists(root / first) ||
        fs::exists(root / second) || !fs::exists(views / "iteration_000001.vtm") ||
        fs::exists(views / "iteration_000002.vtm") || !fs::exists(views / "note_2.vtm"))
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
        resumed.reset();
        fs::remove_all(parent);
        return 0;
    }
}
