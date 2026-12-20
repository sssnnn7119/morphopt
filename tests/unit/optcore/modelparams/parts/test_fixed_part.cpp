#include "optcore/modelparams/parts/box_part.h"
#include "optcore/modelparams/parts/cad_part.h"
#include "optcore/modelparams/parts/inp_part.h"
#include "utils/tensor.h"

#include <ATen/ATen.h>

#include <fstream>
#include <random>

namespace
{
    /// Verify structured row order, face indices and independence of assembly copies.
    void check_box()
    {
        morphopt::BoxPart box("body", "skin", 4., 2., 1., 2., 1);
        auto copy = box.build_part();
        const auto cells = morphopt::to_aten(copy.get_element("C3D8").get_connectivity());
        if (copy.get_nodes().shape()[0] != 27 || cells.size(0) != 8 ||
            !cells[0].equal(at::tensor({0, 9, 12, 3, 1, 10, 13, 4}, at::kLong)))
        {
            throw std::runtime_error("Unexpected C3D8 connectivity");
        }
        const auto skin = copy.get_surface("skin");
        const std::array sides{5, 3, 2, 4, 0, 1};
        if (skin.get_group_count() != sides.size())
        {
            throw std::runtime_error("Missing box face");
        }
        for (std::size_t i = 0; i < skin.get_group_count(); ++i)
        {
            if (skin.get_face(i) != sides[i] || skin.get_indices(i).numel() != 4)
            {
                throw std::runtime_error("Incorrect C3D8 side");
            }
        }
        copy.set_parameters(morphopt::to_torchfea(at::full({27, 3}, 10., at::kDouble)));
        copy.delete_node_set("nodes_xmin");
        const auto original = box.build_part();
        if (morphopt::to_aten(original.get_nodes()).max().item<double>() != 4. ||
            original.get_node_set("nodes_xmin").numel() != 9)
        {
            throw std::runtime_error("A previous build modified the cached mesh");
        }
    }

    /// Ensure numeric OCC face ordering preserves the clamp, input, symmetry plane and jaw.
    void check_gripper()
    {
        const torchfea::api::CADHistory history(R"({
            "version": 1, "mesh_size": 0.6, "exterior_surface": "extern", "sets": [], "operations": [
                {"type":"Box","id":"domain","values":[0,0,0,40,20,1],"inputs":[],"step":""},
                {"type":"Box","id":"opening","values":[28,0,0,12,7,1],"inputs":[],"step":""},
                {"type":"Cut","id":"cut_opening","values":[],"inputs":["domain","opening"],"step":""},
                {"type":"Box","id":"clamp","values":[-1,16,0,1,4,1],"inputs":[],"step":""},
                {"type":"Fuse","id":"join_clamp","values":[],"inputs":["cut_opening","clamp"],"step":""},
                {"type":"Box","id":"input","values":[-1,0,0,1,2,1],"inputs":[],"step":""},
                {"type":"Fuse","id":"join_input","values":[],"inputs":["join_clamp","input"],"step":""},
                {"type":"Box","id":"jaw","values":[37,6,0,3,1,1],"inputs":[],"step":""},
                {"type":"Fuse","id":"join_jaw","values":[],"inputs":["join_input","jaw"],"step":""}
            ]
        })");
        morphopt::CADPart gripper("gripper", history, 2, {{"upper", {}, {}}});
        const auto mesh = gripper.build_part();
        const auto cells = mesh.get_element("C3D4").get_connectivity().shape();
        const auto points = morphopt::to_aten(mesh.get_nodes());
        if (mesh.get_order() != 2 || cells[0] == 0 || cells[1] != 4 ||
            mesh.get_node_set("all").numel() != static_cast<size_t>(points.size(0)))
        {
            throw std::runtime_error("Expected an unpromoted C3D4 mesh with quadratic interpolation");
        }
        const auto xyz = points.accessor<double, 2>();
        const auto check_face =
            [&](const std::string &p_name, double p_xmin, double p_xmax, double p_ymin, double p_ymax)
        {
            const auto indices = morphopt::to_aten(mesh.get_node_set(p_name + "_nodes"));
            const std::span rows(indices.const_data_ptr<int64_t>(), static_cast<std::size_t>(indices.numel()));
            if (rows.empty() || mesh.get_surface(p_name).get_group_count() == 0)
            {
                throw std::runtime_error("Empty gripper selection " + p_name);
            }
            for (auto row : rows)
            {
                if (xyz[row][0] < p_xmin - 1e-9 || xyz[row][0] > p_xmax + 1e-9 || xyz[row][1] < p_ymin - 1e-9 ||
                    xyz[row][1] > p_ymax + 1e-9)
                {
                    throw std::runtime_error("Incorrect gripper selection " + p_name);
                }
            }
        };
        check_face("face_6", -1., -1., 16., 20.);
        check_face("face_7", -1., -1., 0., 2.);
        check_face("face_8", -1., 28., 0., 0.);
        check_face("face_13", 37., 40., 6., 6.);
    }

    /// Read a single-part INP mesh with explicit and implicit part selection.
    void check_inp()
    {
        const auto file = std::filesystem::temp_directory_path() /
                          ("morphopt-test-" + std::to_string(std::random_device{}()) + ".inp");
        std::ofstream(file) << "*Part,name=P\n*Node\n1,0,0,0\n2,1,0,0\n3,0,1,0\n4,0,0,1\n"
                               "*Element,type=C3D4,elset=solid\n10,1,2,3,4\n*Nset,nset=base\n1,2,3\n"
                               "*Surface,type=ELEMENT,name=face\nsolid,S3\n"
                               "*Solid Section,elset=solid,material=Rubber\n,\n*End Part\n"
                               "*Material,name=Rubber\n*Hyperelastic,neo hooke\n.225,.444444\n";
        morphopt::INPPart selected("solid", "face", file, "P");
        const morphopt::INPPart only("solid", "", file, "");
        std::filesystem::remove(file);
        if (!morphopt::to_aten(selected.build_part().get_node_set("base")).equal(at::tensor({0, 1, 2}, at::kLong)) ||
            !only.m_surface_sets.contains("face") || only.m_exterior_surface != "part_extern")
        {
            throw std::runtime_error("INP selections were not preserved");
        }
    }
}

/// Run fixed part tests independently of a complete optimization.
///
/// @return Zero when all source meshes pass.
int main()
{
    check_box();
    check_gripper();
    check_inp();
    return 0;
}
