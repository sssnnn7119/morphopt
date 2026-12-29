#pragma once
#include <QDialog>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;

namespace morphopt::gui
{
    /// Select the saved iteration and devices for a continuation.
    class RunDialog : public QDialog
    {
    public:
        RunDialog(bool chinese, const QString &directory, int last, QWidget *parent);
        QStringList arguments() const;

    private:
        QComboBox *m_device;
        QLineEdit *m_workers;
        QSpinBox *m_count;
        QSpinBox *m_step = nullptr;
        QCheckBox *m_fork = nullptr;
    };
}
