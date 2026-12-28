#pragma once
#include "document.h"

namespace morphopt::model
{
    inline constexpr auto restart_file = "scripts/MAIN_SCRIPT_FOR_RESTART.morph";

    std::string read_asset(const std::filesystem::path &file, const std::string &kind);
    std::string decode_step(std::string_view data);

    enum class AssetScope
    {
        InitialDesign, ///< Capture initial surfaces and fields, rebase other links.
        Linked,        ///< Copy every external input, retain inline definitions.
        All            ///< Also extract embedded STEP and Python sources.
    };

    struct Asset
    {
        std::string name, embedded;
        std::filesystem::path source; ///< Linked files stay on disk until preview or publication.
        std::string bytes() const;
        std::vector<std::string> references;
        Path owner;
    };
    struct Bundle
    {
        Json document;
        std::vector<Asset> assets;
    };

    /// Path fields use the same file picker and relocation rules, even before a file is selected.
    inline bool asset_field(std::string_view key)
    {
        return key == "file" || key == "mesh_file" || key == "path_stl";
    }

    /// Find external references in a task or a subtree.
    std::vector<Path> assets(const Json &doc);
    /// Resolve links absolutely for workers or relative to a new task directory.
    void relocate(Json &doc, const std::filesystem::path &base, const std::filesystem::path &destination = {});
    /// Plan a portable bundle without modifying any files.
    Bundle collect_assets(Json doc, const std::filesystem::path &base, const std::filesystem::path &destination,
                          AssetScope scope);
}
