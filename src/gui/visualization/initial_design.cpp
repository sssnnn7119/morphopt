#include "initial_design.h"

#include "utils/bsp_archive.h"
#include "utils/bsp_solid.h"
#include "utils/cpgeo_caps.h"
#include "utils/simp_field.h"

#include <cpgeo.hpp>

#include <QCache>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>

#include <cstring>

namespace morphopt::gui::definition
{
    const InitialDesign &initialDesign(const QJsonObject &params, const QString &base)
    {
        const auto type = params["type"].toString();
        const QFileInfo file(QDir(base), params["file"].toString());
        const auto spacing = params["seed_size"].toDouble(1.4);
        const auto key = type + QString::number(spacing, 'g', 17) + ":" + QString::number(file.size()) + ":" +
                         QString::number(file.lastModified().toMSecsSinceEpoch()) + ":" + file.absoluteFilePath();
        static thread_local QCache<QString, InitialDesign> cache;
        if (const auto *entry = cache.object(key))
        {
            return *entry;
        }
        auto *data = new InitialDesign;
        cache.insert(key, data);
        try
        {
            const auto path = file.filesystemAbsoluteFilePath();
            detail::require(file.isFile(), "Select an initial design file");
            if (type == "SIMP_BSPFieldMaterials")
            {
                const auto field = detail::read_simp_field(path);
                for (double bound : field.m_bounds)
                {
                    data->bounds.append(bound);
                }
                const auto [x, y, z] = field.m_size;
                data->fieldSize = QString("%1 × %2 × %3").arg(x).arg(y).arg(z);
            }
            else if (type == "bsp_file")
            {
                const auto net = detail::read_bsp_archive(path);
                detail::require(spacing > 0., "Expected positive seed_size");
                detail::mesh_bsp_solid(net.m_controls, net.m_rows, net.m_columns, net.m_degree, spacing, data->vertices,
                                       data->triangles);
                data->hasCaps = true;
            }
            else
            {
                // Use the same reference nodes and connectivity as the optimization history.
                const auto model = cpgeo::api::CPGEO::load(path);
                const auto state = model.snapshot();
                const auto &mesh = state->m_control_mesh;
                const auto result = model.evaluate_reference({state->m_reference_nodes, 3 * mesh.m_vertex_count});
                data->vertices.resize(mesh.m_vertex_count);
                data->triangles.resize(mesh.m_triangle_count);
                std::memcpy(data->vertices.data(), result.m_positions.data(),
                            result.m_positions.size() * sizeof(double));
                std::memcpy(data->triangles.data(), mesh.m_triangles, 3 * mesh.m_triangle_count * sizeof(int32_t));
                data->hasCaps = !detail::cpgeo_caps(*state).empty();
            }
        }
        catch (const std::exception &error)
        {
            data->error = QString::fromUtf8(error.what());
        }
        return *data;
    }
}
