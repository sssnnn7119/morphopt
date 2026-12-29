#pragma once

#include "utils/json.h"
#include <filesystem>
#include <functional>
#include <set>

namespace morphopt::model
{
    using Path = Json::json_pointer;

    /// The ordered .morph tree is the editable model. Paths identify nodes without view-specific IDs.
    struct Section
    {
        const char *kind;
        const char *name;
    };
    inline constexpr Section sections[] = {{"geometry", "Geometry"},
                                           {"loads", "Loads"},
                                           {"steps", "Load steps"},
                                           {"materials", "Materials"},
                                           {"objective", "Objective Function"},
                                           {"solver", "Solver"},
                                           {"updater", "Updater"}};

    /// Field descriptions, legal types, initial values and captions shared by both editors.
    const Json &catalog();
    const Json &field(const Json &value, const std::string &key);
    std::string text(const Json &value, const std::string &key, const std::string &fallback = {});
    std::vector<std::string> child_kinds(const std::string &family, const std::string &type);
    /// Apply editable defaults, reporting unsupported fields and recovered sections.
    std::pair<Json, std::vector<std::string>> import_document(const Json &source, bool chinese);
    Json blank(const std::string &label = "untitled");
    Json defaults(const std::string &family, const std::string &type);
    const Json &children(const Json &doc, const std::string &family);
    Path module(const Json &doc, const std::string &kind);
    Json make_node(const std::string &family, const std::string &type, const std::string &name);
    std::string unique_name(const std::vector<std::string> &used, const std::string &prefix);
    /// Prepare a child with contextual defaults before any interactive file or feature selection.
    Json new_child(const Json &doc, const Path &parent, const std::string &family, const std::string &type,
                   const std::filesystem::path &base = {});
    /// Insert a model child and update all dependent load cases and surface references.
    Path insert(Json &doc, const Path &parent, Json node, const std::string &copy_from = {});
    /// Move an array item, or erase it if the destination is negative.
    void rearrange(Json &doc, const Path &list, int from, int to);
    void remove_references(Json &doc, const Json &node);
    std::string instance_field(const std::string &field);
    Json material(const std::string &type, const std::string &model, bool file);
    /// Preserve shared parameters when switching the material law or its field source.
    Json change_material(const Json &current, const std::string &law, bool file);
    /// Select an instance, point or INP source and invalidate dependent selections.
    void assign_reference(const Json &doc, Json &params, const std::string &key, const std::string &value,
                          const std::filesystem::path &base);
    void assign_part(const Json &doc, Json &material, const std::string &name, const std::filesystem::path &base = {});
    /// A single list of expression operands, with paths relative to the objective settings.
    struct Objectives
    {
        explicit Objectives(const Json &settings);
        std::vector<std::pair<std::string, Path>> entries;
        std::string sum, expression;
    };
    /// Remove an objective or metric and keep expression operands in registration order.
    void erase_response(Json &doc, const Path &path);
    /// Create a displacement, workspace objective, or metric for the selected controls.
    Json response(const std::string &kind, const std::string &reference = {}, const std::string &step = {});
    /// Resize or reorder both axes of the per-surface clearance matrix.
    Json distance_matrix(const Json &values, int count, const std::vector<int> &order = {});
    Json term(const std::string &type, int surfaces = 0);
    Json updater(const Json &target);
    bool is_updatable(const std::string &type);
    /// Include the current component when editing an existing binding.
    std::vector<Path> updater_targets(const Json &doc, bool material, const std::string &current = {});
    /// Resolve the available objective, penalty, symmetry or strategy types in catalogue order.
    std::vector<std::string> term_options(const Json &doc, const Json &config, const std::string &family);
    inline const std::vector<std::string> offset_penalties{"InwardCurvatureRadius", "OffsetSurfaceMinThickness"};
    /// Adapt distance matrices and offset constraints when switching the target part.
    void retarget(const Json &doc, Json &config, const std::string &name);
    /// Match each volume constraint to its SIMP material's element block.
    void sync_volume_blocks(Json &doc);
    Json load_defaults(const std::string &type, Json values = Json::array());
    Json amplitudes(const Json &doc);
    std::vector<std::string> names(const Json &doc, const std::string &family);
    std::vector<Path> cad_parts(const Json &doc);
    int surface_count(const Json &part);
    int surface_count(const Json &doc, const std::string &part);
    struct BoundarySurface
    {
        Json params = Json::object();
        std::vector<Json> poses;
    };
    std::vector<BoundarySurface> boundary_surfaces(const Json &part, const Json &updates);
    struct PartSets
    {
        std::vector<std::string> nodes, surfaces, elements;
        std::string name;
        const std::vector<std::string> &for_field(const std::string &key) const;
    };
    /// File-backed surfaces may supply their cap metadata from a geometry reader.
    using CapReader = std::function<bool(const Json &)>;
    bool has_end_caps(const Json &surface, const CapReader &read_caps = {});
    /// Inspect INP headers without loading coordinates or element connectivity.
    std::vector<PartSets> inp_parts(const std::filesystem::path &file);
    std::vector<std::string> live_operations(const Json &children, size_t limit);
    PartSets part_sets(const Json &part, const Json &updates, int face_count = 0, const CapReader &read_caps = {},
                       const std::filesystem::path &base = {});
    void sync_sets(Json &doc, Json &part, const CapReader &read_caps = {});
    void remap_surfaces(Json &doc, Json &part, int from, int to);
    void rename(Json &doc, const std::string &kind, const std::string &before, const std::string &after);
    struct CaseReferences
    {
        std::string name;
        std::vector<Path> affected;
        std::set<std::string> retained, owners;
        std::vector<std::string> unused;

        /// Apply the editor's two choices to the inspected document in one edit.
        void apply(Json &doc, bool remove_terms, bool remove_unused = false) const;
    };
    /// Include explicit solver groups and references from all terms outside the edit.
    CaseReferences case_references(const Json &doc, const Path &term, const std::string &name = {});
    void workspace_cases(Json &doc, const Path &term);
    /// Resample only when the quadrature changes. Keep edits to existing case amplitudes otherwise.
    void edit_workspace(Json &doc, const Path &path, const std::string &key, Json value);
    std::vector<std::string> expression_variables(const std::string &expression, const std::vector<std::string> &names);
    void replace_variable(std::string &expression, const std::string &before, const std::string &after);
}
