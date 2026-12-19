#include "shapeopt/strategies.h"

#include "optcore/history.h"
#include "optcore/logging.h"
#include "shapeopt/objectivefuncs/surfacefairness.h"
#include "shapeopt/surfaces/grouped_basis.h"
#include "shapeopt/update_boundary_part.h"

#include <torch/csrc/autograd/autograd.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkStaticPointLocator.h>

#include <algorithm>
#include <fstream>
#include <numbers>

namespace morphopt
{
    namespace
    {
        /// Collect the current peak coordinates in constraint registration order.
        ///
        /// @param[in] p_problem Measured trial.
        /// @return Name-to-peak dictionary for the strategy log.
        Json peaks(const UpdaterBoundaryPart &p_problem)
        {
            Json result = Json::object();
            for (const auto &constraint : p_problem.m_constraints_funcs)
            {
                auto &term = constraint->m_barrier;
                result[term.m_name] = term.m_peak;
            }
            return result;
        }

    }

    void SensitivityShapeUpdate::weight_samples(std::vector<ShapeSamples> &p_blocks) const
    {
        std::vector<Tensor> controls, gradients;
        for (const auto &block : p_blocks)
        {
            if (block.m_active)
            {
                controls.push_back(block.m_origin);
                gradients.push_back(block.m_gradient);
            }
        }
        // Rescale each coordinate by its span, matching NearestNDInterpolator(rescale=True).
        const auto design = at::cat(controls).cpu();
        const auto magnitudes = at::cat(gradients).norm(2, 1).cpu();
        const auto low = design.amin(0);
        const auto span = design.amax(0) - low;
        const auto scale = at::where(span > 0, span, 1.);
        const auto coordinates = ((design - low) / scale).contiguous();
        vtkNew<vtkPoints> points;
        points->SetDataTypeToDouble();
        points->SetNumberOfPoints(design.size(0));
        for (int64_t i = 0; i < design.size(0); ++i)
        {
            points->SetPoint(i, coordinates.const_data_ptr<double>() + 3 * i);
        }
        vtkNew<vtkPolyData> cloud;
        cloud->SetPoints(points);
        vtkNew<vtkStaticPointLocator> nearest;
        nearest->SetDataSet(cloud);
        nearest->BuildLocator();
        for (auto &block : p_blocks)
        {
            const auto queries = ((block.reference_positions().cpu() - low) / scale).contiguous();
            auto values = at::empty({queries.size(0)}, at::kDouble);
            auto *samples = values.data_ptr<double>();
            double minimum = std::numeric_limits<double>::infinity();
            for (int64_t i = 0; i < queries.size(0); ++i)
            {
                const auto id = nearest->FindClosestPoint(queries.const_data_ptr<double>() + 3 * i);
                samples[i] = magnitudes.const_data_ptr<double>()[id];
                if (samples[i] > 0)
                {
                    minimum = std::min(minimum, samples[i]);
                }
            }
            const auto factors = values.clamp_min_(std::isfinite(minimum) ? minimum : 1.).to(block.m_area.device());
            block.m_area = block.m_area * factors;
            if (block.m_quadrature.defined())
            {
                if (block.m_bsp)
                {
                    block.m_quadrature = block.m_area;
                }
                else
                {
                    // The three interior samples per triangle are permutations of (4, 1, 1) / 6.
                    auto corners = factors.index_select(0, block.m_faces.flatten()).view({-1, 3});
                    block.m_quadrature *= ((corners.sum(1, true) + 3 * corners) / 6).flatten();
                }
            }
        }
    }

    AdaptiveShapeUpdate::AdaptiveShapeUpdate(int p_max_solves, double p_initial_tolerance, double p_final_tolerance,
                                             double p_tightening_increment, double p_violation_tolerance,
                                             double p_weight_change_limit)
        : m_max_solves(p_max_solves), m_initial_tolerance(p_initial_tolerance), m_final_tolerance(p_final_tolerance),
          m_tightening_increment(p_tightening_increment), m_violation_tolerance(p_violation_tolerance),
          m_weight_change_limit(p_weight_change_limit)
    {
        detail::require(p_max_solves > 0 && p_tightening_increment > 0 && p_violation_tolerance > 0,
                        "Invalid adaptive update limits");
        detail::require(this->m_final_tolerance >= 0 && this->m_final_tolerance <= this->m_initial_tolerance &&
                            this->m_initial_tolerance < 1. / 3.,
                        "Invalid adaptive tolerance range");
        detail::require(this->m_weight_change_limit > 1, "weight_change_limit must exceed one");
    }

    Tensor AdaptiveShapeUpdate::solve_update(BaseUpdater &p_updater, const Tensor &p_origin)
    {
        auto &problem = dynamic_cast<UpdaterBoundaryPart &>(p_updater);
        auto &tol = problem.m_tolerance;
        tol = this->m_started ? this->m_tolerance : this->m_initial_tolerance;
        auto x = p_origin;
        auto initial = problem.closure(x, false, true);
        auto threshold = [&]() { return 1 + tol / (0.05 + tol); };
        if (this->m_started &&
            std::ranges::all_of(
                problem.m_constraints_funcs, [&](const auto &p_term)
                { return p_term->m_barrier.m_peak <= std::max(threshold(), 1 + 2 * this->m_violation_tolerance); }))
        {
            tol = std::max(this->m_final_tolerance, tol - this->m_tightening_increment);
            initial = problem.closure(x, false, true);
        }
        this->m_started = true;
        this->m_tolerance = tol;
        auto design = x.detach().requires_grad_(true);
        auto work = problem.closure(design).front();
        auto physical = torch::autograd::grad({work}, {design}).front();
        this->constraint_weights(problem, physical);
        this->m_peaks.clear();
        double scale = 0;
        std::vector<double> limits;
        const bool rebuilt = std::ranges::any_of(problem.part()->m_meshes, &ControlMesh::m_rebuilt);
        for (std::size_t i = 0; i < problem.m_constraints_funcs.size(); ++i)
        {
            auto &term = problem.m_constraints_funcs[i]->m_barrier;
            this->m_peaks.emplace_back(term.m_name, term.m_peak);
            limits.push_back(std::max(threshold(), term.m_peak));
            if (rebuilt && dynamic_cast<const Fairness *>(problem.m_constraints_funcs[i].get()))
            {
                double energy = physical.abs().sum().item<double>();
                if (initial[i + 1].item<double>() * problem.m_constraint_weights[i].m_value > energy)
                {
                    scale = energy > 0 ? energy : 1;
                }
            }
        }
        {
            Json weights = Json::object(), penalties = Json::object();
            for (std::size_t i = 0; i < problem.m_constraints_funcs.size(); ++i)
            {
                auto &term = problem.m_constraints_funcs[i]->m_barrier;
                weights[term.m_name] = problem.m_constraint_weights[i].m_value;
                penalties[term.m_name] = initial[i + 1].item<double>();
            }
            log_message("shapeopt.strategies",
                        std::format("Shape update: tolerance={:.6g} base_weights={} peak_z={} base_penalties={}", tol,
                                    weights.dump(), peaks(problem).dump(), penalties.dump()));
        }
        double baseline = problem.merit(initial).item<double>();
        for (int stage = 1; stage <= this->m_max_solves; ++stage)
        {
            const bool repair = scale > 0 && stage == 1;
            x = problem.solve_subproblem(x, repair ? scale : 0.);
            std::vector<double> previous;
            for (auto &constraint : problem.m_constraints_funcs)
            {
                auto &term = constraint->m_barrier;
                previous.push_back(term.m_extra);
                term.m_extra = 0;
            }
            auto trial = problem.closure(x, false, true);
            double current = problem.merit(trial).item<double>();
            detail::require(std::isfinite(current), "Invalid subproblem solution");
            {
                double change = trial.front().item<double>() - initial.front().item<double>();
                log_message("shapeopt.strategies", std::format("Shape {}solve {}/{}: physical_change={:.8g} peak_z={}",
                                                               repair ? "reconstruction " : "", stage, m_max_solves,
                                                               change, peaks(problem).dump()));
            }
            if (problem.m_constraints_funcs.empty() || stage == this->m_max_solves)
            {
                break;
            }
            bool retry = false;
            for (std::size_t i = 0; i < problem.m_constraints_funcs.size(); ++i)
            {
                auto &term = problem.m_constraints_funcs[i]->m_barrier;
                if (repair)
                {
                    limits[i] = std::max(threshold(), std::min(limits[i], term.m_peak));
                }
                else if (term.m_peak > limits[i])
                {
                    term.m_start = std::max(0., limits[i] - this->m_violation_tolerance);
                    term.m_extra = 1;
                    retry = true;
                }
            }
            if (repair)
            {
                baseline = current;
            }
            if (!retry && stage >= 2)
            {
                break;
            }
            if (retry)
            {
                auto unit = problem.closure(x);
                for (std::size_t i = 0; i < problem.m_constraints_funcs.size(); ++i)
                {
                    auto &term = problem.m_constraints_funcs[i]->m_barrier;
                    if (term.m_extra == 0)
                    {
                        term.m_extra = previous[i];
                        continue;
                    }
                    double cost = (unit[i + 1] - trial[i + 1]).item<double>() * problem.m_constraint_weights[i].m_value;
                    double gain = std::max(0., baseline - current);
                    double factor = std::min(4., this->m_weight_change_limit);
                    double weight = std::max(1., factor * previous[i]);
                    if (cost > 0)
                    {
                        weight = std::max(weight, factor * gain / cost);
                    }
                    term.m_extra = std::min(weight, this->m_weight_change_limit * std::max(1., previous[i]));
                }
                Json surcharges;
                for (auto &constraint : problem.m_constraints_funcs)
                {
                    auto &term = constraint->m_barrier;
                    if (term.m_extra > 0)
                    {
                        surcharges[term.m_name] = term.m_extra;
                    }
                }
                log_message("shapeopt.strategies", "Shape retry: local excess coefficients=" + surcharges.dump());
            }
        }
        return x;
    }

    Json AdaptiveShapeUpdate::history_data() const
    {
        auto penalties = Json::object();
        for (const auto &[name, peak] : this->m_peaks)
        {
            penalties[name] = {{"peak_z", peak}};
        }
        return {{"tolerance", this->m_tolerance}, {"penalties", std::move(penalties)}};
    }

    void AdaptiveShapeUpdate::load(const std::filesystem::path &p_folder, int p_step)
    {
        std::ifstream input(p_folder / ("adaptive_weights_" + std::to_string(p_step) + ".json"));
        const auto data = Json::parse(input);
        this->m_tolerance = data.at("tolerance");
        this->m_started = data.at("started");
        this->m_design_gradient_norm = data.at("design_gradient_norm");
        this->m_penalties.clear();
        for (const auto &[name, record] : data.at("penalties").items())
        {
            const double weight = record.at("initial_weight");
            const double norm = record.at("reference_design_gradient_norm");
            detail::require(weight > 0 && norm > 0 && std::isfinite(weight) && std::isfinite(norm),
                            "Invalid saved penalty: " + name);
            m_penalties.emplace(name, Penalty{weight, norm, record.at("violation").get<double>()});
        }
    }

    void AdaptiveShapeUpdate::save(const std::filesystem::path &p_folder, int p_step) const
    {
        auto penalties = Json::object();
        for (const auto &[name, peak] : this->m_peaks)
        {
            if (!this->m_penalties.contains(name))
            {
                continue;
            }
            const auto &record = this->m_penalties.at(name);
            penalties[name] = {{"initial_weight", record.m_initial_weight},
                               {"reference_design_gradient_norm", record.m_reference_design_gradient_norm},
                               {"violation", record.m_violation}};
        }
        const Json state = {{"tolerance", this->m_tolerance},
                            {"started", this->m_started},
                            {"design_gradient_norm", this->m_design_gradient_norm},
                            {"penalties", std::move(penalties)}};
        std::filesystem::create_directories(p_folder);
        detail::publish(p_folder / ("adaptive_weights_" + std::to_string(p_step) + ".json"), state.dump());
    }

    void AdaptiveShapeUpdate::constraint_weights(UpdaterBoundaryPart &p_updater, const Tensor &p_physical)
    {
        double norm = p_physical.norm().item<double>();
        detail::require(std::isfinite(norm), "Nonfinite control gradient");
        if (norm > 0)
        {
            this->m_design_gradient_norm = norm;
        }
        auto &records = this->m_penalties;
        std::vector<std::size_t> pending;
        for (std::size_t i = 0; i < p_updater.m_constraints_funcs.size(); ++i)
        {
            if (norm > 0 && !records.contains(p_updater.m_constraints_funcs[i]->m_barrier.m_name))
            {
                pending.push_back(i);
            }
        }
        if (!pending.empty())
        {
            auto lengths = p_physical.norm(2, 1, true);
            auto direction = at::where(lengths > 0, p_physical / lengths, at::zeros_like(p_physical)) *
                             std::tan(std::numbers::pi / 4);
            std::map<std::size_t, Tensor> strongest;
            for (double sign : {-1., 1.})
            {
                auto probe = (sign * direction).requires_grad_(true);
                auto terms = p_updater.closure(probe, true);
                for (auto i : pending)
                {
                    auto gradient = torch::autograd::grad({terms[i + 1]}, {probe}, {}, i != pending.back()).front();
                    double response = gradient.norm().item<double>();
                    detail::require(std::isfinite(response), "Nonfinite calibration gradient");
                    if (response > 0 && (!strongest.contains(i) || response > strongest.at(i).norm().item<double>()))
                    {
                        strongest[i] = gradient;
                    }
                }
            }
            for (const auto &[i, g] : strongest)
            {
                double magnitude = g.norm().item<double>();
                double weight =
                    std::max(-2 * at::dot((p_physical / magnitude).flatten(), (g / magnitude).flatten()).item<double>(),
                             0.25 * norm / magnitude);
                records[p_updater.m_constraints_funcs[i]->m_barrier.m_name] = {weight, norm, 0};
            }
        }
        for (std::size_t i = 0; i < p_updater.m_constraints_funcs.size(); ++i)
        {
            const auto &term = p_updater.m_constraints_funcs[i]->m_barrier;
            auto &weight = p_updater.m_constraint_weights[i].m_value;
            if (records.contains(term.m_name))
            {
                auto &record = records.at(term.m_name);
                record.m_violation = term.m_peak;
                weight =
                    record.m_initial_weight * (this->m_design_gradient_norm / record.m_reference_design_gradient_norm);
                detail::require(std::isfinite(weight) && weight > 0, "Invalid penalty coefficient");
            }
        }
    }
}
