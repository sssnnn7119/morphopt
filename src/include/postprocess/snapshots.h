#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace morphopt
{
    struct Params;
    class ObjectiveFunction;

    /// Finite-element nodes in assembly coordinates with one vector and named scalar contours.
    struct ContourMesh
    {
        std::vector<double> m_points;
        std::vector<double> m_displacements;
        std::vector<int32_t> m_triangles;
        std::map<std::string, std::vector<double>> m_fields;

        /// Publish point data and exterior triangles as compressed VTK PolyData.
        /// @param[in] p_path Destination VTP file.
        void save(const std::filesystem::path &p_path) const;
    };

    /// Save solved surfaces, control nets, displacements and density before the accepted update.
    ///
    /// @param[in] p_params Solved design with retained sampling.
    /// @param[in,out] p_objective Live model whose loads are activated for each step.
    /// @param[in] p_log Run log directory.
    /// @param[in] p_step One-based solved iteration.
    void save_snapshot(const Params &p_params, ObjectiveFunction &p_objective, const std::filesystem::path &p_log,
                       int p_step);
}
