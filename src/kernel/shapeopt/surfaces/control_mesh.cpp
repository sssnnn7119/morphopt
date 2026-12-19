#include "shapeopt/surfaces/control_mesh.h"

#include <algorithm>
#include <numbers>

namespace morphopt
{
    namespace
    {
        /// Measure control support using all knots active at each triangle center.
        ///
        /// @param[in] p_model Current CPGEO handle.
        /// @return True if the area ratio exceeds five.
        bool imbalanced(const py::object &p_model)
        {
            auto np = py::module_::import("numpy");
            auto state = p_model.attr("snapshot")();
            py::object tri = state.attr("triangles");
            py::object refs = state.attr("reference_nodes");
            auto centers = refs[tri].attr("mean")(1);
            centers =
                centers / np.attr("linalg").attr("norm")(centers, py::arg("axis") = 1, py::arg("keepdims") = true);
            auto basis = p_model.attr("basis_reference")(centers);
            auto faces = p_model.attr("evaluate_reference")(refs)[tri].attr("transpose")(1, 0, 2);
            auto a = faces[py::int_(0)];
            auto areas = np.attr("linalg").attr("norm")(
                np.attr("cross")(faces[py::int_(1)] - a, faces[py::int_(2)] - a), py::arg("axis") = 1);
            auto counts = np.attr("diff")(basis.attr("query_point_offsets")).attr("astype")("int64");
            auto influence = np.attr("bincount")(basis.attr("control_indices").attr("astype")("int64"),
                                                 np.attr("repeat")(areas, counts), py::len(refs));
            return influence.attr("max")().cast<double>() > 5 * influence.attr("min")().cast<double>();
        }
    }

    ControlMesh::ControlMesh(const CPGEOSurface &p_surface, const fs::path &p_checkpoint)
    {
        const auto cpgeo = py::module_::import("cpgeo");
        const auto np = py::module_::import("numpy");
        const double seed = p_surface.m_seed_size;
        if (!p_checkpoint.empty())
        {
            this->m_model = cpgeo.attr("CPGEO").attr("load")(p_checkpoint.string());
            auto data = np.attr("load")(p_checkpoint.string());
            this->m_disks = data.attr("get")("cap_disks");
            data.attr("close")();
        }
        else
        {
            const auto &origin = p_surface.m_init_location;
            const double tau = 2 * std::numbers::pi;
            const int n = std::max(3, int(std::nearbyint(tau * p_surface.m_r0 / seed)));
            const int layers = std::max(1, int(std::nearbyint(p_surface.m_length / seed)));
            std::vector<Point> points;
            std::vector<Face> faces;
            std::vector<int> fixed;
            std::vector<std::array<double, 4>> disks;
            auto ring = [&](double p_z, double p_radius, int p_count)
            {
                for (int j = 0; j < p_count; ++j)
                {
                    double angle = -tau * j / p_count;
                    points.push_back({origin[0] + p_radius * np.attr("cos")(angle).cast<double>(),
                                      origin[1] + p_radius * np.attr("sin")(angle).cast<double>(), origin[2] + p_z});
                }
            };
            for (int i = 0; i <= layers; ++i)
            {
                const double z = p_surface.m_length * i / layers;
                double radius = p_surface.m_r0;
                if (p_surface.m_perturbation_L > 0)
                {
                    radius *= 1 + 0.04 * np.attr("cos")(2 * (z / p_surface.m_length) * std::numbers::pi *
                                                        (p_surface.m_length / p_surface.m_perturbation_L))
                                             .cast<double>();
                }
                ring(z, radius, n);
                if (i < layers)
                {
                    for (int j = 0; j < n; ++j)
                    {
                        int a = i * n + j, b = i * n + (j + 1) % n;
                        faces.push_back({a, b, a + n});
                        faces.push_back({b, b + n, a + n});
                    }
                }
            }
            for (int i : {0, layers})
            {
                const double z = i ? p_surface.m_length : 0;
                const double radius = points[i * n][0] - origin[0];
                disks.push_back({origin[0], origin[1], origin[2] + z, radius});
                std::vector<int> ids;
                for (int j = 0; j < n; ++j)
                {
                    ids.push_back(i * n + j);
                }
                const int start = points.size();
                ring(z, 0, 1);
                const int count = std::max(1, int(std::nearbyint(radius / seed)));
                for (int k = 1; k < count; ++k)
                {
                    double r = radius * k / count;
                    ring(z, r, std::max(3, int(std::nearbyint(tau * r / seed))));
                }
                for (int j = start; j < int(points.size()); ++j)
                {
                    ids.push_back(j);
                }
                fixed.insert(fixed.end(), ids.begin(), ids.end());
                std::vector<std::array<double, 2>> xy;
                for (int j : ids)
                {
                    xy.push_back({points[j][0], points[j][1]});
                }
                Array<int> triangles = py::module_::import("scipy.spatial")
                                           .attr("Delaunay")(matrix(xy))
                                           .attr("simplices")
                                           .cast<Array<int>>();
                for (py::ssize_t j = 0; j < triangles.shape(0); ++j)
                {
                    faces.push_back(
                        {ids[triangles.at(j, i ? 2 : 0)], ids[triangles.at(j, 1)], ids[triangles.at(j, i ? 0 : 2)]});
                }
            }
            py::list generators;
            for (const auto &mirror : p_surface.m_symmetry_constraints)
            {
                generators.append(cpgeo.attr("symmetry_mirror")(mirror.m_plane, mirror.m_offset));
            }
            this->m_disks = p_surface.m_fix_end_caps ? py::object(matrix(disks)) : py::none();
            this->m_model = cpgeo.attr("CPGEO")(
                matrix(points), matrix(faces), std::min<std::size_t>(20, points.size() - 1),
                py::arg("seed_size") = seed,
                py::arg("generators") = generators.empty() ? py::none() : py::object(generators),
                py::arg("fixed_control_indices") = p_surface.m_fix_end_caps ? py::cast(fixed) : py::none());
            this->m_rebuilt = true;
        }
        this->reinitialize(p_surface, p_checkpoint.empty());
    }

    void ControlMesh::reinitialize(const CPGEOSurface &p_surface, bool p_first)
    {
        const auto seed = p_surface.m_seed_size;
        this->m_rebuilt = p_first || imbalanced(this->m_model);
        if (this->m_rebuilt)
        {
            this->m_model.attr("reconstruct")(seed, 4, py::arg("matching_alpha") = 0.1);
        }
        this->m_snapshot = this->m_model.attr("snapshot")();
        this->m_evaluated = this->m_model.attr("evaluate_reference")(this->m_snapshot.attr("reference_nodes"));
        auto mesh = this->m_model.attr("sample_reference_mesh")(seed, 2).cast<py::tuple>();
        this->m_reference = mesh[0].cast<Array<double>>();
        this->m_faces = mesh[1].cast<Array<int>>();
        m_uv = m_model.attr("reference_to_uv")(m_reference).cast<Array<double>>();
        this->m_nodes = this->m_model.attr("evaluate_reference")(this->m_reference).cast<Array<double>>();
    }

    void ControlMesh::match_coordinates(const Array<double> &p_points)
    {
        auto np = py::module_::import("numpy");
        auto dot = [&](const py::object &a, const py::object &b) { return np.attr("einsum")("ij,ij->i", a, b); };
        constexpr long batch = 4096;
        for (long start = 0; start < p_points.shape(0); start += batch)
        {
            py::slice rows(start, std::min(start + batch, p_points.shape(0)), 1);
            py::object uv = m_uv[rows], points = p_points[rows];
            for (int iteration = 0; iteration < 5; ++iteration)
            {
                auto values = m_model.attr("evaluate_uv")(uv, 2).cast<py::tuple>();
                auto diff = py::object(values[0]) - points;
                auto first = values[1].attr("transpose")(2, 0, 1);
                py::object u = first[py::int_(0)], v = first[py::int_(1)];
                auto gu = dot(diff, u), gv = dot(diff, v);
                auto norm = np.attr("sqrt")(gu * gu + gv * gv);
                if (np.attr("all")(np.attr("less")(norm, 0.01)).cast<bool>())
                {
                    break;
                }

                auto second = values[2].attr("transpose")(2, 3, 0, 1);
                auto a = dot(u, u) + dot(diff, second[py::make_tuple(0, 0)]);
                auto b = dot(u, v) + dot(diff, second[py::make_tuple(0, 1)]);
                auto c = dot(v, v) + dot(diff, second[py::make_tuple(1, 1)]);
                auto determinant = a * c - b * b;
                auto divisor =
                    np.attr("where")(np.attr("less")(np.attr("abs")(determinant), 1e-12), 1e-12, determinant);
                auto step =
                    np.attr("stack")(py::make_tuple((b * gv - c * gu) / divisor, (b * gu - a * gv) / divisor), 1);
                auto error = dot(diff, diff);
                auto updated = uv.attr("copy")();
                auto pending = np.attr("ones_like")(error, py::arg("dtype") = "bool");
                for (int k = 0; k <= 7; ++k)
                {
                    auto trial = uv + step * py::float_(std::ldexp(1., -k));
                    auto residual = m_model.attr("evaluate_uv")(trial) - points;
                    auto accept = np.attr("logical_and")(pending, np.attr("less")(dot(residual, residual), error));
                    updated[accept] = trial[accept];
                    pending.attr("__setitem__")(accept, false);
                    if (!pending.attr("any")().cast<bool>())
                    {
                        break;
                    }
                }
                uv = updated;
            }
            m_uv[rows] = uv;
        }
    }

    void ControlMesh::save(const fs::path &p_path) const
    {
        auto temporary = p_path.string() + ".tmp.npz";
        this->m_model.attr("save")(temporary);
        if (!this->m_disks.is_none())
        {
            auto zip = py::module_::import("zipfile").attr("ZipFile")(temporary, "a");
            auto buffer = py::module_::import("io").attr("BytesIO")();
            py::module_::import("numpy").attr("save")(buffer, this->m_disks);
            zip.attr("writestr")("cap_disks.npy", buffer.attr("getvalue")());
            zip.attr("close")();
        }
        fs::rename(temporary, p_path);
    }

}
