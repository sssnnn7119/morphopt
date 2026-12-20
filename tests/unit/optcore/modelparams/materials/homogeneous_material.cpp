#include "optcore/modelparams/materials/homogeneous_material.h"
#include "utils/tensor.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/autograd.h>

#include <cmath>
#include <stdexcept>

namespace
{
    using morphopt::HomogeneousMaterial;
    using Models = morphopt::MaterialModels;

    /// Evaluate a constitutive law on one initialized integration point.
    ///
    /// @param[in] p_law Material definition retaining the active design.
    /// @param[in] p_deformation Deformation gradient with one batch and one point.
    /// @return Scalar energy density with the original parameter graph.
    at::Tensor point_energy(const torchfea::api::MaterialDefinition &p_law, const at::Tensor &p_deformation)
    {
        torchfea::api::PartDefinition part(
            torchfea::api::Tensor({0., 0., 0., 1., 0., 0., 0., 1., 0., 0., 0., 1.}, {4, 3}));
        part.set_element("tet", torchfea::api::ElementDefinition::c3d4(std::array<int64_t, 4>{0, 1, 2, 3}, p_law));
        torchfea::api::AssemblyDefinition model;
        model.set_part("body", part);
        torchfea::api::FEAController controller(model);
        controller.initialize();
        auto assembly = controller.get_assembly();
        assembly.prepare();
        const auto point = assembly.get_part("body").get_element("tet").get_material("material_0");
        return morphopt::to_aten(point.strain_energy_density_c3(morphopt::to_torchfea(p_deformation))).sum();
    }

    /// Compare energy sensitivities to independent central differences on a deformed material point.
    ///
    /// @param[in] p_model Declared solid constitutive model.
    /// @param[in] p_type Expected TorchFEA definition type.
    void check_gradient(const Models::MaterialParameters &p_model, std::string_view p_type)
    {
        const HomogeneousMaterial material("rubber", "body", p_model, 1., true);
        const auto design = material.obtain_design_sensitivity_vars().requires_grad_(true);
        const auto deformation = at::tensor({1.15, .2, 0., 0., .86, 0., 0., 0., 1.25}, at::kDouble).view({1, 1, 3, 3});
        auto energy = [&](const at::Tensor &p_values)
        {
            const auto law = Models::create_material(p_model, p_values);
            if (law.get_type() != p_type)
            {
                throw std::runtime_error("Incorrect constitutive law");
            }
            return point_energy(law, deformation);
        };
        const auto gradient = torch::autograd::grad({energy(design)}, {design}).front();
        const auto x = design.detach();
        const double h = 1e-5;
        for (int64_t i = 0; i < x.numel(); ++i)
        {
            auto delta = at::zeros_like(x);
            delta[i] = h;
            const double numeric = (energy(x + delta) - energy(x - delta)).item<double>() / (2 * h);
            const double error = numeric - gradient[i].item<double>();
            if (!std::isfinite(error) || std::abs(error) > 1e-7)
            {
                throw std::runtime_error("Incorrect parameter derivative in " + std::string(p_type));
            }
        }
    }

    /// Verify that a named assignment preserves other block families and their constitutive laws.
    void check_blocks()
    {
        torchfea::api::PartDefinition part(morphopt::to_torchfea(at::zeros({8, 3}, at::kDouble)));
        part.set_element("inner", torchfea::api::ElementDefinition::c3d4(std::array<int64_t, 4>{0, 1, 2, 3}));
        part.set_element("outer",
                         torchfea::api::ElementDefinition::c3d8(std::array<int64_t, 8>{0, 1, 2, 3, 4, 5, 6, 7}));
        torchfea::api::AssemblyDefinition model;
        model.set_part("body", part);
        const HomogeneousMaterial base("fixed", "body", Models::NeoHookeanLnJParams{.5, 5.}, 1.);
        model = base.set_materials(std::move(model));
        const HomogeneousMaterial selected("design", "body", Models::NeoHookeanParams{.4, 4.}, 1., true, "outer");
        const auto design = selected.obtain_design_sensitivity_vars().requires_grad_(true);
        model = selected.modify_assembly(design, std::move(model));
        const auto assigned = model.get_part("body");
        const auto inner = assigned.get_element("inner");
        const auto outer = assigned.get_element("outer");
        const auto law = outer.get_material("material_0");
        if (base.obtain_design_sensitivity_vars().defined() || outer.get_type() != "C3D8" ||
            inner.get_material_count() != 1 || inner.get_material("material_0").get_type() != "NeoHookeanLnJ" ||
            outer.get_material_count() != 1 || law.get_type() != "NeoHookean")
        {
            throw std::runtime_error("Unexpected material block assignment");
        }
        const auto dilation = (at::eye(3, at::kDouble) * 2.).view({1, 1, 3, 3});
        const auto energy = point_energy(law, dilation);
        const auto gradient = torch::autograd::grad({energy}, {design}).front();
        if (!at::allclose(gradient, at::tensor({0., 24.5}, at::kDouble)))
        {
            throw std::runtime_error("Material assignment broke the design graph");
        }
    }
}

/// Exercise all material laws and a mixed mesh with named blocks.
///
/// @return Zero when all checks pass.
int main()
{
    check_gradient(Models::LinearElasticParams{3., .3}, "LinearElastic");
    check_gradient(Models::NeoHookeanParams{.5, 5.}, "NeoHookean");
    check_gradient(Models::NeoHookeanLnJParams{.5, 5.}, "NeoHookeanLnJ");
    check_gradient(Models::MooneyRivlinParams{.5, .1, 5.}, "MooneyRivlin");
    check_gradient(Models::YeohParams{.5, -.1, .02, 5.}, "Yeoh");
    check_gradient(Models::GentParams{.5, 20., 5.}, "Gent");
    check_gradient(Models::ArrudaBoyceParams{.5, 10., 5.}, "ArrudaBoyce");
    check_gradient(Models::OgdenParams{{.5, .15}, {1.5, 2.5}, 5.}, "Ogden");
    check_blocks();
}
