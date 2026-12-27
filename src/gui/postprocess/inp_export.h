#pragma once

#include <QString>

namespace morphopt::gui
{
    /// Write part meshes or a single archived case as an Abaqus input deck.
    /// @param model Input femodel_N.tfea in the result directory.
    /// @param destination Output .inp file, committed only after a successful conversion.
    /// @param selection Case name or --parts for part definitions without the assembly.
    /// @param linear Disable geometric nonlinearity for a static job.
    void exportInp(const QString &model, const QString &destination, const QString &selection, bool linear);
}
