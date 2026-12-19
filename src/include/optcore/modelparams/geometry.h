#pragma once

#include "optcore/modelparams/baseparam.h"
#include "optcore/modelparams/parts/base_part.h"

namespace morphopt
{
    /// Register parts and resolve assembly names across all parts.
    class GeometryParams : public BaseParams<Part>
    {
    public:
        /// Create the declared parts in task order.
        ///
        /// @param[in] p_geometry Geometry node.
        explicit GeometryParams(const Json &p_geometry);

        /// Resolve an assembly placement to its source part.
        ///
        /// @param[in] p_instance Instance registration name.
        /// @return Part owned by this geometry collection.
        [[nodiscard]] const Part &part_for_instance(const std::string &p_instance) const;

        /// Generate parts and instances for the current design.
        ///
        /// @param[in] p_cache Working directory for geometry export.
        /// @return Editable TorchFEA assembly definition.
        pybind11::object generate(const std::filesystem::path &p_cache);

    private:
        std::map<std::string, std::string> m_instance_parts; ///< Instance name to owning part name.
    };
}
