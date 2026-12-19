#include "optcore/task_parser.h"

#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>

namespace
{
    namespace fs = std::filesystem;
    using morphopt::Json;

    /// Find a root section independently of the ordering of the task nodes.
    /// @param[in,out] p_task Task being prepared or checked.
    /// @param[in] p_kind Required section kind.
    /// @return Matching section.
    Json &section(Json &p_task, const std::string &p_kind)
    {
        for (auto &node : p_task.at("root").at("children"))
        {
            if (node.at("kind") == p_kind)
            {
                return node;
            }
        }
        throw std::runtime_error("Missing section: " + p_kind);
    }

    constexpr auto mesh = "*Part,name=P\n*Node\n1,0,0,0\n2,1,0,0\n3,0,1,0\n4,0,0,1\n"
                          "*Element,type=C3D4,elset=solid\n10,1,2,3,4\n*Surface,type=ELEMENT,name=face\nsolid,S3\n"
                          "*Solid Section,elset=solid,material=Rubber\n,\n*End Part\n"
                          "*Material,name=Rubber\n*Hyperelastic,neo hooke\n.225,.444444\n";
    constexpr auto surface = "solid s\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\n"
                             "endloop\nendfacet\nendsolid s\n";
    constexpr auto first = "def term(states): return states['load_case_1'].gc[0]\n";
    constexpr auto second = "def term(states): return states['load_case_1'].gc[1]\n";
    constexpr auto third = "def term(states): return states['load_case_1'].gc[2]\n";

    /// Check that each reference points to the right bytes under this archive.
    /// @param[in] p_root Moved or branched run directory.
    void verify(const fs::path &p_root)
    {
        const auto path = p_root / morphopt::History::task_file;
        auto document = Json::parse(std::ifstream(path));
        if (fs::path(document.at("result_folder").get<std::string>()).is_absolute())
        {
            throw std::runtime_error("Absolute output path in archived task");
        }
        auto check = [&](const Json &p_reference, const char *p_expected)
        {
            const fs::path relative = p_reference.get<std::string>();
            if (relative.parent_path() != "morphopt_assets")
            {
                throw std::runtime_error("Nonportable asset path: " + relative.string());
            }
            std::ifstream file(path.parent_path() / relative, std::ios::binary);
            if (std::string(std::istreambuf_iterator<char>(file), {}) != p_expected)
            {
                throw std::runtime_error("Incorrect asset contents: " + relative.string());
            }
        };
        const auto &parts = section(document, "geometry").at("children");
        check(parts.at(1).at("params").at("mesh_file"), mesh);
        check(parts.at(2).at("children").at(0).at("params").at("path_stl"), surface);
        const auto &variables = section(document, "objective").at("params").at("objective_function").at("variables");
        check(variables.at("a").at("file"), first);
        check(variables.at("b").at("file"), second);
        check(variables.at("c").at("file"), third);
        if (variables.at("c").contains("source"))
        {
            throw std::runtime_error("Python source was retained in the archived document");
        }
    }
}

/// Archive two colliding Python filenames, an inline objective and imported meshes.
/// @param[in] p_argv Test program and bending example path.
/// @return Zero if both the moved archive and its independent branch can be loaded.
int main(int, char **p_argv)
{
    const auto parent = fs::temp_directory_path() / ("morphopt-assets-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(parent))
    {
        throw std::runtime_error("Cannot create temporary test directory");
    }
    const auto source = parent / "input";
    fs::create_directories(source / "other");
    std::ofstream(source / "mesh.inp", std::ios::binary) << mesh;
    std::ofstream(source / "surface.stl", std::ios::binary) << surface;
    std::ofstream(source / "term.py", std::ios::binary) << first;
    std::ofstream(source / "other/term.py", std::ios::binary) << second;
    auto document = Json::parse(std::ifstream(p_argv[1]));
    document["result_folder"] = (parent / "results").string();
    auto &parts = section(document, "geometry").at("children");
    parts.push_back({{"kind", "part"},
                     {"name", "solid"},
                     {"children", Json::array()},
                     {"params", {{"type", "INPPart"}, {"mesh_file", "mesh.inp"}, {"inp_part_name", "P"}}}});
    auto shell = parts.at(0);
    shell["name"] = "shell";
    shell["children"] =
        Json::array({{{"kind", "surface"},
                      {"params", {{"type", "mesh_surface"}, {"path_stl", (source / "surface.stl").string()}}}}});
    parts.push_back(shell);
    auto &materials = section(document, "materials").at("children");
    for (const auto name : {"solid", "shell"})
    {
        auto material = materials.at(0);
        material["name"] = name;
        material["params"]["part_name"] = name;
        materials.push_back(material);
    }
    const Json term = {{"type", "python"}, {"function", "term"}, {"steps", {"load_case_1"}}, {"loads", Json::array()}};
    auto &objective = section(document, "objective").at("params").at("objective_function");
    objective["expression"] = "a + b - c";
    auto &variables = objective.at("variables");
    variables = {{"a", term}, {"b", term}, {"c", term}};
    variables["a"]["file"] = "term.py";
    variables["b"]["file"] = (source / "other/term.py").string();
    variables["c"]["source"] = third;
    std::ofstream(source / "input.morph") << document;
    auto task = morphopt::TaskParser(source / "input.morph").parse();
    const auto run = task.m_history.open(task.m_result_folder, task.m_label, {});
    if (run.parent_path() != parent / "results")
    {
        throw std::runtime_error("Original result folder was ignored");
    }
    fs::remove_all(source);
    const auto moved = parent / "moved";
    fs::rename(run, moved);
    verify(moved);
    auto restored = morphopt::Controller::load(moved);
    const auto branch = restored.m_history.open({}, restored.m_label, moved, 1, true);
    fs::remove_all(moved);
    verify(branch);
    (void)morphopt::Controller::load(branch);
    fs::remove_all(parent);
    return 0;
}
