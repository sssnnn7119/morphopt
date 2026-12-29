#pragma once
#include "assets.h"

namespace morphopt::model
{
    /// Locate the saved task in a result directory. Compiled tasks may have no definition.
    std::filesystem::path archived_task(const std::filesystem::path &root);
    bool is_archive(const std::filesystem::path &root);
    bool can_resume(const std::filesystem::path &root);

    /// Read the ordered definition without running user code. Editors can keep the original bytes.
    Json read(const std::filesystem::path &file, std::string *source = nullptr);

    /// Resolve task sections for the numerical parser. A compiled objective omits the restart bundle.
    Json prepare_task(Json document, const std::filesystem::path &directory, Bundle *archive);
    /// Publish a prepared bundle. Future branches use the published files as their source.
    void publish(Bundle &bundle, const std::filesystem::path &file);

    /// Recover field order and numeric types after editing with an unordered JSON frontend.
    /// The explicit load case sequence takes precedence over the source document.
    Json ordered_document(const Json &document, std::string_view original, const std::vector<std::string> &steps);
    std::vector<std::string> step_order(std::string_view original);

    /// Expand optional fields and resolve linked paths for the read-only source view.
    Json preview_document(Json doc, const std::filesystem::path &base);
    std::string serialize(const Json &doc);
    /// Write one document without copying assets, e.g. a temporary worker input.
    void write(const std::filesystem::path &file, const Json &doc);
    /// Publish a task after writing the assets it owns. Return its relocated definition.
    Json save(Json doc, const std::filesystem::path &base, const std::filesystem::path &file,
              AssetScope scope = AssetScope::Linked);
}
