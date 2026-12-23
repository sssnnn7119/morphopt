#include "optcore/objfunc.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/autograd.h>

#include <stdexcept>
#include <vector>

int main()
{
    using namespace morphopt;
    Expression direct([count = 0](const ObjectiveFunction::States &, const DesignVariables &) mutable
                      { return at::scalar_tensor(++count, at::kDouble); });
    for (const double expected : {1., 2.})
    {
        if (direct.bind({})({}, DesignVariables{}).m_value.item<double>() != expected)
        {
            throw std::runtime_error("Rebinding discarded the C++ callback state");
        }
    }

    int calls = 0;
    auto x = [&](const ObjectiveFunction::States &, const DesignVariables &design)
    {
        ++calls;
        return design["x"];
    };
    auto y = [](const ObjectiveFunction::States &, const DesignVariables &design) { return design["y"]; };

    // The temporary expression and its callback map go out of scope before the first evaluation.
    ObjectiveFunction::Function objective = Expression("x^2 + y*x", {"x", "y"}).bind({{"x", x}, {"y", y}});
    for (const double value : {2., 4.})
    {
        DesignVariables design;
        design.insert("x", at::scalar_tensor(value, at::kDouble).requires_grad_(true));
        design.insert("y", at::scalar_tensor(3., at::kDouble).requires_grad_(true));

        calls = 0;
        const auto result = objective({}, design);
        if (calls != 1 || result.m_contributions != std::vector{value, 3., value} ||
            result.m_value.item<double>() != value * value + 3. * value)
        {
            throw std::runtime_error("Bound objective changed response reuse, order or value");
        }
        const auto gradient = torch::autograd::grad({result.m_value}, {design["x"], design["y"]});
        if (gradient[0].item<double>() != 2. * value + 3. || gradient[1].item<double>() != value)
        {
            throw std::runtime_error("Bound objective lost a design derivative");
        }
    }
}
