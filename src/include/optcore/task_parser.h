#pragma once

#include "optcore/controller.h"
#include "optcore/modelparams/materials/models.h"
#include "utils/json.h"

#include <array>
#include <optional>

namespace morphopt
{
    class BaseSurface;
    class BoundaryPart;
    class UpdaterBoundaryPart;

    /// Translate a .morph document into the same objects as a compiled task.
    class TaskParser
    {
    public:
        /// Read a task document without evaluating user callbacks.
        ///
        /// @param[in] p_path Path to the task file.
        explicit TaskParser(const std::filesystem::path &p_path);

        /// Build an independent, validated controller in dependency order.
        ///
        /// @param[in] p_objective Optional C++ objective replacing the task objective node.
        /// @return Task owning its model, solver, updaters and objective.
        [[nodiscard]] Controller parse(std::optional<ObjectiveFunction> p_objective = std::nullopt) const;

        /// Decode a part including all assembly placements and surfaces.
        ///
        /// @param[in] p_part Named part node.
        /// @param[in] p_updates Geometry updates defining grid divisibility, symmetries and surface relations.
        /// @return Part ready for shared ownership by the geometry collection.
        static std::shared_ptr<Part> parse_part(const Json &p_part, const Json &p_updates = Json::array());

        /// Decode the CAD history for both interactive previews and volume meshing.
        /// @param[in] p_part CAD part with ordered operations and resolved STEP paths.
        /// @return TorchFEA document without a tetrahedral mesh.
        static torchfea::api::CADHistory parse_cad(const Json &p_part);

    private:
        Json m_document;                   ///< Device-independent task definition.
        std::filesystem::path m_directory; ///< Base directory for task-relative files.

        /// Runtime sections and the portable restart definition with its assets.
        struct PreparedTask
        {
            Json m_nodes;      ///< Root sections indexed by kind, with resolved model paths and scripts.
            History m_history; ///< Restart document and assets, empty for compiled objectives.
        };

        /// Resolve runtime paths and archive external and embedded resources in declaration order.
        ///
        /// @param[in] p_compiled Skip the task objective and restart document for a C++ objective.
        /// @return Runtime sections and the archive for this parse.
        [[nodiscard]] PreparedTask prepare_assets(bool p_compiled) const;

        /// Read the embedded bytes or external file of a CAD import.
        /// @param[in] p_params StepImport parameters with a resolved file or base64 data.
        /// @return Raw STEP bytes.
        static std::string read_step(const Json &p_params);

        /// Decode geometry, FEA components, steps and materials.
        ///
        /// @param[in] p_nodes Root children indexed by kind.
        /// @return Registered model.
        static Params parse_params(const Json &p_nodes);

        /// Construct a boundary surface using the grid divisibility required by its symmetry rules.
        ///
        /// @param[in] p_params Surface definition.
        /// @param[in] p_index Position in the part's surface list.
        /// @param[in] p_rules Ordered symmetry and relation rules for the part.
        /// @return Surface ready for registration on the part.
        [[nodiscard]] static std::unique_ptr<BaseSurface> parse_surface(const Json &p_params, std::size_t p_index,
                                                                        const std::vector<const Json *> &p_rules);

        /// Construct a CAD, box or imported mesh with the declared placements.
        ///
        /// @param[in] p_part Named part node.
        /// @param[in] p_instances Placements in declaration order.
        /// @return Fixed part and its reusable reference mesh.
        static std::shared_ptr<Part> parse_fixed_part(const Json &p_part, std::vector<Part::Instance> p_instances);

        /// Decode the constitutive model for a material.
        ///
        /// @param[in] p_settings Material parameters.
        /// @return Typed constitutive parameters.
        static MaterialModels::MaterialParameters parse_material(const Json &p_settings);

        /// Decode one load, coupling, boundary condition or reference point.
        ///
        /// @param[in] p_node Named FEA component node.
        /// @return Owned FEA definition.
        static std::unique_ptr<BaseFEAComponent> parse_component(const Json &p_node);

        /// Bind update definitions to the registered model.
        ///
        /// @param[in] p_settings Updater parameters.
        /// @param[in] p_params Model owning the target parts.
        /// @return Updates in registration order.
        static Updaters parse_updaters(const Json &p_settings, const Params &p_params);

        /// Define one shape subproblem and its geometric constraints.
        ///
        /// @param[in] p_update Boundary update parameters.
        /// @param[in] p_part Shared target for the weak updater binding.
        /// @return Update bound to this part.
        static std::unique_ptr<UpdaterBoundaryPart> parse_boundary_update(const Json &p_update,
                                                                          const std::shared_ptr<BoundaryPart> &p_part);

        /// Decode scalar responses and their expression.
        ///
        /// @param[in] p_definition Objective function parameters.
        /// @param[in] p_fea Model used to resolve reference points.
        /// @return Objective with its requested dependencies.
        static ObjectiveFunction parse_objective(const Json &p_definition, const FEAParams &p_fea);

        /// Translate weighted responses and workspace quadrature from UI tasks into a native callback.
        ///
        /// @param[in] p_settings Objective node parameters.
        /// @param[in] p_fea Registered components and steps.
        /// @return Scalar objective with its load dependencies.
        static ObjectiveFunction parse_objective_terms(const Json &p_settings, const FEAParams &p_fea);

        /// Resolve the signed sum in declaration-independent expression order.
        ///
        /// @param[in] p_expression Scalar expression supplied by the task.
        /// @param[in] p_variables Declared variables indexed by name.
        /// @return Signed variable names, including repeated terms.
        static std::vector<std::pair<char, std::string>> parse_terms(const std::string &p_expression,
                                                                     const Json &p_variables);

        /// Read a nonempty string without converting numbers or nulls.
        ///
        /// @param[in] p_object Owning JSON object.
        /// @param[in] p_key Required string field.
        /// @return Validated field value.
        static std::string text(const Json &p_object, const std::string &p_key);

        /// Read a positive finite scalar.
        ///
        /// @param[in] p_object Owning JSON object.
        /// @param[in] p_key Required numeric field.
        /// @return Validated positive value.
        static double positive(const Json &p_object, const std::string &p_key);

        /// Read a positive integer without truncation.
        ///
        /// @param[in] p_object Owning JSON object.
        /// @param[in] p_key Required integer field.
        /// @return Validated count.
        static int count(const Json &p_object, const std::string &p_key);

        /// Read a three-dimensional coordinate or rotation.
        ///
        /// @param[in] p_object Owning JSON object.
        /// @param[in] p_key Required vector field.
        /// @return Three components in model order.
        static std::array<double, 3> xyz(const Json &p_object, const std::string &p_key);
    };
}
