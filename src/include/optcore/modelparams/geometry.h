#pragma once

#include "optcore/modelparams/baseparam.h"
#include "optcore/modelparams/parts/base_part.h"

namespace morphopt
{
    /// Register parts and resolve assembly names across all parts.
    class GeometryParams : public BaseParams<Part, std::shared_ptr<Part>>
    {
    public:
        /// Register a part and its instances in assembly order.
        ///
        /// @param[in] p_part Part retained by the model for the lifetime of the task.
        virtual void add_part(std::shared_ptr<Part> p_part);

        /// Resolve an assembly placement to its source part.
        ///
        /// @param[in] p_instance Instance registration name.
        /// @return Part owned by this geometry collection.
        [[nodiscard]] virtual const Part &part_for_instance(const std::string &p_instance) const;

        /// Generate parts and instances for the current design.
        ///
        /// @return Editable TorchFEA assembly definition.
        [[nodiscard]] virtual torchfea::api::AssemblyDefinition generate();

    private:
        std::map<std::string, std::string> m_instance_parts; ///< Instance name to owning part name.
    };
}
