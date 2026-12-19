#include "optcore/modelparams/materialsparams.h"
#include "shapeopt/surfaces/npz.h"
#include "simp/objectivefuncs/boundarys.h"
#include "simp/objectivefuncs/densityfield.h"
#include "simp/objectivefuncs/sensitivity.h"
#include "simp/objectivefuncs/volfrac.h"
#include "simp/update_simpmaterial.h"

#include <assembly/assembly.h>
#include <part/elements/dimension3/c3d4.h>
#include <topology/fskew_penalty.h>
#include <topology/weighted_material.h>
#include <torch/csrc/autograd/autograd.h>

#include <chrono>
#include <cmath>
#include <numbers>

namespace
{
    using namespace morphopt;

    /// Compare scalar fields independently of debug assertions.
    ///
    /// @param[in] p_value Computed value.
    /// @param[in] p_expected Analytic reference.
    void check(double p_value, double p_expected)
    {
        if (!std::isfinite(p_value) || std::abs(p_value - p_expected) > 1.e-10)
        {
            throw std::runtime_error("SIMP mismatch: " + std::to_string(p_value) + " versus " +
                                     std::to_string(p_expected));
        }
    }

    /// Construct a unit design domain with one cell per axis.
    ///
    /// @return Uniform field with a half-density initial state.
    std::shared_ptr<SIMP_BSPFieldMaterials> material()
    {
        return std::make_shared<SIMP_BSPFieldMaterials>("body", "solid", MaterialModels::NeoHookeanLnJParams{2., 20.},
                                                        1., .01, std::array<double, 6>{0, 1, 0, 1, 0, 1}, 1., 1, 0., 2.,
                                                        8, "C3D4");
    }

    /// Check native integration, RAMP, the optional void penalty, and the adjoint mapping.
    ///
    /// @param[in] p_material Material to bind.
    void check_mapping(const std::shared_ptr<SIMP_BSPFieldMaterials> &p_material)
    {
        const auto nodes = at::tensor({0., 0., 0., 1., 0., 0., 0., 1., 0., 0., 0., 1.}, at::kDouble).view({4, 3});
        torchfea::PartDefinition part(torchfea::PartParameters(nodes), 2);
        part.add_element(torchfea::C3D4Definition({{0, 1, 2, 3}}), "C3D4");
        torchfea::AssemblyDefinition model;
        model.add_part(std::move(part), "solid");
        model.add_instance(torchfea::InstanceDefinition("solid"), "instance");
        p_material->set_materials(model);
        const auto assembly = model.create_component();
        assembly->initialize();
        assembly->prepare();
        const auto samples = p_material->samples(at::kCPU);
        const auto &element =
            dynamic_cast<const torchfea::Element3D &>(assembly->get_part("solid").get_element("C3D4"));
        if (!at::allclose(samples.m_volumes, element.get_weights()))
        {
            throw std::runtime_error("SIMP quadrature differs from the assembled model");
        }
        check(samples.m_volumes.numel(), 4);
        check(samples.m_volumes.sum().item<double>(), 1. / 6);
        check((samples.m_weights.sum(1) - 1).abs().max().item<double>(), 0.);

        auto adjoint = model;
        const auto cps = p_material->obtain_design_sensitivity_vars().requires_grad_(true);
        p_material->modify_assembly(cps, adjoint);
        if (adjoint.get_model_hash() != model.get_model_hash())
        {
            throw std::runtime_error("Differentiating the material changed its solved definition");
        }
        using namespace torchfea::topology;
        const auto &block = *adjoint.get_parts().at("solid")->get_elements().at("C3D4");
        const auto &law = dynamic_cast<const WeightedMaterialDefinition &>(*block.get_materials().at("matrix"));
        const auto ratio = law.m_parameters.m_material_ratio.mean();
        check(ratio.item<double>(), .109);
        check(torch::autograd::grad({ratio}, {cps}).front().sum().item<double>(), .99 * .09);

        p_material->modify_assembly(at::full_like(cps, -4.5), adjoint);
        const auto &solid = dynamic_cast<const torchfea::Element3DDefinition &>(
            *adjoint.get_parts().at("solid")->get_elements().at("C3D4"));
        const auto &energy = dynamic_cast<const FSkewPenaltyDefinition &>(solid.get_energy("void"));
        check(energy.m_parameters.m_penalty_factor.mean().item<double>(), 1.);

        // Linear interpolation of the x coordinate has unit derivative under a rigid x translation.
        auto moving = std::make_shared<torchfea::PartDefinition>(*adjoint.get_parts().at("solid"));
        const auto positions = nodes.clone().requires_grad_(true);
        moving->m_parameters.m_nodes = positions;
        adjoint.set_part(moving, "solid");
        const auto x = at::tensor({0., 0., 0., 0., 1., 1., 1., 1.}, at::kDouble);
        check((samples.evaluate(x) - element.get_gaussian_points().select(-1, 0).flatten()).abs().max().item<double>(),
              0.);
        p_material->modify_assembly(x, adjoint);
        const auto &matrix = adjoint.get_parts().at("solid")->get_elements().at("C3D4")->get_materials().at("matrix");
        const auto mapped = dynamic_cast<const WeightedMaterialDefinition &>(*matrix).m_parameters.m_material_ratio;
        const auto spatial = torch::autograd::grad({mapped.mean()}, {positions}).front();
        const auto density = samples.evaluate(x).sigmoid();
        const auto derivative = .99 * 9 * density * (1 - density) / (1 + 8 * (1 - density)).square();
        check(spatial.select(1, 0).sum().item<double>(), derivative.mean().item<double>());
    }

    /// Verify that the unpenalized density governs volume and that the trial step is bounded.
    ///
    /// @param[in] p_material Uniform field with prepared quadrature.
    /// @param[in] p_folder Temporary checkpoint directory.
    void check_update(const std::shared_ptr<SIMP_BSPFieldMaterials> &p_material, const std::filesystem::path &p_folder)
    {
        UpdaterSIMPMaterial updater(p_material, 4, .35, std::make_unique<FixedUpdate>(2.));
        updater.add_objective(std::make_unique<Sensitivity>());
        updater.add_constraint(std::make_unique<MinValue>(-15., 0., 2));
        updater.add_constraint(std::make_unique<MaxValue>(15., 0., 2));
        updater.add_constraint(std::make_unique<VolFrac>(.4, .4, "C3D4", 100.));
        const auto gradient = at::arange(-4., 4., at::kDouble);
        updater.reinitialize("cpu", gradient);
        const auto trial = at::zeros_like(gradient).requires_grad_(true);
        const auto terms = updater.closure(trial);
        check(terms.at(0).item<double>(), 0.);
        check(terms.at(1).item<double>(), 0.);
        check(terms.at(2).item<double>(), 0.);
        check(terms.at(3).item<double>(), 1.);
        const auto slope = torch::autograd::grad({terms.front()}, {trial}, {}, true).front();
        check((slope - gradient * (.7 / std::numbers::pi)).abs().max().item<double>(), 0.);
        const auto volume_slope = torch::autograd::grad({terms.back()}, {trial}).front();
        check(volume_slope.sum().item<double>(), 5. * .7 / std::numbers::pi);
        check(MinValue(-1., .05, 2).evaluate(at::tensor({-1., 0.}, at::kDouble)).item<double>(), 1.);
        check(MaxValue(1., .05, 2).evaluate(at::tensor({1., 0.}, at::kDouble)).item<double>(), 1.);

        const auto increment = updater.update();
        check(updater.m_constraint_weights.at(2).m_value, 2.);
        if (!(increment.abs().max().item<double>() < .35 && increment.norm().item<double>() > 0))
        {
            throw std::runtime_error("Unexpected SIMP step length");
        }
        check(p_material->obtain_design_sensitivity_vars().abs().max().item<double>(), 0.);
        updater.update_variables(increment);
        check((p_material->obtain_design_sensitivity_vars() - increment).abs().max().item<double>(), 0.);
        updater.save(p_folder, 1);
        const auto lengths = load_npz(p_folder / "step_length_1.npz").at("step_length");
        check(lengths.numel(), 8);
        check(lengths.to(at::kDouble).mean().item<double>(), static_cast<double>(at::Half(.35)));
    }

    /// Verify combined material objectives across a checkpoint boundary.
    ///
    /// @param[in] p_folder Temporary checkpoint directory.
    void check_objectives(const std::filesystem::path &p_folder)
    {
        auto field = material();
        auto make_update = [&]()
        {
            auto updater = std::make_unique<UpdaterSIMPMaterial>(field, 2, .5, std::make_unique<FixedUpdate>());
            updater->add_objective(std::make_unique<QuadraticSensitivity>(2));
            updater->add_objective(std::make_unique<DensityFieldMinimize>(.01));
            return updater;
        };
        const auto zero = field->obtain_design_sensitivity_vars();
        const auto ones = at::ones_like(zero);
        auto first = make_update();
        first->reinitialize("cpu", zero);
        first->save(p_folder, 1);
        field->set_parameters(ones);
        auto resumed = make_update();
        resumed->load(p_folder, 1);
        resumed->reinitialize("cpu", 2 * ones);
        // atan(1) gives a .25 step. The quadratic model of sum(x^2) is exact in this direction.
        check(resumed->closure(ones).front().item<double>(), 8 * (1.25 * 1.25 - 1) + .01 * 121);
        try
        {
            UpdaterSIMPMaterial empty(field, 1, .5, std::make_unique<FixedUpdate>());
            empty.reinitialize("cpu", zero);
            throw std::runtime_error("Updater without a material objective was accepted");
        }
        catch (const std::invalid_argument &)
        {
        }
    }

    /// Verify compact material state and VTK point order after loading.
    ///
    /// @param[in] p_folder Temporary checkpoint directory.
    void check_checkpoint(const std::filesystem::path &p_folder)
    {
        MaterialsParams materials;
        auto current = material();
        materials.add_material(current);
        materials.reinitialize(p_folder, 1);
        const auto cps = at::arange(8, at::kDouble) * .15;
        current->set_parameters(cps);
        const auto grid = current->density_grid();
        const auto moduli = current->get_material_ratio(cps) * 2.;
        check(grid.numel(), 27);
        check(grid[2].item<double>(), moduli[4].item<double>());
        check(grid[18].item<double>(), moduli[1].item<double>());
        materials.save(p_folder, 1);
        materials.reinitialize(p_folder, 2);
        check((current->obtain_design_sensitivity_vars() - cps).abs().max().item<double>(), 0.);

        MaterialsParams restored;
        restored.add_material(material());
        restored.reinitialize(p_folder, 2);
        const auto loaded = restored.interface("body").obtain_design_sensitivity_vars();
        check((loaded - cps.to(at::kHalf).to(at::kDouble)).abs().max().item<double>(), 0.);
    }
}

/// Exercise the SIMP field, reciprocal objective and checkpoint format.
///
/// @return Zero if all analytic checks pass.
int main()
{
    const auto folder =
        std::filesystem::temp_directory_path() /
        ("morphopt_simp_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto field = material();
    check_mapping(field);
    check_update(field, folder);
    check_objectives(folder);
    check_checkpoint(folder);
    std::filesystem::remove_all(folder);
}
