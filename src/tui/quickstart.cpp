#include "editor.h"
#include "utils/platform.h"
#include "job.h"
#include <thread>
#include <map>
#include <chrono>

namespace morphopt::tui
{
    namespace fs = std::filesystem;
    namespace
    {
        fs::path wizard_program()
        {
            const auto self = detail::executable();
            return self.parent_path() / fs::path("morphopt-ui").replace_extension(self.extension());
        }

        Json layer()
        {
            return {
                {"length", 80.},       {"chambers", 2},       {"arrangement", "ring"}, {"radius", 3.},
                {"center_radius", 4.}, {"shape", "cylinder"}, {"phase_degrees", 0.},   {"pressure_channels", {1, 2}}};
        }

        Json goal(bool simp)
        {
            if (simp)
            {
                return {{"kind", "stiffness"}, {"target", 1.}, {"force_n", 1.}, {"weight", 1.}};
            }
            return {{"kind", "bend"},
                    {"target", 90.},
                    {"weight", 1.},
                    {"pressures_kpa", {{"1", 60.}, {"2", 0.}}},
                    {"workspace_pressure_kpa", 60.},
                    {"gauss_order", 3},
                    {"workspace_channels", {1, 2}}};
        }

        Json wizard_options(bool simp)
        {
            Json options = {{"method", simp ? "simp" : "shapeopt"},
                            {"label", simp ? "Beam" : "Actuator"},
                            {"result_folder", "results"},
                            {"mesh_size", 1.4},
                            {"mu", simp ? 10. : .482},
                            {"kappa", simp ? 100. : 4.8},
                            {"objectives", Json::array({goal(simp)})}};
            if (simp)
            {
                options.update(Json{{"length", 40.}, {"height", 16.}, {"depth", 8.}, {"volume_fraction", .4}});
            }
            else
            {
                options.update(
                    Json{{"radius", 10.}, {"wall", 2.}, {"optimize_outer", true}, {"layers", Json::array({layer()})}});
            }
            return options;
        }

    }
    bool Editor::has_quickstart()
    {
        static const bool available = fs::is_regular_file(wizard_program());
        return available;
    }

    void Editor::quickstart()
    {
        choosing = true;
        choose(tr("快速开始", "Quick start"),
               {tr("气动驱动器形状优化", "Shape optimization"), tr("梁的拓扑优化", "SIMP topology optimization")},
               [this](int index)
               {
                   choosing = false;
                   baseline = doc = {{"quickstart", wizard_options(index == 1)}};
                   levels = {{Path("/quickstart"), choices[index]}};
                   rebuild();
               });
    }

    Json Editor::wizard_item(const std::string &key) const
    {
        return key == "layers" ? layer() : goal(doc.at("quickstart").at("method") == "simp");
    }

    // The desktop worker owns the parametric generator. It runs with QCoreApplication
    // and returns an ordinary task, without creating a window or initializing VTK.
    void Editor::generate()
    {
        const auto &options = doc.at("quickstart");
        Job builder({"--worker", "quickstart", zh ? "zh" : "en", options.dump(-1, ' ', true)}, wizard_program());
        std::string output;
        for (;;)
        {
            if (const auto status = builder.poll(output))
            {
                if (*status)
                {
                    throw std::runtime_error(output.empty() ? tr("生成任务失败", "Task generation failed") : output);
                }
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        auto result = Json::parse(output);
        task::module(result, "geometry");
        change(
            [&]
            {
                doc = std::move(result);
                select(0);
            });
        message = tr("已生成任务 · U 返回快速开始", "Task generated · U returns to quick start");
    }

    // Shared channels represent one actuator input, even across different layers.
    void Editor::sync_pressures()
    {
        auto &options = doc.at("quickstart");
        if (options.at("method") == "simp")
        {
            return;
        }
        for (auto &objective : options.at("objectives"))
        {
            auto &current = objective.at("pressures_kpa");
            Json pressures = Json::object();
            for (const auto &row : options.at("layers"))
            {
                for (const auto &value : row.at("pressure_channels"))
                {
                    if (!value.is_number_integer() || value < 1)
                    {
                        throw std::invalid_argument("Pressure channels must be positive integers");
                    }
                    auto key = value.dump();
                    pressures[key] = current.value(key, 0.);
                }
            }
            current = std::move(pressures);
        }
    }

    void Editor::set_option(const Path &path, const Json &next)
    {
        const auto &key = path.back();
        auto &p = doc.at(path.parent_pointer());
        doc.at(path) = next;
        if (key == "chambers" && next.is_number_integer() && next >= 1 && next <= 8)
        {
            auto &channels = p.at("pressure_channels");
            size_t count = next.get<int>();
            while (channels.size() < count)
            {
                channels.push_back(channels.size() + 1);
            }
            channels.get_ref<Json::array_t &>().resize(count);
        }
        if (key == "kind" && next.get<std::string>().starts_with("workspace_"))
        {
            p["workspace_channels"] = next == "workspace_plane" ? Json{1, 2} : Json{1, 2, 3};
        }
    }
    void Editor::wizard_rows(const Path &path, const Json &v)
    {
        const bool simp = doc.at("quickstart").at("method") == "simp";
        const auto mode = v.value("kind", "");
        if (path == Path("/quickstart"))
        {
            action(tr("生成可编辑任务", "Generate editable task"), "generate", path);
        }
        const std::map<std::string, std::string> titles = {
            {"length", tr("长度 (mm)", "Length (mm)")},
            {"label", tr("名称", "Name")},
            {"result_folder", tr("结果目录", "Result folder")},
            {"mu", tr("剪切模量 μ (MPa)", "Shear modulus (MPa)")},
            {"kappa", tr("体积模量 κ (MPa)", "Bulk modulus (MPa)")},
            {"radius", tr("半径 (mm)", "Radius (mm)")},
            {"mesh_size", tr("网格尺寸 (mm)", "Mesh size (mm)")},
            {"wall", tr("最小壁厚 (mm)", "Minimum wall (mm)")},
            {"layers", tr("气腔层", "Cavity layers")},
            {"objectives", tr("优化目标", "Objectives")},
            {"volume_fraction", tr("体积分数", "Volume fraction")},
            {"pressures_kpa", tr("通道气压 (kPa)", "Channel pressures (kPa)")},
            {"kind", tr("目标类型", "Objective type")},
            {"weight", tr("权重", "Weight")},
            {"force_n", tr("端部力 (N)", "Tip force (N)")},
            {"height", tr("高度 (mm)", "Height (mm)")},
            {"depth", tr("厚度 (mm)", "Depth (mm)")},
            {"chambers", tr("气腔数量", "Cavities")},
            {"center_radius", tr("中心距 (mm)", "Center radius (mm)")},
            {"shape", tr("气腔形状", "Shape")},
            {"phase_degrees", tr("相位角 (°)", "Phase (°)")},
            {"pressure_channels", tr("压力通道", "Channels")},
            {"arrangement", tr("排列", "Arrangement")},
            {"optimize_outer", tr("优化外壁", "Optimize outer wall")},
            {"gauss_order", tr("高斯点数", "Gauss order")},
            {"workspace_channels", tr("工作空间通道", "Workspace channels")},
            {"workspace_pressure_kpa", tr("压力上限 (kPa)", "Upper pressure (kPa)")},
            {"target", !simp && (mode == "bend" || mode == "twist") ? tr("目标角度 (°)", "Target angle (°)")
                                                                    : tr("目标值", "Target")}};
        for (const auto &[key, val] : v.items())
        {
            if (key == "method")
            {
                continue;
            }
            if (mode.starts_with("workspace_"))
            {
                if (key == "target" || key == "pressures_kpa")
                {
                    continue;
                }
            }
            else if (key.starts_with("workspace_") || key == "gauss_order" || (mode == "stiffness" && key == "target"))
            {
                continue;
            }
            Json spec = Json::object();
            if (key == "chambers")
            {
                spec = {{"type", "int"}, {"minimum", 1}, {"maximum", 8}};
            }
            if (key == "gauss_order")
            {
                spec = {{"type", "int"}, {"minimum", 1}, {"maximum", 64}};
            }
            if (key == "kind")
            {
                spec["choices"] = simp ? Json{"stiffness", "bend"} : Json{"bend",
                                                                          "contact",
                                                                          "extend",
                                                                          "twist",
                                                                          "workspace_plane",
                                                                          "workspace_space",
                                                                          "workspace_rotation",
                                                                          "workspace_pose"};
            }
            if (key == "arrangement")
            {
                spec["choices"] = {"ring", "line"};
            }
            if (key == "shape")
            {
                spec["choices"] = {"cylinder", "sphere"};
            }
            field(path / key, titles.contains(key) ? titles.at(key) : key, spec);
        }
    }
}
