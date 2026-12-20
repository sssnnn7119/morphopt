#include "analysis.h"

#include "optcore/modelparams/feaparams.h"
#include "optcore/modelparams/parts/base_part.h"
#include "postprocess/snapshots.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "utils/npz.h"
#include "utils/bsp_basis.h"
#include "utils/platform.h"
#include "utils/tensor.h"
#include "utils/validation.h"

#include <ATen/ATen.h>
#include <ATen/core/grad_mode.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <span>

namespace morphopt
{
    namespace
    {
        using detail::require;
        using torchfea::api::FEAController;
        using torchfea::api::LoadParameters;
        using torchfea::api::Tensor;
        namespace fs = std::filesystem;

        /// Rebuild native parameters in the same order as load_parameter_values().
        LoadParameters parameters(const std::string &p_type, std::span<const double> p_values)
        {
            const auto scalar = [&](size_t i) { return Tensor::scalar(p_values[i]); };
            if (p_type == "Pressure")
            {
                return LoadParameters::pressure(scalar(0));
            }
            if (p_type == "BodyForce")
            {
                return LoadParameters::body_force(Tensor(p_values, {3}));
            }
            if (p_type == "ConcentrateForce")
            {
                return LoadParameters::concentrate_force(Tensor(p_values, {3}));
            }
            if (p_type == "Moment")
            {
                return LoadParameters::moment(Tensor(p_values, {3}));
            }
            if (p_type == "PenaltyDof")
            {
                return LoadParameters::penalty_dof(scalar(0), scalar(1));
            }
            if (p_type == "SpringRpPoint")
            {
                const auto length = scalar(1);
                return LoadParameters::spring_rp_point(scalar(0), p_values.size() == 5 ? &length : nullptr,
                                                       Tensor(p_values.last(3), {3}));
            }
            if (p_type == "SpringRpRp")
            {
                if (p_values.size() == 1)
                {
                    return LoadParameters::spring_rp_rp(scalar(0));
                }
                const auto length = scalar(1);
                return LoadParameters::spring_rp_rp(scalar(0), &length);
            }
            if (p_type == "SphericalJoint")
            {
                return LoadParameters::spherical_joint(scalar(0), Tensor(p_values.subspan(1), {3}));
            }
            if (p_type == "SingleDoFJoint")
            {
                return LoadParameters::single_dof_joint(scalar(0), Tensor(p_values.subspan(1, 3), {3}),
                                                        Tensor(p_values.subspan(4), {6}));
            }
            if (p_type == "Contact" || p_type == "ContactSelf")
            {
                const auto create = p_type == "Contact" ? LoadParameters::contact : LoadParameters::contact_self;
                return create(scalar(0), scalar(1), scalar(2), scalar(3), scalar(4), scalar(5));
            }
            throw std::invalid_argument("Unsupported load type: " + p_type);
        }

        /// Keep disabled loads out of the private model, including contacts and joints.
        torchfea::api::AssemblyDefinition without_loads(const torchfea::api::AssemblyDefinitionView &p_model)
        {
            torchfea::api::AssemblyDefinition model;
            for (size_t i = 0; i < p_model.get_part_count(); ++i)
            {
                const auto name = p_model.get_part_name(i);
                model.set_part(name, p_model.get_part(name));
            }
            for (size_t i = 0; i < p_model.get_instance_count(); ++i)
            {
                const auto name = p_model.get_instance_name(i);
                model.set_instance(name, p_model.get_instance(name));
            }
            for (size_t i = 0; i < p_model.get_reference_point_count(); ++i)
            {
                const auto name = p_model.get_reference_point_name(i);
                model.set_reference_point(name, p_model.get_reference_point(name));
            }
            for (size_t i = 0; i < p_model.get_constraint_count(); ++i)
            {
                const auto name = p_model.get_constraint_name(i);
                model.set_constraint(name, p_model.get_constraint(name));
            }
            for (size_t i = 0; i < p_model.get_boundary_count(); ++i)
            {
                const auto name = p_model.get_boundary_name(i);
                model.set_boundary(name, p_model.get_boundary(name));
            }
            return model;
        }

        /// Quote one identifier for RFC 4180 output, including embedded quotation marks.
        std::string quoted_name(const std::string &p_name)
        {
            std::string text = "\"";
            for (const auto ch : p_name)
            {
                if (ch == '"')
                {
                    text += '"';
                }
                text += ch;
            }
            return text + '"';
        }

        constexpr std::array contours{"S_Mises", "S11", "S22", "S33", "S12", "S13", "S23",
                                      "E11",     "E22", "E33", "E12", "E13", "E23", "strain_energy_density"};
        using Components = std::array<double, contours.size()>;

        struct Tables
        {
            std::ofstream m_nodes;
            std::ofstream m_elements;
            std::ofstream m_points;

            explicit Tables(const fs::path &p_prefix)
            {
                const auto open = [&](std::ofstream &file, const char *suffix)
                {
                    file.exceptions(std::ios::badbit | std::ios::failbit);
                    file.open(fs::path(p_prefix) += suffix);
                    file.precision(std::numeric_limits<double>::max_digits10);
                };
                open(m_nodes, ".csv");
                open(m_elements, ".elements.csv");
                open(m_points, ".reference_points.csv");
                m_nodes << "instance,node_id,X,Y,Z,U1,U2,U3,U,x,y,z";
                for (const auto name : contours)
                {
                    m_nodes << ',' << name;
                }
                m_nodes << '\n';
                m_elements << "instance,element_block,element_id,integration_point,CX,CY,CZ,X,Y,Z,"
                              "strain_energy_density,reference_volume,strain_energy,S11,S22,S33,S12,S13,S23,"
                              "S_Mises,E11,E22,E33,E12,E13,E23\n";
                m_points << "reference_point_id,reference_point,X,Y,Z,U1,U2,U3,U,UR1,UR2,UR3,UR,x,y,z\n";
            }
        };

        /// Compute Cauchy stress, Green-Lagrange strain and energy at each integration point.
        /// Tensor components and coordinates are expressed in the global assembly frame.
        std::vector<Components> project(const std::string &p_name, const torchfea::api::PartDefinition &p_definition,
                                        const torchfea::api::Part &p_part, const torchfea::api::Instance &p_instance,
                                        const at::Tensor &p_nodes, const at::Tensor &p_u, std::ostream &p_elements)
        {
            std::vector<Components> sums(p_nodes.size(0));
            std::vector<size_t> counts(sums.size());
            const auto rotation = to_aten(p_instance.get_rotation_matrix());
            const auto translation = to_aten(p_instance.get_translation());
            const auto local = to_torchfea(p_u.matmul(rotation));
            const auto identity = at::eye(3, p_nodes.options());
            for (size_t i = 0; i < p_definition.get_element_count(); ++i)
            {
                const auto name = p_definition.get_element_name(i);
                const auto block = p_part.get_element(name);
                const auto n = block.get_num_elements();
                if (!n)
                {
                    continue;
                }
                const auto gradient = to_aten(block.get_deformation_gradient(local)).reshape({n, -1, 3, 3});
                const auto jacobian = at::linalg_det(gradient);
                require((jacobian > 0).all().item<bool>(),
                        "Cannot compute Cauchy stress for inverted elements in " + name);
                const auto piola = to_aten(block.get_first_piola_stress(local)).reshape_as(gradient);
                const auto cauchy = piola.matmul(gradient.transpose(-1, -2)) / jacobian.unsqueeze(-1).unsqueeze(-1);
                const auto stress = rotation.matmul((cauchy + cauchy.transpose(-1, -2)) * .5).matmul(rotation.t());
                const auto strain =
                    rotation.matmul((gradient.transpose(-1, -2).matmul(gradient) - identity) * .5).matmul(rotation.t());
                const auto trace = stress.diagonal(0, -2, -1).sum(-1);
                const auto deviator = stress - trace.unsqueeze(-1).unsqueeze(-1) * identity / 3.;
                const auto mises = (deviator.square().sum({-1, -2}) * 1.5).sqrt();
                const auto energy = to_aten(block.get_strain_energy_density(local)).reshape({n, -1});
                const auto weights = to_aten(block.get_weights()).reshape({n, -1}).expand_as(energy).contiguous();
                std::vector<at::Tensor> fields{mises};
                for (const auto &tensor : {stress, strain})
                {
                    for (const int j : {0, 4, 8, 1, 2, 5})
                    {
                        fields.push_back(tensor.flatten(-2).select(-1, j));
                    }
                }
                fields.push_back(energy);
                const auto data = at::stack(fields, -1).contiguous();
                const auto positions =
                    (to_aten(block.get_gaussian_points()).reshape({n, -1, 3}).matmul(rotation.t()) + translation)
                        .contiguous();
                const auto connectivity =
                    to_aten(block.get_definition().get_connectivity()).reshape({n, -1}).contiguous();
                const auto centers =
                    p_nodes.index_select(0, connectivity.flatten()).reshape({n, -1, 3}).mean(1).contiguous();
                const auto ids = connectivity.accessor<int64_t, 2>();
                const auto coordinates = positions.accessor<double, 3>();
                const auto centroid = centers.accessor<double, 2>();
                const auto values = data.accessor<double, 3>();
                const auto volume = weights.accessor<double, 2>();
                const auto prefix = quoted_name(p_name) + "," + quoted_name(name) + ",";
                for (int64_t element = 0; element < n; ++element)
                {
                    Components means{};
                    double total = 0.;
                    for (int64_t point = 0; point < data.size(1); ++point)
                    {
                        const auto weight = volume[element][point];
                        const auto row = values[element][point];
                        total += weight;
                        for (size_t k = 0; k < means.size(); ++k)
                        {
                            means[k] += row[k] * weight;
                        }

                        p_elements << prefix << element + 1 << ',' << point + 1;
                        for (int j = 0; j < 3; ++j)
                        {
                            p_elements << ',' << centroid[element][j];
                        }
                        for (int j = 0; j < 3; ++j)
                        {
                            p_elements << ',' << coordinates[element][point][j];
                        }
                        p_elements << ',' << row[13] << ',' << weight << ',' << row[13] * weight;
                        for (int j : {1, 2, 3, 4, 5, 6, 0, 7, 8, 9, 10, 11, 12})
                        {
                            p_elements << ',' << row[j];
                        }
                        p_elements << '\n';
                    }
                    // First weight integration points by reference volume, then average incident elements equally.
                    if (total <= 0 || !std::ranges::all_of(means, [](double v) { return std::isfinite(v); }))
                    {
                        continue;
                    }
                    for (auto &value : means)
                    {
                        value /= total;
                    }
                    for (int64_t j = 0; j < ids.size(1); ++j)
                    {
                        const auto node = ids[element][j];
                        auto &sum = sums.at(node);
                        for (size_t k = 0; k < means.size(); ++k)
                        {
                            sum[k] += means[k];
                        }
                        ++counts[node];
                    }
                }
            }
            for (size_t i = 0; i < sums.size(); ++i)
            {
                for (auto &value : sums[i])
                {
                    value = counts[i] ? value / counts[i] : std::numeric_limits<double>::quiet_NaN();
                }
            }
            return sums;
        }

        /// Publish the undeformed surface or a solved state including its tables.
        std::string export_fields(FEAController &p_controller,
                                  const std::optional<torchfea::api::StaticResult> &p_result, const fs::path &p_prefix)
        {
            const at::NoGradGuard no_grad;
            auto assembly = p_controller.get_assembly();
            assembly.prepare();
            at::Tensor rgc;
            std::optional<Tables> csv;
            if (p_result)
            {
                assembly.apply(nullptr, p_result->get_work_condition(), 1.);
                rgc = to_aten(assembly.gc_to_rgc(p_result->get_gc())).cpu().contiguous();
                csv.emplace(p_prefix);
            }
            const auto definition = p_controller.get_definition();
            ContourMesh mesh;
            double maximum = 0.;
            const auto write_three = [](std::ostream &out, const double *data)
            { out << ',' << data[0] << ',' << data[1] << ',' << data[2]; };
            const auto deformed = [](std::ostream &out, const double *x, const double *u)
            { out << ',' << x[0] + u[0] << ',' << x[1] + u[1] << ',' << x[2] + u[2]; };
            for (size_t i = 0; i < definition.get_instance_count(); ++i)
            {
                const auto name = definition.get_instance_name(i);
                const auto part_name = definition.get_instance(name).get_part_name();
                const auto instance = assembly.get_instance(name);
                const auto part = assembly.get_part(part_name);
                const auto nodes = to_aten(instance.get_nodes()).contiguous();
                const auto offset = mesh.m_points.size() / 3;
                for (const auto id : part.get_surface(Part::m_exterior_name).get_triangle_mesh().copy_indices_to_cpu())
                {
                    mesh.m_triangles.push_back(static_cast<int32_t>(id + offset));
                }
                const auto *coordinates = nodes.data_ptr<double>();
                mesh.m_points.insert(mesh.m_points.end(), coordinates, coordinates + nodes.numel());
                if (!p_result)
                {
                    continue;
                }
                const auto [begin, end] = assembly.get_rgc_slice(name);
                const auto displacement = rgc.narrow(0, begin, end - begin).reshape_as(nodes);
                const auto projected =
                    project(name, definition.get_part(part_name), part, instance, nodes, displacement, csv->m_elements);
                const auto prefix = quoted_name(name) + ",";
                for (int64_t node = 0; node < nodes.size(0); ++node)
                {
                    const auto *x = nodes.data_ptr<double>() + node * 3;
                    const auto *u = displacement.data_ptr<double>() + node * 3;
                    const auto magnitude = std::hypot(u[0], u[1], u[2]);
                    maximum = std::max(maximum, magnitude);
                    mesh.m_displacements.insert(mesh.m_displacements.end(), u, u + 3);
                    mesh.m_fields["U_mag"].push_back(magnitude);
                    mesh.m_fields["U1"].push_back(u[0]);
                    mesh.m_fields["U2"].push_back(u[1]);
                    mesh.m_fields["U3"].push_back(u[2]);
                    csv->m_nodes << prefix << node + 1;
                    write_three(csv->m_nodes, x);
                    write_three(csv->m_nodes, u);
                    csv->m_nodes << ',' << magnitude;
                    deformed(csv->m_nodes, x, u);
                    for (size_t k = 0; k < contours.size(); ++k)
                    {
                        const auto value = projected[node][k];
                        mesh.m_fields[contours[k]].push_back(value);
                        csv->m_nodes << ',' << value;
                    }
                    csv->m_nodes << '\n';
                }
            }
            if (!p_result)
            {
                mesh.m_displacements.resize(mesh.m_points.size());
                mesh.save(fs::path(p_prefix) += ".vtp");
                return std::format("{} nodes", mesh.m_points.size() / 3);
            }
            std::vector<std::string> points;
            for (size_t i = 0; i < definition.get_reference_point_count(); ++i)
            {
                points.push_back(definition.get_reference_point_name(i));
            }
            std::ranges::sort(points);
            for (size_t i = 0; i < points.size(); ++i)
            {
                const auto &name = points[i];
                const auto position = assembly.get_reference_point(name).get_node().copy_to_cpu();
                const auto [begin, end] = assembly.get_rgc_slice(name);
                const auto *u = rgc.data_ptr<double>() + begin;
                csv->m_points << i + 1 << ',' << quoted_name(name);
                write_three(csv->m_points, position.data());
                write_three(csv->m_points, u);
                csv->m_points << ',' << std::hypot(u[0], u[1], u[2]);
                write_three(csv->m_points, u + 3);
                csv->m_points << ',' << std::hypot(u[3], u[4], u[5]);
                deformed(csv->m_points, position.data(), u);
                csv->m_points << '\n';
            }
            csv->m_nodes.close();
            csv->m_elements.close();
            csv->m_points.close();
            mesh.save(fs::path(p_prefix) += ".vtp");
            return std::format("{}  ·  {} nodes  ·  {} reference points\nmax |U| = {:.8g}", p_result->get_info().m_name,
                               mesh.m_points.size() / 3, points.size(), maximum);
        }
    }

    void sample(const Json &p_request, const std::filesystem::path &p_output)
    {
        const auto archive = load_npz(p_request.at("checkpoint").get<fs::path>());
        if (p_request.contains("seed_size"))
        {
            const auto spacing = p_request.at("seed_size").get<double>();
            require(spacing > 0, "Surface spacing must be positive");
            const auto surface = CPGEOSurface::load_checkpoint(archive);
            const auto mesh = surface.sample_reference_mesh({spacing, 2});
            const auto points = surface.evaluate_reference({mesh->m_vertices, 3 * mesh->m_vertex_count});
            ContourMesh output;
            output.m_points.assign(points.m_positions.begin(), points.m_positions.end());
            output.m_displacements.resize(output.m_points.size());
            output.m_triangles.assign(mesh->m_triangles, mesh->m_triangles + 3 * mesh->m_triangle_count);
            output.save(p_output);
            return;
        }

        // A density image samples the physical material law on the original grid.
        // A voxel surface thresholds the unpenalized fraction at the centers of a new grid.
        const auto controls = archive.at("cps").to(at::kDouble).contiguous();
        const auto counts = archive.at("bsp_size").to(at::kLong).contiguous();
        const auto box = archive.at("bounding_box").to(at::kDouble).contiguous();
        const auto degree = archive.at("degree").item<int>();
        require(counts.numel() == 3 && box.numel() == 6 && degree >= 0 && degree < controls.numel(),
                "Invalid SIMP checkpoint");
        const auto size = counts.data_ptr<int64_t>();
        const auto bounds = box.data_ptr<double>();
        const bool voxels = p_request.contains("voxel_size");
        const auto voxel = p_request.value("voxel_size", 1.);
        const auto minimum = p_request.value("simp_ratio_min", 0.);
        const auto penalty = p_request.value("materialpenalty", 0.);
        const auto full = p_request.value("density_max", 1.);
        require(voxel > 0 && penalty >= 0 && minimum >= 0 && minimum <= 1, "Invalid material sampling parameters");
        int32_t dimensions[3];
        std::array<std::vector<BspBasis>, 3> axes;
        int64_t remaining = controls.numel(), total = 1;
        for (int d = 0; d < 3; ++d)
        {
            const double lo = bounds[2 * d], hi = bounds[2 * d + 1];
            require(lo < hi && size[d] > degree && remaining % size[d] == 0, "Invalid B-spline control grid");
            remaining /= size[d];
            const double n = voxels ? std::ceil((hi - lo) / voxel) : p_request.at("shape").at(d).get<int>();
            require(n > 0 && n <= std::numeric_limits<int32_t>::max() - 1 &&
                        total <= std::numeric_limits<int32_t>::max() / n,
                    "Invalid volume size");
            dimensions[d] = int32_t(n);
            total *= dimensions[d];
        }
        require(remaining == 1, "Incorrect number of SIMP controls");
        for (int d = 0; d < 3; ++d)
        {
            const double lo = bounds[2 * d], hi = bounds[2 * d + 1];
            const auto spacing = voxels ? (hi - lo) / dimensions[d] : p_request.at("spacing").at(d).get<double>();
            const auto origin = voxels ? lo + spacing / 2 : p_request.at("origin").at(d).get<double>();
            axes[d].resize(dimensions[d]);
            for (int i = 0; i < dimensions[d]; ++i)
            {
                axes[d][i].evaluate(std::clamp(origin + i * spacing, lo, hi), lo, hi, size[d], degree);
            }
        }

        std::ofstream output;
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.open(p_output, std::ios::binary);
        output.write(reinterpret_cast<const char *>(dimensions), sizeof(dimensions));
        output.write(reinterpret_cast<const char *>(bounds), 6 * sizeof(double));
        const auto cp = controls.data_ptr<double>();
        std::vector<double> row(dimensions[0]);
        for (const auto &z : axes[2])
        {
            for (const auto &y : axes[1])
            {
                for (size_t ix = 0; ix < row.size(); ++ix)
                {
                    const auto &x = axes[0][ix];
                    double field = 0;
                    for (int i = 0; i <= degree; ++i)
                    {
                        for (int j = 0; j <= degree; ++j)
                        {
                            const auto start = ((x.m_first + i) * size[1] + y.m_first + j) * size[2] + z.m_first;
                            double line = 0;
                            for (int k = 0; k <= degree; ++k)
                            {
                                line += z.m_values[k] * cp[start + k];
                            }
                            field += x.m_values[i] * y.m_values[j] * line;
                        }
                    }
                    const auto ratio = 1. / (1. + std::exp(-field));
                    row[ix] = voxels ? ratio : full * (minimum + (1 - minimum) * ratio / (1 + penalty * (1 - ratio)));
                }
                output.write(reinterpret_cast<const char *>(row.data()), row.size() * sizeof(double));
            }
        }
        output.close();
    }

    void analyze(const Json &p_request, const std::filesystem::path &p_prefix)
    {
        const auto model_path = p_request.at("model").get<fs::path>();
        auto controller = FEAController::load_model(detail::utf8(model_path), {"cpu"});
        const auto solver = controller.get_solver();
        const auto result_path = p_request.value("result", fs::path{});
        const auto name = result_path.empty()
                              ? (solver.get_step_count() ? solver.get_step_name(0) : std::string("analysis"))
                              : p_request.at("case").get<std::string>();
        std::optional<torchfea::api::StaticResult> result;
        if (!result_path.empty())
        {
            result = torchfea::api::StaticResult::load(detail::utf8(result_path));
            const auto info = result->get_info();
            // Sparse numbered archives can store several results from a step originally named "0".
            const auto numeric = [](const std::string &key)
            { return !key.empty() && key.find_first_not_of("0123456789") == std::string::npos; };
            const auto numbered = numeric(name) && numeric(info.m_name) &&
                                  result_path.filename().string().starts_with("result_" + name + "_iter_");
            require(info.m_converged && info.m_has_gc && (info.m_name == name || numbered),
                    "Expected a converged result for " + name);
            require(result->get_model_hash() == controller.get_definition().get_model_hash(),
                    "The result does not belong to this finite-element model");
        }
        const auto original = result                    ? result->get_work_condition()
                              : solver.get_step_count() ? solver.get_step(name)
                                                        : torchfea::api::WorkCondition(name);
        const auto solve = p_request.contains("loads");
        const auto &inputs = solve ? p_request.at("loads") : p_request;
        require(inputs.is_object(), "Expected a mapping of enabled loads");
        torchfea::api::WorkCondition edited(name);
        auto loads = Json::array();
        for (size_t i = 0; i < original.get_load_count(); ++i)
        {
            const auto key = original.get_load_name(i);
            const auto param = original.get_load_parameters(key);
            const auto type = param.get_type();
            const auto enabled = !solve || inputs.contains(key);
            const auto packed = load_parameter_values(param).cpu().contiguous();
            const auto first = packed.data_ptr<double>();
            std::vector<double> values(first, first + packed.numel());
            if (solve && enabled)
            {
                auto next = inputs.at(key).get<std::vector<double>>();
                require(next.size() == values.size() &&
                            std::ranges::all_of(next, [](double x) { return std::isfinite(x); }),
                        std::format("Expected {} finite values for {}", values.size(), key));
                values = std::move(next);
                edited.set_load_parameters(key, parameters(type, values));
            }
            const auto load = controller.get_definition().get_load(key);
            std::string target;
            if (type == "Pressure")
            {
                target = load.get_pressure_instance_name() + " · " + load.get_pressure_surface_name();
            }
            else if (type == "BodyForce")
            {
                target = load.get_body_force_instance_name() + " · " + load.get_body_force_element_name();
            }
            else if (type == "ConcentrateForce")
            {
                target = load.get_concentrate_force_rp_name();
            }
            else if (type == "Moment")
            {
                target = load.get_moment_rp_name();
            }
            else if (type == "PenaltyDof")
            {
                target = load.get_penalty_dof_obj_name();
            }
            else if (type == "SpringRpPoint")
            {
                target = load.get_spring_rp_point_rp_name();
            }
            else if (type == "SpringRpRp")
            {
                target = load.get_spring_rp_rp_name1() + " · " + load.get_spring_rp_rp_name2();
            }
            else if (type == "SphericalJoint")
            {
                target = load.get_spherical_joint_rp_name1() + " · " + load.get_spherical_joint_rp_name2();
            }
            else if (type == "SingleDoFJoint")
            {
                target = load.get_single_dof_joint_rp_name1() + " · " + load.get_single_dof_joint_rp_name2();
            }
            else if (type == "ContactSelf")
            {
                target = load.get_contact_self_instance_name() + " · " + load.get_contact_self_surface_name();
            }
            else if (type == "Contact")
            {
                target = load.get_contact_instance_name1() + " · " + load.get_contact_surface_name1() + " / " +
                         load.get_contact_instance_name2() + " · " + load.get_contact_surface_name2();
            }
            loads.push_back(
                {{"name", key}, {"type", type}, {"target", target}, {"values", values}, {"enabled", enabled}});
        }
        if (solve)
        {
            require(edited.get_load_count() == inputs.size(), "Unknown load in the edited condition");
            const auto model_output = fs::path(p_prefix) += ".tfea";
            const auto result_output = fs::path(p_prefix) += ".tres";
            require(
                (!fs::exists(model_output) || !fs::equivalent(model_path, model_output)) &&
                    (result_path.empty() || !fs::exists(result_output) || !fs::equivalent(result_path, result_output)),
                "Analysis outputs cannot replace the archived model or result");
            const auto options = controller.get_solver().get_options();
            if (edited.get_load_count() == controller.get_definition().get_load_count())
            {
                controller.set_solver(options);
            }
            else
            {
                auto model = without_loads(controller.get_definition());
                for (size_t i = 0; i < edited.get_load_count(); ++i)
                {
                    const auto load = edited.get_load_name(i);
                    model.set_load(load, controller.get_definition().get_load(load));
                }
                controller = FEAController(model, options);
            }
            controller.get_solver().add_step(edited);
            controller.solve();
            result = controller.get_solver().get_result(name);
            require(result->get_info().m_converged, "Independent analysis failed to converge");
            controller.save_model(detail::utf8(model_output));
            result->save(detail::utf8(result_output));
        }
        else
        {
            controller.initialize();
        }
        auto fields = Json::array({"U_mag", "U1", "U2", "U3"});
        for (const auto field : contours)
        {
            fields.push_back(field);
        }
        if (!result)
        {
            fields.clear();
        }
        const auto summary = export_fields(controller, result, p_prefix);
        const Json output = {{"case", name}, {"fields", fields}, {"loads", loads}, {"summary", summary}};
        detail::publish(fs::path(p_prefix) += ".json", output.dump());
    }
}
