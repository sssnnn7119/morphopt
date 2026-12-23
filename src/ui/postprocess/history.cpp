#include "history.h"

#include "utils/json.h"

#include <QIODevice>

#include <algorithm>
#include <cmath>
#include <limits>

namespace morphopt::ui
{
    namespace
    {
        // The kernel serializes each cell as JSON and quotes complex cells using CSV escaping.
        // JSON strings escape embedded newlines, so one line is always one complete record.
        Json record(QByteArrayView p_line)
        {
            QByteArray json("[");
            bool quoted = false;
            bool empty = true;
            for (qsizetype i = 0; i < p_line.size(); ++i)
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
            return Json::parse(json.constData(), json.constData() + json.size(), nullptr, false);
        }

        QString title(const QStringList &p_path, bool p_chinese)
        {
            static const QHash<QString, QPair<QString, QString>> names{
                {"iteration", {"迭代", "Iteration"}},
                {"objective", {"目标值", "Objective"}},
                {"num_nodes", {"节点数", "Nodes"}},
                {"num_elements", {"单元数", "Elements"}},
                {"time.init", {"初始化时间 (s)", "Initialization time (s)"}},
                {"time.fea", {"有限元时间 (s)", "FEA time (s)"}},
                {"time.sens", {"灵敏度时间 (s)", "Sensitivity time (s)"}},
                {"time.update", {"更新时间 (s)", "Update time (s)"}},
                {"iterations", {"累计子迭代步数", "Total inner steps"}},
                {"solves", {"实际子求解次数", "Subproblem solves"}},
                {"update_strategy_state.tolerance", {"约束放宽比例", "Constraint relaxation"}},
                {"constraint_weights", {"权重", "Weight"}},
                {"peak_z", {"峰值 z（惩罚宽度）", "Peak z (transition widths)"}},
                {"violation", {"违反度", "Violation"}}};
            const auto label = [p_chinese](const QString &key)
            {
                const auto it = names.constFind(key);
                return it == names.constEnd() ? key : (p_chinese ? it->first : it->second);
            };
            if (p_path.front() == "metrics" && p_path.size() > 1)
            {
                return (p_chinese ? "指标 " : "Metric ") + p_path.mid(1).join('.');
            }
            if (p_path.front() == "optimizers" && p_path.size() > 2)
            {
                const auto prefix = p_path[1] + " · ";
                if (p_path.size() == 4 && p_path[2] == "constraint_weights")
                {
                    return prefix + p_path[3] + " " + label(p_path[2]);
                }
                if (p_path.size() == 6 && p_path[2] == "update_strategy_state" && p_path[3] == "penalties")
                {
                    return prefix + p_path[4] + " " + label(p_path[5]);
                }
                return prefix + label(p_path.mid(2).join('.'));
            }
            return label(p_path.join('.'));
        }

        QByteArray escaped(const QString &p_text)
        {
            return '"' + p_text.toUtf8().replace("\"", "\"\"") + '"';
        }
    }

    bool History::load(const QByteArray &p_csv)
    {
        QList<QStringList> fields;
        QList<QList<QVariant>> rows;
        QHash<QStringList, int> indices;
        const auto lines = p_csv.split('\n');
        if (!p_csv.isEmpty())
        {
            const auto header = QString::fromUtf8(lines.front()).trimmed().split(',');
            if (header.front() != "iteration" || !header.contains("objective"))
            {
                return false;
            }
            int previous = 0;
            for (qsizetype line = 1; line < lines.size(); ++line)
            {
                const auto bytes = QByteArrayView(lines[line]).trimmed();
                if (bytes.isEmpty())
                {
                    continue;
                }
                const auto cells = record(bytes);
                if (!cells.is_array() || cells.size() != size_t(header.size()) || !cells.front().is_number_integer())
                {
                    return false;
                }
                const auto iteration = cells.front().get<int>();
                if (iteration <= previous)
                {
                    return false;
                }
                previous = iteration;
                auto &row = rows.emplaceBack();
                const auto flatten = [&](const auto &self, const QStringList &path, const Json &cell) -> void
                {
                    if (cell.is_structured())
                    {
                        // Retain the serialized order of metrics and optimizer settings.
                        for (const auto &[key, value] : cell.items())
                        {
                            self(self, path + QStringList{QString::fromStdString(key)}, value);
                        }
                    }
                    else
                    {
                        int index = indices.value(path, -1);
                        if (index == -1)
                        {
                            index = static_cast<int>(fields.size());
                            indices.insert(path, index);
                            fields.append(path);
                        }
                        if (row.size() <= index)
                        {
                            row.resize(index + 1);
                        }
                        if (cell.is_number())
                        {
                            row[index] = cell.get<double>();
                        }
                        else if (cell.is_string())
                        {
                            row[index] = QString::fromStdString(cell.get<std::string>());
                        }
                        else if (cell.is_boolean())
                        {
                            row[index] = cell.get<bool>();
                        }
                    }
                };
                for (int i = 0; i < header.size(); ++i)
                {
                    flatten(flatten, {header[i]}, cells[i]);
                }
            }
        }
        beginResetModel();
        m_fields = std::move(fields);
        m_rows = std::move(rows);
        endResetModel();
        return true;
    }

    bool History::writeCsv(QIODevice &p_output) const
    {
        for (int r = -1; r < rowCount(); ++r)
        {
            QByteArray line;
            for (int c = 0; c < columnCount(); ++c)
            {
                if (c)
                {
                    line += ',';
                }
                if (r < 0)
                {
                    line += escaped(key(c));
                }
                else if (const auto item = m_rows[r].value(c); item.isValid())
                {
                    line += item.typeId() == QMetaType::QString ? escaped(item.toString()) : item.toString().toUtf8();
                }
            }
            line += "\r\n";
            if (p_output.write(line) != line.size())
            {
                return false;
            }
        }
        return true;
    }

    void History::setLanguage(bool p_chinese)
    {
        m_chinese = p_chinese;
        if (!m_fields.isEmpty())
        {
            emit headerDataChanged(Qt::Horizontal, 0, columnCount() - 1);
        }
    }

    int History::rowCount(const QModelIndex &p_parent) const
    {
        return p_parent.isValid() ? 0 : static_cast<int>(m_rows.size());
    }

    int History::columnCount(const QModelIndex &p_parent) const
    {
        return p_parent.isValid() ? 0 : static_cast<int>(m_fields.size());
    }

    QVariant History::data(const QModelIndex &p_index, int p_role) const
    {
        if (!p_index.isValid())
        {
            return {};
        }
        const auto item = m_rows.at(p_index.row()).value(p_index.column());
        if ((p_role == Qt::DisplayRole || p_role == Qt::ToolTipRole) && item.typeId() == QMetaType::Double)
        {
            return QString::number(item.toDouble(), 'g', 6);
        }
        if (p_role == Qt::DisplayRole || p_role == Qt::ToolTipRole)
        {
            return item;
        }
        if (p_role == Qt::TextAlignmentRole)
        {
            return int(Qt::AlignLeft | Qt::AlignVCenter);
        }
        return {};
    }

    QVariant History::headerData(int p_section, Qt::Orientation p_orientation, int p_role) const
    {
        if (p_orientation == Qt::Vertical && p_role == Qt::DisplayRole)
        {
            return p_section + 1;
        }
        if (p_orientation == Qt::Horizontal && p_section >= 0 && p_section < columnCount())
        {
            if (p_role == Qt::DisplayRole || p_role == Qt::ToolTipRole)
            {
                return title(m_fields[p_section], m_chinese);
            }
        }
        return {};
    }

    double History::value(int p_row, int p_column) const
    {
        const auto item = m_rows.at(p_row).value(p_column);
        // Numeric-looking labels and identifiers remain text, just as in the saved history.
        if (item.typeId() == QMetaType::QString)
        {
            return std::numeric_limits<double>::quiet_NaN();
        }
        bool ok = false;
        const auto number = item.toDouble(&ok);
        return ok ? number : std::numeric_limits<double>::quiet_NaN();
    }

    int History::step(int p_row) const
    {
        return p_row >= 0 && p_row < rowCount() ? m_rows[p_row].front().toInt() : 0;
    }

    int History::rowForStep(int p_step) const
    {
        const auto first = std::lower_bound(m_rows.cbegin(), m_rows.cend(), p_step,
                                            [](const auto &row, int step) { return row.front().toInt() < step; });
        return std::min(static_cast<int>(first - m_rows.cbegin()), rowCount() - 1);
    }

    QString History::key(int p_column) const
    {
        return m_fields.value(p_column).join('.');
    }

    int History::column(const QString &p_key) const
    {
        for (int i = 0; i < columnCount(); ++i)
        {
            if (key(i) == p_key)
            {
                return i;
            }
        }
        return -1;
    }

    bool History::numeric(int p_column) const
    {
        bool found = false;
        for (int row = 0; row < rowCount(); ++row)
        {
            if (!m_rows[row].value(p_column).isValid())
            {
                continue;
            }
            if (!std::isfinite(value(row, p_column)))
            {
                return false;
            }
            found = true;
        }
        return found;
    }
}
