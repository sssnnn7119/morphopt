#include "postprocess/history_table.h"

#include <algorithm>
#include <map>
#include <sstream>

namespace morphopt
{
    namespace
    {
        // The kernel serializes each cell as JSON and quotes complex cells using CSV escaping.
        // JSON strings escape embedded newlines, so one line is always one complete record.
        Json record(std::string_view p_line)
        {
            std::string json("[");
            bool quoted = false;
            bool empty = true;
            for (std::size_t i = 0; i < p_line.size(); ++i)
            {
                const char ch = p_line[i];
                if (ch == '"')
                {
                    if (quoted && i + 1 < p_line.size() && p_line[i + 1] == '"')
                    {
                        json += '"';
                        ++i;
                    }
                    else
                    {
                        quoted = !quoted;
                    }
                }
                else if (!quoted && ch == ',')
                {
                    if (empty)
                    {
                        json += "null";
                    }
                    json += ',';
                    empty = true;
                }
                else
                {
                    json += ch;
                    empty = false;
                }
            }
            if (quoted)
            {
                return {};
            }
            if (empty)
            {
                json += "null";
            }
            json += ']';
            return Json::parse(json, nullptr, false);
        }

    }

    std::optional<HistoryTable> HistoryTable::parse(std::string_view p_csv)
    {
        HistoryTable table;
        if (p_csv.empty())
        {
            return table;
        }

        std::istringstream input{std::string(p_csv)};
        std::string line;
        std::getline(input, line);
        if (line.ends_with('\r'))
        {
            line.pop_back();
        }
        std::istringstream names(line);
        Field header;
        for (std::string name; std::getline(names, name, ',');)
        {
            header.push_back(name);
        }
        if (header.empty() || header.front() != "iteration" || std::ranges::find(header, "objective") == header.end())
        {
            return std::nullopt;
        }

        std::map<Field, size_t> indices;
        int previous = 0;
        while (std::getline(input, line))
        {
            if (line.find_first_not_of(" \t\r") == std::string::npos)
            {
                continue;
            }
            const auto cells = record(line);
            if (!cells.is_array() || cells.size() != header.size() || !cells.front().is_number_integer() ||
                cells.front() <= previous)
            {
                return std::nullopt;
            }
            previous = cells.front().get<int>();
            auto &row = table.rows.emplace_back();
            const auto flatten = [&](const auto &self, Field &path, const Json &cell) -> void
            {
                if (cell.is_structured())
                {
                    for (const auto &[key, value] : cell.items())
                    {
                        path.push_back(key);
                        self(self, path, value);
                        path.pop_back();
                    }
                    return;
                }
                const auto [it, added] = indices.try_emplace(path, table.fields.size());
                if (added)
                {
                    table.fields.push_back(path);
                }
                if (row.size() <= it->second)
                {
                    row.resize(it->second + 1);
                }
                row[it->second] = cell;
            };
            for (size_t i = 0; i < header.size(); ++i)
            {
                Field path{header[i]};
                flatten(flatten, path, cells[i]);
            }
        }
        return table;
    }
}
