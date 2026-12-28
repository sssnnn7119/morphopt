#pragma once
#include <ftxui/component/event.hpp>
#include "model/document.h"
#include "model/run_devices.h"
#include <ftxui/component/component_base.hpp>
#include <functional>
#include <deque>

namespace morphopt::tui
{
    using model::Path;

    /// Keyboard-driven forms over a private copy of a task. The monitor receives only saved files.
    class Editor
    {
    public:
        using File = std::filesystem::path;
        Editor(bool chinese, model::RunDevices &settings, File directory, File file = {}, bool copy = false);
        void input(const ftxui::Event &event);
        ftxui::Element render(int width, int height) const;
        void quickstart();
        void tools(const File &result, int iteration);
        bool closed = false;
        bool showOverview = false;
        File saved;
        std::vector<std::string> command;
        File request;

    private:
        struct Row
        {
            Path path;
            std::string title, value, help;
            std::string action;
            Json spec = Json::object();
            bool removable = false, inserts = false;
        };
        struct Level
        {
            Path path;
            std::string title;
            int cursor = 0;
        };
        struct Revision
        {
            Json doc;
            std::vector<Level> levels;
            int section;
        };
        model::RunDevices &devices;
        bool zh, sidebar = false, choosing = false, toolbox = false;
        File base, source, archive;
        Json doc, baseline;
        std::vector<Level> levels;
        int section = 0;
        std::deque<Revision> undo, redo;
        std::vector<Row> rows;
        std::string message, error, caption, buffer;
        std::vector<std::string> choices;
        int choice = 0, caret = 0;
        bool multiline = false, replace = false;
        ftxui::Component inputBox;
        std::function<void(int)> pick;
        std::function<void(std::string)> accept;

        std::string tr(const char *cn, const char *en) const { return zh ? cn : en; }
        std::string local(const Json &item, const char *key, const std::string &fallback = "") const;
        std::string heading(int index) const;
        bool wizard() const { return doc.contains("quickstart") && !doc.contains("root"); }
        void generate();
        Json wizard_item(const std::string &key) const;
        void set_option(const Path &path, const Json &value);
        void wizard_rows(const Path &path, const Json &v);
        void action(std::string title, std::string key, Path pos);
        void addition(std::string title, std::string key, Path pos);
        void field(Path pos, std::string title = "", Json spec = Json::object(), bool removable = false);
        void select(int index, bool focusModules = false);
        void rebuild();
        void change(const std::function<void()> &edit);
        void restore(bool forward);
        void choose(std::string title, std::vector<std::string> labels, std::function<void(int)> action,
                    int current = 0);
        void prompt(std::string title, std::string value, std::function<void(std::string)> action, bool multi = false);
        void dispatch(const ftxui::Event &event);
        void activate(Row row);
        void run_action(const Row &row);
        void enter_child(const Path &path);
        void add_response(const Path &settings, const std::string &type);
        void browse(const Row &row, const File &directory);
        void snippet(const Path &path, const Json &spec, Json arguments);
        void edit(const Row &row, bool raw = false);
        void assign(const Row &row, Json value);
        void rearrange(const Row &row, int offset);
        enum class SaveMode
        {
            current,
            copy,
            overview
        };
        void write(SaveMode mode);
        void expression(const Path &path);
        void tools_command(std::vector<std::string> args, Json data = nullptr);
    };
}
