#pragma once

#include "optcore/modelparams/base_model_component.h"

#include <array>
#include <set>
#include <string>
#include <vector>

#include <controller.h>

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
        void add_to_assembly(torchfea::AssemblyDefinition &p_assembly);

        /// Mesh this component for the current design.
        ///
        /// @return TorchFEA part definition.
        virtual torchfea::PartDefinition build_part() = 0;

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
        /// Set the exterior region and use an identity placement when none is supplied.
        ///
        /// @param[in] p_name Registered part name.
        /// @param[in] p_exterior Exterior surface set.
        /// @param[in] p_instances Assembly placements in registration order.
        Part(std::string p_name, std::string p_exterior, std::vector<Instance> p_instances);

        /// Register a placement of this part.
        ///
        /// @param[in] p_instance Name and rigid pose in the assembly.
        void add_instance(Instance p_instance);

    private:
        std::vector<Instance> m_instances; ///< Assembly placements in task order.
    };
}
