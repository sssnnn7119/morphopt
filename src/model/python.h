#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace morphopt::model
{
    /// Byte offsets refer to the UTF-8 source, so a rename preserves surrounding Python code.
    struct PythonLiteral
    {
        std::string value;
        size_t start, end;
    };

    std::vector<PythonLiteral> python_literals(std::string_view source);

    struct PythonSignature
    {
        std::string code; ///< Comments and strings masked, line breaks preserved.
        std::string argument;
        int body_line; ///< First possible body line, zero-based, or -1 for an inline body.
    };

    /// Locate a top-level callback without an interpreter or execution of user code.
    std::optional<PythonSignature> python_signature(std::string source, const std::string &function);
}
