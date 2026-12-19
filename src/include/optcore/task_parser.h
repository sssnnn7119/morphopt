#pragma once

#include "optcore/controller.h"
#include <array>
#include <optional>

namespace morphopt
{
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

        /// Override execution settings before building and archiving the task.
        ///
        /// @param[in] p_device Single worker and updater device, empty to keep the declared devices.
        /// @param[in] p_output Optional result folder override.
        void override_execution(const std::string &p_device, const std::string &p_output);

        /// Build an independent, validated controller in dependency order.
        ///
        /// @param[in] p_objective Optional C++ objective replacing the task objective node.
        /// @return Task owning its model, solver, updaters and objective.
        [[nodiscard]] Controller parse(std::optional<ObjectiveFunction> p_objective = std::nullopt) const;

        /// Freeze the effective document for manual resume.
        ///
        /// @param[in] p_path Destination task file.
        void save(const std::filesystem::path &p_path) const;

        /// Decode a part including all assembly placements and surfaces.
        ///
        /// @param[in] p_part Named part node.
        /// @return Boundary part ready for shared ownership by the geometry collection.
        static std::shared_ptr<BoundaryPart> parse_part(const Json &p_part);

    private:
        Json m_document; ///< Source document with execution overrides.

        /// Decode geometry, FEA components, steps and materials.
        ///
        /// @param[in] p_nodes Root children indexed by kind.
        /// @return Registered model.
        static Params parse_params(const Json &p_nodes);

        /// Decode one load, coupling, boundary condition or reference point.
        ///
        /// @param[in] p_node Named FEA component node.
        /// @return Owned FEA definition.
        static std::unique_ptr<BaseFEAComponent> parse_component(const Json &p_node);

        /// Read worker placement and explicit step chains.
        ///
        /// @param[in] p_settings Solver parameters.
        /// @return Solver for the registered model.
        static Solver parse_solver(const Json &p_settings);

        /// Bind update definitions to the registered model.
        ///
        /// @param[in] p_settings Updater parameters.
        /// @param[in,out] p_params Model owning the target parts.
        /// @return Updates in registration order.
        static Updaters parse_updaters(const Json &p_settings, Params &p_params);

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
