#pragma once

extern "C"
{
#include <gmshc.h>
}

#include <type_traits>

namespace morphopt::gmsh
{
    /// Raise the last Gmsh diagnostic on failure.
    /// @param[in] p_status Error code returned by the C API.
    void check(int p_status);

    /// Call a Gmsh C function and check its trailing error code.
    /// @param[in] p_function Gmsh API entry point.
    /// @param[in] p_args Arguments preceding the status pointer.
    /// @return The native result for functions that return a value.
    template <class Function, class... Args> auto call(Function p_function, Args... p_args)
    {
        int status = 0;
        if constexpr (std::is_void_v<std::invoke_result_t<Function, Args..., int *>>)
        {
            p_function(p_args..., &status);
            check(status);
        }
        else
        {
            const auto result = p_function(p_args..., &status);
            check(status);
            return result;
        }
    }

    /// Own the Gmsh model for one CAD operation or BSP export.
    class Session
    {
    public:
        Session();
        Session(const Session &) = delete;
        Session &operator=(const Session &) = delete;
        ~Session();
    };
}
