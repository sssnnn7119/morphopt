#include "utils/gmsh.h"

#include <stdexcept>
#include <string>

namespace morphopt::gmsh
{
    void check(int p_status)
    {
        if (p_status)
        {
            char *error = nullptr;
            int ignored = 0;
            gmshLoggerGetLastError(&error, &ignored);
            const std::string message = error && *error ? error : "Gmsh operation failed";
            gmshFree(error);
            throw std::runtime_error(message);
        }
    }

    Session::Session()
    {
        if (call(gmshIsInitialized))
        {
            throw std::runtime_error("Another Gmsh session is active");
        }
        call(gmshInitialize, 0, nullptr, 0, 0);
    }

    Session::~Session()
    {
        int ignored = 0;
        gmshFinalize(&ignored);
    }
}
