#pragma once

#include <QJsonObject>
#include <QJsonArray>

#include <array>
#include <cstdint>
#include <vector>

namespace morphopt::gui::definition
{
    /// Local geometry or field metadata shared by the editor, asset browser and model checks.
    struct InitialDesign
    {
        std::vector<std::array<double, 3>> vertices;
        std::vector<std::array<int32_t, 3>> triangles;
        QJsonArray bounds;
        QString fieldSize;
        bool hasCaps = false;
        QString error;
    };

    /// Inspect an initial file relative to the task directory. The cache owns the returned data.
    const InitialDesign &initialDesign(const QJsonObject &params, const QString &base);
}
