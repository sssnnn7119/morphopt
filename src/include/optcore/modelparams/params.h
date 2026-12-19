#pragma once

#include "optcore/modelparams/feaparams.h"
#include "optcore/modelparams/geometry.h"
#include "optcore/modelparams/materialsparams.h"

#include <pybind11/pytypes.h>

#include <filesystem>

namespace morphopt
{
    /// Model shared by the solver, updater and objective.
    struct Params
    {
        GeometryParams m_geometry;   ///< Parts and their assembly placements.
        FEAParams m_feamodel;        ///< FEA interfaces and load steps.
        MaterialsParams m_materials; ///< Material assignments.

        std::size_t m_num_elements = 0; ///< Total volume elements in the last assembly.
        std::size_t m_num_nodes = 0;    ///< Total volume nodes in the last assembly.

        /// Register geometry before resolving FEA and material references.
        ///
        /// @param[in] p_nodes Top-level components keyed by kind.
        explicit Params(const Json &p_nodes);

        /// Restore or refresh the control meshes before building the model.
        ///
        /// @param[in] p_log Task log directory.
        /// @param[in] p_step One-based outer step.
        void reinitialize(const std::filesystem::path &p_log, int p_step);

        /// Assemble the meshed geometry, materials and FEA components.
        ///
        /// @param[in] p_cache Task cache directory.
        /// @return Initialized TorchFEA controller for the current design.
        pybind11::object create_feamodel(const std::filesystem::path &p_cache);

        /// Persist the updated geometry after a completed outer step.
        ///
        /// @param[in] p_log Task log directory.
        /// @param[in] p_step Completed one-based outer step.
        void save(const std::filesystem::path &p_log, int p_step) const;
    };
}
