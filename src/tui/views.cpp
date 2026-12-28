#include "monitor.h"
#include "style.h"

#include "utils/platform.h"

#include <ftxui/dom/canvas.hpp>
#include <ftxui/screen/string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace morphopt::tui
{
    using namespace ftxui;

    int Monitor::column(std::string_view name) const
    {
        return int(std::ranges::find(m_labels, name) - m_labels.begin());
    }

    double Monitor::number(int row, int col) const
    {
        if (row >= 0 && row <= last())
        {
            const auto &cells = m_history.rows[row];
            if (col < int(cells.size()) && cells[col].is_number())
            {
                return cells[col].get<double>();
            }
        }
        return std::numeric_limits<double>::quiet_NaN();
    }

    Element Monitor::chart(int col) const
    {
        double low = INFINITY, high = -INFINITY;
        for (int i = 0; i <= last(); ++i)
        {
            const auto v = number(i, col);
            low = std::min(low, v);
            high = std::max(high, v);
        }
        if (!std::isfinite(low))
        {
            return label(tr("暂无数值", "No numeric samples"), muted) | center | flex;
        }

        auto plot = canvas(
                        [=, this](Canvas &c)
                        {
                            const int w = c.width() - 1, h = c.height() - 1;
                            if (w <= 1 || h <= 1)
                            {
                                return;
                            }
                            for (int x = 0; x < w; x += 4)
                            {
                                c.DrawPoint(x, h / 2, true, line);
                            }
                            const auto horizontal = [&](int i)
                            { return last() ? int(std::round(double(i) * w / last())) : w / 2; };
                            const int cursor = horizontal(m_row);
                            for (int y = 0; y < h; y += 3)
                            {
                                c.DrawPoint(cursor, y, true, blue);
                            }
                            int prior = -1;
                            for (int i = 0; i <= last(); ++i)
                            {
                                const auto v = number(i, col);
                                if (!std::isfinite(v))
                                {
                                    prior = -1;
                                    continue;
                                }
                                const int y =
                                    high == low ? h / 2 : int(std::round((high - v) / (high - low) * (h - 2))) + 1;
                                if (prior < 0)
                                {
                                    c.DrawPoint(horizontal(i), y, true, teal);
                                }
                                else
                                {
                                    c.DrawPointLine(horizontal(i - 1), prior, horizontal(i), y, teal);
                                }
                                if (i == m_row)
                                {
                                    c.DrawPointCircleFilled(cursor, y, 1, amber);
                                }
                                prior = y;
                            }
                        }) |
                    flex;
        const auto key = m_labels.at(col);
        return panel(
            key == "objective" ? tr("目标值", "Objective") : key,
            vbox({hbox({vbox({field(fmt(high), 12, muted), filler(), field(fmt(low), 12, muted)}), text(" "), plot,
                        text(" ")}) |
                      flex,
                  hbox({text("             "), label(fmt(number(0, 0)), muted), filler(),
                        label(tr("迭代 ", "Step ") + fmt(number(m_row, 0)) + "   " + fmt(number(m_row, col)), amber),
                        filler(), label(fmt(number(last(), 0)) + " ", muted)})}));
    }

    Element Monitor::overview(bool wide) const
    {
        if (last() < 0)
        {
            return panel(tr("运行输出", "Process output"),
                         vbox({filler(),
                               label(m_job ? tr("正在准备首个检查点", "Waiting for first checkpoint")
                                           : tr("暂无迭代记录", "No committed steps"),
                                     teal) |
                                   center,
                               label(can_run() && m_result.empty()
                                         ? tr("按 C 检查任务，按 R 开始优化", "Press C to check or R to run")
                                         : tr("按 5 查看日志", "Press 5 for logs"),
                                     muted) |
                                   center,
                               filler()})) |
                   flex;
        }
        const int objective = column("objective");
        const auto value = [&](std::string_view name) { return number(m_row, column(name)); };
        const auto stat = [&](const std::string &name, const std::string &s, Color ink)
        { return hbox({label(" " + name + " ", muted), label(s, ink) | bold, filler()}) | flex; };
        const int series = m_series.empty() ? objective : m_series[m_series_index];
        Elements top{stat(tr("迭代", "Step"), fmt(number(m_row, 0)) + " / " + fmt(number(last(), 0)), white),
                     stat(tr("目标值", "Objective"), fmt(number(m_row, objective)), teal),
                     stat(tr("单元", "Elements"), fmt(value("num_elements")), white),
                     stat(tr("节点", "Nodes"), fmt(value("num_nodes")), white)};
        Elements times;
        const std::array stages = {tr("初始化", "Init"), tr("有限元", "FEA"), tr("灵敏度", "Gradient"),
                                   tr("更新", "Update")};
        const std::array durations{value("time.init"), value("time.fea"), value("time.sens"), value("time.update")};
        double total = 0;
        for (double duration : durations)
        {
            if (std::isfinite(duration))
            {
                total += duration;
            }
        }
        for (int i = 0; i < 4; ++i)
        {
            const double t = durations[i];
            const double share = (total > 0 && std::isfinite(t)) ? t / total : 0;
            times.push_back(hbox({label(" " + stages[i]) | size(WIDTH, EQUAL, 11),
                                  gauge(float(share)) | color(i % 2 ? teal : blue) | flex,
                                  field(std::isfinite(t) ? std::format("{:.2f} s", t) : "—", 11), text(" ")}));
        }
        times.push_back(
            hbox({label(tr(" 合计", " Total"), muted), filler(), label(std::format("{:.2f} s ", total), teal)}));

        Elements metrics;
        for (int i = 0; i < int(m_labels.size()) && metrics.size() < 5; ++i)
        {
            if (m_labels[i].starts_with("metrics."))
            {
                metrics.push_back(hbox(
                    {label(" " + m_labels[i].substr(8)) | flex, field(fmt(number(m_row, i)), 14, teal), text(" ")}));
            }
        }
        if (metrics.empty())
        {
            metrics.push_back(label(" —", muted));
        }

        auto timing = panel(tr("本步耗时", "Step timing"), vbox(std::move(times))) | flex;
        auto summary = panel(tr("指标", "Metrics"), vbox(std::move(metrics))) | flex;
        return vbox({hbox(std::move(top)) | bgcolor(surface), chart(series) | flex,
                     hbox({timing, summary}) | size(HEIGHT, EQUAL, 7),
                     wide ? details() | size(HEIGHT, EQUAL, 8) : emptyElement()});
    }

    Element Monitor::history(bool wide) const
    {
        if (last() < 0)
        {
            return overview(false);
        }
        const int col = m_series.empty() ? column("objective") : m_series[m_series_index];
        const auto row = [&](int i)
        {
            Elements cells;
            const auto add = [&](const std::string &title, int key, int width, Color ink = white)
            { cells.push_back(field(i < 0 ? title : fmt(number(i, key)), width, i < 0 ? muted : ink)); };
            add(tr("迭代", "Step"), 0, 8);
            add(tr("目标值", "Objective"), column("objective"), 15, teal);
            if (col != column("objective") && wide)
            {
                add(tr("选中列", "Selected"), col, 15, amber);
            }
            cells.push_back(filler());
            add(tr("初始化", "Init"), column("time.init"), 11);
            add(tr("有限元", "FEA"), column("time.fea"), 11);
            add(tr("灵敏度", "Gradient"), column("time.sens"), 11);
            add(tr("更新", "Update"), column("time.update"), 11);
            if (wide)
            {
                add(tr("单元", "Elements"), column("num_elements"), 11);
                add(tr("节点", "Nodes"), column("num_nodes"), 11);
            }
            cells.push_back(text(" "));
            return hbox(std::move(cells));
        };
        Elements lines;
        for (int i = 0; i <= last(); ++i)
        {
            lines.push_back(row(i));
        }
        return vbox(
            {chart(col) | size(HEIGHT, EQUAL, 9), panel(tr("迭代记录 · 分阶段耗时 (s)", "Iterations · Stage times (s)"),
                                                        vbox({row(-1), scrolling(std::move(lines), m_row)})) |
                                                      flex});
    }

    Element Monitor::details() const
    {
        Elements rows;
        for (int i = 0; i < int(m_labels.size()); ++i)
        {
            const auto &path = m_history.fields[i];
            if (path.front() != "optimizers" || path.size() < 2)
            {
                continue;
            }
            auto name = m_labels[i].substr(std::string_view("optimizers.").size());
            if (path.size() == 4 && path[2] == "constraint_weights")
            {
                const auto prefix = "optimizers." + path[1] + ".update_strategy_state.penalties." + path[3] + ".";
                const auto peak = column(prefix + "peak_z");
                const auto violation = column(prefix + "violation");
                rows.push_back(hbox({label(" " + path[1], blue) | size(WIDTH, EQUAL, 18), label(path[3]) | flex,
                                     field(fmt(number(m_row, i)), 16, teal), field(fmt(number(m_row, peak)), 13, amber),
                                     field(fmt(number(m_row, violation)), 13), text(" ")}));
            }
            else if (m_page == Page::optimizers &&
                     !(path.size() == 6 && path[3] == "penalties" && (path[5] == "peak_z" || path[5] == "violation") &&
                       column("optimizers." + path[1] + ".constraint_weights." + path[4]) < int(m_labels.size())))
            {
                rows.push_back(hbox({label(" " + name, muted) | flex, field(fmt(number(m_row, i)), 16),
                                     text("                             ")}));
            }
        }
        const auto header =
            hbox({label(tr(" 组件", " Component"), muted) | size(WIDTH, EQUAL, 18),
                  label(tr("约束", "Constraint"), muted) | flex, field(tr("权重 / 数值", "Weight / value"), 16, muted),
                  field(tr("峰值 z", "Peak z"), 13, muted), field(tr("违反度", "Violation"), 13, muted), text(" ")});
        return panel(tr("优化器", "Optimizers") + "  ·  " + tr("迭代 ", "Step ") + fmt(number(m_row, 0)),
                     vbox({header, scrolling(std::move(rows), m_page == Page::optimizers ? m_scroll : 0)}));
    }

    Element Monitor::task(int width) const
    {
        const auto title = tr("任务定义", "Task definition");
        if (m_sections.empty())
        {
            return panel(title,
                         label(tr("此结果目录未保存任务定义", "No saved task definition in this run"), muted) | center);
        }

        const auto section_name = [&](const std::string &kind)
        {
            static constexpr const char *names[][3] = {
                {"summary", "任务摘要", "Summary"},
                {"geometry", "几何部件", "Geometry"},
                {"loads", "载荷与边界条件", "Loads & BCs"},
                {"steps", "载荷工况", "Load cases"},
                {"materials", "材料", "Materials"},
                {"objective", "目标函数", "Objective"},
                {"solver", "求解器", "Solver"},
                {"updater", "设计更新器", "Updaters"},
            };
            for (const auto &[id, zh, en] : names)
            {
                if (kind == id)
                {
                    return tr(zh, en);
                }
            }
            return kind;
        };

        const int sidebar = width >= 100 ? 23 : 19;
        Elements sections;
        for (int i = 0; i < int(m_sections.size()); ++i)
        {
            auto item = label(" " + section_name(m_sections[i].kind), i == m_section ? white : muted);
            if (i == m_section)
            {
                item = item | bold | bgcolor(selection);
            }
            sections.push_back(item);
        }
        const auto &current = m_sections[m_section];
        const int available = width - sidebar - 6;
        const int key_width = std::min(m_section == 0 ? 21 : 29, available * 2 / 5);
        Elements rows;
        for (const auto &row : current.rows)
        {
            const auto name = m_section == 0 && row.heading ? section_name(row.key) : row.key;
            const std::string key = std::string(1 + row.depth * 2, ' ') + name;
            if (row.heading && row.value.empty())
            {
                rows.push_back(wrapped(key, available, blue) | bold);
                continue;
            }

            auto caption = wrapped(key, available, row.heading ? blue : muted);
            auto value =
                wrapped(row.value.empty() ? "—" : row.value, available - key_width, row.heading ? teal : white);
            if (string_width(key) >= key_width)
            {
                rows.push_back(vbox({caption, hbox({text("   "), value})}));
            }
            else
            {
                rows.push_back(hbox({caption | size(WIDTH, EQUAL, key_width), value}));
            }
        }
        if (current.kind == "solver")
        {
            rows.push_back(label(tr(" 未分组的工况各自独立求解。", " Ungrouped cases run independently."), muted));
        }

        if (can_run())
        {
            sections.push_back(separator());
            sections.push_back(label(tr(" 下次运行", " Next run"), blue));
            sections.push_back(label(" " + m_devices.main + " · " + std::to_string(m_devices.count()) +
                                     tr(" 个求解线程", m_devices.count() == 1 ? " worker" : " workers")));
            const auto &steps = m_options.iterations;
            sections.push_back(label(" " + (steps == "0" ? tr("持续计算", "Continuous")
                                                         : steps + tr(" 步", steps == "1" ? " step" : " steps"))));
        }
        auto nav = panel(title, vbox(std::move(sections)));
        const auto header = section_name(current.kind) + (m_inspect ? "  •" : "");
        auto path = m_task.lexically_relative(std::filesystem::current_path());
        if (path.empty() || *path.begin() == "..")
        {
            path = m_task;
        }
        auto content = panel(header, vbox({wrapped(detail::utf8(path), available, muted), separator(),
                                           scrolling(std::move(rows), m_scroll, m_inspect)}));
        return hbox({nav | size(WIDTH, EQUAL, sidebar), content | flex});
    }

    Element Monitor::body(int width, int height) const
    {
        const bool wide = width >= 110 && height >= 31;
        if (m_page == Page::overview)
        {
            return overview(wide);
        }
        if (m_page == Page::history)
        {
            return history(wide);
        }
        if (m_page == Page::optimizers)
        {
            return details();
        }
        if (m_page == Page::task)
        {
            return task(width);
        }
        Elements lines;
        for (const auto &line : m_log)
        {
            lines.push_back(label(" " + line, line.find("ERROR") != std::string::npos  ? red
                                              : line.find("WARN") != std::string::npos ? amber
                                                                                       : white));
        }
        const std::array names = {std::string("morphopt.log"), std::string("torchfea.log"), tr("进程输出", "Console")};
        return panel(names[m_log_source] + "  ·  " + (m_tail ? tr("跟随", "Following") : tr("已定位", "Pinned")),
                     scrolling(std::move(lines), m_scroll));
    }

    Element Monitor::dialog(int width) const
    {
        if (m_panel == Panel::files)
        {
            Elements lines;
            for (const auto &p : m_files)
            {
                const bool file = p.extension() == ".morph";
                lines.push_back(label(
                    p == m_directory.parent_path() ? "  ../" : "  " + detail::utf8(p.filename()) + (file ? "" : "/"),
                    file ? teal : white));
            }
            return panel(tr("选择任务或结果目录", "Open task or result folder"),
                         vbox({label(" " + detail::utf8(m_directory), blue), separator(),
                               scrolling(std::move(lines), m_file), separator(),
                               hbox({shortcut("↑↓", tr("选择", "Select")), shortcut("Enter", tr("打开", "Open")),
                                     m_options.attach ? text("") : shortcut("N", tr("新建", "New")),
                                     !m_options.attach
                                         ? shortcut("W", tr("快速开始", "Quick start"))
                                         : text(""),
                                     shortcut("←", tr("上级目录", "Parent")),
                                     shortcut("Esc", tr("返回", "Back"))})})) |
                   flex;
        }
        Elements lines;
        std::string caption;
        if (m_panel == Panel::run)
        {
            caption = m_result.empty() ? tr("开始优化", "Run optimization")
                                       : tr("从上次保存的迭代续算", "Resume last checkpoint");
            Elements fields;
            auto row = [&](const std::string &title, const std::string &value)
            {
                const bool active = int(fields.size()) == m_edit;
                Element content = label(" " + value);
                if (active)
                {
                    content = hbox({content, label("▏", teal) | focus}) | xframe;
                }
                fields.push_back(hbox({label(" " + title, active ? teal : muted) | size(WIDTH, EQUAL, 21),
                                       content | flex | bgcolor(active ? line : background)}));
            };
            row(tr("新增步数", "Additional steps"),
                m_run.steps == "0" ? tr("0 · 持续计算", "0 · Continuous") : m_run.steps);
            row(tr("主设备", "Main device"), m_run.devices.main);
            row(tr("工作线程数", "Worker count"), m_run.threads);
            for (int i = 0; i < m_run.devices.count(); ++i)
            {
                row(tr("求解设备 · 线程 ", "Solver worker ") + std::to_string(i + 1), m_run.devices.worker(i));
            }
            row(m_result.empty() ? tr("输出目录", "Output directory") : tr("起始步（空为最新）", "Step (blank=last)"),
                m_run.path);
            const int visible = std::min(int(fields.size()), 9);
            lines.push_back(scrolling(std::move(fields), m_edit, false) | size(HEIGHT, EQUAL, visible));
            if (!m_result.empty())
            {
                lines.push_back(shortcut("F", m_fork ? tr("保留原结果 · 新目录续算", "Keep original · branch run")
                                                     : tr("原目录续算", "Resume in place")));
            }
            lines.push_back(label(tr(" 每个线程可选择 cpu、cuda 或 cuda:N。新增线程默认使用 CPU。",
                                     " Devices: cpu, cuda or cuda:N. New workers use CPU."),
                                  muted));
            lines.push_back(shortcut("Tab / ↑↓", tr("切换输入框，直接键入替换原值", "Next field. Type to replace.")));
        }
        else if (m_panel == Panel::help)
        {
            caption = tr("快捷键", "Shortcuts");
            lines = {shortcut("1–5 / Tab",
                              tr("任务、总览、历史、优化器、日志", "Task, overview, history, optimizers, logs")),
                     shortcut("↑↓ / PgUp PgDn", tr("选择迭代或滚动", "Select step or scroll")),
                     shortcut("← →", tr("切换曲线，包括指标与权重", "Switch chart, including metrics and weights")),
                     shortcut("→ / ←", tr("任务页进入参数或返回模块", "Task parameters / modules")),
                     shortcut("Home / End", tr("首行 / 恢复跟随最新数据", "First row / follow latest")),
                     shortcut("L", tr("切换内核日志、求解日志和进程输出", "Cycle engine, solver and console logs")),
                     shortcut("N / D / X", tr("新建、编辑任务、CAD 与结果工具", "New, edit, CAD and result tools")),
                     shortcut("O / C / R", tr("打开、检查、开始或续算", "Open, check, run or resume")),
                     shortcut("S", tr("保存当前步后停止", "Stop after checkpoint")),
                     shortcut("E", tr("English", "中文")),
                     shortcut("Q", tr("退出，保留后台任务", "Quit and detach"))};
            if (!m_options.attach)
            {
                lines.push_back(shortcut("W", tr("快速开始向导", "Quick start wizard")));
            }
        }
        else
        {
            caption = tr("确认", "Confirm");
            lines.push_back(label(m_panel == Panel::stop
                                      ? tr(" 保存当前迭代后停止优化？", " Stop after the current checkpoint?")
                                      : tr(" 退出终端界面并保持后台运行？", " Exit and leave the engine running?"),
                                  amber));
        }
        lines.push_back(separator());
        lines.push_back(hbox({shortcut("Enter", tr("确定", "Confirm")), shortcut("Esc", tr("取消", "Cancel"))}));
        return panel(caption, vbox(std::move(lines))) |
               size(WIDTH, EQUAL, std::min(width - 4, m_panel == Panel::run ? 82 : 64)) | center;
    }

    Element Monitor::render(int width, int height) const
    {
        if (width < 76 || height < 22)
        {
            return label(tr("请将终端扩大至至少 76 × 22，按 q 退出", "Resize to at least 76 x 22. Press q to exit."),
                         amber) |
                   center;
        }
        if (m_editor)
        {
            return m_editor->render(width, height);
        }
        const std::array states = {tr("就绪", "READY"),       tr("结果目录", "ARCHIVE"), tr("检查中", "CHECKING"),
                                   tr("检查通过", "CHECKED"), tr("运行中", "RUNNING"),   tr("等待保存", "STOPPING"),
                                   tr("已停止", "STOPPED"),   tr("已完成", "COMPLETE"),  tr("处理中", "WORKING"),
                                   tr("失败", "FAILED")};
        const std::array names = {tr("任务", "Task"), tr("总览", "Overview"), tr("迭代历史", "History"),
                                  tr("优化器", "Optimizers"), tr("日志", "Logs")};
        Elements tabs;
        for (int i = 0; i < 5; ++i)
        {
            const bool current = int(m_page) == i;
            tabs.push_back(label(" " + std::to_string(i + 1) + " " + names[i] + " ", current ? background : muted) |
                           bgcolor(current ? blue : surface) | bold);
        }
        tabs.push_back(filler());
        if (m_options.attach)
        {
            tabs.push_back(label(tr("只读  ", "READ ONLY  "), amber));
        }
        const auto file = detail::utf8((m_result.empty() ? m_task : m_result).filename());
        auto title =
            hbox({label("  MorphOpt  ", teal) | bold, label("│  ", line), label(file) | flex,
                  label(" ● " + states[int(m_status)] + "  ", m_status == Status::failed ? red : teal) | bold});
        Elements actions;
        if (!m_job)
        {
            actions.push_back(shortcut("O", tr("打开", "Open")));
            if (!m_options.attach)
            {
                actions.push_back(shortcut("N", tr("新建", "New")));
                if (m_task.empty() || width >= 110)
                {
                    actions.push_back(shortcut("W", tr("快速开始", "Quick start")));
                }
            }
        }
        if (!m_options.attach && !m_task.empty() && !m_job)
        {
            actions.push_back(shortcut("D", tr("编辑", "Edit")));
            if (has_tools())
            {
                actions.push_back(shortcut("X", tr("工具", "Tools")));
            }
            actions.push_back(shortcut("C", tr("检查", "Check")));
        }
        if (can_run())
        {
            actions.push_back(shortcut("R", m_result.empty() ? tr("开始", "Run") : tr("续算", "Resume")));
        }
        if (m_status == Status::running && m_announced)
        {
            actions.push_back(shortcut("S", tr("停止", "Stop")));
        }
        if (m_page == Page::logs)
        {
            actions.push_back(shortcut("L", tr("切换日志", "Source")));
        }
        else if (last() >= 0 && (m_page == Page::overview || m_page == Page::history))
        {
            actions.push_back(shortcut("←→", tr("曲线", "Series")));
            actions.push_back(shortcut("↑↓", tr("迭代", "Step")));
        }
        else if (m_page == Page::task && !m_sections.empty())
        {
            actions.push_back(shortcut("↑↓", m_inspect ? tr("参数", "Rows") : tr("模块", "Module")));
            actions.push_back(shortcut(m_inspect ? "←" : "→", m_inspect ? tr("返回", "Back") : tr("详情", "Inspect")));
        }
        actions.push_back(filler());
        actions.push_back(shortcut("?", tr("帮助", "Help")));
        actions.push_back(shortcut("Q", m_job ? tr("分离", "Detach") : tr("退出", "Quit")));
        auto content = m_panel == Panel::none ? body(width, height) : dialog(width);
        return vbox({title, hbox(std::move(tabs)) | bgcolor(surface), text(""), content | flex,
                     m_error.empty() ? separator() | color(line) : label(" " + m_error, red),
                     hbox(std::move(actions)) | bgcolor(surface)}) |
               bgcolor(background) | color(white);
    }
}
