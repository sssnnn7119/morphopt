#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/point_load.h"
#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/fea/spring.h"
#include "optcore/objectivevars/displacement.h"
#include "optcore/objectivevars/nativevariable.h"
#include "optcore/objectivevars/pythonvariable.h"
#include "optcore/task_parser.h"
#include "utils/platform.h"
#include "utils/tensor.h"

#include <torchfea.hpp>
#include <ATen/ATen.h>

#include <iostream>
#include <iomanip>

namespace
{
    /// Native extension with explicit dependence on two independent design blocks.
    struct DesignCost final : morphopt::ScalarVariable
    {
        at::Tensor evaluate(const States &, const morphopt::DesignVariables &design) const override
        {
            return design["geometry/height"].square() * design["materials/material_1"][0];
        }
    };

    /// Verify the task-column convention and derivative through a spring Jacobian.
    ///
    /// @param[in] p_folder Private archive shared with the test callback process.
    void check_spring_jacobian(const std::filesystem::path &p_folder)
    {
        using namespace morphopt;
        Params params;
        auto &fea = *params.m_feamodel;
        fea.add_component(std::make_unique<ReferencePoint>("tip", std::array{0., 0., 0.}, true));
        fea.add_component(
            std::make_unique<ReferencePointBoundaryCondition>("guide", "tip", std::vector<int64_t>{1, 2, 3, 4, 5}));
        fea.add_component(std::make_unique<SpringToGround>("anchor", "tip"));
        fea.add_component(std::make_unique<ConcentratedForce>("force", "tip"));
        using torchfea::api::LoadParameters;
        using torchfea::api::Tensor;
        torchfea::api::WorkCondition step("pull");
        const auto length = Tensor::scalar(1.);
        step.set_load_parameters(
            "anchor", LoadParameters::spring_rp_point(Tensor::scalar(2.), &length, Tensor({1., 0., 0.}, {3})));
        step.set_load_parameters("force", LoadParameters::concentrate_force(Tensor({.2, 0., 0.}, {3})));
        fea.add_step(std::move(step));
        const auto definition = fea.add_to_assembly({});
        torchfea::api::FEAController model(definition);
        model.get_solver().add_step(fea.m_work_conditions.at("pull"));
        model.solve();
        std::vector<torchfea::api::StaticResult> results;
        results.push_back(model.get_solver().get_result("pull"));
        model.save_model(morphopt::detail::utf8(p_folder / "femodel_3.tfea"));
        results.front().save(morphopt::detail::utf8(p_folder / "result_pull_iter_3.tres"));
        // Here ux = Px - x0 - L0 + F/k, so d(ux)/dL0 = -1 and d(ux)/dPx = +1.
        ObjectiveFunction::Variables variables;
        auto callback = std::make_unique<PythonVariable>();
        callback->m_function = "response";
        callback->m_source = "def response(states):\n"
                             "    s = states['pull']\n"
                             "    j = s.jacobian['anchor'][0]\n"
                             "    assert j.shape == (5,) and j[0] == 0 and 'force' not in s.jacobian\n"
                             "    return s.gc[0] * (j[1] + 2*j[2])\n";
        callback->m_steps = {"pull"};
        callback->m_loads = {{"anchor", 1}, {"anchor", 2}};
        variables.emplace("response", std::move(callback));
        // Share column 1 with the first callback and request two other columns only here.
        auto other = std::make_unique<PythonVariable>();
        other->m_function = "check";
        other->m_source = "def check(states):\n"
                          "    s = states['pull']\n"
                          "    j = s.jacobian['anchor'][0]\n"
                          "    assert abs(j[0] + .05) < 1e-10 and j[2] == 0\n"
                          "    assert abs(s.jacobian['force'][0, 0] - .5) < 1e-10\n"
                          "    return s.gc[0] * (j[1] + 1)\n";
        other->m_steps = {"pull"};
        other->m_loads = {{"anchor", 1}, {"anchor", 0}, {"force", 0}};
        variables.emplace("other", std::move(other));
        ObjectiveFunction objective({"pull"}, std::move(variables), "response + other");
        objective.validate(fea);
        const auto design = params.obtain_design_sensitivity_vars();
        const auto bind = [&](torchfea::api::AssemblyDefinition assembly, const DesignVariables &variables)
        { return params.modify_assembly(variables, std::move(assembly)); };
        const auto gradient = objective.design_gradient(model.get_definition(), results, design, bind, p_folder, 3);
        if (std::abs(objective.m_value - .1) > 1e-10 ||
            std::abs(gradient["feamodel/tip"][0].item<double>() + 1.) > 1e-10)
        {
            throw std::runtime_error("Ground spring sensitivity columns differ from the task order");
        }
    }

    /// Compare native and mixed objectives on a wrapped law with an independent element energy.
    ///
    /// @param[in] p_folder Directory containing the one-element pressure fixture.
    /// @param[in,out] p_native Native displacement expression.
    /// @param[in,out] p_mixed Equivalent expression containing a Python variable.
    void check_weighted_law(const std::filesystem::path &p_folder, morphopt::ObjectiveFunction &p_native,
                            morphopt::ObjectiveFunction &p_mixed)
    {
        auto origin =
            torchfea::api::FEAController::load_model(morphopt::detail::utf8(p_folder / "femodel_1.tfea"), {"cpu"});
        morphopt::DesignVariables design;
        design.insert("materials/compound", at::tensor({.35, .1, .02, 4.8, .8, .05}, at::kDouble));
        const auto bind = [](torchfea::api::AssemblyDefinition assembly, const morphopt::DesignVariables &variables)
        {
            using namespace torchfea::api;
            using morphopt::to_torchfea;
            const auto &x = variables["materials/compound"];
            auto part = assembly.get_part("actuator");
            // Quadratic interpolation gives a nonzero Hessian to the skew penalty.
            part.set_order(2);
            const auto rows = part.get_element("C3D4").get_connectivity().copy_indices_to_cpu();
            auto block = ElementDefinition::c3d4(rows);
            const auto law =
                MaterialDefinition::yeoh(to_torchfea(x[0]), to_torchfea(x[1]), to_torchfea(x[2]), to_torchfea(x[3]));
            block.add_material(MaterialDefinition::weighted_material(law, to_torchfea(x[4])), "matrix");
            block.add_energy(ElementEnergyDefinition::f_skew_penalty(to_torchfea(x[5])), "void");
            part.set_element("C3D4", block);
            assembly.set_part("actuator", part);
            return assembly;
        };
        const auto definition = bind(origin.get_definition().clone(), design);
        const auto source = origin.get_solver();
        torchfea::api::FEAController model(definition, source.get_options());
        const auto solver = model.get_solver();
        for (const auto &step : p_native.m_steps)
        {
            model.get_solver().add_step(source.get_step(step));
        }
        model.solve();
        model.save_model(morphopt::detail::utf8(p_folder / "femodel_2.tfea"));
        std::vector<torchfea::api::StaticResult> results;
        for (const auto &step : p_native.m_steps)
        {
            results.push_back(solver.get_result(step));
            results.back().save(morphopt::detail::utf8(p_folder / ("result_" + step + "_iter_2.tres")));
        }
        const auto native = p_native.design_gradient(definition, results, design, bind, p_folder, 2);
        const auto mixed = p_mixed.design_gradient(definition, results, design, bind, p_folder, 2);
        const auto &expected = native["materials/compound"];
        if (!expected.ne(0).all().item<bool>() || !at::allclose(expected, mixed["materials/compound"], 1e-7, 1e-13))
        {
            throw std::runtime_error("Mixed objective lost a weighted material or element energy derivative");
        }
    }
}

/// Compare native and mixed objectives on the same two equilibria.
/// @param[in] p_argc Four for a saved run or ten for the coupled tetrahedron fixture.
/// @param[in] p_argv Program, tasks, fixture directory and optional target and finite difference.
/// @return Zero if all coordinates agree and the height derivative matches the perturbation.
int main(int p_argc, char **p_argv)
{
    try
    {
        if (p_argc != 4 && p_argc != 10)
        {
            throw std::invalid_argument("Expected two tasks, an archive and optionally six reference values");
        }
        auto native = morphopt::TaskParser(p_argv[1]).parse();
        auto mixed = morphopt::TaskParser(p_argv[2]).parse();
        const std::filesystem::path folder = p_argv[3];
        auto model =
            torchfea::api::FEAController::load_model(morphopt::detail::utf8(folder / "femodel_1.tfea"), {"cpu"});
        std::vector<torchfea::api::StaticResult> results;
        for (const auto &step : native.m_params->m_feamodel->m_steps)
        {
            results.push_back(torchfea::api::StaticResult::load(
                morphopt::detail::utf8(folder / ("result_" + step + "_iter_1.tres"))));
        }
        const auto definition = model.get_definition();
        const auto nodes = morphopt::to_aten(definition.get_part("actuator").get_nodes());
        morphopt::DesignVariables design;
        morphopt::ApplyDesign apply;
        if (p_argc == 4)
        {
            design.insert("geometry/actuator", nodes);
            auto extra = native.m_params->obtain_design_sensitivity_vars();
            design.update(extra);
            apply = [&](auto assembly, const auto &vars)
            {
                assembly.set_part_parameters("actuator", morphopt::to_torchfea(vars["geometry/actuator"]));
                morphopt::DesignVariables others;
                for (const auto &item : vars)
                {
                    if (item.key() != "geometry/actuator")
                    {
                        others.insert(item.key(), item.value());
                    }
                }
                return native.m_params->modify_assembly(others, std::move(assembly));
            };
        }
        else
        {
            design.insert("geometry/height", nodes[3][2]);
            design.insert("materials/material_1", at::tensor({0.482, 4.8}, at::kDouble));
            design.insert("feamodel/RP_1", at::tensor({1., 0., 1.}, at::kDouble));
            apply = [&](auto assembly, const auto &vars)
            {
                const auto &height = vars["geometry/height"];
                const auto &material = vars["materials/material_1"];
                auto positions = nodes.clone();
                positions.index_put_({3, 2}, height);
                assembly.set_part_parameters("actuator", morphopt::to_torchfea(positions));
                auto rubber = at::stack({material[0] + 0.1 * (height.square() - 1.), material[1]});
                morphopt::DesignVariables bound;
                bound.insert("materials/material_1", rubber);
                bound.insert("feamodel/RP_1", vars["feamodel/RP_1"]);
                return native.m_params->modify_assembly(bound, std::move(assembly));
            };
        }
        auto a = native.m_objfun->design_gradient(definition, results, design, apply, folder, 1);
        using Objective = morphopt::ObjectiveFunction;
        struct Bending : Objective
        {
            explicit Bending(std::vector<std::string> steps) : Objective(std::move(steps)) {}

            Result objective_function(const States &states, const morphopt::DesignVariables &design) const override
            {
                return rotation_loss(states, design);
            }

            morphopt::Json get_metrics(const Result &result) const override
            {
                return {{"loss", result.m_value.item<double>()}};
            }

            static at::Tensor rotation_loss(const States &states, const morphopt::DesignVariables &)
            {
                auto ry = [](const auto &state)
                {
                    const auto &assembly = state.apply();
                    return morphopt::to_aten(assembly.gc_to_rgc(state.get_gc()))
                        .select(0, assembly.get_rgc_slice("RP_1").first + 4);
                };
                return -ry(states.at("load_case_1")) + ry(states.at("load_case_2"));
            }
        };
        // A compiled objective can replace even a Python node without starting its interpreter.
        auto compiled = morphopt::TaskParser(p_argv[2]).parse(std::make_unique<Bending>(native.m_objfun->m_steps));
        auto bending = Bending::rotation_loss;
        auto cpp = compiled.m_objfun->design_gradient(definition, results, design, apply, folder, 1);
        if (!compiled.m_objfun->m_variables.empty() ||
            std::abs(compiled.m_objfun->m_value - native.m_objfun->m_value) > 1e-10)
        {
            throw std::runtime_error("Compiled objective mismatch");
        }
        auto b = mixed.m_objfun->design_gradient(definition, results, design, apply, folder, 1);
        if (native.m_objfun->m_metrics.size() != 2 || native.m_objfun->m_metrics != mixed.m_objfun->m_metrics ||
            compiled.m_objfun->m_metrics.size() != 2 ||
            compiled.m_objfun->m_metrics.at("loss") != compiled.m_objfun->m_value ||
            compiled.m_objfun->m_metrics.at("objective_0") != compiled.m_objfun->m_value)
        {
            throw std::runtime_error("Expression or scalar callback metrics changed");
        }
        for (const auto &item : a)
        {
            if (!at::allclose(cpp[item.key()], item.value(), 1e-7, 1e-10))
            {
                throw std::runtime_error("Compiled gradient mismatch for " + item.key());
            }
            const auto &actual = b[item.key()];
            std::cout << item.key()
                      << " max gradient deviation = " << (actual - item.value()).abs().max().item<double>() << '\n';
            if (actual.sizes() != item.value().sizes() || !at::allclose(item.value(), actual, 1e-7, 1e-10))
            {
                throw std::runtime_error("Inconsistent design gradient for " + item.key());
            }
        }
        if (mixed.m_objfun->m_variables.size() != 2 ||
            !dynamic_cast<const morphopt::PythonVariable *>(mixed.m_objfun->m_variables.at("positive_ry").get()) ||
            !dynamic_cast<const morphopt::Displacement *>(mixed.m_objfun->m_variables.at("negative_ry").get()) ||
            std::abs(native.m_objfun->m_value - mixed.m_objfun->m_value) > 1e-10)
        {
            throw std::runtime_error("Native and mixed objectives disagree");
        }
        if (p_argc == 4)
        {
            return 0;
        }
        if (std::abs(native.m_objfun->m_value - std::stod(p_argv[4])) > 1e-10)
        {
            throw std::runtime_error("Objective mismatch");
        }
        // Double the objective while recording each variable in reference order.
        auto repeated = morphopt::TaskParser(folder / "repeated.morph").parse();
        const auto twice = repeated.m_objfun->design_gradient(definition, results, design, apply, folder, 1);
        // A bound expression can be supplied directly wherever a C++ objective is accepted.
        Objective doubled(native.m_objfun->m_steps,
                          morphopt::Expression("2 * bend", {"bend"}).bind({{"bend", bending}}));
        const auto doubled_gradient = doubled.design_gradient(definition, results, design, apply, folder, 1);
        if (std::abs(doubled.m_value - repeated.m_objfun->m_value) > 1e-10 || doubled.m_metrics.size() != 1 ||
            doubled.m_metrics.at("objective_0") != compiled.m_objfun->m_value)
        {
            throw std::runtime_error("Expression callback lost its original response in history");
        }
        const auto &metrics = repeated.m_objfun->m_metrics;
        const auto &base = native.m_objfun->m_metrics;
        for (const auto *file : {"observed.morph", "combined.morph"})
        {
            auto task = morphopt::TaskParser(folder / file).parse();
            const auto gradient = task.m_objfun->design_gradient(definition, results, design, apply, folder, 1);
            const auto &row = task.m_objfun->m_metrics;
            if (row.size() != 4 || row.begin().key() != "rotation" || row.at("angle") != base.at("objective_1") ||
                row.at("objective_0") != base.at("objective_0") || row.at("objective_1") != base.at("objective_1") ||
                std::abs(task.m_objfun->m_value - native.m_objfun->m_value) > 1e-10)
            {
                throw std::runtime_error("Incorrect mixed objective or metric order");
            }
            for (const auto &item : a)
            {
                if (!at::allclose(gradient[item.key()], item.value(), 1e-7, 1e-10))
                {
                    throw std::runtime_error("Mixed objective gradient mismatch for " + item.key());
                }
            }
        }
        if (std::abs(repeated.m_objfun->m_value - 2 * native.m_objfun->m_value) > 1e-10 || metrics.size() != 4 ||
            metrics.at("objective_0") != base.at("objective_1") ||
            metrics.at("objective_1") != base.at("objective_0") ||
            metrics.at("objective_2") != base.at("objective_0") || metrics.at("objective_3") != base.at("objective_1"))
        {
            throw std::runtime_error("Repeated expression references changed value or order");
        }
        for (const auto &item : a)
        {
            if (!at::allclose(twice[item.key()], 2 * item.value(), 1e-7, 1e-10) ||
                !at::allclose(doubled_gradient[item.key()], twice[item.key()], 1e-7, 1e-10))
            {
                throw std::runtime_error("Repeated response gradient mismatch for " + item.key());
            }
        }
        // Compare each parsed objective with the same hand-written differentiable expression.
        Objective nonlinear(native.m_objfun->m_steps,
                            [](const Objective::States &states, const morphopt::DesignVariables &)
                            {
                                const auto x = morphopt::Displacement{"load_case_1", "RP_1", 4}(states);
                                const auto y = morphopt::Displacement{"load_case_2", "RP_1", 4}(states);
                                return -(1. + x).pow(8) +
                                       (y.abs() + .25).sqrt() * x.sin().exp() / (1. + .25 * y.cos()) -
                                       (1.5 + (y * x).tan()).log();
                            });
        const auto expected = nonlinear.design_gradient(definition, results, design, apply, folder, 1);
        const auto positive = base.at("objective_0").get<double>();
        const auto negative = base.at("objective_1").get<double>();
        for (const auto &[file, other] :
             {std::pair{"nonlinear.morph", negative}, std::pair{"nonlinear_mixed.morph", negative},
              std::pair{"nonlinear_combined.morph", -2. * negative}})
        {
            auto task = morphopt::TaskParser(folder / file).parse();
            const auto gradient = task.m_objfun->design_gradient(definition, results, design, apply, folder, 1);
            const morphopt::Json raw = {{"objective_0", positive}, {"objective_1", other}, {"objective_2", positive},
                                        {"objective_3", other},    {"objective_4", other}, {"objective_5", positive}};
            if (task.m_objfun->m_metrics != raw || std::abs(task.m_objfun->m_value - nonlinear.m_value) > 1e-10)
            {
                throw std::runtime_error("Incorrect nonlinear objective or metrics in " + std::string(file));
            }
            for (const auto &item : expected)
            {
                if (!at::allclose(gradient[item.key()], item.value(), 1e-7, 1e-10))
                {
                    throw std::runtime_error("Nonlinear gradient mismatch for " + item.key() + " in " + file);
                }
            }
        }
        const auto derivatives = at::stack(
            {a["geometry/height"], a["materials/material_1"][0], a["materials/material_1"][1], a["feamodel/RP_1"][0]});
        for (int i = 0; i < 4; ++i)
        {
            double difference = std::stod(p_argv[5 + i]);
            double derivative = derivatives[i].item<double>();
            std::cout << std::setprecision(12) << "Adjoint = " << derivative << ", finite difference = " << difference
                      << '\n';
            if (std::abs(derivative - difference) > 1e-8 + 1e-5 * std::abs(difference))
            {
                throw std::runtime_error("Coupled design sensitivity mismatch");
            }
        }
        check_weighted_law(folder, *native.m_objfun, *mixed.m_objfun);
        // A native observation is recorded without changing the mixed adjoint.
        mixed.m_objfun->m_observations.emplace_back(
            "height", std::make_unique<morphopt::NativeVariable>(
                          [](const Objective::States &, const morphopt::DesignVariables &vars)
                          { return vars["geometry/height"]; }));
        // The mapped shear modulus depends on both height and the original material coordinate.
        auto &variable = dynamic_cast<morphopt::PythonVariable &>(*mixed.m_objfun->m_variables.at("positive_ry"));
        variable.m_function = "mapped";
        variable.m_source += "\ndef mapped(states):\n"
                             "    part = states['load_case_1'].apply().get_part('actuator')\n"
                             "    return positive_ry(states) + part.get_element('C3D4').get_material().mu.sum()\n";
        int mappings = 0;
        const auto counted_apply = [&](auto assembly, const auto &vars)
        {
            ++mappings;
            return apply(std::move(assembly), vars);
        };
        const auto mapped = mixed.m_objfun->design_gradient(definition, results, design, counted_apply, folder, 1);
        if (mappings != 1)
        {
            throw std::runtime_error("Mixed objective must apply the design exactly once");
        }
        if (std::abs(mixed.m_objfun->m_value - (std::stod(p_argv[4]) - .482)) > 1e-10 ||
            !at::allclose(mapped["geometry/height"], a["geometry/height"] - .2, 1e-8, 1e-10) ||
            !at::allclose(mapped["materials/material_1"], a["materials/material_1"] - at::tensor({1., 0.}, at::kDouble),
                          1e-8, 1e-10))
        {
            throw std::runtime_error("Python callback lost a mapped material derivative");
        }
        // Direct dependence on the original coordinates must add to the equilibrium terms.
        variable.m_function = "direct";
        variable.m_source += "\ndef direct(states, design):\n    return positive_ry(states) + "
                             "design['geometry']['height']**2 * design['materials']['material_1'][0]\n";
        auto direct = mixed.m_objfun->design_gradient(definition, results, design, apply, folder, 1);
        if (mixed.m_objfun->m_metrics.at("height") != design["geometry/height"].item<double>())
        {
            throw std::runtime_error("Native observation missing from mixed history");
        }
        if (!at::allclose(direct["geometry/height"], a["geometry/height"] - 0.964, 1e-8, 1e-10) ||
            !at::allclose(direct["materials/material_1"], a["materials/material_1"] - at::tensor({1., 0.}, at::kDouble),
                          1e-8, 1e-10))
        {
            throw std::runtime_error("Direct design term was not accumulated");
        }
        Objective coupled(
            native.m_objfun->m_steps, [&](const Objective::States &states, const morphopt::DesignVariables &vars)
            { return bending(states, vars) - vars["geometry/height"].square() * vars["materials/material_1"][0]; });
        auto combined = coupled.design_gradient(definition, results, design, apply, folder, 1);
        Objective::Variables variables;
        variables.emplace("positive_ry", std::make_unique<morphopt::Displacement>("load_case_1", "RP_1", 4));
        variables.emplace("negative_ry", std::make_unique<morphopt::Displacement>("load_case_2", "RP_1", 4));
        variables.emplace("cost", std::make_unique<DesignCost>());
        Objective extended(native.m_objfun->m_steps, std::move(variables), "-positive_ry + negative_ry - cost");
        const auto extension = extended.design_gradient(definition, results, design, apply, folder, 1);
        if (std::abs(extended.m_value - coupled.m_value) > 1e-10)
        {
            throw std::runtime_error("Custom native variable value mismatch");
        }
        for (const auto &item : direct)
        {
            if (!at::allclose(extension[item.key()], combined[item.key()], 1e-7, 1e-10))
            {
                throw std::runtime_error("Custom native variable gradient mismatch for " + item.key());
            }
            if (!at::allclose(combined[item.key()], item.value(), 1e-7, 1e-10))
            {
                throw std::runtime_error("Compiled direct gradient mismatch for " + item.key());
            }
        }
        Objective::Variables callbacks;
        auto callback = std::make_unique<morphopt::PythonVariable>(variable);
        auto &response = *callback;
        response.m_source =
            "def direct(states, design):\n    return design['materials']['material_1'].square().sum()\n";
        callbacks.emplace("direct", std::move(callback));
        Objective python_only(native.m_objfun->m_steps, std::move(callbacks), "direct");
        // Two independent callbacks identify the interpreter without affecting the objective.
        morphopt::PythonVariable process;
        process.m_steps = response.m_steps;
        process.m_function = "pid";
        process.m_source = "def pid(states, design):\n"
                           "    import os\n"
                           "    return design['geometry']['height'] * 0 + os.getpid()\n";
        for (const auto *name : {"first", "second"})
        {
            python_only.m_observations.emplace_back(name, std::make_unique<morphopt::PythonVariable>(process));
        }
        auto only = python_only.design_gradient(definition, results, design, apply, folder, 1);
        if (!at::allclose(only["materials/material_1"], 2 * design["materials/material_1"]) ||
            only["geometry/height"].item<double>() != 0.)
        {
            throw std::runtime_error("Design-only gradient mismatch");
        }
        Objective design_only(native.m_objfun->m_steps,
                              [](const Objective::States &, const morphopt::DesignVariables &vars)
                              { return vars["materials/material_1"].square().sum(); });
        const auto direct_only = design_only.design_gradient(definition, results, design, apply, folder, 1);
        for (const auto &item : only)
        {
            if (!at::allclose(direct_only[item.key()], item.value(), 1e-7, 1e-10))
            {
                throw std::runtime_error("Compiled design-only gradient mismatch for " + item.key());
            }
        }
        const auto pid = python_only.m_metrics.at("first");
        if (pid != python_only.m_metrics.at("second"))
        {
            throw std::runtime_error("Python callbacks did not share one interpreter");
        }
        response.m_source = "def direct(states):\n    return states['load_case_1'].jacobian['pressure_1'][0,0]\n";
        response.m_loads = {{"pressure_1", 0}};
        auto jac = python_only.design_gradient(definition, results, design, apply, folder, 1);
        if (pid != python_only.m_metrics.at("first"))
        {
            throw std::runtime_error("Rebinding a callback restarted the interpreter");
        }
        Objective jacobian({"load_case_1"}, [](const Objective::States &states, const morphopt::DesignVariables &)
                           { return morphopt::to_aten(states.at("load_case_1").get_jacobian("pressure_1"))[0][0]; },
                           {"pressure_1"});
        auto cpp_jac = jacobian.design_gradient(definition, results, design, apply, folder, 1);
        // A Python observation can request a column already consumed by a C++ objective.
        response.m_steps = {"load_case_1"};
        jacobian.m_observations.emplace_back("python_jacobian", std::make_unique<morphopt::PythonVariable>(response));
        const auto observed = jacobian.design_gradient(definition, results, design, apply, folder, 1);
        if (jacobian.m_metrics.at("python_jacobian") != jacobian.m_value ||
            !at::allclose(observed["geometry/height"], cpp_jac["geometry/height"], 1e-7, 1e-10))
        {
            throw std::runtime_error("Python observation changed the C++ objective gradient");
        }
        if (!at::allclose(cpp_jac["geometry/height"], jac["geometry/height"], 1e-7, 1e-10))
        {
            throw std::runtime_error("Compiled load Jacobian sensitivity mismatch");
        }
        double reference = std::stod(p_argv[9]);
        const auto actual = jac["geometry/height"].item<double>();
        std::cout << "Jacobian adjoint = " << actual << ", finite difference = " << reference << '\n';
        if (std::abs(actual - reference) > 1e-8 + 1e-5 * std::abs(reference))
        {
            throw std::runtime_error("Load Jacobian sensitivity mismatch");
        }
        check_spring_jacobian(folder);
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
