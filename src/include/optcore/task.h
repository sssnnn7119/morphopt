#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace morphopt
{
    using Json = nlohmann::ordered_json;

    namespace detail
    {
        /// Require a valid task field.
        ///
        /// @param[in] p_valid Condition expected by the consuming component.
        /// @param[in] p_message Diagnostic for the invalid field.
        inline void require(bool p_valid, const std::string &p_message)
        {
            if (!p_valid)
            {
                throw std::invalid_argument(p_message);
            }
        }

        /// Read a nonempty string without converting numbers or nulls.
        ///
        /// @param[in] p_object Owning JSON object.
        /// @param[in] p_key Required string field.
        /// @return Validated field value.
        inline std::string text(const Json &p_object, const std::string &p_key)
        {
            const auto &value = p_object.at(p_key);
            require(value.is_string() && !value.get_ref<const std::string &>().empty(), "Invalid " + p_key);
            return value.get<std::string>();
        }

        /// Read a positive finite scalar.
        ///
        /// @param[in] p_object Owning JSON object.
        /// @param[in] p_key Required numeric field.
        /// @return Validated positive value.
        inline double positive(const Json &p_object, const std::string &p_key)
        {
            const auto &value = p_object.at(p_key);
            require(value.is_number() && value > 0 && std::isfinite(value.get<double>()), "Invalid " + p_key);
            return value.get<double>();
        }

        /// Read a positive integer without truncation.
        ///
        /// @param[in] p_object Owning JSON object.
        /// @param[in] p_key Required integer field.
        /// @return Validated count.
        inline int count(const Json &p_object, const std::string &p_key)
        {
            const auto &value = p_object.at(p_key);
            require(value.is_number_integer() && value > 0 && value <= std::numeric_limits<int>::max(),
                    "Invalid " + p_key);
            return value.get<int>();
        }

        /// Read a three-dimensional coordinate or rotation.
        ///
        /// @param[in] p_object Owning JSON object.
        /// @param[in] p_key Required vector field.
        /// @return Three components in model order.
        inline std::array<double, 3> xyz(const Json &p_object, const std::string &p_key)
        {
            const auto &values = p_object.at(p_key);
            require(values.is_array() && values.size() == 3, "Expected three entries in " + p_key);
            for (const auto &value : values)
            {
                require(value.is_number() && std::isfinite(value.get<double>()), "Invalid coordinate in " + p_key);
            }
            return values.get<std::array<double, 3>>();
        }
    }
}
