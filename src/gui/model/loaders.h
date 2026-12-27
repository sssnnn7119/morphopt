#pragma once

#include <QJsonObject>
#include <QStringList>
#include <utility>

namespace morphopt::gui::definition
{
    /// Project an imported task onto the editable model schema.
    /// @param document JSON task before the first edit, with assets resolved by the file loader.
    /// @param chinese Report recoverable import issues in Chinese instead of English.
    /// @return The editable document and one localized notice per discarded or defaulted entry.
    std::pair<QJsonObject, QStringList> importDocument(const QJsonObject &document, bool chinese);
}
