#include "postprocess/snapshots.h"

#include "optcore/objfunc.h"
#include "simp/simpmaterial.h"

#include <ATen/ATen.h>

#include <fstream>
#include <random>

/// Save a material-only design without a boundary part or solved FEA model.
///
/// @param[in] p_argc One for the unit test or two to keep the files for independent readback.
/// @param[in] p_argv Program and optional log directory.
/// @return Zero for a complete density snapshot and an empty load case index.
int main(int p_argc, char **p_argv)
{
    using namespace morphopt;
    namespace fs = std::filesystem;
    Params params;
    auto material = std::make_shared<SIMP_BSPFieldMaterials>(
        "solid", "part", MaterialModels::NeoHookeanLnJParams{2., 10.}, 1., 1e-5,
        std::array<double, 6>{0., 4., 0., 2., 0., 1.}, .5, 1, 0., 0., 8, "C3D4");
    // Distinct control values along every axis expose transposed point order.
    material->set_parameters(at::arange(9 * 5 * 3, at::kDouble) * .01);
    params.m_materials->add_material(material);
    ObjectiveFunction objective({}, [](const auto &, const auto &) { return at::Tensor{}; });
    const auto log = p_argc == 2
                         ? fs::path(p_argv[1])
                         : fs::temp_directory_path() / ("morphopt-snapshot-" + std::to_string(std::random_device{}()));
    fs::create_directories(log / "views");
    save_snapshot(params, objective, log, 1);
    const auto folder = log / "views/iteration_000001";
    std::ifstream scene(log / "views/iteration_000001.vtm");
    const std::string xml((std::istreambuf_iterator<char>(scene)), {});
    scene.close();
    const bool valid = xml.find("solid") != std::string::npos && xml.find(".vti") != std::string::npos &&
                       Json::parse(std::ifstream(folder / "load_cases.json")) == Json::object() &&
                       !fs::exists(log / "params");
    if (p_argc == 1)
    {
        fs::remove_all(log);
    }
    return valid ? 0 : 1;
}
