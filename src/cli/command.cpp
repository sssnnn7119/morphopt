#include "cli/command.h"
#include "cli/analysis.h"
#include "cli/preview.h"

#include "optcore/modelparams/materials/base_material.h"
#include "optcore/task_parser.h"
#include "postprocess/sample.h"
#include "postprocess/step_export.h"
#include "utils/platform.h"
#include "utils/validation.h"

#include <c10/core/impl/DeviceGuardImplInterface.h>
#include <torchfea/inp.hpp>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <dlfcn.h>
#endif

namespace
{
    /// Read a one-based step or a positive iteration budget.
    ///
    /// @param[in] p_text CLI argument.
    /// @return Positive integer.
    int number(std::string_view p_text)
    {
        int value = 0;
        auto end = p_text.data() + p_text.size();
        auto result = std::from_chars(p_text.data(), end, value);
        morphopt::detail::require(result.ec == std::errc() && result.ptr == end && value > 0,
                                  "Expected a positive step or iteration count");
        return value;
    }

    /// Map NeoHookeanLnJ to Abaqus' built-in Neo-Hookean law in a private definition.
    ///
    /// @param[in] p_model Original definition with immutable element blocks.
    /// @return Assembly with the original named material regions and mesh.
    torchfea::api::AssemblyDefinition abaqus_model(const torchfea::api::AssemblyDefinitionView &p_model)
    {
        auto model = p_model.clone();
        for (std::size_t i = 0; i < model.get_part_count(); ++i)
        {
            const auto name = model.get_part_name(i);
            auto part = model.get_part(name);
            for (std::size_t j = 0; j < part.get_element_count(); ++j)
            {
                const auto key = part.get_element_name(j);
                const auto original = part.get_element(key);
                auto block = morphopt::BaseMaterial::copy_mesh(original);
                for (std::size_t k = 0; k < original.get_material_count(); ++k)
                {
                    const auto id = original.get_material_name(k);
                    auto law = original.get_material(id);
                    if (law.get_type() == "NeoHookeanLnJ")
                    {
                        law = torchfea::api::MaterialDefinition::neo_hookean(law.get_neo_hookean_lnj_mu(),
                                                                             law.get_neo_hookean_lnj_kappa());
                    }
                    if (const auto rows = original.get_material_indices(id); rows.get())
                    {
                        block.add_material(law, id, rows.copy_indices_to_cpu());
                    }
                    else
                    {
                        block.add_material(law, id);
                    }
                }
                part.set_element(key, block);
            }
            model.set_part(name, part);
        }
        return model;
    }

    /// Export an archived finite-element model, a single load case or the part meshes.
    ///
    /// @param[in] p_model Path to the shared model, femodel_N.tfea for historical cases.
    /// @param[in] p_output Destination Abaqus input deck.
    /// @param[in] p_selection A load case, --parts or empty to export the saved solver.
    /// @param[in] p_linear Disable geometric nonlinearity in the exported steps.
    void export_inp(const std::filesystem::path &p_model, const std::filesystem::path &p_output,
                    const std::string &p_selection, bool p_linear)
    {
        namespace fs = std::filesystem;
        using morphopt::detail::require;
        using morphopt::detail::utf8;
        using torchfea::api::FEAController;
        using torchfea::api::FeaInp;
        const bool parts = p_selection == "--parts";
        require(!fs::exists(p_output) || !fs::equivalent(p_model, p_output), "Cannot overwrite the source model");
        auto controller = FEAController::load_model(utf8(p_model), {"cpu"});
        if (parts)
        {
            const auto definition = controller.get_definition();
            torchfea::api::AssemblyDefinition mesh;
            for (std::size_t i = 0; i < definition.get_part_count(); ++i)
            {
                const auto name = definition.get_part_name(i);
                mesh.set_part(name, definition.get_part(name));
            }
            controller = FEAController(mesh);
        }
        else if (!p_selection.empty())
        {
            const auto stem = utf8(p_model.stem());
            require(stem.starts_with("femodel_") && stem.size() > 8 &&
                        stem.find_first_not_of("0123456789", 8) == std::string::npos,
                    "Case export requires an archived femodel_N.tfea file");
            require(!p_selection.starts_with("--") && p_selection.find_first_of("/\\") == std::string::npos,
                    "Invalid INP load case: " + p_selection);
            const auto path = p_model.parent_path() / ("result_" + p_selection + "_iter_" + stem.substr(8) + ".tres");
            require(!fs::exists(p_output) || !fs::equivalent(path, p_output), "Cannot overwrite the source result");
            const auto result = torchfea::api::StaticResult::load(utf8(path));
            require(result.get_info().m_name == p_selection &&
                        result.get_model_hash() == controller.get_definition().get_model_hash(),
                    "The saved result does not match the model and load case");
            controller = FEAController(abaqus_model(controller.get_definition()));
            controller.get_solver().add_step(result.get_work_condition());
        }

        // Write beside the requested file so a failed conversion never replaces an existing deck.
        const auto scratch = p_output.parent_path() / ("morphopt-inp-" + std::to_string(std::random_device{}()));
        require(fs::create_directory(scratch), "Cannot stage the INP deck");
        try
        {
            const auto deck = scratch / "model.inp";
            FeaInp::from_controller_with_options(controller, !p_linear, .1, 1.e-6, .1, 1000, false).to_inp(utf8(deck));
            if (parts)
            {
                // The native writer always emits a step, even with no solver conditions.
                std::ifstream input(deck);
                std::ofstream output(scratch / "parts.inp");
                output.exceptions(std::ios::failbit | std::ios::badbit);
                output << "*Heading\nMorphOpt part meshes\n";
                bool copying = false, found = false;
                for (std::string line; std::getline(input, line);)
                {
                    if (line.starts_with("*PART,"))
                    {
                        copying = true;
                    }
                    if (copying)
                    {
                        output << line << '\n';
                    }
                    if (line.starts_with("*End Part"))
                    {
                        copying = false;
                        found = true;
                    }
                }
                require(input.eof() && found && !copying, "TorchFEA did not export complete parts");
            }
            fs::rename(parts ? scratch / "parts.inp" : deck, p_output);
        }
        catch (...)
        {
            fs::remove_all(scratch);
            throw;
        }
        fs::remove_all(scratch);
    }
}

int morphopt::run_cli(int p_argc, char **p_argv, Controller *p_task)
{
    const bool compiled = p_task != nullptr;
    using morphopt::detail::require;
    namespace fs = std::filesystem;
    const std::string_view command = p_argc > 1 ? p_argv[1] : "";
    const bool check = command == "check";
    const bool utility =
        !compiled && (command == "mesh" || command == "preview" || command == "inp" || command == "cad-step" ||
                      command == "step" || command == "analyze" || command == "sample");
    const bool resume = command == "resume";
    const bool help = command == "--help" || command == "-h";
    const bool need_path = resume || !compiled;
    const int first_option = need_path ? 3 : 2;
    if ((!check && !utility && !resume && command != "run") || p_argc < first_option ||
        (check && p_argc != first_option) || (utility && (p_argc < 4 || p_argc > (command == "inp" ? 6 : 4))))
    {
        const auto input = compiled ? "" : " TASK.morph";
        auto &out = help ? std::cout : std::cerr;
        out << "Usage: " << p_argv[0] << " check" << input << " | run" << input
            << " [--output DIR] | resume RUN [--start-step N] [--keep-original]\n"
            << "  run/resume: --device DEVICE [--solver-devices D1,D2,...] [--iterations N]\n";
        if (!compiled)
        {
            out << "       " << p_argv[0] << " mesh PART.json OUTPUT.tfea\n";
            out << "       " << p_argv[0] << " preview PART.json OUTPUT.json | cad-step PART.json OUTPUT.step\n";
            out << "       " << p_argv[0] << " inp MODEL.tfea OUTPUT.inp [CASE|--parts] [--linear]\n";
            out << "       " << p_argv[0] << " step SURFACE.cpgeo|SURFACE.npz OUTPUT.step\n";
            out << "       " << p_argv[0] << " analyze REQUEST.json OUTPUT_PREFIX\n";
            out << "       " << p_argv[0] << " sample REQUEST.json OUTPUT.raw|OUTPUT.vtp|OUTPUT.obj|OUTPUT.stl\n";
        }
        return help ? 0 : 2;
    }
    try
    {
        if (utility)
        {
            if (command == "step")
            {
                export_step(p_argv[2], p_argv[3]);
                return 0;
            }
            if (command == "inp")
            {
                const bool linear = p_argc > 4 && std::string_view(p_argv[p_argc - 1]) == "--linear";
                require(p_argc - int(linear) <= 5, "Expected at most one case or --parts, followed by --linear");
                export_inp(p_argv[2], p_argv[3], p_argc - int(linear) == 5 ? p_argv[4] : "", linear);
                return 0;
            }
            std::ifstream input(p_argv[2]);
            require(input.is_open(), "Cannot open request file");
            const auto request = Json::parse(input);
            if (command == "sample")
            {
                sample(request, p_argv[3]);
                return 0;
            }
            if (command == "analyze")
            {
                analyze(request, p_argv[3]);
                return 0;
            }
            if (command == "preview")
            {
                detail::publish(p_argv[3], preview(request).dump());
                return 0;
            }
            if (command == "cad-step")
            {
                TaskParser::parse_cad(request.at("part")).export_step(p_argv[3]);
                return 0;
            }
            auto part = TaskParser::parse_part(request.at("part"), request.value("geometry", Json::array()));
            const auto output = fs::absolute(p_argv[3]);
            part->reinitialize(output.parent_path(), 0);
            GeometryParams geometry;
            geometry.add_part(std::move(part));
            torchfea::api::FEAController(geometry.generate()).save_model(morphopt::detail::utf8(output));
            return 0;
        }
        std::string device, output;
        std::vector<std::string> workers;
        int count = 0, start_step = 0;
        bool keep_original = false;
        for (int i = first_option; i < p_argc; ++i)
        {
            const std::string_view option = p_argv[i];
            if (resume && option == "--keep-original")
            {
                keep_original = true;
                continue;
            }
            require(++i < p_argc, "Missing option value");
            const std::string value = p_argv[i];
            require(!value.empty(), "Empty option value");
            if (option == "--iterations")
            {
                count = number(value);
            }
            else if (option == "--device")
            {
                device = value;
            }
            else if (option == "--solver-devices")
            {
                std::size_t begin = 0;
                while (true)
                {
                    const auto end = value.find(',', begin);
                    const auto worker = value.substr(begin, end - begin);
                    require(!worker.empty(), "Empty solver device");
                    workers.push_back(worker);
                    if (end == std::string::npos)
                    {
                        break;
                    }
                    begin = end + 1;
                }
            }
            else if (resume && option == "--start-step")
            {
                start_step = number(value);
            }
            else if (!resume && option == "--output")
            {
                output = value;
            }
            else
            {
                throw std::invalid_argument("Unsupported option: " + std::string(option));
            }
        }
        require(check || !device.empty(), "Specify --device for run or resume");

#if defined(_WIN32) || defined(__linux__)
        // CPU-built wheels share the installed PyTorch libraries. Register CUDA before ATen caches its hooks.
        const auto cuda = [](std::string_view p_name) { return p_name == "cuda" || p_name.starts_with("cuda:"); };
        if ((cuda(device) || std::any_of(workers.begin(), workers.end(), cuda)) &&
            !c10::impl::hasDeviceGuardImpl(c10::DeviceType::CUDA))
        {
            // The registrations outlive the optimization, so keep the library loaded until process exit.
#ifdef _WIN32
            // Resolve the backend beside the loaded torch_cpu.dll, independent of the working directory.
            std::wstring path(32768, L'\0');
            const auto cpu = GetModuleHandleW(L"torch_cpu.dll");
            const auto size = cpu ? GetModuleFileNameW(cpu, path.data(), static_cast<DWORD>(path.size())) : 0;
            require(size && size < path.size(), "Cannot locate torch_cpu.dll");
            path.resize(size);
            const auto library = fs::path(path).parent_path() / L"torch_cuda.dll";
            if (!LoadLibraryExW(library.c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS))
            {
                throw std::runtime_error("Cannot load torch_cuda.dll. Check the CUDA-enabled PyTorch installation "
                                         "(Windows error " +
                                         std::to_string(GetLastError()) + ")");
            }
#else
            if (!dlopen("libtorch_cuda.so", RTLD_NOW | RTLD_GLOBAL))
            {
                const auto *error = dlerror();
                throw std::runtime_error(std::string("Cannot load the PyTorch CUDA backend: ") +
                                         (error ? error : "libtorch_cuda.so"));
            }
#endif
            require(c10::impl::hasDeviceGuardImpl(c10::DeviceType::CUDA), "PyTorch did not register its CUDA backend");
        }
#endif
        std::optional<Controller> parsed;
        if (!compiled)
        {
            parsed.emplace(resume ? Controller::load(p_argv[2]) : TaskParser(p_argv[2]).parse());
        }
        auto &task = compiled ? *p_task : *parsed;
        if (compiled && resume)
        {
            task.m_run_dir = fs::canonical(p_argv[2]);
        }
        if (!check)
        {
            if (!output.empty())
            {
                task.m_result_folder = output;
            }
            if (!workers.empty())
            {
                task.m_solver->set_devices(std::move(workers));
            }
            task.optimize(device, count, start_step, keep_original);
            return 0;
        }
        task.m_objfun->check_callbacks();
        std::cout << "Task: " << task.m_label << '\n';
        for (const auto &part : task.m_params->m_geometry->interfaces())
        {
            std::cout << "Part: " << part->m_name << " (" << part->m_surface_sets.size() << " surfaces)\n";
        }
        std::cout << "Groups: " << Json(task.m_solver->m_task_step_list).dump()
                  << "\nObjective: " << task.m_objfun->m_expression.m_text
                  << "\nConfiguration checked. No optimization was run.\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        if (need_path)
        {
            std::cerr << p_argv[2] << ": ";
        }
        std::cerr << error.what() << '\n';
        return 1;
    }
}
