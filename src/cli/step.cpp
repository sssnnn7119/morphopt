#include "step.h"

#include "shapeopt/surfaces/cpgeo_surface.h"
#include "utils/npz.h"
#include "utils/platform.h"
#include "utils/validation.h"

#include <cmath>
#include <cstdlib>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace morphopt
{
    namespace
    {
        // Use the same Gmsh 4.15 runtime as TorchFEA CAD. This command runs in a separate process.
        auto library()
        {
#ifdef _WIN32
            constexpr auto name = "gmsh-4.15.dll";
#elif defined(__APPLE__)
            constexpr auto name = "libgmsh.4.15.dylib";
#else
            constexpr auto name = "libgmsh.so.4.15";
#endif
            std::vector<fs::path> candidates;
#ifdef _WIN32
            const auto *file = _wgetenv(L"TORCHFEA_GMSH_LIBRARY");
#else
            const auto *file = std::getenv("TORCHFEA_GMSH_LIBRARY");
#endif
            if (file && *file)
            {
                candidates.emplace_back(file);
            }
            else
            {
                for (const auto key : {"GMSH_ROOT", "CONDA_PREFIX"})
                {
                    if (const auto *prefix = std::getenv(key); prefix && *prefix)
                    {
                        for (const auto folder : {"lib", "bin", "Library/bin", ""})
                        {
                            candidates.emplace_back(fs::path(prefix) / folder / name);
                        }
                    }
                }
                candidates.emplace_back(name);
            }
            for (const auto &file : candidates)
            {
#ifdef _WIN32
                const auto module = LoadLibraryW(file.c_str());
#else
                const auto module = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
                if (module)
                {
                    return module;
                }
            }
            throw std::runtime_error("Set TORCHFEA_GMSH_LIBRARY to the Gmsh 4.15 runtime for STEP export");
        }

        auto resolve(const char *p_name)
        {
            static const auto module = library();
#ifdef _WIN32
            const auto address = GetProcAddress(module, p_name);
#else
            const auto address = dlsym(module, p_name);
#endif
            if (!address)
            {
                throw std::runtime_error(std::string("Gmsh 4.15 is missing ") + p_name);
            }
            return address;
        }

        template <class T> T *symbol(const char *p_name)
        {
            return reinterpret_cast<T *>(resolve(p_name));
        }

        void check(int p_status, const char *p_name)
        {
            if (p_status)
            {
                char *error = nullptr;
                int ignored = 0;
                symbol<void(char **, int *)>("gmshLoggerGetLastError")(&error, &ignored);
                const auto message = std::string(p_name) + " failed. " + (error ? error : "");
                symbol<void(void *)>("gmshFree")(error);
                throw std::runtime_error(message);
            }
        }

        // The Gmsh C ABI appends an error code to each operation.
        template <class T = void, class... Args> T call(const char *p_name, Args... p_args)
        {
            const auto invoke = symbol<T(Args..., int *)>(p_name);
            int status = 0;
            if constexpr (std::is_void_v<T>)
            {
                invoke(p_args..., &status);
                check(status, p_name);
            }
            else
            {
                const auto result = invoke(p_args..., &status);
                check(status, p_name);
                return result;
            }
        }

        struct Session
        {
            void (*m_finalize)(int *) = symbol<void(int *)>("gmshFinalize");

            Session() { call("gmshInitialize", 0, static_cast<char **>(nullptr), 0, 0); }

            ~Session()
            {
                int status = 0;
                m_finalize(&status);
            }
        };

        /// Distinct knot values and their multiplicities on a single parametric axis.
        struct Knots
        {
            std::vector<double> m_values;
            std::vector<int> m_counts;

            explicit Knots(std::span<const double> p_knots, bool p_clamp_cubic = false)
            {
                for (const auto value : p_knots)
                {
                    detail::require(std::isfinite(value) && (m_values.empty() || value >= m_values.back()),
                                    "Invalid spline knot sequence");
                    if (m_values.empty() || value != m_values.back())
                    {
                        m_values.push_back(value);
                        m_counts.push_back(1);
                    }
                    else
                    {
                        ++m_counts.back();
                    }
                }
                detail::require(m_values.size() >= 2, "Incomplete spline knot sequence");
                if (p_clamp_cubic)
                {
                    m_counts.front() = m_counts.back() = 4;
                }
            }
        };

        // Gmsh expects u-fast indexing. The two checkpoint formats store v-fast grids.
        std::vector<int> patch(const double *p_poles, int p_rows, int p_columns, int p_degree, const Knots &p_u,
                               const Knots &p_v, bool p_periodic)
        {
            const auto point = symbol<int(double, double, double, double, int, int *)>("gmshModelOccAddPoint");
            std::vector<int> tags;
            std::vector<int> temporary;
            tags.reserve(size_t(p_rows) * (p_columns + int(p_periodic)));
            temporary.reserve(2 * size_t(p_rows) * p_columns);
            for (int j = 0; j < p_columns; ++j)
            {
                for (int i = 0; i < p_rows; ++i)
                {
                    const auto xyz = p_poles + 3 * (size_t(i) * p_columns + j);
                    detail::require(std::isfinite(xyz[0]) && std::isfinite(xyz[1]) && std::isfinite(xyz[2]),
                                    "Invalid spline pole coordinates");
                    int status = 0;
                    const auto tag = point(xyz[0], xyz[1], xyz[2], 0., -1, &status);
                    check(status, "gmshModelOccAddPoint");
                    tags.push_back(tag);
                    temporary.insert(temporary.end(), {0, tag});
                }
            }
            if (p_periodic)
            {
                // Repeating the original tags closes the v-axis without adding a new pole.
                for (int i = 0; i < p_rows; ++i)
                {
                    tags.push_back(tags[i]);
                }
            }

            const int *points = tags.data();
            const double *weights = nullptr;
            const int *wires = nullptr;
            const auto face =
                call<int>("gmshModelOccAddBSplineSurface", points, tags.size(), p_rows, -1, p_degree, p_degree, weights,
                          size_t{0}, p_u.m_values.data(), p_u.m_values.size(), p_v.m_values.data(), p_v.m_values.size(),
                          p_u.m_counts.data(), p_u.m_counts.size(), p_v.m_counts.data(), p_v.m_counts.size(), wires,
                          size_t{0}, 0);
            std::vector<int> faces{face};
            if (p_periodic)
            {
                for (const int end : {0, p_rows - 1})
                {
                    std::vector<int> ring;
                    for (int j = 0; j <= p_columns; ++j)
                    {
                        ring.push_back(tags[size_t(j) * p_rows + end]);
                    }
                    const int *ids = ring.data();
                    const int edge =
                        call<int>("gmshModelOccAddBSpline", ids, ring.size(), -1, p_degree, weights, size_t{0},
                                  p_v.m_values.data(), p_v.m_values.size(), p_v.m_counts.data(), p_v.m_counts.size());
                    const int loop = call<int>("gmshModelOccAddCurveLoop", &edge, size_t{1}, -1);
                    faces.push_back(call<int>("gmshModelOccAddPlaneSurface", &loop, size_t{1}, -1));
                }
            }
            // Drop construction points per patch so large fits never accumulate loose vertices.
            call("gmshModelOccRemove", static_cast<const int *>(temporary.data()), temporary.size(), 0);
            return faces;
        }

        std::vector<int> cylinder(const Arrays &p_data)
        {
            const auto &size = p_data.at("size");
            detail::require(size.numel() == 2, "Invalid B-spline dimensions");
            const auto rows = size[0].item<int>();
            const auto columns = size[1].item<int>();
            const auto degree = p_data.at("degree").item<int>();
            const auto &points = p_data.at("control_points");
            const auto &u = p_data.at("knots_0");
            const auto &v = p_data.at("knots_1");
            detail::require(degree > 0 && rows > degree && columns > degree &&
                                points.sizes() == at::IntArrayRef{int64_t(rows) * columns, 3} &&
                                u.numel() == int64_t(rows) + degree + 1 &&
                                v.numel() == int64_t(columns) + 2LL * degree + 1,
                            "Inconsistent B-spline checkpoint");
            // OCC extends the periodic knot vector itself outside the base interval.
            return patch(points.data_ptr<double>(), rows, columns, degree,
                         Knots({u.data_ptr<double>(), size_t(u.numel())}),
                         Knots({v.data_ptr<double>() + degree, size_t(columns) + 1}), true);
        }

        std::vector<int> fitting(const Arrays &p_data)
        {
            const auto surface = CPGEOSurface::load_checkpoint(p_data);
            const auto fit = surface.fit_spline_patches();
            std::vector<int> faces;
            for (const auto &grid : std::span(fit->m_patches, fit->m_patch_count))
            {
                const auto u = grid.m_u_break_count;
                const auto v = grid.m_v_break_count;
                faces.push_back(patch(grid.m_poles, int(u + 2), int(v + 2), 3, Knots({grid.m_u_breaks, u}, true),
                                      Knots({grid.m_v_breaks, v}, true), false)
                                    .front());
            }
            return faces;
        }
    }

    void export_step(const fs::path &p_input, const fs::path &p_output)
    {
        detail::require(!fs::exists(p_output) || !fs::equivalent(p_input, p_output),
                        "A STEP file cannot overwrite the source archive");
        const auto data = load_npz(p_input);
        detail::require(data.contains("control_points"), "Expected an archived CPGEO or BSP surface");
        const Session session;
        call("gmshOptionSetNumber", "General.Terminal", 0.);
        call("gmshModelAdd", "MorphOpt");
        const auto faces = data.contains("knots_0") ? cylinder(data) : fitting(data);
        const int shell = call<int>("gmshModelOccAddSurfaceLoop", faces.data(), faces.size(), -1, 1);
        const int solid = call<int>("gmshModelOccAddVolume", &shell, size_t{1}, -1);
        double volume = 0.;
        call("gmshModelOccGetMass", 3, solid, &volume);
        detail::require(std::isfinite(volume) && volume > 0., "The fitted shell does not enclose a positive volume");

        // Sewing creates replacement faces. Remove the original collection before writing the solid.
        std::vector<int> originals;
        for (const auto face : faces)
        {
            originals.insert(originals.end(), {2, face});
        }
        call("gmshModelOccRemove", static_cast<const int *>(originals.data()), originals.size(), 1);
        call("gmshModelOccSynchronize");

        // A positive mass alone does not guarantee closure. All sewn face boundaries must cancel.
        const auto boundary = [](std::span<const int> entities)
        {
            int *tags = nullptr;
            size_t count = 0;
            call("gmshModelGetBoundary", entities.data(), entities.size(), &tags, &count, 1, 0, 0);
            std::vector<int> result;
            if (count)
            {
                result.assign(tags, tags + count);
            }
            symbol<void(void *)>("gmshFree")(tags);
            return result;
        };
        const int entity[] = {3, solid};
        const auto sewn = boundary(entity);
        detail::require(!sewn.empty() && boundary(sewn).empty(), "The fitted STEP shell has open edges");

        auto temp = p_output;
        temp += "." + std::to_string(std::random_device{}()) + ".step";
        try
        {
            call("gmshWrite", detail::utf8(temp).c_str());
            detail::require(fs::file_size(temp) > 0, "Empty STEP file");
            fs::rename(temp, p_output);
        }
        catch (...)
        {
            std::error_code error;
            fs::remove(temp, error);
            throw;
        }
    }
}
