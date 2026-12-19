#include "optcore/modelparams/parts/box_part.h"
#include "optcore/modelparams/parts/cad_part.h"
#include "optcore/modelparams/parts/inp_part.h"

#include <fstream>
#include <random>

namespace
{
    /// Verify structured row order, face indices and independence of assembly copies.
    void check_box()
    {
        morphopt::BoxPart box("body", "skin", 4., 2., 1., 2., 1);
        auto copy = box.build_part();
        const auto &cells = copy.get_elements().at("C3D8")->m_elems;
        if (copy.m_parameters.get_node_count() != 27 || cells.size() != 8 ||
            cells.front() != std::vector<int64_t>{0, 9, 12, 3, 1, 10, 13, 4})
        {
            throw std::runtime_error("Unexpected C3D8 connectivity");
        }
        const auto &skin = copy.get_surfaces().at("skin")->m_groups;
        const std::array sides{5, 3, 2, 4, 0, 1};
        if (skin.size() != sides.size())
        {
            throw std::runtime_error("Missing box face");
        }
        for (std::size_t i = 0; i < skin.size(); ++i)
        {
            if (skin[i].m_face != sides[i] || skin[i].m_element_indices.size() != 4)
            {
                throw std::runtime_error("Incorrect C3D8 side");
            }
        }
        copy.m_parameters.m_nodes.fill_(10.);
        copy.delete_node_set("nodes_xmin");
        const auto &original = box.get_part();
        if (original.m_parameters.m_nodes.max().item<double>() != 4. ||
            original.get_node_sets().at("nodes_xmin").size() != 9)
        {
            throw std::runtime_error("Assembly copy modified the cached mesh");
        }
    }

    /// Ensure numeric OCC face ordering preserves the clamp, input, symmetry plane and jaw.
    void check_gripper()
    {
        using namespace torchfea::cad;
        CADHistory history(.6);
        history.add_operation(Box(0., 0., 0., 40., 20., 1.), "domain");
        history.add_operation(Box(28., 0., 0., 12., 7., 1.), "opening");
        history.add_operation(Cut("domain", "opening"), "cut_opening");
        history.add_operation(Box(-1., 16., 0., 1., 4., 1.), "clamp");
        history.add_operation(Fuse("cut_opening", "clamp"), "join_clamp");
        history.add_operation(Box(-1., 0., 0., 1., 2., 1.), "input");
        history.add_operation(Fuse("join_clamp", "input"), "join_input");
        history.add_operation(Box(37., 6., 0., 3., 1., 1.), "jaw");
        history.add_operation(Fuse("join_input", "jaw"), "join_jaw");
        morphopt::CADPart gripper("gripper", history, 2, {{"upper", {}, {}}});
        const auto &mesh = gripper.get_part();
        const auto &cells = mesh.get_elements().at("C3D4")->m_elems;
        if (mesh.m_order != 2 || cells.empty() || cells.front().size() != 4 ||
            mesh.get_node_sets().at("all").size() != static_cast<size_t>(mesh.m_parameters.get_node_count()))
        {
            throw std::runtime_error("Expected an unpromoted C3D4 mesh with quadratic interpolation");
        }
        const auto xyz = mesh.m_parameters.m_nodes.accessor<double, 2>();
        const auto check_face =
            [&](const std::string &p_name, double p_xmin, double p_xmax, double p_ymin, double p_ymax)
        {
            const auto &rows = mesh.get_node_sets().at(p_name + "_nodes");
            if (rows.empty() || mesh.get_surfaces().at(p_name)->m_groups.empty())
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
        const morphopt::INPPart selected("solid", "face", file, "P");
        const morphopt::INPPart only("solid", "", file, "");
        std::filesystem::remove(file);
        if (selected.get_part().get_node_sets().at("base") != std::vector<int64_t>{0, 1, 2} ||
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
