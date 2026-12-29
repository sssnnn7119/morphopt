#include "camera_gestures.h"

#include <QApplication>
#include <QMetaMethod>
#include <QStyleHints>
#include <QTouchEvent>
#include <QWidget>

#include <vtkCamera.h>
#include <vtkMatrix4x4.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace morphopt::gui
{
    CameraGestures::CameraGestures(QWidget *target, vtkCamera *camera) : QObject(target), m_camera(camera)
    {
        target->setAttribute(Qt::WA_AcceptTouchEvents);
        target->installEventFilter(this);
        m_hold.setSingleShot(true);
        connect(&m_hold, &QTimer::timeout, this,
                [this]
                {
                    m_lastTap.invalidate();
                    if (!m_flight && isSignalConnected(QMetaMethod::fromSignal(&CameraGestures::held)))
                    {
                        m_active = false;
                        emit held(m_previous.p1());
                    }
                });
    }

    void CameraGestures::lookAround(vtkCamera *camera, QPointF delta)
    {
        const auto *direction = camera->GetDirectionOfProjection();
        const auto *eye = camera->GetPosition();
        constexpr double angle = std::numbers::pi / 180.;
        const auto yaw = std::atan2(direction[1], direction[0]) - delta.x() * .2 * angle;
        const auto pitch = std::clamp(std::asin(std::clamp(direction[2], -1., 1.)) - delta.y() * .2 * angle,
                                      -89. * angle, 89. * angle);
        const auto distance = camera->GetDistance();
        camera->SetFocalPoint(eye[0] + distance * std::cos(yaw) * std::cos(pitch),
                              eye[1] + distance * std::sin(yaw) * std::cos(pitch), eye[2] + distance * std::sin(pitch));
        camera->SetViewUp(0., 0., 1.);
    }

    void CameraGestures::transform(vtkCamera *camera, QSize size, QPointF from, QPointF to, double factor, double roll)
    {
        // The export preview can have a different aspect ratio from the live render window.
        const auto offset = [&](QPointF pixel)
        {
            const double span = camera->GetParallelProjection()
                                    ? camera->GetParallelScale()
                                    : camera->GetDistance() * std::tan(qDegreesToRadians(camera->GetViewAngle() * .5));
            const int extent =
                !camera->GetParallelProjection() && camera->GetUseHorizontalViewAngle() ? size.width() : size.height();
            const auto delta = (pixel - QPointF(size.width() * .5, size.height() * .5)) * (2. * span / extent);
            const auto matrix = camera->GetViewTransformMatrix();
            std::array<double, 3> result;
            for (int i = 0; i < 3; ++i)
            {
                result[i] = matrix->GetElement(0, i) * delta.x() - matrix->GetElement(1, i) * delta.y();
            }
            return result;
        };
        const auto before = offset(from);
        if (factor != 1.)
        {
            if (camera->GetParallelProjection())
            {
                camera->SetParallelScale(camera->GetParallelScale() / factor);
            }
            else
            {
                camera->Dolly(factor);
            }
        }
        if (roll != 0.)
        {
            camera->Roll(roll);
        }
        const auto after = offset(to);
        double eye[3], focus[3];
        camera->GetPosition(eye);
        camera->GetFocalPoint(focus);
        for (int i = 0; i < 3; ++i)
        {
            eye[i] += before[i] - after[i];
            focus[i] += before[i] - after[i];
        }
        camera->SetPosition(eye);
        camera->SetFocalPoint(focus);
    }

    bool CameraGestures::eventFilter(QObject *object, QEvent *event)
    {
        switch (event->type())
        {
        case QEvent::TouchCancel:
        case QEvent::Hide:
        case QEvent::WindowDeactivate:
        case QEvent::FocusOut:
            m_active = false;
            m_hold.stop();
            m_lastTap.invalidate();
            return event->type() == QEvent::TouchCancel;
        case QEvent::TouchBegin:
            m_active = true;
            break;
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
            break;
        default:
            return false;
        }

        // Own the complete sequence so neither QVTK nor synthesized mouse input repeats it.
        auto *touch = static_cast<QTouchEvent *>(event);
        touch->accept();
        if (!m_active)
        {
            return true;
        }
        auto *widget = static_cast<QWidget *>(object);
        const auto *hints = QApplication::styleHints();
        const auto position = [widget](const QEventPoint &p) { return widget->mapFromGlobal(p.globalPosition()); };
        if (event->type() == QEvent::TouchEnd)
        {
            m_active = false;
            const auto point = m_previous.p1();
            const bool tap = m_hold.isActive() && touch->points().size() == 1 &&
                             (point - position(touch->point(0))).manhattanLength() < hints->startDragDistance();
            m_hold.stop();
            if (!tap)
            {
                m_lastTap.invalidate();
            }
            else if (m_lastTap.isValid() && m_lastTap.elapsed() < hints->mouseDoubleClickInterval() &&
                     QLineF(m_tapPosition, point).length() <= hints->touchDoubleTapDistance())
            {
                m_lastTap.invalidate();
                emit doubleTapped();
            }
            else
            {
                m_lastTap.start();
                m_tapPosition = point;
                emit tapped(point);
            }
            return true;
        }

        const QEventPoint *first = nullptr, *second = nullptr;
        for (const auto &p : touch->points())
        {
            if (p.state() == QEventPoint::Released)
            {
                continue;
            }
            if (!first)
            {
                first = &p;
            }
            else if (!second)
            {
                second = &p;
            }
            else
            {
                // Ignore additional fingers for the remainder of this contact sequence.
                m_hold.stop();
                m_lastTap.invalidate();
                m_active = false;
                return true;
            }
        }
        if (!first || widget->size().isEmpty())
        {
            return true;
        }
        if (second && first->id() > second->id())
        {
            std::swap(first, second);
        }
        const QLineF points(position(*first), second ? position(*second) : position(*first));
        const int secondId = second ? second->id() : -1;
        if (event->type() == QEvent::TouchBegin || first->id() != m_first || secondId != m_second)
        {
            // Rebase on every contact change. Lifting one finger cannot turn a pinch into a tap.
            m_first = first->id();
            m_second = secondId;
            m_previous = points;
            m_twist = 0.;
            if (!second && event->type() == QEvent::TouchBegin)
            {
                m_hold.start(hints->mousePressAndHoldInterval());
            }
            else
            {
                m_hold.stop();
                m_lastTap.invalidate();
            }
            return true;
        }

        if (second)
        {
            double factor = 1., roll = 0.;
            if (std::min(m_previous.length(), points.length()) > hints->startDragDistance())
            {
                factor = points.length() / m_previous.length();
                if (!m_flight)
                {
                    // Small variations in finger angle during a pinch should not tilt the model.
                    const auto angle = std::remainder(m_previous.angleTo(points), 360.);
                    const auto next = std::clamp(m_twist + angle, -4., 4.);
                    roll = m_twist + angle - next;
                    m_twist = next;
                }
            }
            transform(m_camera, widget->size(), m_previous.center(), points.center(), factor, roll);
        }
        else
        {
            const auto delta = points.p1() - m_previous.p1();
            if (m_hold.isActive() && delta.manhattanLength() < hints->startDragDistance())
            {
                return true;
            }
            m_hold.stop();
            m_lastTap.invalidate();
            if (m_flight)
            {
                lookAround(m_camera, delta);
            }
            else
            {
                m_camera->Azimuth(-200. * delta.x() / widget->width());
                m_camera->Elevation(200. * delta.y() / widget->height());
                m_camera->OrthogonalizeViewUp();
            }
        }
        m_previous = points;
        emit changed();
        return true;
    }
}
