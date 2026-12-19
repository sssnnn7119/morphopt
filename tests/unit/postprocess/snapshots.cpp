#include "postprocess/snapshots.h"

#include "optcore/modelparams/params.h"
#include "simp/simpmaterial.h"

#include <fstream>
#include <random>

/// Render a material-only design without a boundary part or solved FEA model.
///
/// @return Zero for a complete JPEG stream.
int main()
{
    using namespace morphopt;
    Params params;
    params.m_materials.add_material(std::make_shared<SIMP_BSPFieldMaterials>(
        "solid", "part", MaterialModels::NeoHookeanLnJParams{1., 10.}, 1., 1e-5,
        std::array<double, 6>{0., 4., 0., 2., 0., 1.}, .5, 1, 0., 0., 8, "C3D4"));
    const auto path = std::filesystem::temp_directory_path() /
                      ("morphopt-preview-" + std::to_string(std::random_device{}()) + ".jpg");
    save_preview(params, path);
    std::ifstream image(path, std::ios::binary);
    const bool header = image.get() == 0xff && image.get() == 0xd8;
    image.seekg(-2, std::ios::end);
    const bool trailer = image.get() == 0xff && image.get() == 0xd9;
    std::filesystem::remove(path);
    return header && trailer ? 0 : 1;
}
