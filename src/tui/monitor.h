#pragma once

#include "job.h"
#include "editor.h"
#include "postprocess/history_table.h"

#include <memory>

#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>

namespace morphopt::tui
{
    enum class Page
    {
        task,
        overview,
        history,
        optimizers,
        logs
    };
    struct Options
    {
        std::filesystem::path path, output;
        std::optional<Page> page;
        [[nodiscard]] model::RunDevices run_devices() const;
        std::string device, workers, iterations = "0";
        bool create = false, edit = false, attach = false, snapshot = false, chinese = true;
    };

    struct TaskSection
    {
        struct Row
        {
            std::string key, value;
            int depth = 0;
            bool heading = false;
        };
        std::string kind;
        std::vector<Row> rows;
    };

    /// Project the saved task into a summary and one parameter list per module.
    std::vector<TaskSection> describe_task(const Json &document);

    /// A single terminal session. Opening an archive never executes code from its scripts directory.
    class Monitor
    {
    public:
        explicit Monitor(Options p_options);
        void refresh();
        [[nodiscard]] bool stopping() const { return m_status == Status::stopping; }
        /// Return true when the session can exit.
        bool input(const ftxui::Event &p_event);
        [[nodiscard]] ftxui::Element render(int p_width, int p_height) const;
        [[nodiscard]] const auto &result() const { return m_result; }

    private:
        using Element = ftxui::Element;
        enum class Panel
        {
            none,
            files,
            run,
            help
        };
        enum class Status
        {
            ready,
            archive,
            checking,
            checked,
            running,
            stopping,
            stopped,
            completed,
            tool,
            failed
        };
        Options m_options;
        Page m_page = Page::task;
        Panel m_panel = Panel::none;
        Status m_status = Status::ready;
        std::filesystem::path m_task, m_result, m_directory;
        std::vector<std::filesystem::path> m_files;
        std::unique_ptr<Job> m_job;
        std::unique_ptr<Editor> m_editor;
        std::filesystem::path m_request;
        model::RunDevices m_devices;
        std::string m_task_output;
        struct RunForm
        {
            model::RunDevices devices;
            std::string steps, threads, path;
            int path_row() const { return 3 + devices.count(); }
        } m_run;
        bool m_from_archive = false;
        bool m_has_cad = false;
        bool m_fork = false;
        std::string m_console, m_error;
        HistoryTable m_history;
        std::filesystem::file_time_type m_written{};
        std::vector<std::string> m_labels, m_log;
        std::vector<TaskSection> m_sections;
        int m_section = 0;
        bool m_inspect = false;
        std::vector<int> m_series;
        int m_row = 0, m_series_index = 0, m_log_source = 0, m_scroll = 0, m_file = 0, m_edit = 0;
        bool m_follow = true, m_tail = true, m_announced = false, m_replace = true;

        std::string tr(const char *zh, const char *en) const { return m_options.chinese ? zh : en; }
        int last() const { return int(m_history.rows.size()) - 1; }
        bool has_tools() const { return m_has_cad || last() >= 0; }
        bool can_run() const;
        void open(const std::filesystem::path &path);
        void browse(const std::filesystem::path &path);
        void start(bool check);
        void edit_run(const ftxui::Event &event);
        void read_history();
        void read_log();
        void select(Page page);
        bool handle(const ftxui::Event &event);
        Element overview(bool wide) const;
        Element history(bool wide) const;
        Element details() const;
        Element chart(int column) const;
        Element dialog(int width) const;
        Element task(int width) const;
        Element body(int width, int height) const;
        double number(int row, int column) const;
        int column(std::string_view name) const;
    };
}
