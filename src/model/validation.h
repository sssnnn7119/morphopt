#pragma once

#include "document.h"
#include <map>

namespace morphopt::model
{
    /// Validate individual editor inputs before committing them to the task.
    bool valid_number(const Json &value, const Json &spec = {});
    bool valid_identifier(const std::string &name);
    bool available_name(const Json &doc, const std::string &family, const std::string &name);
    bool valid_channel(const Json &channels, const Json &pair);
    std::string workspace_limit_issue(const Json &value, bool zh);
    std::string workspace_issue(const Json &doc, const Json &term, bool zh);
    std::string snippet_issue(const Json &doc, const Json &snippet, const Json &values, bool zh);

    /// Host-supplied information that is unavailable in a standalone terminal.
    struct Inspection
    {
        std::map<std::string, int> face_counts;
        CapReader read_caps;
        std::function<std::string(const Json &)> initial_design, python;
    };
    struct Issue
    {
        Path path;
        std::string message;
    };
    std::vector<Issue> issues(const Json &doc, const std::filesystem::path &base, bool zh,
                              const Inspection &inspection = {});
}
