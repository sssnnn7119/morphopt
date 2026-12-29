#pragma once

#include <QWidget>

namespace morphopt::gui
{
    class History;

    /// Interactive history graph sharing the table model and the viewport's iteration cursor.
    class HistoryPlot final : public QWidget
    {
        Q_OBJECT
    public:
        explicit HistoryPlot(const History &p_history, QWidget *p_parent = nullptr);
        void setSelection(int p_row, int p_column, bool p_chinese);
        [[nodiscard]] bool save(const QString &p_file) const;

    signals:
        void rowSelected(int p_row);

    protected:
        void paintEvent(QPaintEvent *) override;
        void mouseMoveEvent(QMouseEvent *p_event) override;
        void mousePressEvent(QMouseEvent *p_event) override;
        void leaveEvent(QEvent *) override;

    private:
        const History &m_history;
        int m_row = -1;
        int m_column = -1;
        int m_hover = -1;
        bool m_chinese = true;

        QRectF m_axes;
        QRectF draw(QPainter &p_painter, const QSize &p_size) const;
        [[nodiscard]] int rowAt(QPointF p_pos) const;
    };
}
