#pragma once

#include <QAbstractTableModel>
#include <QStringList>
#include <QVariant>

class QIODevice;

namespace morphopt::gui
{
    /// Display the kernel's committed CSV rows, including nested metrics and optimizer state.
    class History final : public QAbstractTableModel
    {
    public:
        using QAbstractTableModel::QAbstractTableModel;

        /// Replace all rows atomically. Invalid or incomplete records leave the model untouched.
        [[nodiscard]] bool load(const QByteArray &p_csv);
        [[nodiscard]] bool writeCsv(QIODevice &p_output) const;
        void setLanguage(bool p_chinese);
        int rowCount(const QModelIndex &p_parent = {}) const override;
        int columnCount(const QModelIndex &p_parent = {}) const override;
        QVariant data(const QModelIndex &p_index, int p_role = Qt::DisplayRole) const override;
        QVariant headerData(int p_section, Qt::Orientation p_orientation, int p_role = Qt::DisplayRole) const override;

        /// Non-numeric and missing values produce gaps in a curve.
        [[nodiscard]] double value(int p_row, int p_column) const;
        [[nodiscard]] int step(int p_row) const;
        [[nodiscard]] int rowForStep(int p_step) const;
        [[nodiscard]] QString key(int p_column) const;
        [[nodiscard]] int column(const QString &p_key) const;
        [[nodiscard]] bool numeric(int p_column) const;

    private:
        QList<QStringList> m_fields;
        QList<QList<QVariant>> m_rows;
        bool m_chinese = true;
    };
}
