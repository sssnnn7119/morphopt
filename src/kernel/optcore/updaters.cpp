#include "optcore/updaters.h"

#include "optcore/logging.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/autograd.h>

#include <deque>
#include <limits>
#include <optional>

namespace morphopt
{
    using at::Tensor;

    namespace
    {
        /// Contract two control fields.
        ///
        /// @param[in] p_a First field.
        /// @param[in] p_b Second field.
        /// @return Scalar inner product on the input device.
        Tensor control_dot(const Tensor &p_a, const Tensor &p_b)
        {
            return at::dot(p_a.flatten(), p_b.flatten());
        }

        /// Render the unconditioned weighted objective at the accepted point.
        ///
        /// @param[in] p_updater Frozen shape coefficients.
        /// @param[in] p_terms Objective and unweighted penalty values.
        /// @param[in] p_step One-based inner iteration.
        void log_status(const BaseUpdater &p_updater, const std::vector<Tensor> &p_terms, int p_step)
        {
            double total = p_terms.front().item<double>();
            std::string columns = "| Iteration | Total | " + p_updater.m_objective_name + " |";
            std::string values = std::format(" {:.8e} |", total);
            for (size_t i = 0; i < p_updater.m_constraint_weights.size(); ++i)
            {
                const auto &term = p_updater.m_constraint_weights[i];
                double value = term.m_value * p_terms[i + 1].item<double>();
                total += value;
                columns += " " + term.m_name + " |";
                values += std::format(" {:.8e} |", value);
            }
            log_message(
                "optcore.updaters",
                std::format("\n{}\n| {}/{} | {:.8e} |{}", columns, p_step, p_updater.m_max_step_iter, total, values),
                "DEBUG");
        }

        /// Positive-curvature pairs retained by one L-BFGS solve.
        class LBFGSHistory
        {
        public:
            /// Discard all curvature information.
            void clear() { this->m_pairs.clear(); }

            /// Check whether an initial unscaled step is needed.
            ///
            /// @return True before the first usable correction.
            [[nodiscard]] bool empty() const { return this->m_pairs.empty(); }

            /// Retain a well-resolved positive-curvature correction.
            ///
            /// @param[in] p_s Accepted design increment.
            /// @param[in] p_y Corresponding gradient change.
            void observe(const Tensor &p_s, const Tensor &p_y)
            {
                auto curvature = control_dot(p_s, p_y);
                if ((curvature > 1e-8 * p_s.norm() * p_y.norm()).item<bool>())
                {
                    if (this->m_pairs.size() >= 20)
                    {
                        this->m_pairs.pop_front();
                    }
                    this->m_pairs.push_back({p_s, p_y, curvature, {}});
                }
            }

            /// Apply the limited-memory inverse Hessian to the negative gradient.
            ///
            /// @param[in] p_direction Independent work tensor on the optimization device.
            /// @return Search direction in design coordinates.
            [[nodiscard]] Tensor inverse_hessian_product(Tensor p_direction)
            {
                // Keep the recursion on the update device to avoid synchronizing each history pair.
                for (auto it = this->m_pairs.rbegin(); it != this->m_pairs.rend(); ++it)
                {
                    it->m_alpha = control_dot(it->m_s, p_direction) / it->m_curvature;
                    p_direction -= it->m_alpha * it->m_y;
                }
                if (!this->m_pairs.empty())
                {
                    const auto &pair = this->m_pairs.back();
                    p_direction /= control_dot(pair.m_y, pair.m_y) / pair.m_curvature;
                }
                for (const auto &pair : this->m_pairs)
                {
                    p_direction += pair.m_s * (pair.m_alpha - control_dot(pair.m_y, p_direction) / pair.m_curvature);
                }
                return p_direction;
            }

        private:
            struct Pair
            {
                Tensor m_s;         ///< Accepted change in control variables.
                Tensor m_y;         ///< Corresponding gradient change.
                Tensor m_curvature; ///< Inner product of the two changes.
                Tensor m_alpha;     ///< Temporary coefficient for the two-loop recursion.
            };
            std::deque<Pair> m_pairs; ///< Oldest to newest.
        };
    }

    struct BaseUpdater::Optimizer
    {
        /// Current accepted point and its detached objective terms.
        struct Evaluation
        {
            Tensor m_point;              ///< Accepted coordinates.
            double m_value;              ///< Merit used for the next Armijo bound.
            Tensor m_gradient;           ///< Gradient at the accepted point.
            std::vector<Tensor> m_terms; ///< Detached objective and penalties for status output.
        };

        /// Objective evaluation and Armijo search shared by inner optimizers.
        struct BaseOpt
        {
            BaseUpdater &m_updater; ///< Borrowed for a single solve.
            double m_scale;         ///< Optional conditioning scale.

            /// Evaluate one trial, differentiating only acceptable values.
            ///
            /// @param[in] p_point Trial coordinates.
            /// @param[in] p_bound Strict Armijo upper bound.
            /// @return Trial data, or no value on rejection.
            [[nodiscard]] std::optional<Evaluation> evaluate(const Tensor &p_point, double p_bound) const
            {
                auto variable = p_point.detach().requires_grad_(true);
                auto terms = this->m_updater.closure(variable);
                auto cost = this->m_updater.merit(terms);
                if (this->m_scale > 0)
                {
                    cost = at::asinh(cost / this->m_scale);
                }
                const double value = cost.item<double>();
                if (!std::isfinite(value) || !(value < p_bound))
                {
                    return std::nullopt;
                }
                // Reuse the Armijo trial graph once. No graph survives an accepted or rejected trial.
                auto gradient = torch::autograd::grad({cost}, {variable}).front();
                gradient.masked_fill_(gradient.isnan(), 0);
                detail::require(at::isfinite(gradient).all().item<bool>(), "Invalid shape gradient or merit");
                for (auto &term : terms)
                {
                    term = term.detach();
                }
                return Evaluation{p_point, value, std::move(gradient), std::move(terms)};
            }

            /// Backtrack from a trial factor, leaving rejected coordinates untouched.
            ///
            /// @param[in] p_current Last accepted evaluation.
            /// @param[in] p_direction Search direction.
            /// @param[in] p_maximum Largest absolute direction component.
            /// @param[in,out] p_alpha Trial factor, zero on exhaustion.
            /// @return Accepted evaluation or no value if the search failed.
            [[nodiscard]] std::optional<Evaluation> line_search_backtracking(const Evaluation &p_current,
                                                                             const Tensor &p_direction,
                                                                             double p_maximum, double &p_alpha) const
            {
                const double slope = control_dot(p_current.m_gradient, p_direction).item<double>();
                while (true)
                {
                    auto next = p_current.m_point + p_alpha * p_direction;
                    if (auto trial = this->evaluate(next, p_current.m_value + 1e-4 * p_alpha * slope))
                    {
                        return trial;
                    }
                    p_alpha *= 0.2;
                    if (p_alpha * p_maximum < 1e-14)
                    {
                        p_alpha = 0;
                        return std::nullopt;
                    }
                }
            }
        };

        /// One fresh limited-memory optimizer per subproblem.
        struct LBFGS : BaseOpt
        {
            LBFGSHistory m_history; ///< Corrections under the current coefficients.

            /// Attempt one step without modifying the accepted point on rejection.
            ///
            /// @param[in,out] p_current Current evaluation, replaced on acceptance.
            /// @return Maximum absolute displacement, zero on rejection.
            [[nodiscard]] double step(Evaluation &p_current)
            {
                const auto &gradient = p_current.m_gradient;
                auto direction = this->m_history.inverse_hessian_product(-gradient);
                if (!direction.isfinite().all().item<bool>() || (direction * gradient).sum().item<double>() > 0)
                {
                    this->m_history.clear();
                    direction = -gradient;
                }
                const double maximum = direction.abs().max().item<double>();
                double alpha = this->m_history.empty() && maximum > 0 ? 1. / maximum : 1.;
                auto trial = this->line_search_backtracking(p_current, direction, maximum, alpha);
                if (!trial)
                {
                    this->m_history.clear();
                    return 0;
                }
                if (alpha * maximum <= 1e-10)
                {
                    this->m_history.clear();
                }
                else
                {
                    this->m_history.observe(trial->m_point - p_current.m_point, trial->m_gradient - gradient);
                }
                p_current = std::move(*trial);
                return alpha * maximum;
            }
        };
    };

    std::shared_ptr<BaseModelComponent> BaseUpdater::target() const
    {
        auto target = this->m_target.lock();
        if (!target)
        {
            throw std::runtime_error("Updater target expired: " + this->m_interface_name);
        }
        return target;
    }

    std::string BaseUpdater::register_constraint(const std::string &p_name)
    {
        const auto prefix = p_name + "_";
        const auto index = std::ranges::count_if(m_constraint_weights,
                                                 [&](const auto &term) { return term.m_name.starts_with(prefix); });
        return m_constraint_weights.emplace_back(Weight{prefix + std::to_string(index)}).m_name;
    }

    Tensor BaseUpdater::merit(const std::vector<Tensor> &p_terms) const
    {
        detail::require(p_terms.size() == this->m_constraint_weights.size() + 1, "Unexpected closure term count");
        Tensor value = at::zeros_like(p_terms.front());
        for (std::size_t i = 0; i < this->m_constraint_weights.size(); ++i)
        {
            value = value + p_terms[i + 1] * this->m_constraint_weights[i].m_value;
        }
        return p_terms.front() + value;
    }

    Tensor BaseUpdater::solve_subproblem(const Tensor &p_origin, double p_scale)
    {
        Optimizer::LBFGS optimizer{{*this, p_scale}, {}};
        ++this->m_solve_count;
        log_message("optcore.updaters", std::format("Updating {}: subproblem solve {}, at most {} steps.",
                                                    m_interface_name, m_solve_count, m_max_step_iter));
        auto current = optimizer.evaluate(p_origin, std::numeric_limits<double>::infinity());
        detail::require(current.has_value(), "Invalid shape gradient or merit");
        int small = 0;
        for (int steps = 1; steps <= this->m_max_step_iter; ++steps)
        {
            ++this->m_iteration_total;
            const double displacement = optimizer.step(*current);
            small = displacement < 1e-10 ? small + 1 : 0;
            if (small > 10)
            {
                log_message("optcore.updaters", std::format("Stopping after {} consecutive small steps.", small));
                break;
            }
            if (steps % 10 == 0)
            {
                log_status(*this, current->m_terms, steps);
            }
        }
        return current->m_point;
    }

    Json BaseUpdater::history_data() const
    {
        auto weights = Json::object();
        for (const auto &term : this->m_constraint_weights)
        {
            weights[term.m_name] = term.m_value;
        }
        return {{"iterations", this->m_iteration_total},
                {"solves", this->m_solve_count},
                {"constraint_weights", std::move(weights)},
                {"update_strategy_state", this->m_update_strategy->history_data()}};
    }

    void Updaters::add_geometry(std::unique_ptr<BaseUpdater> p_update)
    {
        add_updater(std::move(p_update), BaseUpdater::Kind::Geometry);
    }

    void Updaters::add_material(std::unique_ptr<BaseUpdater> p_update)
    {
        add_updater(std::move(p_update), BaseUpdater::Kind::Materials);
    }

    void Updaters::add_updater(std::unique_ptr<BaseUpdater> p_update, BaseUpdater::Kind p_kind)
    {
        detail::require(p_update != nullptr, "Missing updater");
        detail::require(!p_update->m_objective_name.empty(),
                        "Missing updater objective: " + p_update->m_interface_name);
        p_update->m_kind = p_kind;
        const auto name = p_update->m_interface_name;
        detail::require(m_updaters.emplace(name, std::move(p_update)).second, "Repeated updater: " + name);
    }

    void Updaters::update(const DesignVariables &p_gradients, const std::string &p_device)
    {
        this->m_var_updaters.clear();
        for (auto &[name, updater] : m_updaters)
        {
            updater->reinitialize(
                p_device,
                p_gradients[(updater->m_kind == BaseUpdater::Kind::Geometry ? "geometry/" : "materials/") + name]);
            this->m_var_updaters.emplace(name, updater->update());
        }
    }

    void Updaters::update_variables()
    {
        for (auto &[name, updater] : m_updaters)
        {
            updater->update_variables(this->m_var_updaters.at(name));
        }
        this->m_var_updaters.clear();
    }

    Json Updaters::history_data() const
    {
        Json stats = Json::object();
        for (const auto &[name, updater] : m_updaters)
        {
            stats[name] = updater->history_data();
        }
        return stats;
    }

    std::filesystem::path BaseUpdater::save_directory(const std::filesystem::path &p_log) const
    {
        return p_log / (m_kind == Kind::Geometry ? "geometryupdater" : "materialupdater") / m_interface_name;
    }

    void Updaters::save(const std::filesystem::path &p_log, int p_step) const
    {
        for (const auto &[name, updater] : m_updaters)
        {
            const auto folder = updater->save_directory(p_log);
            updater->save(folder, p_step);
            updater->m_update_strategy->save(folder / "update_strategy", p_step);
        }
    }

    void Updaters::load(const std::filesystem::path &p_log, int p_step)
    {
        for (auto &[name, updater] : m_updaters)
        {
            const auto folder = updater->save_directory(p_log);
            updater->load(folder, p_step);
            updater->m_update_strategy->load(folder / "update_strategy", p_step);
        }
    }
}
