#pragma once

#include "utils/json.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace morphopt
{
    /// One committed history snapshot. Nested fields retain their declaration order.
    struct HistoryTable
    {
        using Field = std::vector<std::string>;
        std::vector<Field> fields;
        std::vector<std::vector<Json>> rows;

        /// Decode a complete history_record.csv. A partial write leaves the caller's last snapshot intact.
        [[nodiscard]] static std::optional<HistoryTable> parse(std::string_view p_csv);
    };
}
