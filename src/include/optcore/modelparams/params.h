#pragma once

#include "optcore/modelparams/feaparams.h"
#include "optcore/modelparams/geometry.h"
#include "optcore/modelparams/materialsparams.h"

#include <torchfea.hpp>
#include <torch/ordered_dict.h>

#include <filesystem>
#include <functional>
#include <memory>

namespace morphopt
{
    /// Component tensors in geometry, FEA and material registration order.
    using DesignVariables = torch::OrderedDict<std::string, at::Tensor>;
    /// Rebind a temporary definition and return the model to use for differentiation.
    using ApplyDesign =
        std::function<torchfea::api::AssemblyDefinition(torchfea::api::AssemblyDefinition, const DesignVariables &)>;

    /// Model shared by the solver, updater and objective.
    struct Params
    {
        std::unique_ptr<GeometryParams> m_geometry;   ///< Parts and their assembly placements.
        std::unique_ptr<FEAParams> m_feamodel;        ///< FEA interfaces and load steps.
        std::unique_ptr<MaterialsParams> m_materials; ///< Material assignments.

        /// Own the three model definitions. The controller initializes them after construction.
        explicit Params(std::unique_ptr<GeometryParams> p_geometry = std::make_unique<GeometryParams>(),
                        std::unique_ptr<FEAParams> p_feamodel = std::make_unique<FEAParams>(),
                        std::unique_ptr<MaterialsParams> p_materials = std::make_unique<MaterialsParams>());
        virtual ~Params() = default;

        /// Register geometry, loads, load cases and materials once, before binding the updaters.
        virtual void initialize();

        std::size_t m_num_elements = 0; ///< Total volume elements in the last assembly.
        std::size_t m_num_nodes = 0;    ///< Total volume nodes in the last assembly.

        /// Restore or refresh the control meshes before building the model.
        ///
        /// @param[in] p_log Task log directory.
        /// @param[in] p_step One-based outer step.
        virtual void reinitialize(const std::filesystem::path &p_log, int p_step);

        /// Assemble the meshed geometry, materials and FEA components.
        ///
        /// @return Initialized TorchFEA controller for the current design.
        virtual torchfea::api::FEAController create_feamodel();

        /// Gather all active components at the current equilibrium.
        /// @return Shaped tensors keyed by collection/component.
        virtual DesignVariables obtain_design_sensitivity_vars() const;

        /// Reconnect all component graphs to a local definition.
        /// @param[in] p_design Named design views on the TorchFEA leaf.
        /// @param[in] p_model Temporary model at the solved values.
        /// @return Assembly with the differentiable design applied.
        [[nodiscard]] virtual torchfea::api::AssemblyDefinition modify_assembly(
            const DesignVariables &p_design, torchfea::api::AssemblyDefinition p_model) const;

        /// Persist the updated geometry after a completed outer step.
        ///
        /// @param[in] p_log Task log directory.
        /// @param[in] p_step Completed one-based outer step.
        virtual void save(const std::filesystem::path &p_log, int p_step) const;
    };
}
