#include "model/definition.h"
#include "application/run_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSpinBox>

namespace morphopt::gui
{
    RunDialog::RunDialog(bool chinese, const QString &directory, int last, QWidget *parent) : QDialog(parent)
    {
        auto t = [chinese](const char *en, const char *zh) { return QString::fromUtf8(chinese ? zh : en); };
        setWindowTitle(t("Continue optimization", "继续优化"));
        setMinimumWidth(380);
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(new QLabel(
            t("Completed %1 iterations. Choose where to resume:", "当前结果已完成至第 %1 步。请选择续跑起始位置：")
                .arg(last)));
        auto *latest = new QRadioButton(t("Resume from the last step", "从结果最后一步续跑"));
        latest->setChecked(true);
        layout->addWidget(latest);
        auto *stepRow = new QHBoxLayout;
        auto *chosen = new QRadioButton(t("Resume from a chosen step:", "从指定步骤续跑："));
        m_step = new QSpinBox;
        m_step->setRange(1, std::max(1, last));
        m_step->setValue(last);
        m_step->setEnabled(false);
        chosen->setEnabled(last > 0);
        connect(chosen, &QRadioButton::toggled, m_step, &QSpinBox::setEnabled);
        stepRow->addWidget(chosen);
        stepRow->addWidget(m_step);
        layout->addLayout(stepRow);
        auto *form = new QFormLayout;
        m_device = new QComboBox;
        m_device->setEditable(true);
        m_device->addItems(definition::devices());
        m_workers = new QLineEdit;
        m_workers->setPlaceholderText("cuda:0,cuda:1");
        QFile log(directory + "/log/morphopt.log");
        if (log.open(QIODevice::ReadOnly))
        {
            static const QRegularExpression pattern(R"(Start step: \d+, device: ([^,]+), solver devices: (\[.*\]))");
            while (!log.atEnd())
            {
                const auto line = log.readLine();
                if (!line.contains("Start step:"))
                {
                    continue;
                }
                const auto match = pattern.match(QString::fromUtf8(line));
                if (!match.hasMatch())
                {
                    continue;
                }
                m_device->setCurrentText(match.captured(1));
                QStringList workers;
                for (auto name : QJsonDocument::fromJson(match.captured(2).toUtf8()).array())
                {
                    workers << name.toString();
                }
                m_workers->setText(workers.join(","));
            }
        }
        m_count = new QSpinBox;
        m_count->setRange(0, 2147483647);
        m_count->setSpecialValueText(t("Unlimited", "持续运行"));
        form->addRow(t("Device", "设备"), m_device);
        form->addRow(t("Solver devices (comma-separated)", "求解设备（逗号分隔）"), m_workers);
        form->addRow(t("Additional iterations", "追加步数"), m_count);
        layout->addLayout(form);
        m_fork = new QCheckBox(t("Keep the original and resume in a new folder", "在新目录续算，保留原结果"));
        layout->addWidget(m_fork);
        auto *note = new QLabel(t("Resuming from an earlier step in the same folder overwrites all later results.",
                                  "在原目录从较早的步骤续算时，将覆盖该步之后的所有结果。"));
        note->setWordWrap(true);
        layout->addWidget(note);
        auto *buttons = new QHBoxLayout;
        auto *ok = new QPushButton(t("Continue", "继续"));
        ok->setObjectName("continue");
        auto *cancel = new QPushButton(t("Cancel", "取消"));
        buttons->addStretch();
        buttons->addWidget(cancel);
        buttons->addWidget(ok);
        layout->addLayout(buttons);
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        connect(ok, &QPushButton::clicked, this,
                [this, t, last]
                {
                    const QRegularExpression device(R"(^(cpu|cuda(?::\d+)?)$)");
                    auto devices = m_workers->text().split(',', Qt::SkipEmptyParts);
                    devices.append(m_device->currentText());
                    for (const auto &name : devices)
                    {
                        if (!device.match(name.trimmed()).hasMatch())
                        {
                            QMessageBox::warning(this, windowTitle(),
                                                 t("Use cpu, cuda or cuda:N.", "请填写 cpu、cuda 或 cuda:N。"));
                            return;
                        }
                    }
                    if (m_step->isEnabled() && m_step->value() < last && !m_fork->isChecked() &&
                        QMessageBox::warning(this, windowTitle(),
                                             t("Replace the saved results after iteration %1?",
                                               "第 %1 步之后的已有结果将被删除并重新计算，确定继续？")
                                                 .arg(m_step->value()),
                                             QMessageBox::Yes | QMessageBox::Cancel,
                                             QMessageBox::Cancel) != QMessageBox::Yes)
                    {
                        return;
                    }
                    accept();
                });
    }

    QStringList RunDialog::arguments() const
    {
        QStringList args{"--device", m_device->currentText().trimmed()};
        auto workers = m_workers->text().split(',', Qt::SkipEmptyParts);
        for (auto &device : workers)
        {
            device = device.trimmed();
        }
        if (!workers.isEmpty())
        {
            args << "--solver-devices" << workers.join(",");
        }
        if (m_count->value())
        {
            args << "--iterations" << QString::number(m_count->value());
        }
        if (m_step->isEnabled())
        {
            args << "--start-step" << QString::number(m_step->value() + 1);
        }
        if (m_fork->isChecked())
        {
            args << "--keep-original";
        }
        return args;
    }
}
