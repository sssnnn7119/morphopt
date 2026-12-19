#include "optcore/task_parser.h"

#include "optcore/modelparams/parts/box_part.h"
#include "optcore/modelparams/parts/cad_part.h"
#include "optcore/modelparams/parts/inp_part.h"

#include <map>
#include <string_view>

namespace morphopt
{
    namespace
    {
        /// Decode the base64 STEP payload embedded by the task editor.
        ///
        /// @param[in] p_data Padded base64 text.
        /// @return Original STEP bytes for the native CAD history.
        std::string decode_step(std::string_view p_data)
        {
            constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            detail::require(!p_data.empty() && p_data.size() % 4 == 0, "Invalid embedded STEP size");
            p_data.remove_suffix(p_data.ends_with("==") ? 2 : p_data.ends_with("=") ? 1 : 0);
            std::string result;
            result.reserve(p_data.size() * 3 / 4);
            unsigned int bits = 0, pending = 0;
            for (const char c : p_data)
            {
                const auto index = alphabet.find(c);
                if (index == std::string_view::npos)
                {
                    throw std::invalid_argument("Invalid embedded STEP character");
                }
                bits = (bits << 6) | static_cast<unsigned int>(index);
                pending += 6;
                if (pending >= 8)
                {
                    pending -= 8;
                    result.push_back(static_cast<char>((bits >> pending) & 255));
                }
            }
            return result;
        }
    }

    std::shared_ptr<Part> TaskParser::parse_fixed_part(const Json &p_part, std::vector<Part::Instance> p_instances)
    {
        const auto name = text(p_part, "name");
        const auto &settings = p_part.at("params");
        const auto type = text(settings, "type");
        const auto exterior = settings.value("exterior_surface", "");
        if (type == "INPPart")
        {
            return std::make_shared<INPPart>(name, exterior, text(settings, "mesh_file"),
                                             settings.value("inp_part_name", ""), std::move(p_instances));
        }
        if (type == "BoxPart")
        {
            return std::make_shared<BoxPart>(name, exterior, positive(settings, "length"), positive(settings, "height"),
                                             positive(settings, "depth"), positive(settings, "mesh_size"),
                                             count(settings, "mesh_order"), std::move(p_instances));
        }
        detail::require(type == "CADPart", "Unsupported part: " + type);
        torchfea::cad::CADHistory history(positive(settings, "mesh_size"));
        if (!exterior.empty())
        {
            history.m_exterior_surface = exterior;
        }

        // TorchFEA stores each operation's numeric arguments in constructor order.
        static const std::map<std::string, std::vector<std::string>> fields{
            {"Box", {"x", "y", "z", "dx", "dy", "dz"}},
            {"Wedge", {"x", "y", "z", "dx", "dy", "dz", "ltx"}},
            {"Cylinder", {"x", "y", "z", "dx", "dy", "dz", "radius"}},
            {"Sphere", {"x", "y", "z", "radius"}},
            {"Cone", {"x", "y", "z", "dx", "dy", "dz", "radius1", "radius2"}},
            {"Torus", {"x", "y", "z", "major_radius", "minor_radius"}},
            {"Translate", {"dx", "dy", "dz"}},
            {"Rotate", {"x", "y", "z", "ax", "ay", "az", "angle"}},
            {"Dilate", {"x", "y", "z", "sx", "sy", "sz"}},
            {"Mirror", {"a", "b", "c", "d"}}};
        for (const auto &node : p_part.at("children"))
        {
            if (node.at("kind") != "cad_operation")
            {
                continue;
            }
            const auto &params = node.at("params");
            torchfea::cad::CADOperation op;
            op.m_type = text(params, "operation_type");
            if (op.m_type == "StepImport")
            {
                op.m_step = decode_step(params.at("data").get_ref<const std::string &>());
            }
            else if (op.m_type == "Fuse" || op.m_type == "Cut" || op.m_type == "Intersect" || op.m_type == "Fragment")
            {
                op.m_inputs = {text(params, "object_id"), text(params, "tool_id")};
            }
            else
            {
                const auto args = fields.find(op.m_type);
                detail::require(args != fields.end(), "Unsupported CAD operation: " + op.m_type);
                if (params.contains("input_id"))
                {
                    op.m_inputs.push_back(text(params, "input_id"));
                }
                for (const auto &key : args->second)
                {
                    op.m_values.push_back(params.at(key).get<double>());
                }
            }
            history.add_operation(std::move(op), text(params, "operation_id"));
        }
        return std::make_shared<CADPart>(name, history, count(settings, "mesh_order"), std::move(p_instances));
    }
}
