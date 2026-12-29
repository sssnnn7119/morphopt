#pragma once

#include <QJsonObject>

namespace morphopt::gui
{
    /// Read a part's nodes, named selections and exterior triangles without importing a solver model.
    QJsonObject inpPreview(const QJsonObject &params, bool sets);
}
