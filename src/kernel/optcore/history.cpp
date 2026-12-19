#include "optcore/history.h"

#include <pybind11/pybind11.h>

#include <fstream>
#include <sstream>

namespace morphopt
{
    namespace fs = std::filesystem;
    namespace py = pybind11;
    namespace detail
    {
        std::string encode(const Json &p_value)
        {
            const auto json = py::module_::import("json");
            return json.attr("dumps")(json.attr("loads")(p_value.dump()), py::arg("allow_nan") = false)
                .cast<std::string>();
        }

        /// Publish a complete file without exposing partial data.
        ///
        /// @param[in] p_path Destination in the current run.
        /// @param[in] p_content Serialized contents.
        void publish(const fs::path &p_path, const std::string &p_content)
        {
            auto temporary = p_path.string() + ".tmp";
            std::ofstream output;
            output.exceptions(std::ios::failbit | std::ios::badbit);
            output.open(temporary, std::ios::binary);
            output << p_content;
            output.close();
            fs::rename(temporary, p_path);
        }

    }
    int History::committed(const fs::path &p_root)
    {
        auto path = p_root / "log/history_record.csv";
        if (!fs::exists(path))
        {
            return 0;
        }
        std::ifstream stream(path);
        std::string line;
        std::getline(stream, line);
        if (line.ends_with('\r'))
        {
            line.pop_back();
        }
        detail::require(line == "iteration,objective,metrics,time,num_elements,num_nodes,optimizers",
                        "Invalid history header");
        int index = 0;
        while (std::getline(stream, line))
        {
            ++index;
            detail::require(line.starts_with(std::to_string(index) + ","), "Non-contiguous history");
        }
        detail::require(stream.eof(), "Cannot read history");
        return index;
    }

    void History::save(const fs::path &p_log, const Json &p_record)
    {
        // The CSV is the commit point. A killed worker may leave uncommitted files at the next index.
        const auto path = p_log / "history_record.csv";
        std::ostringstream out;
        if (this->m_iteration == 0)
        {
            out << "iteration,objective,metrics,time,num_elements,num_nodes,optimizers\r\n";
        }
        else
        {
            std::ifstream previous(path, std::ios::binary);
            detail::require(previous.good(), "Missing history");
            out << previous.rdbuf();
        }
        bool first = true;
        for (const auto &value : p_record)
        {
            if (!first)
            {
                out << ',';
            }
            first = false;
            auto cell = detail::encode(value);
            if (value.is_number())
            {
                out << cell;
            }
            else
            {
                out << '"';
                for (char c : cell)
                {
                    if (c == '"')
                    {
                        out << '"';
                    }
                    out << c;
                }
                out << '"';
            }
        }
        out << "\r\n";
        detail::publish(path, out.str());
        ++this->m_iteration;
    }
}
