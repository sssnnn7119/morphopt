#include "editor.h"
#include "utils/platform.h"
#include <fstream>
#include <format>
#include <algorithm>

namespace morphopt::tui
{
    namespace fs = std::filesystem;
    using detail::utf8;

    // Keep numerical work in the same engine processes as the GUI. All outputs go to
    // a fresh directory so that a re-solve cannot overwrite an archived equilibrium.
    void Editor::tools_command(std::vector<std::string> args, Json data)
    {
        auto proposed = fs::current_path() / ("export-" + args[0]);
        prompt(tr("新建输出目录", "New output directory"), utf8(proposed),
               [this, args, data](const std::string &text)
               {
                   if (text.empty())
                   {
                       throw std::invalid_argument(tr("请输入目录", "Specify an output directory"));
                   }
                   auto out = fs::absolute(fs::path(text)).lexically_normal();
                   if (!fs::create_directories(out))
                   {
                       throw std::invalid_argument(tr("目录已存在，请选择新目录", "Choose a new directory"));
                   }
                   command = args;
                   command[2] = utf8(out / args[2]);
                   if (!data.is_null())
                   {
                       request = out / "request.json";
                       detail::publish(request, data.dump(2));
                       command[1] = utf8(request);
                   }
                   closed = true;
               });
    }

    void Editor::tools(const File &result, int iteration)
    {
        toolbox = true;
        auto log = result / "log";
        auto models = log / "femodel&results";
        auto step = std::to_string(iteration);
        auto model = models / ("femodel_" + step + ".tfea");
        std::vector<std::string> labels;
        std::vector<std::function<void()>> actions;
        auto add = [&](std::string label, std::function<void()> action)
        {
            labels.push_back(std::move(label));
            actions.push_back(std::move(action));
        };
        if (iteration > 0)
        {
            std::vector<std::string> cases;
            std::ifstream names(models / "load_cases.json");
            if (names)
            {
                cases = Json::parse(names).get<std::vector<std::string>>();
            }
            else
            {
                cases = task::names(doc, "step");
            }
            std::erase_if(cases, [&](const auto &name)
                          { return !fs::is_regular_file(models / ("result_" + name + "_iter_" + step + ".tres")); });
            if (fs::is_regular_file(model))
            {
                for (bool solve : {false, true})
                {
                    if (!cases.empty())
                    {
                        add(solve ? tr("修改载荷并重新求解有限元", "Edit loads and re-solve FEA")
                                  : tr("有限元结果 · 节点、单元、参考点 CSV",
                                       "FE results · node, element and RP tables (CSV)"),
                            [=, this]
                            {
                                choose(tr("选择工况", "Load case"), cases,
                                       [=, this](int i)
                                       {
                                           const auto name = cases[i];
                                           Json input = {{"model", utf8(model)},
                                                         {"result", utf8(models / ("result_" + name + "_iter_" + step +
                                                                                   ".tres"))},
                                                         {"case", name}};
                                           if (!solve)
                                           {
                                               tools_command({"analyze", "", "fields"}, input);
                                               return;
                                           }
                                           const auto &values =
                                               doc.at(task::module(doc, "steps") / "params" / "step_values").at(name);
                                           prompt(
                                               tr("载荷参数 · 删除载荷行可停用该载荷",
                                                  "Load values · omit disabled loads"),
                                               values.dump(2),
                                               [this, input](const std::string &s) mutable
                                               {
                                                   input["loads"] = Json::parse(s);
                                                   if (!input["loads"].is_object())
                                                   {
                                                       throw std::invalid_argument("Expected a load mapping");
                                                   }
                                                   tools_command({"analyze", "", "analysis"}, input);
                                               },
                                               true);
                                       });
                            });
                    }
                }
                add(tr("Abaqus 输入文件 · INP", "Abaqus input deck · INP"),
                    [=, this]
                    {
                        auto options = cases;
                        options.insert(options.begin(),
                                       {tr("全部工况", "All cases"), tr("仅部件网格", "Part meshes only")});
                        choose("Abaqus INP", options,
                               [=, this](int i)
                               {
                                   std::vector<std::string> args{"inp", utf8(model), "model.inp"};
                                   if (i)
                                   {
                                       args.push_back(i == 1 ? "--parts" : cases[i - 2]);
                                   }
                                   if (i == 1)
                                   {
                                       tools_command(args);
                                       return;
                                   }
                                   choose(tr("几何非线性", "Geometric nonlinearity"), {"NLGEOM = YES", "NLGEOM = NO"},
                                          [this, args](int n) mutable
                                          {
                                              if (n)
                                              {
                                                  args.emplace_back("--linear");
                                              }
                                              tools_command(args);
                                          });
                               });
                    });
            }
            for (bool surface : {true, false})
            {
                const auto root = log / (surface ? "geometry" : "materials");
                if (!fs::is_directory(root))
                {
                    continue;
                }
                std::vector<fs::path> files;
                auto suffix = surface ? "_iter-" + std::to_string(iteration - 1) : "simp_material_iter_" + step;
                for (const auto &entry : fs::recursive_directory_iterator(root))
                {
                    const auto &p = entry.path();
                    if (entry.is_regular_file() && utf8(p.stem()).ends_with(suffix) &&
                        (p.extension() == ".cpgeo" || p.extension() == ".npz"))
                    {
                        files.push_back(p);
                    }
                }
                if (files.empty())
                {
                    continue;
                }
                std::sort(files.begin(), files.end());
                std::vector<std::string> names;
                for (const auto &file : files)
                {
                    names.push_back(utf8(file.lexically_relative(root)));
                }
                add(surface ? tr("几何曲面 · STEP / 采样 / 原文件", "Geometry · STEP / sampling / original")
                            : tr("材料场 · 体素 / 原文件", "Material · voxels / original"),
                    [=, this]
                    {
                        choose(tr("可更新组件", "Design component"), names,
                               [=, this](int i)
                               {
                                   const auto path = files[i];
                                   auto options = std::vector<std::string>{tr("原文件", "Original file")};
                                   if (surface)
                                   {
                                       options.emplace_back("STEP");
                                   }
                                   if (path.extension() == ".cpgeo")
                                   {
                                       options.emplace_back("STL");
                                   }
                                   if (path.extension() == ".cpgeo")
                                   {
                                       options.emplace_back(tr("曲面网格 · VTP", "Surface mesh · VTP"));
                                   }
                                   if (!surface)
                                   {
                                       options.emplace_back(tr("体素面网格 · OBJ", "Voxel surface · OBJ"));
                                   }
                                   choose(
                                       names[i], options,
                                       [=, this](int mode)
                                       {
                                           if (!mode)
                                           {
                                               prompt(tr("保存文件", "Save file"),
                                                      utf8(fs::current_path() / path.filename()),
                                                      [this, path](const std::string &file)
                                                      {
                                                          fs::copy_file(path, file);
                                                          choose(tr("导出完成", "Exported"), {file},
                                                                 [this](int) { closed = true; });
                                                      });
                                           }
                                           else if (!surface)
                                           {
                                               prompt(tr("体素尺寸", "Voxel size"), "1.0",
                                                      [this, path](const std::string &size)
                                                      {
                                                          auto voxel = Json::parse(size).get<double>();
                                                          if (!(voxel > 0))
                                                          {
                                                              throw std::invalid_argument(
                                                                  "Voxel size must be positive");
                                                          }
                                                          prompt(tr("相对密度阈值", "Density threshold"), "0.5",
                                                                 [this, path, voxel](const std::string &t)
                                                                 {
                                                                     tools_command(
                                                                         {"sample", "", "voxels.obj"},
                                                                         {{"checkpoint", utf8(path)},
                                                                          {"voxel_size", voxel},
                                                                          {"threshold", Json::parse(t).get<double>()}});
                                                                 });
                                                      });
                                           }
                                           else if (mode == 1)
                                           {
                                               tools_command({"step", utf8(path), "surface.step"});
                                           }
                                           else
                                           {
                                               prompt(tr("采样间距", "Sample spacing"), "1.0",
                                                      [this, path, mode](const std::string &s)
                                                      {
                                                          tools_command(
                                                              {"sample", "", mode == 2 ? "surface.stl" : "surface.vtp"},
                                                              {{"checkpoint", utf8(path)},
                                                               {"seed_size", Json::parse(s).get<double>()}});
                                                      });
                                           }
                                       });
                               });
                    });
            }
            const auto csv = log / "history_record.csv";
            if (fs::is_regular_file(csv))
            {
                add(tr("迭代历史 · CSV", "Iteration history · CSV"),
                    [this, csv]
                    {
                        prompt(tr("保存文件", "Save file"), utf8(fs::current_path() / csv.filename()),
                               [this, csv](const std::string &s)
                               {
                                   fs::copy_file(csv, s);
                                   choose(tr("导出完成", "Exported"), {s}, [this](int) { closed = true; });
                               });
                    });
            }
        }
        for (const auto &path : task::cad_parts(doc))
        {
            const auto name = doc.at(path).at("name").get<std::string>();
            add("CAD / " + name + " · STEP",
                [this, path]
                {
                    Json data = {{"part", doc.at(path)},
                                 {"geometry", doc.at(task::module(doc, "updater") / "params" / "geometry")}};
                    for (const auto &p : task::assets(data))
                    {
                        data.at(p) = utf8(base / data.at(p).get<fs::path>());
                    }
                    tools_command({"cad-step", "", "part.step"}, data);
                });
        }
        if (labels.empty())
        {
            throw std::invalid_argument(tr("当前没有可用的导出项", "No exports available"));
        }
        choose(iteration > 0 ? tr("结果工具 · 迭代 ", "Result tools · step ") + step : tr("任务工具", "Task tools"),
               labels, [actions = std::move(actions)](int index) { actions[index](); });
    }
}
