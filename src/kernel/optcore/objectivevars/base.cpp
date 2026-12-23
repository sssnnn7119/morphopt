#include "optcore/objectivevars/base.h"

#include "utils/validation.h"

#include <ATen/Functions.h>

namespace morphopt
{
    at::Tensor ObjectiveVariable::DesignLayout::flatten() const
    {
        detail::require(!m_design.is_empty(), "No active design variables");
        std::vector<at::Tensor> blocks;
        for (const auto &item : m_design)
        {
            const auto &value = item.value();
            detail::require(value.is_floating_point() && value.numel() > 0, "Invalid design block: " + item.key());
            blocks.push_back(value.detach().cpu().to(at::kDouble).flatten());
        }
        auto design = at::cat(blocks);
        detail::require(design.isfinite().all().item<bool>(), "Nonfinite design");
        return design;
    }

    DesignVariables ObjectiveVariable::DesignLayout::unpack(const at::Tensor &p_vector) const
    {
        DesignVariables views;
        int64_t offset = 0;
        for (const auto &item : m_design)
        {
            const auto &value = item.value();
            views.insert(item.key(), p_vector.narrow(0, offset, value.numel()).view_as(value).to(value.options()));
            offset += value.numel();
        }
        return views;
    }

    std::vector<torchfea::api::JacobianColumn> ObjectiveVariable::Bindings::jacobian_columns(
        const std::vector<torchfea::api::StaticResult> &p_results, const std::vector<std::string> &p_steps,
        const std::vector<std::string> &p_loads)
    {
        std::vector<torchfea::api::JacobianColumn> columns;
        // A whole-block request supersedes any partial selection on that step.
        for (const auto &step : p_steps)
        {
            for (const auto &load : p_loads)
            {
                m_columns[step][load].m_indices.clear();
            }
        }
        if (m_columns.empty())
        {
            return columns;
        }
        for (const auto &result : p_results)
        {
            const auto condition = result.get_work_condition();
            const auto step = condition.get_name();
            for (auto &[load, block] : m_columns[step])
            {
                block.m_width = load_parameter_values(condition.get_load_parameters(load)).numel();
                if (block.m_indices.empty())
                {
                    for (int64_t i = 0; i < block.m_width; ++i)
                    {
                        block.m_indices.insert(i);
                    }
                }
                for (const auto index : block.m_indices)
                {
                    columns.push_back({step, load, index});
                }
            }
        }
        return columns;
    }
}
