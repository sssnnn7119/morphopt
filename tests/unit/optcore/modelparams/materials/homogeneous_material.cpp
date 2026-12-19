#include "optcore/modelparams/materials/homogeneous_material.h"

#include <part/elements/dimension3/c3d4.h>
#include <part/elements/dimension3/c3d8.h>
#include <torch/csrc/autograd/autograd.h>

#include <cmath>
#include <stdexcept>

namespace
{
    using morphopt::HomogeneousMaterial;
    using Models = morphopt::MaterialModels;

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
            if (law->get_type() != p_type)
            {
                throw std::runtime_error("Incorrect constitutive law");
            }
            const auto point = law->create_component();
            point->prepare();
            return point->strain_energy_density_C3(deformation).sum();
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
        torchfea::PartDefinition part(torchfea::PartParameters(at::zeros({8, 3}, at::kDouble)));
        part.add_element(torchfea::C3D4Definition({{0, 1, 2, 3}}), "inner");
        part.add_element(torchfea::C3D8Definition({{0, 1, 2, 3, 4, 5, 6, 7}}), "outer");
        torchfea::AssemblyDefinition model;
        model.add_part(std::move(part), "body");
        torchfea::FEAController fe(std::move(model));
        const HomogeneousMaterial base("fixed", "body", Models::NeoHookeanLnJParams{.5, 5.}, 1.);
        base.set_materials(fe);
        const HomogeneousMaterial selected("design", "body", Models::NeoHookeanParams{.4, 4.}, 1., true, "outer");
        const auto design = selected.obtain_design_sensitivity_vars().requires_grad_(true);
        selected.modify_assembly(design, fe.get_definition());
        const auto &blocks = fe.get_definition().get_parts().at("body")->get_elements();
        const auto &inner = blocks.at("inner")->get_materials();
        const auto &outer = blocks.at("outer")->get_materials();
        if (base.obtain_design_sensitivity_vars().defined() || blocks.at("outer")->get_type() != "C3D8" ||
            inner.size() != 1 || inner.begin()->second->get_type() != "NeoHookeanLnJ" || outer.size() != 1 ||
            outer.begin()->second->get_type() != "NeoHookean")
        {
            throw std::runtime_error("Unexpected material block assignment");
        }
        const auto point = outer.begin()->second->create_component();
        point->prepare();
        const auto dilation = (at::eye(3, at::kDouble) * 2.).view({1, 1, 3, 3});
        const auto energy = point->strain_energy_density_C3(dilation).sum();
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
