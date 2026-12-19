#pragma once

#include <pybind11/pybind11.h>

namespace morphopt
{
    /// Access a child of the worker's logger while holding the Python GIL.
    ///
    /// @param[in] p_name Module path under morphopt.
    /// @return Python logger sharing the worker's console and file handlers.
    inline pybind11::object logger(const std::string &p_name)
    {
        return pybind11::module_::import("logging").attr("getLogger")("morphopt." + p_name);
    }
}
