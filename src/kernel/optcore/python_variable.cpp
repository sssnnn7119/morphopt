#include "optcore/python_variable.h"

namespace py = pybind11;

namespace morphopt
{
    void PythonVariables::check(const ObjectiveFunction &p_objective)
    {
        const auto ast = py::module_::import("ast");
        for (const auto &[name, spec] : p_objective.m_python)
        {
            const auto tree = ast.attr("parse")(spec.m_source, name + ".py");
            bool found = false;
            for (const auto &node : tree.attr("body"))
            {
                if (py::isinstance(node, ast.attr("FunctionDef")) &&
                    node.attr("name").cast<std::string>() == spec.m_function)
                {
                    found = true;
                }
            }
            detail::require(found, "Missing Python function: " + spec.m_function);
            py::module_::import("builtins").attr("compile")(tree, name + ".py", "exec");
        }
    }

    PythonVariables::PythonVariables(const ObjectiveFunction &p_objective) : m_objective(p_objective)
    {
        const auto builtins = py::module_::import("builtins");
        for (const auto &[name, spec] : p_objective.m_python)
        {
            py::dict scope;
            scope["__name__"] = name;
            const auto code = builtins.attr("compile")(spec.m_source, name + ".py", "exec");
            builtins.attr("exec")(code, scope);
            this->m_functions.emplace(name, scope[py::str(spec.m_function)]);
        }
    }

    py::object PythonVariables::evaluate(const py::dict &p_states, Json *p_metrics) const
    {
        std::map<std::string, py::object> values;
        const py::object tensor = py::module_::import("torch").attr("Tensor");
        for (const auto &[name, spec] : this->m_objective.m_python)
        {
            py::dict selected;
            for (const auto &step : spec.m_steps)
            {
                const auto key = py::str(step);
                selected[key] = p_states[key];
            }
            auto value = this->m_functions.at(name)(selected);
            detail::require(py::isinstance(value, tensor) && value.attr("ndim").cast<int>() == 0 &&
                                value.attr("isfinite")().attr("item")().cast<bool>() &&
                                value.attr("requires_grad").cast<bool>(),
                            "Expected a finite differentiable scalar: " + name);
            values.emplace(name, std::move(value));
        }
        for (const auto &[name, spec] : this->m_objective.m_displacements)
        {
            const auto state = p_states[py::str(spec.m_step)];
            const auto assembly = state.attr("apply")();
            const auto slice = assembly.attr("get_rgc_slice")(spec.m_reference_point);
            const auto start = slice[py::int_(0)].cast<int>();
            const auto rgc = assembly.attr("gc_to_rgc")(state.attr("gc"));
            values.emplace(name, rgc.attr("select")(0, start + spec.m_component));
        }
        if (p_metrics)
        {
            std::size_t index = 0;
            for (const auto &[op, name] : m_objective.m_terms)
            {
                double value = values.at(name).attr("item")().cast<double>();
                (*p_metrics)["objective_" + std::to_string(index++)] = op == '-' ? -value : value;
            }
        }
        auto result = this->m_objective.evaluate(values);
        detail::require(result.attr("isfinite")().attr("item")().cast<bool>(), "Non-finite objective");
        return result;
    }
}
