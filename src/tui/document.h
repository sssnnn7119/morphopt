#pragma once

#include "utils/json.h"
#include <filesystem>

namespace morphopt::tui
{
    using Path = Json::json_pointer;

    /// The in-memory document is the ordered .morph tree, including fields unknown to the editor.
    namespace task
    {
        const Json &catalog();
        Json blank();
        Path module(const Json &doc, const std::string &kind);
        Json make_node(const std::string &family, const std::string &type, const std::string &name);
        Json material(const std::string &type, const std::string &model, bool file);
        void assign_part(const Json &doc, Json &material, const std::string &name);
        /// A single list of expression operands, with paths relative to the objective settings.
        struct Objectives
        {
            explicit Objectives(const Json &settings);
            std::vector<std::pair<std::string, Path>> entries;
            std::string sum, expression;
        };
        void reorder_terms(Json &settings, int from, int to);
        Json term(const std::string &type, int surfaces = 0);
        Json updater(const Json &target);
        Json amplitudes(const Json &doc);
        std::vector<std::string> names(const Json &doc, const std::string &family);
        std::vector<Path> cad_parts(const Json &doc);
        int surface_count(const Json &doc, const std::string &part);
        void remap_surfaces(Json &doc, const Json &part, int from, int to);
        void rename(Json &doc, const std::string &kind, const std::string &before, const std::string &after);
        void workspace_cases(Json &doc, const Path &term);
        std::vector<std::string> issues(const Json &doc, const std::filesystem::path &base, bool zh);
        std::vector<Path> assets(const Json &doc);
        Json save(Json doc, const std::filesystem::path &base, const std::filesystem::path &file);
    }
}
