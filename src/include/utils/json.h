#pragma once

#include <nlohmann/json.hpp>

namespace morphopt
{
    /// Preserve field order in task definitions, history rows and Python requests.
    using Json = nlohmann::ordered_json;
}
