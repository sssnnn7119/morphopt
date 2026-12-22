#include "optcore/objectivevars/displacement.h"

#include "utils/tensor.h"

namespace morphopt
{
    at::Tensor Displacement::evaluate(const States &p_states, const DesignVariables &) const
    {
        const auto value = (*this)(p_states);
        return m_coefficient * (m_target ? (value - *m_target).square() : value);
    }

    at::Tensor Displacement::operator()(const States &p_states) const
    {
        const auto &state = p_states.at(this->m_step);
        const auto &assembly = state.apply();
        const auto begin = assembly.get_rgc_slice(this->m_reference_point).first;
        return to_aten(assembly.gc_to_rgc(state.get_gc())).select(0, begin + this->m_component);
    }
}
