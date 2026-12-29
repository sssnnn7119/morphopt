#pragma once

#include "optcore/modelparams/parts/fixed_part.h"

namespace morphopt
{
    /// Fixed tetrahedral mesh generated from an ordered TorchFEA CAD history.
    class CADPart : public FixedPart
    {
    public:
        void initialize() override
        {
            Part::initialize();
            define_operations();
        }

        /// Construct a CAD history and submit it with set_history() during registration.
        virtual void define_operations() {}

        /// Replay the operations once and retain the mesh with stable face names.
        ///
        /// @param[in] p_name Part registration name.
        /// @param[in] p_history CAD operations, mesh spacing and exterior selection.
        /// @param[in] p_order Interpolation order, one or two.
        /// @param[in] p_instances Assembly placements, defaulting to the identity.
        /// @param[in] p_exterior Exterior selection named by the CAD history.
        CADPart(std::string p_name, const torchfea::api::CADHistory &p_history, int p_order,
                std::vector<Instance> p_instances = {}, std::string p_exterior = "extern");

    protected:
        /// Start a class-defined part. Operations run after the subclass is fully constructed.
        explicit CADPart(std::string p_name, std::string p_exterior = "extern")
            : FixedPart(std::move(p_name), std::move(p_exterior), {})
        {
        }

        /// Mesh the completed history once and register the resulting selections.
        void set_history(const torchfea::api::CADHistory &p_history, int p_order);

        /// Add custom face and node sets before the source mesh is cached.
        virtual void define_mesh_sets([[maybe_unused]] torchfea::api::PartDefinition &p_part) const {}
    };
}
