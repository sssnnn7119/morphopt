#include "optcore/solver.h"

/// Verify explicit chains, omitted load cases and duplicate rejection.
///
/// @return Zero for a consistent solver schedule.
int main()
{
    using namespace morphopt;
    FEAParams cases;
    for (const auto *name : {"A", "B", "C", "D"})
    {
        cases.add_step(torchfea::api::WorkCondition(name));
    }
    Solver solver(std::vector<std::vector<std::string>>{{"C", "B"}});
    if (solver.devices("cpu") != std::vector<std::string>{"cpu"} ||
        solver.devices("cuda:1") != std::vector<std::string>{"cuda:1"})
    {
        throw std::runtime_error("Solver kept a stale main device");
    }
    solver.set_devices({"cpu", "cpu"});
    if (solver.devices("cuda:0") != std::vector<std::string>{"cpu", "cpu"})
    {
        throw std::runtime_error("Explicit worker placement was lost");
    }
    solver.configure(cases);
    const std::vector<std::vector<std::string>> expected{{"C", "B"}, {"A"}, {"D"}};
    if (solver.m_task_step_list != expected)
    {
        throw std::runtime_error("Solver lost load case order");
    }
    for (auto groups : std::vector<std::vector<std::vector<std::string>>>{{{"A"}, {"A"}}, {{"missing"}}, {{}}})
    {
        try
        {
            Solver(groups).configure(cases);
            return 1;
        }
        catch (const std::invalid_argument &)
        {
        }
    }
    return 0;
}
