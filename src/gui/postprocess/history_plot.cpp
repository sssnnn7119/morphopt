#include "history_plot.h"
#include "history.h"
#include "theme/fonts.h"

#include <QMouseEvent>
#include <QFontDatabase>
#include <QPainter>
#include <QPainterPath>
#include <QSaveFile>
#include <QSvgGenerator>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <limits>

namespace morphopt::gui
{
    namespace
    {
        QFont chartFont(double pixels)
        {
            auto font = roleFont("chart");
            const auto system = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
            if (system.pointSizeF() > 0. && font.pointSizeF() > 0.)
            {
                pixels *= font.pointSizeF() / system.pointSizeF();
            }
            font.setPixelSize(std::max(1, qRound(pixels)));
            return font;
        }

        /// Match the original linear plot's five percent margins and decimal tick spacing.
        struct Axis
        {
            double low;
            double high;
            QList<double> ticks;
            QStringList labels;

            Axis(double minimum, double maximum, int n)
            {
                if (maximum == minimum)
                {
                    const auto delta = maximum != 0. ? std::abs(maximum) * .05 : .05;
                    maximum += delta;
                    minimum -= delta;
                }
                const auto padding = (maximum - minimum) * .05;
                low = minimum - padding;
                high = maximum + padding;
                const auto target = (high - low) / std::clamp(n, 2, 9);
                if (!std::isfinite(target) || target <= 0.)
                {
                    return;
                }
                const auto power = std::pow(10., std::floor(std::log10(target)));
                auto spacing = 10. * power;
                for (const auto factor : {1., 2., 2.5, 5., 10.})
                {
                    if (factor * power >= target)
                    {
                        spacing = factor * power;
                        break;
                    }
                }
                const auto first = std::ceil(low / spacing);
                const bool scientific = spacing < 1.e-5 || spacing > 1.e6;
                int decimals = 0;
                while (decimals < 6 && std::abs(spacing * std::pow(10., decimals) -
                                                std::round(spacing * std::pow(10., decimals))) > 1.e-8)
                {
                    ++decimals;
                }
                for (int i = 0; i <= 10; ++i)
                {
                    const auto tick = (first + i) * spacing;
                    if (tick > high + spacing * 1.e-9)
                    {
                        break;
                    }
                    ticks.append(tick);
                    labels.append(QString::number(tick, scientific ? 'g' : 'f', scientific ? 4 : decimals)
                                      .replace('-', QChar(0x2212)));
                }
            }

            [[nodiscard]] double fraction(double value) const { return (value - low) / (high - low); }
        };
    }

    HistoryPlot::HistoryPlot(const History &p_history, QWidget *p_parent) : QWidget(p_parent), m_history(p_history)
    {
        setMinimumSize(195, 100);
        setMouseTracking(true);
        setObjectName("historyPlot");
        setProperty("textRole", "chart");
    }

    void HistoryPlot::setSelection(int p_row, int p_column, bool p_chinese)
    {
        m_row = p_row;
        m_column = p_column;
        m_chinese = p_chinese;
        m_hover = -1;
        update();
    }

    void HistoryPlot::paintEvent(QPaintEvent *)
    {
        QPainter painter(this);
        painter.setFont(chartFont(13. * logicalDpiY() / 96.));
        m_axes = draw(painter, size());
    }

    QRectF HistoryPlot::draw(QPainter &p_painter, const QSize &p_size) const
    {
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        const QColor fg(dark ? "#dce4ee" : "#000000");
        const QColor bg(dark ? "#121212" : "#ffffff");
        const QColor grid(dark ? "#8793a3" : "#d8d8d8");
        const QColor line(dark ? "#38c7ce" : "#159da5");
        p_painter.setRenderHint(QPainter::Antialiasing);
        p_painter.fillRect(QRect(QPoint(), p_size), bg);
        const auto count = m_history.rowCount();
        if (!count || m_column < 0)
        {
            return {};
        }
        double low = std::numeric_limits<double>::infinity();
        double high = -low;
        for (int i = 0; i < count; ++i)
        {
            const auto value = m_history.value(i, m_column);
            low = std::min(low, value);
            high = std::max(high, value);
        }
        if (!std::isfinite(low))
        {
            return {};
        }

        const auto font = p_painter.font();
        const auto metrics = p_painter.fontMetrics();
        const double scale = font.pixelSize() / 13.;
        const auto top = 25.5 * scale;
        const auto bottom = p_size.height() - 45.5 * scale;
        const Axis yAxis(low, high, int((bottom - top) / (32 * scale)));
        int width = 0;
        for (const auto &label : yAxis.labels)
        {
            width = std::max(width, metrics.horizontalAdvance(label));
        }
        const auto left = std::max(52.5 * scale, width + 33. * scale);
        const QRectF box(QPointF(left, top), QPointF(p_size.width() - 3.5 * scale, bottom));
        if (box.isEmpty())
        {
            return {};
        }
        const Axis xAxis(m_history.step(0), m_history.step(count - 1), int(box.width() / (43 * scale)));
        const auto x = [&](double v) { return box.left() + box.width() * xAxis.fraction(v); };
        const auto y = [&](double v) { return box.bottom() - box.height() * yAxis.fraction(v); };

        const auto title = m_history.headerData(m_column, Qt::Horizontal).toString();
        const auto fullTitle = m_chinese ? title + "随迭代变化" : title + " vs Iteration";
        p_painter.setPen(fg);
        auto heading = font;
        heading.setPixelSize(qRound(15. * scale));
        p_painter.setFont(heading);
        p_painter.drawText(QRectF(box.left(), 0, box.width(), top - 2 * scale), Qt::AlignCenter, fullTitle);
        p_painter.setFont(font);
        p_painter.drawText(QRectF(box.left(), bottom + 23 * scale, box.width(), 18 * scale), Qt::AlignCenter,
                           m_chinese ? "迭代" : "Iteration");
        p_painter.save();
        p_painter.translate(11 * scale, box.center().y());
        p_painter.rotate(-90);
        p_painter.drawText(QRectF(-box.height() / 2, -10 * scale, box.height(), 20 * scale), Qt::AlignCenter,
                           metrics.elidedText(title, Qt::ElideMiddle, int(box.height())));
        p_painter.restore();

        // Match the 100 dpi history canvas. Qt clamps dash units to one device pixel for hairlines.
        const double pointSize = 100. / 72. * scale;
        const double gridWidth = .5 * pointSize;
        const double pixels = p_painter.device()->devicePixelRatioF();
        const double unit = std::min(1., gridWidth * pixels);
        const auto pixelCenter = [pixels](double value) { return (std::floor(value * pixels) + .5) / pixels; };
        QPen gridPen(grid, gridWidth, Qt::DashLine, Qt::FlatCap);
        gridPen.setDashPattern({3.7 * unit, 1.6 * unit});
        for (int i = 0; i < yAxis.ticks.size(); ++i)
        {
            const auto v = pixelCenter(y(yAxis.ticks[i]));
            p_painter.setPen(gridPen);
            p_painter.drawLine(QPointF(box.left(), v), QPointF(box.right(), v));
            p_painter.setPen(fg);
            p_painter.drawLine(QPointF(box.left() - 5 * scale, v), QPointF(box.left(), v));
            p_painter.drawText(QRectF(18 * scale, v - 10 * scale, box.left() - 27 * scale, 20 * scale),
                               Qt::AlignRight | Qt::AlignVCenter, yAxis.labels[i]);
        }
        for (int i = 0; i < xAxis.ticks.size(); ++i)
        {
            const auto v = pixelCenter(x(xAxis.ticks[i]));
            p_painter.setPen(gridPen);
            p_painter.drawLine(QPointF(v, box.top()), QPointF(v, box.bottom()));
            p_painter.setPen(fg);
            p_painter.drawLine(QPointF(v, bottom), QPointF(v, bottom + 5 * scale));
            p_painter.drawText(QRectF(v - 45 * scale, bottom + 4 * scale, 90 * scale, 18 * scale), Qt::AlignCenter,
                               xAxis.labels[i]);
        }
        p_painter.setPen(QPen(grid, scale));
        p_painter.drawRect(box);
        QPainterPath path;
        p_painter.setBrush(line);
        p_painter.setPen(Qt::NoPen);
        bool connected = false;
        for (int i = 0; i < count; ++i)
        {
            const auto value = m_history.value(i, m_column);
            if (!std::isfinite(value))
            {
                connected = false;
                continue;
            }
            const QPointF point(x(m_history.step(i)), y(value));
            if (connected)
            {
                path.lineTo(point);
            }
            else
            {
                path.moveTo(point);
            }
            connected = true;
            const auto radius = i == m_hover ? (i == m_row ? 6. : 5.5) * scale : 3. * pointSize;
            p_painter.drawEllipse(point, radius, radius);
        }
        p_painter.strokePath(path, QPen(line, 1.5 * pointSize, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        return box;
    }

    bool HistoryPlot::save(const QString &p_file) const
    {
        QSaveFile file(p_file);
        if (!file.open(QIODevice::WriteOnly))
        {
            return false;
        }
        const QSize canvas(1200, 720);
        const auto render = [&](QPaintDevice *device)
        {
            QPainter painter(device);
            painter.setFont(chartFont(21));
            draw(painter, canvas);
        };
        if (p_file.endsWith(".svg", Qt::CaseInsensitive))
        {
            QSvgGenerator svg;
            svg.setSize(canvas);
            svg.setViewBox(QRect(QPoint(), canvas));
            svg.setOutputDevice(&file);
            render(&svg);
        }
        else
        {
            QImage image(canvas, QImage::Format_RGB32);
            render(&image);
            if (!image.save(&file, "PNG"))
            {
                return false;
            }
        }
        return file.commit();
    }

    int HistoryPlot::rowAt(QPointF p_pos) const
    {
        const int first = m_history.step(0);
        const int last = m_history.step(m_history.rowCount() - 1);
        const auto &box = m_axes;
        if (m_column < 0 || first == 0 || box.isEmpty() || !box.adjusted(-5, -5, 5, 5).contains(p_pos))
        {
            return -1;
        }
        const double step = first + (last - first) * (1.1 * (p_pos.x() - box.left()) / box.width() - .05);
        const int row = m_history.rowForStep(qCeil(step));
        return row > 0 && step - m_history.step(row - 1) < m_history.step(row) - step ? row - 1 : row;
    }

    void HistoryPlot::mouseMoveEvent(QMouseEvent *p_event)
    {
        const auto row = rowAt(p_event->position());
        if (m_hover != row)
        {
            m_hover = row;
            update();
        }
        if (row >= 0)
        {
            const auto value = m_history.data(m_history.index(row, m_column)).toString();
            QToolTip::showText(p_event->globalPosition().toPoint(),
                               QString("%1 %2   ·   %3")
                                   .arg(m_chinese ? "第" : "Step")
                                   .arg(m_history.step(row))
                                   .arg(value.isEmpty() ? "—" : value),
                               this);
        }
        else
        {
            QToolTip::hideText();
        }
    }

    void HistoryPlot::mousePressEvent(QMouseEvent *p_event)
    {
        const auto row = rowAt(p_event->position());
        if (p_event->button() == Qt::LeftButton && row >= 0)
        {
            emit rowSelected(row);
        }
    }

    void HistoryPlot::leaveEvent(QEvent *)
    {
        m_hover = -1;
        update();
    }
}
