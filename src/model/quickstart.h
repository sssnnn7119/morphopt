#pragma once

#include "document.h"

namespace morphopt::model
{
    struct Cavity
    {
        int layer, channel;
        double x, y, z, radius, length;
        bool sphere;
    };

    /// Preserve each pressure input while layers and channel assignments change.
    void sync_pressures(Json &options, bool chinese);

    /// Axial layers in series. Cavities on the same channel receive one pressure input.
    std::vector<Cavity> cavity_layout(const Json &options, bool chinese);

    /// Convert wizard options into ordinary editable .morph sections.
    Json quick_document(const Json &options, bool chinese);
}
