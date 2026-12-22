#include "simp/simpmaterial.h"

#include "utils/bsp_basis.h"
#include "utils/npz.h"
#include "utils/tensor.h"
#include "utils/validation.h"

#include <ATen/ATen.h>

#include <algorithm>
#include <cmath>

namespace morphopt
{
    namespace
    {

        std::filesystem::path archive_path(const std::filesystem::path &p_folder, int p_step)
        {
            return p_folder / ("simp_material_iter_" + std::to_string(p_step) + ".npz");
        }
    }

    SIMP_BSPFieldMaterials::SIMP_BSPFieldMaterials(std::string p_name, std::string p_part_name,
                                                   MaterialModels::MaterialParameters p_model, double p_density,
                                                   double p_simp_ratio_min, std::array<double, 6> p_bounding_box,
                                                   double p_simp_field_resolution, int p_degree, double p_initial_ratio,
                                                   double p_voidpenalfactor, int p_materialpenalty,
                                                   std::string p_elementname)
        : BaseMaterial(std::move(p_name), std::move(p_part_name), std::move(p_model), p_density,
                       std::move(p_elementname)),
          m_bounding_box(p_bounding_box), m_simp_ratio_min(p_simp_ratio_min), m_degree(p_degree),
          m_voidpenalfactor(p_voidpenalfactor), m_materialpenalty(p_materialpenalty)
    {
        this->validate_interpolation();
        detail::require(p_degree > 0 && p_simp_field_resolution > 0, "Invalid SIMP interpolation parameters");
        for (int axis = 0; axis < 3; ++axis)
        {
            const auto extent = p_bounding_box[2 * axis + 1] - p_bounding_box[2 * axis];
            this->m_bsp_size[axis] = static_cast<int64_t>(extent / p_simp_field_resolution) + 1;
            detail::require(this->m_bsp_size[axis] > p_degree, "Too few SIMP controls for requested spline degree");
        }
        this->m_cps = at::full(this->m_bsp_size, p_initial_ratio, at::kDouble).flatten();
    }

    SIMP_BSPFieldMaterials::SIMP_BSPFieldMaterials(std::string p_name, std::string p_part_name,
                                                   MaterialModels::MaterialParameters p_model, double p_density,
                                                   double p_simp_ratio_min,
                                                   const std::filesystem::path &p_initial_field,
                                                   double p_voidpenalfactor, int p_materialpenalty,
                                                   std::string p_elementname)
        : SIMP_BSPFieldMaterials(std::move(p_name), std::move(p_part_name), std::move(p_model), p_density,
                                 p_simp_ratio_min, detail::read_simp_field(p_initial_field), p_voidpenalfactor,
                                 p_materialpenalty, std::move(p_elementname))
    {
    }

    SIMP_BSPFieldMaterials::SIMP_BSPFieldMaterials(std::string p_name, std::string p_part_name,
                                                   MaterialModels::MaterialParameters p_model, double p_density,
                                                   double p_simp_ratio_min, const detail::SimpField &p_field,
                                                   double p_voidpenalfactor, int p_materialpenalty,
                                                   std::string p_elementname)
        : BaseMaterial(std::move(p_name), std::move(p_part_name), std::move(p_model), p_density,
                       std::move(p_elementname)),
          m_bounding_box(p_field.m_bounds), m_bsp_size(p_field.m_size), m_simp_ratio_min(p_simp_ratio_min),
          m_degree(p_field.m_degree), m_voidpenalfactor(p_voidpenalfactor), m_materialpenalty(p_materialpenalty),
          m_cps(at::tensor(p_field.m_controls, at::kDouble))
    {
        this->validate_interpolation();
    }

    void SIMP_BSPFieldMaterials::validate_interpolation() const
    {
        detail::require(m_simp_ratio_min >= 0 && m_simp_ratio_min <= 1 && m_materialpenalty >= 0 &&
                            m_voidpenalfactor >= 0,
                        "Invalid SIMP interpolation parameters");
    }

    void SIMP_BSPFieldMaterials::reinitialize(const std::filesystem::path &p_folder, int p_step)
    {
        if (!this->m_initialized && p_step > 1)
        {
            const auto checkpoint = detail::read_simp_field(archive_path(p_folder, p_step - 1));
            detail::require(checkpoint.m_size == this->m_bsp_size && checkpoint.m_degree == this->m_degree &&
                                checkpoint.m_bounds == this->m_bounding_box,
                            "SIMP checkpoint grid differs from the configured field");
            this->m_cps = at::tensor(checkpoint.m_controls, at::kDouble);
        }
        this->m_initialized = true;
    }

    void SIMP_BSPFieldMaterials::save(const std::filesystem::path &p_folder, int p_step) const
    {
        std::filesystem::create_directories(p_folder);
        save_npz(archive_path(p_folder, p_step), {{"cps", this->m_cps.view({-1, 1}).to(at::kHalf)},
                                                  {"bsp_size", at::tensor(this->m_bsp_size, at::kLong)},
                                                  {"bounding_box", at::tensor(this->m_bounding_box, at::kDouble)},
                                                  {"degree", at::tensor({this->m_degree}, at::kLong)},
                                                  {"density", at::tensor({this->m_density}, at::kDouble)}});
    }

    void SIMP_BSPFieldMaterials::set_parameters(const at::Tensor &p_cps)
    {
        this->m_cps = p_cps.detach().reshape_as(this->m_cps).to(this->m_cps.options());
    }

    at::Tensor SIMP_BSPFieldMaterials::get_material_ratio(const at::Tensor &p_field) const
    {
        const auto rho = p_field.sigmoid();
        const auto ramp = rho / (1 + this->m_materialpenalty * (1 - rho));
        return ramp * (1 - this->m_simp_ratio_min) + this->m_simp_ratio_min;
    }

    at::Tensor SIMP_BSPFieldMaterials::Samples::evaluate(const at::Tensor &p_cps) const
    {
        const auto values = p_cps.index_select(0, this->m_indices.flatten()).view_as(this->m_weights);
        return (values * this->m_weights).sum(1);
    }

    SIMP_BSPFieldMaterials::Samples SIMP_BSPFieldMaterials::basis(const at::Tensor &p_points) const
    {
        const int64_t side = this->m_degree + 1;
        const auto count = p_points.size(0), support = side * side * side;
        Samples result{at::empty({count, support}, at::kLong), at::empty({count, support}, at::kDouble), {}};
        const auto points = p_points.cpu().contiguous();
        const auto coordinates = points.accessor<double, 2>();
        auto *indices = result.m_indices.data_ptr<int64_t>();
        auto *weights = result.m_weights.data_ptr<double>();
        at::Tensor derivatives;
        double *slopes = nullptr;
        if (points.requires_grad())
        {
            derivatives = at::empty({count, support, 3}, at::kDouble);
            slopes = derivatives.data_ptr<double>();
        }

        std::array<BspBasis, 3> axes;
        const auto &[x, y, z] = axes;
        for (int64_t row = 0; row < count; ++row)
        {
            for (int d = 0; d < 3; ++d)
            {
                axes[d].evaluate(coordinates[row][d], this->m_bounding_box[2 * d], this->m_bounding_box[2 * d + 1],
                                 this->m_bsp_size[d], this->m_degree);
            }
            for (int64_t i = 0; i < side; ++i)
            {
                for (int64_t j = 0; j < side; ++j)
                {
                    const auto base = ((x.m_first + i) * this->m_bsp_size[1] + y.m_first + j) * this->m_bsp_size[2];
                    for (int64_t k = 0; k < side; ++k)
                    {
                        *indices++ = base + z.m_first + k;
                        *weights++ = x.m_values[i] * y.m_values[j] * z.m_values[k];
                        if (slopes)
                        {
                            *slopes++ = x.m_slopes[i] * y.m_values[j] * z.m_values[k];
                            *slopes++ = x.m_values[i] * y.m_slopes[j] * z.m_values[k];
                            *slopes++ = x.m_values[i] * y.m_values[j] * z.m_slopes[k];
                        }
                    }
                }
            }
        }
        if (slopes)
        {
            // Moving nodes change the evaluation coordinates as well as the design controls.
            const auto displacement = (points - points.detach()).unsqueeze(1);
            result.m_weights = result.m_weights + (derivatives * displacement).sum(2);
        }
        return result;
    }

    SIMP_BSPFieldMaterials::Samples SIMP_BSPFieldMaterials::quadrature(
        const torchfea::api::PartDefinition &p_part) const
    {
        // TorchFEA promotes the mesh before selecting the native integration rule.
        torchfea::api::PartDefinition mesh(p_part.get_nodes(), p_part.get_order());
        mesh.set_element(this->m_elementname,
                         replace_material(p_part.get_element(this->m_elementname),
                                          MaterialModels::create_material(this->m_material_parameters)));
        torchfea::api::AssemblyDefinition model;
        model.set_part(this->m_part_name, mesh);
        torchfea::api::FEAController controller(model);
        controller.initialize();
        auto assembly = controller.get_assembly();
        assembly.prepare();
        const auto element = assembly.get_part(this->m_part_name).get_element(this->m_elementname);
        auto result = this->basis(to_aten(element.get_gaussian_points()).reshape({-1, 3}));
        result.m_volumes = to_aten(element.get_weights());
        return result;
    }

    SIMP_BSPFieldMaterials::Samples SIMP_BSPFieldMaterials::samples(const at::Device &p_device) const
    {
        return {this->m_samples.m_indices.to(p_device), this->m_samples.m_weights.to(p_device),
                this->m_samples.m_volumes.to(p_device)};
    }

    torchfea::api::AssemblyDefinition SIMP_BSPFieldMaterials::set_materials(
        torchfea::api::AssemblyDefinition p_model) const
    {
        this->m_samples = this->quadrature(p_model.get_part(this->m_part_name));
        return this->modify_assembly(this->m_cps, std::move(p_model));
    }

    torchfea::api::AssemblyDefinition SIMP_BSPFieldMaterials::modify_assembly(
        const at::Tensor &p_design, torchfea::api::AssemblyDefinition p_model) const
    {
        auto part = p_model.get_part(this->m_part_name);
        const auto samples = part.get_nodes().requires_grad() ? this->quadrature(part) : this->m_samples;
        const auto field = samples.evaluate(p_design).view_as(samples.m_volumes);
        const auto law = torchfea::api::MaterialDefinition::weighted_material(
            MaterialModels::create_material(this->m_material_parameters), to_torchfea(this->get_material_ratio(field)));
        auto block = replace_material(part.get_element(this->m_elementname), law, "matrix");
        for (std::size_t i = 0; i < block.get_energy_count(); ++i)
        {
            if (block.get_energy_name(i) == "void")
            {
                block.delete_energy("void");
                break;
            }
        }
        if (this->m_voidpenalfactor > 0)
        {
            const auto t = ((-3 - field) / 3).clamp(0, 1);
            const auto penalty = t.pow(3) * (t * (6 * t - 15) + 10) * this->m_voidpenalfactor;
            block.add_energy(torchfea::api::ElementEnergyDefinition::f_skew_penalty(to_torchfea(penalty)), "void");
        }
        part.set_element(this->m_elementname, block);
        p_model.set_part(this->m_part_name, part);
        return p_model;
    }

    double SIMP_BSPFieldMaterials::mumax() const
    {
        if (const auto *model = std::get_if<MaterialModels::NeoHookeanLnJParams>(&this->m_material_parameters))
        {
            return model->m_mu;
        }
        if (const auto *model = std::get_if<MaterialModels::NeoHookeanParams>(&this->m_material_parameters))
        {
            return model->m_mu;
        }
        return 1.;
    }

    at::Tensor SIMP_BSPFieldMaterials::density_grid() const
    {
        std::array<at::Tensor, 3> coordinates;
        for (int d = 0; d < 3; ++d)
        {
            coordinates[2 - d] = at::linspace(this->m_bounding_box[2 * d], this->m_bounding_box[2 * d + 1],
                                              2 * this->m_bsp_size[d] - 1, at::kDouble);
        }
        const auto grid = at::meshgrid(coordinates, "ij");
        const auto points = at::stack({grid[2], grid[1], grid[0]}, -1).view({-1, 3});
        return this->get_material_ratio(this->basis(points).evaluate(this->m_cps)) * this->mumax();
    }
}
