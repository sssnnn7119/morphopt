#include "optcore/expression.h"
#include "utils/validation.h"

#include <ATen/ATen.h>
#include <algorithm>
#include <cmath>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace morphopt
{
    namespace
    {
        using Tensor = at::Tensor;
        const std::map<std::string, Tensor (Tensor::*)() const> unary{
            {"neg()", &Tensor::neg}, {"abs()", &Tensor::abs}, {"sqrt()", &Tensor::sqrt}, {"exp()", &Tensor::exp},
            {"log()", &Tensor::log}, {"sin()", &Tensor::sin}, {"cos()", &Tensor::cos},   {"tan()", &Tensor::tan}};
    }

    Expression::Expression(std::string_view p_text, const std::vector<std::string> &p_names) : m_text(p_text)
    {
        using detail::require;
        std::set<std::string> unused(p_names.begin(), p_names.end());
        require(unused.size() == p_names.size(), "Duplicate objective variable");
        std::size_t pos = 0;
        auto peek = [&]() -> char
        {
            while (pos < p_text.size() && std::string_view(" \r\t\n").find(p_text[pos]) != std::string_view::npos)
            {
                ++pos;
            }
            return pos < p_text.size() ? p_text[pos] : '\0';
        };
        auto check = [&](bool valid)
        {
            if (!valid)
            {
                throw std::invalid_argument("Invalid objective expression at position " + std::to_string(pos + 1));
            }
        };
        // Precedence climbing keeps products left-associative and powers right-associative.
        // A unary sign binds below a power, so -a^2 means -(a^2).
        auto parse = [&](auto &self, int minimum, int depth) -> void
        {
            check(depth < 128);
            const auto first = peek();
            if (first == '-' || first == '+')
            {
                ++pos;
                self(self, 3, depth + 1);
                if (first == '-')
                {
                    m_program.emplace_back("neg()");
                }
            }
            else if ((first >= '0' && first <= '9') || first == '.')
            {
                std::istringstream input(std::string(p_text.substr(pos)));
                input.imbue(std::locale::classic());
                double value;
                check((input >> value) && std::isfinite(value));
                pos = input.eof() ? p_text.size() : pos + static_cast<std::size_t>(input.tellg());
                m_program.emplace_back(value);
            }
            else
            {
                constexpr std::string_view identifier =
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
                const auto begin = pos;
                if (first != '(')
                {
                    check(identifier.find(first) != std::string_view::npos);
                    pos = std::min(p_text.find_first_not_of(identifier, pos), p_text.size());
                }
                const std::string name(p_text.substr(begin, pos - begin));
                if (peek() == '(')
                {
                    require(name.empty() || (name != "neg" && unary.contains(name + "()")),
                            "Unknown objective function: " + name);
                    ++pos;
                    self(self, 1, depth + 1);
                    check(peek() == ')');
                    ++pos;
                    if (!name.empty())
                    {
                        m_program.emplace_back(name + "()");
                    }
                }
                else
                {
                    require(std::ranges::find(p_names, name) != p_names.end(), "Unknown objective variable: " + name);
                    unused.erase(name);
                    m_references.push_back(name);
                    m_program.emplace_back(name);
                }
            }
            while (true)
            {
                const auto op = peek();
                const int precedence = op == '^' ? 4 : op == '*' || op == '/' ? 2 : op == '+' || op == '-' ? 1 : 0;
                if (precedence < minimum)
                {
                    return;
                }
                ++pos;
                self(self, precedence + (op != '^'), depth + 1);
                m_program.emplace_back(std::string(1, op));
            }
        };
        parse(parse, 1, 0);
        check(pos == p_text.size());
        if (!unused.empty())
        {
            throw std::invalid_argument("Unused objective variable: " + *unused.begin());
        }
    }

    Expression::Expression(Function p_function)
        : m_text("C++"), m_function(std::make_shared<Function>(std::move(p_function)))
    {
        detail::require(static_cast<bool>(*m_function), "Missing C++ objective");
    }

    Expression::Function Expression::bind(ObjectiveVariable::Scalars p_scalars, std::vector<std::string> p_observations,
                                          Batch p_batch) const
    {
        return [expression = *this, scalars = std::move(p_scalars), observations = std::move(p_observations),
                batch = std::move(p_batch)](const States &states, const DesignVariables &design)
        {
            Values values = batch ? batch(states, design) : Values{};
            for (const auto &[name, response] : scalars)
            {
                values.emplace(name, response(states, design));
            }
            Result result =
                expression.m_function ? (*expression.m_function)(states, design) : Result(expression.evaluate(values));
            for (const auto &name : expression.m_references)
            {
                result.m_contributions.push_back(values.at(name).item<double>());
            }
            for (const auto &name : observations)
            {
                result.m_measurements.emplace_back(name, values.at("#" + name).item<double>());
            }
            return result;
        };
    }

    at::Tensor Expression::evaluate(const Values &p_values) const
    {
        if (m_program.empty() || p_values.empty())
        {
            throw std::invalid_argument("Objective evaluation requires an expression and variable values");
        }
        using Binary = Tensor (*)(const Tensor &, const Tensor &);
        static const std::map<std::string, Binary> binary{
            {"+", [](const Tensor &p_a, const Tensor &p_b) { return p_a + p_b; }},
            {"-", [](const Tensor &p_a, const Tensor &p_b) { return p_a - p_b; }},
            {"*", [](const Tensor &p_a, const Tensor &p_b) { return p_a * p_b; }},
            {"/", [](const Tensor &p_a, const Tensor &p_b) { return p_a / p_b; }},
            {"^", [](const Tensor &p_a, const Tensor &p_b) { return p_a.pow(p_b); }}};

        std::vector<Tensor> stack;
        for (const auto &token : m_program)
        {
            if (const auto *number = std::get_if<double>(&token))
            {
                stack.push_back(p_values.begin()->second.new_full({}, *number));
                continue;
            }
            const auto &name = std::get<std::string>(token);
            if (const auto op = unary.find(name); op != unary.end())
            {
                stack.back() = (stack.back().*op->second)();
            }
            else if (const auto pair = binary.find(name); pair != binary.end())
            {
                const auto right = std::move(stack.back());
                stack.pop_back();
                stack.back() = pair->second(stack.back(), right);
            }
            else
            {
                stack.push_back(p_values.at(name));
            }
        }
        return stack.back();
    }
}
