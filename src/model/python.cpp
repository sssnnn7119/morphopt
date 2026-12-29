#include "python.h"
#include "utils/json.h"
#include <algorithm>
#include <cctype>

namespace morphopt::model
{
    // Emit the complete token span and the inner text bounds of each closed string.
    static void scan_python(std::string_view source, auto visit)
    {
        for (size_t i = 0; (i = source.find_first_of("#'\"", i)) != source.npos;)
        {
            if (source[i] == '#')
            {
                const auto end = std::min(source.find('\n', i), source.size());
                visit(i, end, 0, 0);
                i = end;
                continue;
            }
            const auto quote = source[i];
            const auto delimiter = source.substr(i, source.substr(i, 3) == std::string(3, quote) ? 3 : 1);
            auto start = i;
            while (start && std::isalpha(static_cast<unsigned char>(source[start - 1])))
            {
                --start;
            }
            i += delimiter.size();
            const auto body = i;
            while (i < source.size() && !source.substr(i).starts_with(delimiter))
            {
                i += source[i] == '\\' ? 2 : 1;
            }
            if (i >= source.size())
            {
                visit(start, source.size(), body, 0);
                break;
            }
            i += delimiter.size();
            visit(start, i, body, delimiter.size());
        }
    }

    std::vector<PythonLiteral> python_literals(std::string_view source)
    {
        std::vector<PythonLiteral> result;
        scan_python(source,
                    [&](size_t start, size_t i, size_t body, size_t width)
                    {
                        if (!width)
                        {
                            return;
                        }
                        const auto prefix = source.substr(start, body - start - width);
                        std::string value(source.substr(body, i - body - width));
                        if (prefix.find_first_not_of("rRuU") != prefix.npos)
                        {
                            return;
                        }
                        if (value.find('\\') != std::string::npos && prefix != "r" && prefix != "R")
                        {
                            // Renamed case names use JSON quoting, also valid in a Python string.
                            std::string escaped = "\"";
                            for (size_t j = 0; j < value.size(); ++j)
                            {
                                if (value[j] == '\\' && j + 1 < value.size())
                                {
                                    if (value[j + 1] != '\'')
                                    {
                                        escaped += '\\';
                                    }
                                    escaped += value[++j];
                                }
                                else
                                {
                                    if (value[j] == '"')
                                    {
                                        escaped += '\\';
                                    }
                                    escaped += value[j];
                                }
                            }
                            const auto decoded = Json::parse(escaped + "\"", nullptr, false);
                            if (!decoded.is_string())
                            {
                                return;
                            }
                            value = decoded.get<std::string>();
                        }
                        result.push_back({std::move(value), start, i});
                    });
        return result;
    }

    std::optional<PythonSignature> python_signature(std::string source, const std::string &function)
    {
        scan_python(source,
                    [&](size_t start, size_t end, size_t body, size_t)
                    {
                        for (auto i = start; i < end; ++i)
                        {
                            if (source[i] != '\n')
                            {
                                source[i] = i == start && body ? '"' : ' ';
                            }
                        }
                    });
        // Only top-level definitions are visible to the objective loader.
        constexpr auto npos = std::string::npos;
        for (auto pos = source.find("def"); pos != npos; pos = source.find("def", pos + 3))
        {
            if ((pos && source[pos - 1] != '\n') || (source[pos + 3] != ' ' && source[pos + 3] != '\t'))
            {
                continue;
            }
            const auto name = source.find_first_not_of(" \t", pos + 3);
            if (name == npos || source.compare(name, function.size(), function) != 0)
            {
                continue;
            }
            const auto open = source.find_first_not_of(" \t", name + function.size());
            if (open == npos || source[open] != '(')
            {
                continue;
            }

            // Annotations and defaults can span lines and contain nested parentheses.
            size_t after = open + 1;
            int depth = 1;
            while (depth && after < source.size())
            {
                const char c = source[after++];
                depth += (c == '(') - (c == ')');
            }
            auto colon = source.find_first_not_of(" \t", after);
            if (colon != npos && source.compare(colon, 2, "->") == 0)
            {
                colon = source.find_first_of(":\n", colon + 2);
            }
            if (colon == npos || source[colon] != ':')
            {
                return std::nullopt;
            }

            const auto first = source.find_first_not_of(" \t\r\n", open + 1);
            auto end = first;
            while (std::isalnum(static_cast<unsigned char>(source[end])) || source[end] == '_')
            {
                ++end;
            }
            auto argument = source.substr(first, end - first);
            const auto body = source.find_first_not_of(" \t\r", colon + 1);
            const int line = body != npos && source[body] == '\n'
                                 ? int(std::count(source.begin(), source.begin() + body, '\n')) + 1
                                 : -1;
            return PythonSignature{std::move(source), std::move(argument), line};
        }
        return std::nullopt;
    }
}
