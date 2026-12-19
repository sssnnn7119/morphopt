#include "simp/update_simpmaterial.h"

#include "shapeopt/surfaces/npz.h"

#include <numbers>

namespace morphopt
{
    UpdaterSIMPMaterial::UpdaterSIMPMaterial(const std::shared_ptr<SIMP_BSPFieldMaterials> &p_material,
                                             int p_iterations, double p_length,
                                             std::unique_ptr<UpdateStrategy> p_strategy, bool p_if_update)
        : BaseUpdater(p_material, p_iterations), m_max_step_length(p_if_update ? p_length : 0.)
    {
        detail::require(p_iterations > 0 && (!p_if_update || p_length > 0) && p_strategy, "Invalid material update");
        this->m_update_strategy = std::move(p_strategy);
    }

    void UpdaterSIMPMaterial::add_objective(std::unique_ptr<MaterialObjective> p_objective)
    {
        register_objective(m_objectives, std::move(p_objective));
    }

    void UpdaterSIMPMaterial::add_constraint(std::unique_ptr<MaterialConstraint> p_constraint)
    {
        detail::require(p_constraint != nullptr, "Missing material constraint");
        register_constraint(p_constraint->m_name);
        this->m_constraints.push_back(std::move(p_constraint));
    }

    void UpdaterSIMPMaterial::reinitialize(const std::string &p_device, const at::Tensor &p_gradient)
    {
        if (m_objectives.empty())
        {
            throw std::invalid_argument("Missing material objective for " + m_interface_name);
        }
        const auto target = this->material();
        const at::Device device(p_device);
        this->m_iteration_total = this->m_solve_count = 0;
        this->m_origin = target->obtain_design_sensitivity_vars().to(device);
        const auto gradient = p_gradient.detach().reshape_as(this->m_origin).to(device);
        for (const auto &objective : this->m_objectives)
        {
            objective->initialize(gradient, this->m_origin, this->m_max_step_length);
        }
        for (const auto &constraint : this->m_constraints)
        {
            constraint->initialize(*target, device);
        }
    }

    std::vector<at::Tensor> UpdaterSIMPMaterial::closure(const at::Tensor &p_x, bool, bool)
    {
        const auto controls = this->m_origin + p_x.atan() * (2. / std::numbers::pi * this->m_max_step_length);
        std::vector<at::Tensor> terms;
        terms.reserve(1 + this->m_constraints.size());
        auto &objective = terms.emplace_back(this->m_objectives.front()->evaluate(controls));
        for (std::size_t i = 1; i < this->m_objectives.size(); ++i)
        {
            objective = objective + this->m_objectives[i]->evaluate(controls);
        }
        for (const auto &constraint : this->m_constraints)
        {
            terms.push_back(constraint->evaluate(controls));
        }
        return terms;
    }

    at::Tensor UpdaterSIMPMaterial::update()
    {
        if (this->m_max_step_length == 0)
        {
            return at::zeros_like(this->m_origin);
        }
        const auto trial = this->m_update_strategy->solve_update(*this, at::randn_like(this->m_origin) * 1e-6);
        return trial.atan() * (2. / std::numbers::pi * this->m_max_step_length);
    }

    void UpdaterSIMPMaterial::update_variables(const at::Tensor &p_increment)
    {
        this->material()->set_parameters(this->m_origin + p_increment);
    }

    void UpdaterSIMPMaterial::load(const std::filesystem::path &p_folder, int p_step)
    {
        for (const auto &objective : this->m_objectives)
        {
            objective->load(p_folder / "objectives" / objective->m_name, p_step);
        }
    }

    void UpdaterSIMPMaterial::save(const std::filesystem::path &p_folder, int p_step) const
    {
        std::filesystem::create_directories(p_folder);
        save_npz(p_folder / ("step_length_" + std::to_string(p_step) + ".npz"),
                 {{"step_length", at::full({this->m_origin.numel()}, this->m_max_step_length, at::kHalf)}});
        for (const auto &objective : this->m_objectives)
        {
            objective->save(p_folder / "objectives" / objective->m_name, p_step);
        }
    }
}
