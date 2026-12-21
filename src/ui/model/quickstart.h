#pragma once

#include <QJsonObject>
#include <QList>

namespace morphopt::ui::definition
{
    struct Cavity
    {
        int layer, channel;
        double x, y, z, radius, length;
        bool sphere;
    };

    /// Axial layers in series. Cavities on the same channel receive one pressure input.
    QList<Cavity> layout(const QJsonObject &options, bool chinese);

    /// Convert wizard options into ordinary editable .morph sections.
    QJsonObject quickDocument(const QJsonObject &options, bool chinese);
}
