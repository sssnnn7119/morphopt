#include "optcore/validation.h"

#include <stdexcept>

namespace morphopt::detail
{
    void require(bool p_valid, const std::string &p_message)
    {
        if (!p_valid)
        {
            throw std::invalid_argument(p_message);
        }
    }
}
