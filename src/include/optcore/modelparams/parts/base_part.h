#pragma once

#include "optcore/modelparams/base_model_component.h"

#include <array>
#include <set>
#include <string>
#include <vector>

#include <pybind11/pytypes.h>

#include <filesystem>

namespace morphopt
{
    /// Part shared by all placements of the same geometry.
    class Part : public BaseModelComponent
    {
    public:
        /// Rigid placement in the assembly.
        struct Instance
        {
            std::string m_name;                  ///< Unique assembly name.
            std::array<double, 3> m_translation; ///< XYZ offset in model units.
            std::array<double, 3> m_rotation;    ///< Exponential coordinates in radians.
        };

        std::string m_exterior_surface;       ///< Surface set shown by default.
        std::set<std::string> m_surface_sets; ///< Surface sets available to loads.
        std::set<std::string> m_node_sets;    ///< Node sets available to boundary conditions.

        /// Inspect instance definitions in declaration order.
        ///
        /// @return Placements owned by this part.
        [[nodiscard]] const auto &instances() const { return this->m_instances; }

        /// Build the part and register its placements in the assembly.
        ///
        /// @param[in,out] p_assembly TorchFEA geometry definition.
        /// @param[in] p_cache Working directory for the current model.
        void add_to_assembly(const pybind11::object &p_assembly, const std::filesystem::path &p_cache);

        /// Mesh this component for the current design.
        ///
        /// @param[in] p_cache Part-specific geometry directory.
        /// @return TorchFEA part definition.
        virtual pybind11::object build_part(const std::filesystem::path &p_cache) = 0;

        /// Initialize, restore or refresh geometry for the next solve.
        ///
        /// @param[in] p_folder Geometry archive for this part.
        /// @param[in] p_step One-based iteration about to start.
        virtual void reinitialize(const std::filesystem::path &p_folder, int p_step) = 0;

        /// Save the accepted geometry of this part.
        ///
        /// @param[in] p_folder Geometry archive for this part.
        /// @param[in] p_step Completed iteration.
        virtual void save(const std::filesystem::path &p_folder, int p_step) const = 0;

    protected:
        /// Read common part settings and register an identity placement if none is specified.
        ///
        /// @param[in] p_part Named part node.
        /// @param[in] p_geometry_kind Child kind handled by the concrete geometry.
        Part(const Json &p_part, const std::string &p_geometry_kind);

        /// Register a placement of this part.
        ///
        /// @param[in] p_instance Name and rigid pose in the assembly.
        void add_instance(Instance p_instance);

    private:
        std::vector<Instance> m_instances; ///< Assembly placements in task order.
    };
}
