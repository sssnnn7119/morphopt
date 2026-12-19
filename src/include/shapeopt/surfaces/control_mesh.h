#pragma once

#include "shapeopt/surfaces/cpgeo_surface.h"

#include <pybind11/numpy.h>
#include <pybind11/stl.h>

#include <filesystem>

namespace morphopt
{
    namespace py = pybind11;
    namespace fs = std::filesystem;
    using Point = std::array<double, 3>;
    using Face = std::array<int, 3>;

    /// Contiguous array at a native CPGEO or TorchFEA binding boundary.
    template <class T> using Array = py::array_t<T, py::array::c_style | py::array::forcecast>;

    /// Copy coordinates or connectivity into owned row-major storage.
    ///
    /// @tparam T Scalar type.
    /// @tparam N Columns per row.
    /// @param[in] p_rows Fixed length rows.
    /// @return Independent NumPy matrix.
    template <class T, std::size_t N> Array<T> matrix(const std::vector<std::array<T, N>> &p_rows)
    {
        Array<T> result({p_rows.size(), N});

        for (std::size_t i = 0; i < p_rows.size(); ++i)
        {
            std::copy_n(p_rows[i].data(), N, result.mutable_data() + i * N);
        }
        return result;
    }

    /// CPGEO state and its current finite element boundary correspondence.
    struct ControlMesh
    {
        py::object m_model;            ///< Native CPGEO handle.
        py::object m_snapshot;         ///< Frozen controls before the update.
        py::object m_evaluated;        ///< Solved surface positions at the control knots.
        py::object m_disks;            ///< Optional cap definitions.
        Array<double> m_reference;     ///< Unit sphere sampling sites.
        Array<double> m_uv;            ///< Matched surface parameters in volume node order.
        Array<double> m_nodes;         ///< Evaluated boundary positions.
        Array<int> m_faces;            ///< Triangle connectivity.
        Array<long> m_volume_ids;      ///< Sample to volume node permutation.
        std::vector<Point> m_gradient; ///< Physical objective derivative per control.
        bool m_rebuilt = false;        ///< Whether knot placement changed this iteration.

        /// Initialize or restore the surface and generate its meshing samples.
        ///
        /// @param[in] p_surface Cylinder definition.
        /// @param[in] p_checkpoint Last accepted geometry, empty for a new run.
        ControlMesh(const CPGEOSurface &p_surface, const fs::path &p_checkpoint);

        /// Recheck support areas and sample the current control mesh.
        ///
        /// @param[in] p_surface Cylinder definition.
        /// @param[in] p_first True only for a newly constructed surface.
        void reinitialize(const CPGEOSurface &p_surface, bool p_first = false);

        /// Persist the native surface and optional fixed cap disks.
        ///
        /// @param[in] p_path Checkpoint filename.
        void save(const fs::path &p_path) const;

        /// Refine the UV parameters against the STL node coordinates in batches.
        ///
        /// @param[in] p_points Coordinates ordered by boundary node index.
        void match_coordinates(const Array<double> &p_points);

        /// Restore full precision at the sorted STL boundary nodes.
        ///
        /// @param[in,out] p_nodes Volume node array owned by the part.
        void bind_samples(const py::object &p_nodes);

        /// Apply the transpose of the sampling basis to volume node sensitivities.
        ///
        /// @param[in] p_nodes Gradient of shape (volume nodes, 3).
        void pullback(const Array<double> &p_nodes);
    };
}
