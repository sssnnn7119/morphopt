#include "opt_runner.h"

#include <iostream>
#include <iomanip>

/// Compare native and mixed objectives on the same two equilibria.
/// @param[in] p_argc Four for a saved run or six for the tetrahedron fixture.
/// @param[in] p_argv Program, tasks, fixture directory and optional target and finite difference.
/// @return Zero if all coordinates agree and the height derivative matches the perturbation.
int main(int p_argc, char **p_argv)
{
    try
    {
        auto native = morphopt::load_task(p_argv[1]);
        auto mixed = morphopt::load_task(p_argv[2]);
        const std::filesystem::path folder = p_argv[3];
        auto model = torchfea::FEAController::load_model(folder / "femodel_1.tfea", {at::kCPU});
        std::vector<torchfea::StaticResult> results;
        for (const auto &step : native.m_params.m_feamodel.m_steps)
        {
            results.push_back(torchfea::StaticResult::load(folder / ("result_" + step + "_iter_1.tres")));
        }
        auto a = native.m_objfun.design_gradient(model->get_definition(), results, "actuator", folder, 1);
        auto b = mixed.m_objfun.design_gradient(model->get_definition(), results, "actuator", folder, 1);
        std::cout << std::setprecision(15) << "Native = " << native.m_objfun.m_value
                  << ", mixed = " << mixed.m_objfun.m_value
                  << ", max gradient deviation = " << (a - b).abs().max().item<double>() << '\n';
        if (mixed.m_objfun.m_python.size() != 1 || !at::allclose(a, b, 1e-7, 1e-10) ||
            std::abs(native.m_objfun.m_value - mixed.m_objfun.m_value) > 1e-10)
        {
            throw std::runtime_error("Native and mixed objectives disagree");
        }
        if (p_argc == 4)
        {
            return 0;
        }
        double target = std::stod(p_argv[4]), difference = std::stod(p_argv[5]);
        double derivative = a[3][2].item<double>();
        std::cout << "Adjoint = " << derivative << ", finite difference = " << difference << '\n';
        if (std::abs(native.m_objfun.m_value - target) > 1e-10 ||
            std::abs(derivative - difference) > 1e-8 + 1e-5 * std::abs(difference))
        {
            throw std::runtime_error("Objective or sensitivity mismatch");
        }
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
