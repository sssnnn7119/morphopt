#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/point_load.h"
#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/fea/spring.h"
#include "optcore/task_parser.h"

#include <controller.h>
#include <part/elements/dimension3/c3d4.h>
#include <part/elements/materials/yeoh.h>
#include <topology/fskew_penalty.h>
#include <topology/weighted_material.h>

#include <iostream>
#include <iomanip>

namespace
{
    /// Verify the task-column convention and derivative through a spring Jacobian.
    ///
    /// @param[in] p_folder Private archive shared with the test callback process.
    void check_spring_jacobian(const std::filesystem::path &p_folder)
    {
        using namespace morphopt;
        Params params;
        auto &fea = params.m_feamodel;
        fea.add_component(std::make_unique<ReferencePoint>("tip", std::array{0., 0., 0.}, true));
        fea.add_component(
            std::make_unique<ReferencePointBoundaryCondition>("guide", "tip", std::vector<int64_t>{1, 2, 3, 4, 5}));
        fea.add_component(std::make_unique<SpringToGround>("anchor", "tip"));
        fea.add_component(std::make_unique<ConcentratedForce>("force", "tip"));
        auto anchor = std::make_shared<torchfea::SpringRpPointParameters>(
            at::tensor(2., at::kDouble), at::tensor(1., at::kDouble), at::tensor({1., 0., 0.}, at::kDouble));
        auto force = std::make_shared<torchfea::ConcentrateForceParameters>(at::tensor({.2, 0., 0.}, at::kDouble));
        fea.add_step({"pull", {{"anchor", anchor}, {"force", force}}});
        torchfea::AssemblyDefinition definition;
        fea.add_to_assembly(definition);
        torchfea::FEAController model(std::move(definition));
        model.get_solver().add_step(fea.m_work_conditions.at("pull"));
        const auto results = model.solve();
        model.save_model(p_folder / "femodel_3.tfea");
        results.front().save(p_folder / "result_pull_iter_3.tres");
        // Here ux = Px - x0 - L0 + F/k, so d(ux)/dL0 = -1 and d(ux)/dPx = +1.
        PythonVariable callback{"response",
                                "def response(states):\n"
                                "    s = states['pull']\n"
                                "    j = s.jacobian['anchor'][0]\n"
                                "    assert j.shape == (5,) and j[0] == 0 and 'force' not in s.jacobian\n"
                                "    return s.gc[0] * (j[1] + 2*j[2])\n",
                                {"pull"},
                                {{"anchor", 1}, {"anchor", 2}}};
        // Share column 1 with the first callback and request two other columns only here.
        PythonVariable other{"check",
                             "def check(states):\n"
                             "    s = states['pull']\n"
                             "    j = s.jacobian['anchor'][0]\n"
                             "    assert abs(j[0] + .05) < 1e-10 and j[2] == 0\n"
                             "    assert abs(s.jacobian['force'][0, 0] - .5) < 1e-10\n"
                             "    return s.gc[0] * (j[1] + 1)\n",
                             {"pull"},
                             {{"anchor", 1}, {"anchor", 0}, {"force", 0}}};
        ObjectiveFunction objective({"pull"}, {{"response", callback}, {"other", other}}, {},
                                    {{'+', "response"}, {'+', "other"}});
        objective.validate(fea);
        const auto design = params.obtain_design_sensitivity_vars();
        const auto bind = [&](torchfea::AssemblyDefinition &assembly, const DesignVariables &variables)
        { params.modify_assembly(variables, assembly); };
        const auto gradient = objective.design_gradient(model.get_definition(), results, design, bind, p_folder, 3);
        if (std::abs(objective.m_value - .1) > 1e-10 ||
            std::abs(gradient["feamodel/tip"][0].item<double>() + 1.) > 1e-10)
        {
            throw std::runtime_error("Ground spring sensitivity columns differ from the task order");
        }
    }

    /// Compare both adjoints on a wrapped law with an independent element energy.
    ///
    /// @param[in] p_folder Directory containing the one-element pressure fixture.
    /// @param[in,out] p_native Native displacement expression.
    /// @param[in,out] p_mixed Equivalent expression containing a Python variable.
    void check_weighted_law(const std::filesystem::path &p_folder, morphopt::ObjectiveFunction &p_native,
                            morphopt::ObjectiveFunction &p_mixed)
    {
        auto model = torchfea::FEAController::load_model(p_folder / "femodel_1.tfea", {at::kCPU});
        morphopt::DesignVariables design;
        design.insert("materials/compound", at::tensor({.35, .1, .02, 4.8, .8, .05}, at::kDouble));
        const auto bind = [](torchfea::AssemblyDefinition &assembly, const morphopt::DesignVariables &variables)
        {
            using namespace torchfea;
            using namespace torchfea::topology;
            const auto &x = variables["materials/compound"];
            auto part = std::make_shared<PartDefinition>(*assembly.get_parts().at("actuator"));
            // Quadratic interpolation gives a nonzero Hessian to the skew penalty.
            part->m_order = 2;
            auto block = std::make_shared<C3D4Definition>(part->get_elements().at("C3D4")->m_elems);
            block->add_material(WeightedMaterialDefinition(YeohDefinition(YeohParameters(x[0], x[1], x[2], x[3])),
                                                           WeightedMaterialParameters(x[4])),
                                "matrix");
            block->add_energy(FSkewPenaltyDefinition(FSkewPenaltyParameters(x[5])), "void");
            part->set_element(std::move(block), "C3D4");
            assembly.set_part(std::move(part), "actuator");
        };
        auto &definition = model->get_definition();
        bind(definition, design);
        const auto results = model->solve();
        model->save_model(p_folder / "femodel_2.tfea");
        for (const auto &result : results)
        {
            result.save(p_folder / ("result_" + result.m_work_condition.m_name + "_iter_2.tres"));
        }
        const auto native = p_native.design_gradient(definition, results, design, bind, p_folder, 2);
        const auto mixed = p_mixed.design_gradient(definition, results, design, bind, p_folder, 2);
        const auto &expected = native["materials/compound"];
        if (!expected.ne(0).all().item<bool>() || !at::allclose(expected, mixed["materials/compound"], 1e-7, 1e-13))
        {
            throw std::runtime_error("Python adjoint lost a weighted material or element energy derivative");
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
        auto model = torchfea::FEAController::load_model(folder / "femodel_1.tfea", {at::kCPU});
        std::vector<torchfea::StaticResult> results;
        for (const auto &step : native.m_params.m_feamodel.m_steps)
        {
            results.push_back(torchfea::StaticResult::load(folder / ("result_" + step + "_iter_1.tres")));
        }
        const auto &definition = model->get_definition();
        const auto &nodes = definition.get_parts().at("actuator")->m_parameters.m_nodes;
        morphopt::DesignVariables design;
        morphopt::ApplyDesign apply;
        if (p_argc == 4)
        {
            design.insert("geometry/actuator", nodes);
            auto extra = native.m_params.obtain_design_sensitivity_vars();
            design.update(extra);
            apply = [&](auto &assembly, const auto &vars)
            {
                assembly.set_part_parameters("actuator", torchfea::PartParameters(vars["geometry/actuator"]));
                morphopt::DesignVariables others;
                for (const auto &item : vars)
                {
                    if (item.key() != "geometry/actuator")
                    {
                        others.insert(item.key(), item.value());
                    }
                }
                native.m_params.modify_assembly(others, assembly);
            };
        }
        else
        {
            design.insert("geometry/height", nodes[3][2]);
            design.insert("materials/material_1", at::tensor({0.482, 4.8}, at::kDouble));
            design.insert("feamodel/RP_1", at::tensor({1., 0., 1.}, at::kDouble));
            apply = [&](auto &assembly, const auto &vars)
            {
                const auto &height = vars["geometry/height"];
                const auto &material = vars["materials/material_1"];
                auto positions = nodes.clone();
                positions.index_put_({3, 2}, height);
                assembly.set_part_parameters("actuator", torchfea::PartParameters(positions));
                auto rubber = at::stack({material[0] + 0.1 * (height.square() - 1.), material[1]});
                morphopt::DesignVariables bound;
                bound.insert("materials/material_1", rubber);
                bound.insert("feamodel/RP_1", vars["feamodel/RP_1"]);
                native.m_params.modify_assembly(bound, assembly);
            };
        }
        auto a = native.m_objfun.design_gradient(definition, results, design, apply, folder, 1);
        using Objective = morphopt::ObjectiveFunction;
        auto bending = [](const Objective::States &states, const morphopt::DesignVariables &)
        {
            auto ry = [](const auto &state)
            {
                const auto &assembly = state.apply();
                return assembly.gc_to_rgc(state.m_gc).select(0, assembly.get_rgc_slice("RP_1").first + 4);
            };
            return -ry(states.at("load_case_1")) + ry(states.at("load_case_2"));
        };
        // A compiled objective can replace even a Python node without starting its interpreter.
        auto compiled = morphopt::TaskParser(p_argv[2]).parse(Objective(native.m_objfun.m_steps, bending));
        auto cpp = compiled.m_objfun.design_gradient(definition, results, design, apply, folder, 1);
        if (!compiled.m_objfun.m_python.empty() ||
            std::abs(compiled.m_objfun.m_value - native.m_objfun.m_value) > 1e-10)
        {
            throw std::runtime_error("Compiled objective mismatch");
        }
        auto b = mixed.m_objfun.design_gradient(definition, results, design, apply, folder, 1);
        if (native.m_objfun.m_metrics.size() != 2 || native.m_objfun.m_metrics != mixed.m_objfun.m_metrics ||
            compiled.m_objfun.m_metrics.size() != 1 ||
            compiled.m_objfun.m_metrics.at("objective_0") != compiled.m_objfun.m_value)
        {
            throw std::runtime_error("Signed expression metrics or scalar callback metrics changed");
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
        if (mixed.m_objfun.m_python.size() != 1 || std::abs(native.m_objfun.m_value - mixed.m_objfun.m_value) > 1e-10)
        {
            throw std::runtime_error("Native and mixed objectives disagree");
        }
        if (p_argc == 4)
        {
            return 0;
        }
        if (std::abs(native.m_objfun.m_value - std::stod(p_argv[4])) > 1e-10)
        {
            throw std::runtime_error("Objective mismatch");
        }
        // Reuse both responses in a different order and double their signed contributions.
        auto repeated = morphopt::TaskParser(folder / "repeated.morph").parse();
        const auto twice = repeated.m_objfun.design_gradient(definition, results, design, apply, folder, 1);
        const auto &metrics = repeated.m_objfun.m_metrics;
        const auto &base = native.m_objfun.m_metrics;
        if (std::abs(repeated.m_objfun.m_value - 2 * native.m_objfun.m_value) > 1e-10 || metrics.size() != 4 ||
            metrics.at("objective_0") != base.at("objective_1") ||
            metrics.at("objective_1") != base.at("objective_0") ||
            metrics.at("objective_2") != base.at("objective_0") || metrics.at("objective_3") != base.at("objective_1"))
        {
            throw std::runtime_error("Repeated expression terms lost their sign or order");
        }
        for (const auto &item : a)
        {
            if (!at::allclose(twice[item.key()], 2 * item.value(), 1e-7, 1e-10))
            {
                throw std::runtime_error("Repeated response gradient mismatch for " + item.key());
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
        check_weighted_law(folder, native.m_objfun, mixed.m_objfun);
        // Direct dependence on the original coordinates must add to the equilibrium terms.
        auto &variable = mixed.m_objfun.m_python.at("positive_ry");
        variable.m_function = "direct";
        variable.m_source += "\ndef direct(states, design):\n    return positive_ry(states) + "
                             "design['geometry']['height']**2 * design['materials']['material_1'][0]\n";
        auto direct = mixed.m_objfun.design_gradient(definition, results, design, apply, folder, 1);
        if (!at::allclose(direct["geometry/height"], a["geometry/height"] - 0.964, 1e-8, 1e-10) ||
            !at::allclose(direct["materials/material_1"], a["materials/material_1"] - at::tensor({1., 0.}, at::kDouble),
                          1e-8, 1e-10))
        {
            throw std::runtime_error("Direct design term was not accumulated");
        }
        Objective coupled(
            native.m_objfun.m_steps, [&](const Objective::States &states, const morphopt::DesignVariables &vars)
            { return bending(states, vars) - vars["geometry/height"].square() * vars["materials/material_1"][0]; });
        auto combined = coupled.design_gradient(definition, results, design, apply, folder, 1);
        for (const auto &item : direct)
        {
            if (!at::allclose(combined[item.key()], item.value(), 1e-7, 1e-10))
            {
                throw std::runtime_error("Compiled direct gradient mismatch for " + item.key());
            }
        }
        variable.m_source =
            "def direct(states, design):\n    return design['materials']['material_1'].square().sum()\n";
        mixed.m_objfun.m_terms = {{'+', "positive_ry"}};
        mixed.m_objfun.m_displacements.clear();
        auto only = mixed.m_objfun.design_gradient(definition, results, design, apply, folder, 1);
        if (!at::allclose(only["materials/material_1"], 2 * design["materials/material_1"]) ||
            only["geometry/height"].item<double>() != 0.)
        {
            throw std::runtime_error("Design-only gradient mismatch");
        }
        Objective design_only(native.m_objfun.m_steps,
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
        variable.m_source = "def direct(states):\n    return states['load_case_1'].jacobian['pressure_1'][0,0]\n";
        variable.m_loads = {{"pressure_1", 0}};
        auto jac = mixed.m_objfun.design_gradient(definition, results, design, apply, folder, 1);
        Objective jacobian({"load_case_1"}, [](const Objective::States &states, const morphopt::DesignVariables &)
                           { return states.at("load_case_1").m_jacobian.at("pressure_1")[0][0]; }, {"pressure_1"});
        auto cpp_jac = jacobian.design_gradient(definition, results, design, apply, folder, 1);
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
