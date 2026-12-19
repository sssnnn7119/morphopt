#pragma once

#include "optcore/modelparams/feaparams.h"
#include "optcore/modelparams/geometry.h"
#include "optcore/modelparams/materialsparams.h"

#include <controller.h>
#include <torch/ordered_dict.h>

#include <filesystem>
#include <functional>

namespace morphopt
{
    /// Component tensors in geometry, FEA and material registration order.
    using DesignVariables = torch::OrderedDict<std::string, at::Tensor>;
    using ApplyDesign = std::function<void(torchfea::AssemblyDefinition &, const DesignVariables &)>;

    /// Model shared by the solver, updater and objective.
    struct Params
    {
        GeometryParams m_geometry;   ///< Parts and their assembly placements.
        FEAParams m_feamodel;        ///< FEA interfaces and load steps.
        MaterialsParams m_materials; ///< Material assignments.

        std::size_t m_num_elements = 0; ///< Total volume elements in the last assembly.
        std::size_t m_num_nodes = 0;    ///< Total volume nodes in the last assembly.

        /// Restore or refresh the control meshes before building the model.
        ///
        /// @param[in] p_log Task log directory.
        /// @param[in] p_step One-based outer step.
        void reinitialize(const std::filesystem::path &p_log, int p_step);

        /// Assemble the meshed geometry, materials and FEA components.
        ///
        /// @return Initialized TorchFEA controller for the current design.
        std::unique_ptr<torchfea::FEAController> create_feamodel();

        /// Gather all active components at the current equilibrium.
        /// @return Shaped tensors keyed by collection/component.
        DesignVariables obtain_design_sensitivity_vars() const;

        /// Reconnect all component graphs to a local definition.
        /// @param[in] p_design Named design views on the TorchFEA leaf.
        /// @param[in,out] p_model Temporary model at the solved values.
        void modify_assembly(const DesignVariables &p_design, torchfea::AssemblyDefinition &p_model) const;

        /// Persist the updated geometry after a completed outer step.
        ///
        /// @param[in] p_log Task log directory.
        /// @param[in] p_step Completed one-based outer step.
        void save(const std::filesystem::path &p_log, int p_step) const;
    };
}
