#include "postprocess/step_export.h"

#include "utils/bsp_solid.h"
#include "utils/gmsh.h"
#include "utils/npz_reader.h"
#include "utils/platform.h"
#include "utils/validation.h"

#include <cpgeo.hpp>

#include <random>
#include <string>

namespace morphopt
{
    namespace fs = std::filesystem;

    void export_step(const fs::path &p_input, const fs::path &p_output)
    {
        detail::require(!fs::exists(p_output) || !fs::equivalent(p_input, p_output),
                        "A STEP file cannot overwrite the source archive");
        if (p_input.extension() == ".cpgeo")
        {
            cpgeo::api::CPGEO::load(p_input).export_step(p_output);
            return;
        }
        detail::require(p_input.extension() == ".npz", "Expected a CPGEO (.cpgeo) or BSP (.npz) surface");
        const gmsh::Session session;
        const auto data = detail::read_npz(p_input);
        const auto size = data.at("size").values<int64_t>();
        detail::require(size.size() == 2, "Invalid B-spline dimensions");
        detail::add_bsp_solid(data.at("control_points").values<double>(), size[0], size[1],
                              data.at("degree").scalar<int64_t>(), data.at("knots_0").values<double>(),
                              data.at("knots_1").values<double>());

        auto temp = p_output;
        temp += "." + std::to_string(std::random_device{}()) + ".step";
        try
        {
            gmsh::call(gmshWrite, detail::utf8(temp).c_str());
            detail::require(fs::file_size(temp) > 0, "Empty STEP file");
            fs::rename(temp, p_output);
        }
        catch (...)
        {
            std::error_code error;
            fs::remove(temp, error);
            throw;
        }
    }
}
