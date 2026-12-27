#include "monitor.h"
#include "utils/platform.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace morphopt::tui
{
    namespace fs = std::filesystem;
    using detail::utf8;
    using ftxui::Event;

    namespace
    {
        constexpr std::size_t log_limit = 128 * 1024;

        bool archive(const fs::path &root)
        {
            return fs::is_regular_file(root / "log/history_record.csv") ||
                   fs::is_regular_file(root / "log/morphopt.log") ||
                   fs::is_regular_file(root / "scripts/MAIN_SCRIPT_FOR_RESTART.morph");
        }
    }

    Monitor::Monitor(Options options) : m_options(std::move(options))
    {
        const auto path = m_options.path.empty() ? fs::current_path() : fs::absolute(m_options.path);
        if (m_options.attach && !archive(path))
        {
            throw std::invalid_argument("Expected a MorphOpt result directory: " + utf8(path));
        }
        if (m_options.create)
        {
            browse(path);
            m_editor = std::make_unique<Editor>(m_options.chinese, m_directory);
            return;
        }
        open(path);
        if (m_options.edit)
        {
            if (m_task.empty())
            {
                throw std::invalid_argument("Select a task file to edit");
            }
            m_editor = std::make_unique<Editor>(m_options.chinese, m_directory, m_task, !m_result.empty());
        }
        if (m_options.page)
        {
            select(*m_options.page);
        }
    }

    void Monitor::browse(const fs::path &path)
    {
        std::vector<fs::path> files{path.parent_path()};
        for (const auto &entry : fs::directory_iterator(path, fs::directory_options::skip_permission_denied))
        {
            std::error_code error;
            if (entry.is_directory(error) || (entry.path().extension() == ".morph" && entry.is_regular_file(error)))
            {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin() + 1, files.end());
        m_directory = path;
        m_files = std::move(files);
        m_file = 0;
        m_panel = Panel::files;
    }

    void Monitor::open(const fs::path &path)
    {
        const bool result = fs::is_directory(path);
        if (result && !archive(path))
        {
            return browse(path);
        }
        const fs::path task = result ? path / "scripts/MAIN_SCRIPT_FOR_RESTART.morph" : path;
        std::vector<TaskSection> sections;
        bool hasCad = false;
        if (fs::is_regular_file(task) && task.extension() == ".morph")
        {
            try
            {
                const auto doc = Json::parse(std::ifstream(task));
                sections = describe_task(doc);
                hasCad = !task::cad_parts(doc).empty();
            }
            catch (const Json::exception &error)
            {
                if (!result)
                {
                    throw;
                }
                // A prior task schema must not prevent inspection of committed results.
                m_error = error.what();
            }
        }
        else if (!result)
        {
            throw std::invalid_argument("Expected a .morph file: " + utf8(path));
        }

        m_panel = Panel::none;
        m_directory = path.parent_path();
        m_task = sections.empty() ? fs::path{} : task;
        m_sections = std::move(sections);
        m_has_cad = hasCad;
        m_section = 0;
        m_result = result ? path : fs::path{};
        m_console.clear();
        m_log.clear();
        m_status = result ? Status::archive : Status::ready;
        m_series_index = m_log_source = m_row = 0;
        m_follow = m_tail = true;
        m_history = {};
        m_series.clear();
        m_labels.clear();
        m_written = {};
        select(result ? Page::overview : Page::task);
        refresh();
    }

    bool Monitor::can_run() const
    {
        return !m_options.attach && !m_job && !m_task.empty() && (m_result.empty() || last() >= 0);
    }

    void Monitor::start(bool check)
    {
        std::vector<std::string> args;
        if (check)
        {
            args = {"check", utf8(m_task)};
        }
        else
        {
            args = m_result.empty() ? std::vector<std::string>{"run", utf8(m_task)}
                                    : std::vector<std::string>{"resume", utf8(m_result)};
            args.insert(args.end(), {"--device", m_options.device});
            if (!m_options.workers.empty())
            {
                args.insert(args.end(), {"--solver-devices", m_options.workers});
            }
            if (m_options.iterations != "0")
            {
                args.insert(args.end(), {"--iterations", m_options.iterations});
            }
            if (!m_result.empty())
            {
                if (!m_run_path.empty())
                {
                    args.insert(args.end(), {"--start-step", m_run_path});
                }
                if (m_fork)
                {
                    args.push_back("--keep-original");
                }
            }
            else if (!m_run_path.empty())
            {
                args.insert(args.end(), {"--output", m_run_path});
            }
        }
        m_job = std::make_unique<Job>(args);
        m_announced = false;
        m_panel = Panel::none;
        m_status = check ? Status::checking : Status::running;
        m_console.clear();
        m_follow = m_tail = true;
        m_log_source = check ? 2 : 0;
        select(check ? Page::logs : Page::overview);
    }

    void Monitor::read_history()
    {
        const auto path = m_result / "log/history_record.csv";
        std::error_code ec;
        const auto stamp = fs::last_write_time(path, ec);
        if (ec || stamp == m_written)
        {
            return;
        }
        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            return;
        }
        const std::string csv{std::istreambuf_iterator<char>(in), {}};
        auto table = HistoryTable::parse(csv);
        if (!table)
        {
            m_error = tr("历史表不完整，保留上次记录。", "Incomplete history. Keeping previous records.");
            return;
        }
        m_written = stamp;
        m_history = std::move(*table);
        m_labels.clear();
        m_series.clear();
        for (const auto &field : m_history.fields)
        {
            std::string label;
            for (const auto &key : field)
            {
                label += (label.empty() ? "" : ".") + key;
            }
            const int col = int(m_labels.size());
            m_labels.push_back(std::move(label));
            if (col && std::ranges::any_of(m_history.rows, [col](const auto &row)
                                           { return col < int(row.size()) && row[col].is_number(); }))
            {
                m_series.push_back(col);
            }
        }
        if (m_series_index >= int(m_series.size()))
        {
            m_series_index = 0;
        }
        m_row = std::max(0, m_follow ? last() : std::min(m_row, last()));
    }

    void Monitor::read_log()
    {
        std::string data;
        if (m_log_source == 2 || m_result.empty())
        {
            data = m_console;
        }
        else
        {
            const auto name = m_log_source ? "torchfea.log" : "morphopt.log";
            std::ifstream in(m_result / "log" / name, std::ios::binary | std::ios::ate);
            if (in)
            {
                // Bound the cost of following multi-gigabyte solver logs.
                const auto start = std::max<std::streamoff>(0, std::streamoff(in.tellg()) - std::streamoff(log_limit));
                in.seekg(start);
                if (start)
                {
                    std::getline(in, data);
                }
                data.assign(std::istreambuf_iterator<char>(in), {});
            }
        }
        m_log.clear();
        std::istringstream lines(std::move(data));
        for (std::string line; std::getline(lines, line);)
        {
            m_log.push_back(std::move(line));
        }
        if (m_page == Page::logs && m_tail)
        {
            m_scroll = std::max(0, int(m_log.size()) - 1);
        }
    }

    void Monitor::refresh()
    {
        if (m_job)
        {
            const auto exit = m_job->poll(m_console);
            if (!m_announced && m_status == Status::running)
            {
                // Only a newly announced run can receive a stop request.
                const auto start = m_console.find("Result: ");
                if (start != std::string::npos)
                {
                    auto end = m_console.find_first_of("\r\n", start);
                    if (end != std::string::npos)
                    {
                        m_result = fs::absolute(m_console.substr(start + 8, end - start - 8));
                        m_announced = true;
                    }
                }
            }
            if (m_console.size() > log_limit)
            {
                const auto cut = m_console.find('\n', m_console.size() - log_limit);
                m_console.erase(0, cut == std::string::npos ? m_console.size() - log_limit : cut + 1);
            }
            if (exit)
            {
                m_job.reset();
                if (m_status == Status::tool)
                {
                    if (!m_request.empty())
                    {
                        std::error_code ec;
                        if (*exit == 0)
                        {
                            // The engine supplies a summary alongside each exported analysis.
                            for (auto file : {"fields.json", "analysis.json"})
                            {
                                std::ifstream input(m_request.parent_path() / file);
                                if (!input)
                                {
                                    continue;
                                }
                                const auto info = Json::parse(input, nullptr, false);
                                if (info.is_object())
                                {
                                    m_console += "\n" + info.value("summary", "");
                                }
                            }
                        }
                        fs::remove(m_request, ec);
                        m_request.clear();
                    }
                    if (*exit == 0)
                    {
                        m_console += tr("\n操作完成。", "\nOperation complete.");
                    }
                }
                if (m_panel == Panel::stop || m_panel == Panel::detach)
                {
                    m_panel = Panel::none;
                }
                if (*exit != 0)
                {
                    m_status = Status::failed;
                    m_error = tr("内核退出，代码 ", "Engine exited with code ") + std::to_string(*exit);
                    m_tail = true;
                    m_log_source = 2;
                    select(Page::logs);
                }
                else
                {
                    m_status = m_status == Status::checking   ? Status::checked
                               : m_status == Status::stopping ? Status::stopped
                                                              : Status::completed;
                }
            }
        }
        if (!m_result.empty())
        {
            read_history();
        }
        if (m_page == Page::logs && m_tail)
        {
            read_log();
        }
    }

    void Monitor::select(Page page)
    {
        m_page = page;
        m_inspect = false;
        m_scroll = 0;
        if (page == Page::logs)
        {
            m_tail = true;
            read_log();
        }
    }

    bool Monitor::input(const Event &event)
    {
        if (event == Event::Custom)
        {
            return false;
        }
        m_error.clear();
        try
        {
            return handle(event);
        }
        catch (const std::exception &error)
        {
            m_error = error.what();
            m_panel = Panel::none;
        }
        return false;
    }

    bool Monitor::handle(const Event &e)
    {
        auto key = e.is_character() ? e.character() : "";
        if (key.size() == 1 && key[0] >= 'A' && key[0] <= 'Z')
        {
            key[0] = char(std::tolower(key[0]));
        }
        if (m_editor)
        {
            m_editor->input(e);
            if (m_editor->closed)
            {
                auto editor = std::move(m_editor);
                if (!editor->saved.empty())
                {
                    open(editor->saved);
                }
                if (editor->showOverview)
                {
                    select(Page::overview);
                }
                if (!editor->command.empty())
                {
                    m_job = std::make_unique<Job>(editor->command);
                    m_request = editor->request;
                    m_console = tr("输出文件  ", "Output  ") + editor->command.at(2) + "\n";
                    m_status = Status::tool;
                    m_log_source = 2;
                    select(Page::logs);
                }
            }
            return false;
        }
        if (!m_options.attach && !m_job)
        {
            if ((key == "n" || (key == "w" && Editor::has_quickstart())) &&
                (m_panel == Panel::none || m_panel == Panel::files))
            {
                m_editor = std::make_unique<Editor>(m_options.chinese, m_directory);
                if (key == "w")
                {
                    m_editor->quickstart();
                }
                return false;
            }
            if ((key == "d" || (key == "x" && has_tools())) && m_panel == Panel::none && !m_task.empty())
            {
                const auto archived = m_result / "scripts/MAIN_SCRIPT_FOR_RESTART.morph";
                const auto &definition = !m_result.empty() && fs::is_regular_file(archived) ? archived : m_task;
                auto editor = std::make_unique<Editor>(m_options.chinese, m_directory, definition, !m_result.empty());
                if (key == "x")
                {
                    editor->tools(m_result, last() < 0 ? 0 : int(number(m_row, 0)));
                }
                m_editor = std::move(editor);
                return false;
            }
        }
        const int delta = e == Event::ArrowUp || key == "k"     ? -1
                          : e == Event::ArrowDown || key == "j" ? 1
                          : e == Event::PageUp                  ? -10
                          : e == Event::PageDown                ? 10
                                                                : 0;
        const auto move = [&](int index, int count)
        {
            const int end = std::max(0, count - 1);
            return e == Event::Home ? 0 : e == Event::End ? end : std::clamp(index + delta, 0, end);
        };
        if (m_panel != Panel::none)
        {
            if (e == Event::Escape)
            {
                m_panel = Panel::none;
                return m_task.empty() && m_result.empty();
            }
            if (m_panel == Panel::files)
            {
                m_file = move(m_file, int(m_files.size()));
                if (key == "q")
                {
                    return true;
                }
                if (e == Event::Backspace || e == Event::ArrowLeft)
                {
                    browse(m_directory.parent_path());
                }
                else if (e == Event::Return || e == Event::ArrowRight)
                {
                    open(m_files[m_file]);
                }
            }
            else if (m_panel == Panel::run)
            {
                std::array fields{&m_options.iterations, &m_options.device, &m_options.workers, &m_run_path};
                auto &value = *fields[m_edit];
                if (e == Event::Tab || e == Event::ArrowUp || e == Event::ArrowDown || e == Event::TabReverse)
                {
                    m_edit = (m_edit + (delta < 0 || e == Event::TabReverse ? 3 : 1)) % 4;
                    m_replace = true;
                }
                else if (key == "f" && !m_result.empty())
                {
                    m_fork = !m_fork;
                }
                else if (e == Event::Backspace && !value.empty())
                {
                    do
                    {
                        unsigned char c = value.back();
                        value.pop_back();
                        if ((c & 0xc0) != 0x80)
                        {
                            break;
                        }
                    } while (!value.empty());
                    m_replace = false;
                }
                else if (e == Event::Return)
                {
                    if (m_options.iterations.empty() || m_options.device.empty())
                    {
                        m_error = tr("请填写步数和设备", "Enter steps and device");
                    }
                    else if (can_run())
                    {
                        start(false);
                    }
                }
                else if (e.is_character() &&
                         ((m_edit == 3 && m_result.empty()) ||
                          (key.size() == 1 && (std::isdigit((unsigned char)key[0]) ||
                                               ((m_edit == 1 || m_edit == 2) &&
                                                (std::isalpha((unsigned char)key[0]) || key == ":" || key == ","))))))
                {
                    if (m_replace)
                    {
                        value.clear();
                    }
                    m_replace = false;
                    if (m_edit == 3 || value.size() < (m_edit ? 40u : 9u))
                    {
                        value += e.character();
                    }
                }
            }
            else if (e == Event::Return || key == "y" || (m_panel == Panel::help && key == "?"))
            {
                const auto panel = m_panel;
                m_panel = Panel::none;
                if (panel == Panel::detach)
                {
                    return true;
                }
                if (panel == Panel::stop && m_job && m_announced)
                {
                    detail::publish(m_result / "log/.stop-after-step", "");
                    m_status = Status::stopping;
                }
            }
            return false;
        }

        if (m_page == Page::task && !m_sections.empty())
        {
            if (e == Event::Return || e == Event::ArrowRight)
            {
                m_inspect = true;
                return false;
            }
            if (e == Event::ArrowLeft || (m_inspect && e == Event::Escape))
            {
                m_inspect = false;
                return false;
            }
            if (delta || e == Event::Home || e == Event::End)
            {
                if (m_inspect || e == Event::PageUp || e == Event::PageDown)
                {
                    m_scroll = move(m_scroll, int(m_sections[m_section].rows.size()));
                }
                else
                {
                    m_section = move(m_section, int(m_sections.size()));
                    m_scroll = 0;
                }
                return false;
            }
        }

        if (key == "q" || e == Event::Escape)
        {
            if (!m_job)
            {
                return true;
            }
            m_panel = Panel::detach;
        }
        else if (key == "?")
        {
            m_panel = Panel::help;
        }
        else if (key == "e")
        {
            m_options.chinese = !m_options.chinese;
        }
        else if (key == "o" && !m_job)
        {
            browse(m_directory);
        }
        else if (key == "c" && !m_job && !m_options.attach && !m_task.empty())
        {
            start(true);
        }
        else if (key == "r" && can_run())
        {
            m_edit = 0;
            m_replace = true;
            m_run_path = m_result.empty() ? utf8(m_options.output) : "";
            m_fork = false;
            m_panel = Panel::run;
        }
        else if (key == "s" && m_job && m_announced && m_status == Status::running)
        {
            m_panel = Panel::stop;
        }
        else if (key.size() == 1 && key >= "1" && key <= "5")
        {
            select(Page(key[0] - '1'));
        }
        else if (e == Event::Tab || e == Event::TabReverse)
        {
            select(Page((int(m_page) + (e == Event::Tab ? 1 : 4)) % 5));
        }
        else if (m_page == Page::logs && key == "l")
        {
            m_log_source = (m_log_source + 1) % 3;
            select(Page::logs);
        }
        else if ((m_page == Page::history || m_page == Page::overview) && !m_series.empty() &&
                 (e == Event::ArrowLeft || e == Event::ArrowRight))
        {
            const int count = int(m_series.size());
            m_series_index = (m_series_index + (e == Event::ArrowLeft ? -1 : 1) + count) % count;
        }
        else if (delta || e == Event::Home || e == Event::End)
        {
            if (m_page == Page::overview || m_page == Page::history)
            {
                m_row = move(m_row, last() + 1);
                m_follow = m_row >= last();
            }
            else
            {
                m_scroll = move(m_scroll, m_page == Page::logs ? int(m_log.size()) : int(m_labels.size()));
                if (m_page == Page::logs)
                {
                    m_tail = e == Event::End;
                }
            }
        }
        return false;
    }
}
