#pragma once

#include <QJsonObject>

class QWidget;

namespace morphopt::ui
{
    /// Build an actuator definition, or return an empty object when canceled.
    QJsonObject quickStart(QWidget *parent, bool chinese, const QJsonObject &initial = {});
}
