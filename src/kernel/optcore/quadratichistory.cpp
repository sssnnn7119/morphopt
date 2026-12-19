#include "optcore/quadratichistory.h"

#include "optcore/validation.h"
#include "shapeopt/surfaces/npz.h"

#include <ATen/ATen.h>
#include <algorithm>

namespace morphopt
{
    QuadraticHistory::QuadraticHistory(int p_memory_size) : m_memory_size(p_memory_size)
    {
        detail::require(p_memory_size > 0, "Quadratic history requires positive memory_size");
    }

    void QuadraticHistory::clear()
    {
        *this = QuadraticHistory(this->m_memory_size);
    }

    std::size_t QuadraticHistory::history_size() const
    {
        return this->m_steps.defined() ? this->m_steps.size(0) : 0;
    }

    bool QuadraticHistory::append_factor(const at::Tensor &p_step, const at::Tensor &p_change)
    {
        auto residual = p_change;
        if (this->m_residuals.defined())
        {
            const auto coefficients = this->m_residuals.mv(p_step) / this->m_denominators;
            residual = residual - this->m_residuals.t().mv(coefficients);
        }
        const auto denominator = at::dot(residual, p_step);
        if (!(denominator.abs() > 1e-8 * residual.norm() * p_step.norm()).item<bool>())
        {
            return false;
        }
        if (this->m_residuals.defined())
        {
            this->m_residuals = at::cat({this->m_residuals, residual.unsqueeze(0)});
            this->m_denominators = at::cat({this->m_denominators, denominator.unsqueeze(0)});
        }
        else
        {
            this->m_residuals = residual.unsqueeze(0);
            this->m_denominators = denominator.unsqueeze(0);
        }
        return true;
    }

    void QuadraticHistory::rebuild()
    {
        this->m_residuals = at::Tensor{};
        this->m_denominators = at::Tensor{};
        for (int64_t i = 0; i < this->m_steps.size(0); ++i)
        {
            this->append_factor(this->m_steps[i], this->m_changes[i]);
        }
    }

    void QuadraticHistory::observe(const at::Tensor &p_point, const at::Tensor &p_gradient,
                                   std::vector<int64_t> p_layout)
    {
        const auto point = p_point.detach().flatten().clone();
        const auto gradient = p_gradient.detach().flatten().to(point).clone();
        detail::require(point.numel() == gradient.numel(), "Quadratic history gradient size mismatch");
        if (!this->m_point.defined() || this->m_point.numel() != point.numel() || this->m_layout != p_layout)
        {
            this->clear();
            this->m_steps = at::empty({0, point.numel()}, point.options());
            this->m_changes = at::empty_like(this->m_steps);
        }
        else
        {
            // Restored arrays start on the CPU. Move them once when the updater selects a device.
            if (this->m_point.device() != point.device())
            {
                this->m_steps = this->m_steps.to(point);
                this->m_changes = this->m_changes.to(point);
                this->rebuild();
            }
            const auto step = point - this->m_point.to(point);
            const auto change = gradient - this->m_gradient.to(point);
            if (this->append_factor(step, change))
            {
                const bool full = this->m_steps.size(0) == this->m_memory_size;
                this->m_steps = at::cat({this->m_steps.slice(0, full ? 1 : 0), step.unsqueeze(0)});
                this->m_changes = at::cat({this->m_changes.slice(0, full ? 1 : 0), change.unsqueeze(0)});
                if (full)
                {
                    this->rebuild();
                }
            }
        }
        this->m_point = point;
        this->m_gradient = gradient;
        this->m_layout = std::move(p_layout);
    }

    at::Tensor QuadraticHistory::operator()(const at::Tensor &p_point) const
    {
        detail::require(this->m_point.defined(), "Missing quadratic history observation");
        const auto delta = p_point.flatten() - this->m_point;
        const auto linear = at::dot(this->m_gradient, delta);
        if (!this->m_residuals.defined())
        {
            return linear;
        }
        // B is a sum of signed rank-one matrices. Evaluate d^T B d with one batched projection.
        return linear + .5 * (this->m_residuals.mv(delta).square() / this->m_denominators).sum();
    }

    void QuadraticHistory::save(const std::filesystem::path &p_folder, int p_step) const
    {
        std::filesystem::create_directories(p_folder);
        const bool observed = this->m_point.defined();
        save_npz(p_folder / ("surrogate_" + std::to_string(p_step) + ".npz"),
                 {{"observed", at::scalar_tensor(observed, at::kBool)},
                  {"point", observed ? this->m_point : at::empty({0}, at::kDouble)},
                  {"gradient", observed ? this->m_gradient : at::empty({0}, at::kDouble)},
                  {"layout", at::tensor(this->m_layout, at::kLong)},
                  {"steps", observed ? this->m_steps : at::empty({0, 0}, at::kDouble)},
                  {"changes", observed ? this->m_changes : at::empty({0, 0}, at::kDouble)}});
    }

    void QuadraticHistory::load(const std::filesystem::path &p_folder, int p_step)
    {
        const auto state = load_npz(p_folder / ("surrogate_" + std::to_string(p_step) + ".npz"));
        this->clear();
        if (!state.at("observed").item<bool>())
        {
            return;
        }
        this->m_point = state.at("point");
        this->m_gradient = state.at("gradient");
        const auto &layout = state.at("layout");
        this->m_layout.resize(layout.numel());
        std::copy_n(layout.const_data_ptr<int64_t>(), layout.numel(), this->m_layout.begin());
        this->m_steps = state.at("steps").slice(0, -this->m_memory_size);
        this->m_changes = state.at("changes").slice(0, -this->m_memory_size);
        this->rebuild();
    }
}
