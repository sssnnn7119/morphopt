#include "opt_runner.h"
#include "optcore/task_parser.h"
#include "optcore/modelparams/fea/contact.h"
#include "optcore/modelparams/fea/pressure.h"
#include "optcore/modelparams/materials/homogeneous_material.h"
#include "shapeopt/strategies.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/update_boundary_part.h"

#include <array>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>

/// Check the bending controller and the native scalar expression.
///
/// @param[in] p_argv Test program and task file.
/// @return Zero when the expected model is assembled.
int main(int, char **p_argv)
{
    // A detached updater must neither extend the model's lifetime nor dereference an expired target.
    std::weak_ptr<morphopt::Part> observed;
    std::unique_ptr<morphopt::BaseUpdater> detached;
    {
        auto controller = morphopt::load_task(p_argv[1]);
        const auto &owner = controller.m_params.m_geometry.interface_ptr("actuator");
        observed = owner;
        detached = std::move(controller.m_updater.m_geometry.at("actuator"));
        if (owner.use_count() != 1 || detached->target() != owner)
        {
            std::cerr << "Unexpected ownership of the updater target\n";
            return 1;
        }
    }
    if (!observed.expired())
    {
        std::cerr << "Updater kept the part alive after controller destruction\n";
        return 1;
    }
    try
    {
        dynamic_cast<morphopt::UpdaterBoundaryPart &>(*detached).add_mirror({0, "xz", 0.});
        std::cerr << "Expired updater target was accepted\n";
        return 1;
    }
    catch (const std::runtime_error &error)
    {
        if (std::string_view(error.what()) != "Updater target expired: actuator")
        {
            throw;
        }
    }

    const auto task = morphopt::load_task(p_argv[1]);
    const auto &geometry = task.m_params.m_geometry;
    const morphopt::Part &part = geometry.interface("actuator");
    const std::array<double, 3> zero{};
    if (&part != &geometry.part_for_instance("actuator-1") || part.instances().size() != 1 ||
        part.instances()[0].m_name != "actuator-1" || part.instances()[0].m_translation != zero ||
        part.instances()[0].m_rotation != zero || part.m_exterior_surface != "surface_0_All")
    {
        std::cerr << "Unexpected part registration or instance pose\n";
        return 1;
    }
    std::ifstream input(p_argv[1]);
    auto document = morphopt::Json::parse(input);
    auto &part_node = document.at("root").at("children").at(0).at("children").at(0);
    auto &children = part_node.at("children");
    auto placement = children.at(0);
    children.erase(0);
    const auto implicit_part = morphopt::TaskParser::parse_part(part_node);
    const auto &identity = implicit_part->instances().at(0);
    if (identity.m_name != part.m_name || identity.m_translation != zero || identity.m_rotation != zero)
    {
        std::cerr << "Missing default identity instance\n";
        return 1;
    }
    placement.at("params").at("translation") = {1, 2, 3};
    placement.at("params").at("rotation") = {0, 0.5, 0};
    children.push_back(placement);
    const auto moved_part = morphopt::TaskParser::parse_part(part_node);
    const auto &pose = moved_part->instances().at(0);
    if (pose.m_translation != std::array<double, 3>{1, 2, 3} || pose.m_rotation != std::array<double, 3>{0, 0.5, 0})
    {
        std::cerr << "Incorrect instance pose\n";
        return 1;
    }
    const auto &boundary = dynamic_cast<const morphopt::BoundaryPart &>(part);
    const auto &outer = dynamic_cast<const morphopt::CPGEOSurface &>(*boundary.m_surfaceinterfaces.at(0));
    const auto &inner = dynamic_cast<const morphopt::CPGEOSurface &>(*boundary.m_surfaceinterfaces.at(1));
    if (boundary.m_fea_seed_size != 1.0 || boundary.m_mesh_order != 1 || boundary.m_surfaceinterfaces.size() != 2 ||
        outer.m_r0 != 8.0 || inner.m_r0 != 4.0 || inner.m_init_location[2] != 3.0 || !outer.m_fix_end_caps ||
        inner.m_fix_end_caps || outer.m_symmetry_constraints.size() != 2 || inner.m_symmetry_constraints.size() != 2 ||
        inner.m_name != "surface_1")
    {
        std::cerr << "Unexpected boundary configuration\n";
        return 1;
    }
    const auto &fea = task.m_params.m_feamodel;
    const auto &material =
        dynamic_cast<const morphopt::HomogeneousMaterial &>(task.m_params.m_materials.interface("material_1"));
    const std::vector<std::vector<std::string>> groups{{"load_case_1"}, {"load_case_2"}};
    if (fea.interfaces().at(0)->m_name != "pressure_1" || !fea.has_interface<morphopt::Pressure>("pressure_1") ||
        !fea.has_interface<morphopt::SelfContact>("self_contact_surface_0") ||
        fea.m_fea_steps_params.at("load_case_1").at("pressure_1").at(0) != 0.06 ||
        fea.m_fea_steps_params.at("load_case_2").at("pressure_1").at(0) != -0.06 ||
        material.m_part_name != part.m_name || material.m_material_parameters.m_mu != 0.482 ||
        material.m_material_parameters.m_kappa != 4.8 || task.m_solver.m_task_step_list != groups)
    {
        std::cerr << "Unexpected FEA or material configuration\n";
        return 1;
    }
    const auto &update = dynamic_cast<const morphopt::UpdaterBoundaryPart &>(*task.m_updater.m_geometry.at("actuator"));
    const auto &strategy = dynamic_cast<const morphopt::AdaptiveShapeUpdate &>(*update.m_update_strategy);
    if (task.m_updater.m_device != "cuda:0" || update.m_constraints_funcs.size() != 3 ||
        update.m_obj_funcs.size() != 1 || strategy.m_max_solves != 3 || task.m_objfun.m_steps.size() != 2 ||
        !task.m_objfun.m_python.empty() || !task.m_objfun.m_loads.empty() ||
        task.m_objfun.m_expression != "-positive_ry + negative_ry")
    {
        std::cerr << "Unexpected updater or objective configuration\n";
        return 1;
    }
    return 0;
}
