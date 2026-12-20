#include "optcore/strategies.h"

#include "optcore/updaters.h"

namespace morphopt
{
    at::Tensor FixedUpdate::solve_update(BaseUpdater &p_updater, const at::Tensor &p_origin)
    {
        for (auto &weight : p_updater.m_constraint_weights)
        {
            weight.m_value = this->m_weight;
        }
        return p_updater.solve_subproblem(p_origin);
    }
}
