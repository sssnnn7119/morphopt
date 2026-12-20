#include "optcore/modelparams/parts/inp_part.h"

#include "utils/platform.h"
#include "utils/validation.h"

namespace morphopt
{
    namespace
    {
        /// Read the selected part without importing assembly loads or work conditions.
        ///
        /// @param[in] p_path Abaqus input file.
        /// @param[in] p_name Part name or empty for a single-part input deck.
        /// @return Mesh including the original named selections.
        torchfea::api::PartDefinition read_part(const std::filesystem::path &p_path, const std::string &p_name)
        {
            const auto document = torchfea::api::FeaInp::from_inp(detail::utf8(p_path));
            if (!p_name.empty())
            {
                return document.to_part(p_name);
            }
            const auto model = document.to_controller(false);
            const auto definition = model.get_definition();
            detail::require(definition.get_part_count() == 1,
                            "Specify inp_part_name for a deck containing multiple parts");
            return definition.get_part(definition.get_part_name(0));
        }
    }

    INPPart::INPPart(std::string p_name, std::string p_exterior, const std::filesystem::path &p_mesh_file,
                     const std::string &p_inp_part_name, std::vector<Instance> p_instances)
        : FixedPart(std::move(p_name), p_exterior.empty() ? Part::m_exterior_name : std::move(p_exterior),
                    std::move(p_instances), read_part(p_mesh_file, p_inp_part_name))
    {
    }
}
