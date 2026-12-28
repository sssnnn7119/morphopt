#include "python.h"
#include "utils/json.h"
#include <algorithm>
#include <cctype>
#include <regex>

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
        static const std::regex def(
            R"(^def[ \t]+([a-zA-Z_]\w*)\s*\(\s*([a-zA-Z_]\w*)?[^)]*\)[ \t]*(?:->[^\n:]+)?:[ \t]*\r?)",
            std::regex::ECMAScript | std::regex::multiline);
        for (std::sregex_iterator it(source.cbegin(), source.cend(), def), end; it != end; ++it)
        {
            if ((*it)[1] == function)
            {
                const auto start = (*it)[0].second;
                const int line =
                    start != source.cend() && *start == '\n' ? int(std::count(source.cbegin(), start, '\n')) + 1 : -1;
                const auto arg = (*it)[2].str();
                return PythonSignature{std::move(source), arg, line};
            }
        }
        return std::nullopt;
    }
}
