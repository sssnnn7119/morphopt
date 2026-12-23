#pragma once

extern "C"
{
#include <gmshc.h>
}

#include <span>
#include <type_traits>

namespace morphopt::gmsh
{
    // The Gmsh C API allocates every output vector, including the nested boolean maps.
    template <class T> struct Buffer
    {
        T *data = nullptr;
        size_t size = 0;
        Buffer() = default;
        Buffer(const Buffer &) = delete;
        Buffer &operator=(const Buffer &) = delete;
        ~Buffer()
        {
            if (data)
            {
                if constexpr (std::is_pointer_v<T>)
                {
                    for (const auto entry : std::span(data, size))
                    {
                        gmshFree(entry);
                    }
                }
                gmshFree(data);
            }
        }
    };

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

    /// Own the Gmsh runtime for a single CAD operation.
    class Session
    {
    public:
        Session();
        Session(const Session &) = delete;
        Session &operator=(const Session &) = delete;
        ~Session();
    };
}
