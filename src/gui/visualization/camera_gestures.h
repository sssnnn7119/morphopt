#pragma once

#include <QElapsedTimer>
#include <QLineF>
#include <QObject>
#include <QSize>
#include <QTimer>

class vtkCamera;

namespace morphopt::gui
{
    /// Direct manipulation of a VTK camera on a Qt canvas or an export preview.
    class CameraGestures final : public QObject
    {
        Q_OBJECT
    public:
        /// Install touch handling on the target without changing mouse input.
        /// @param[in] target Widget receiving touch points in logical pixels.
        /// @param[in] camera Camera shared with the widget's mouse controls.
        CameraGestures(QWidget *target, vtkCamera *camera);

        /// Turn the camera in place in first-person mode.
        /// @param[in] camera Camera whose eye position must stay fixed.
        /// @param[in] delta Pointer displacement in logical pixels.
        static void lookAround(vtkCamera *camera, QPointF delta);

        /// Keep the focal-plane point under the gesture center as it moves, scales and turns.
        /// @param[in] camera Parallel or perspective camera.
        /// @param[in] size Viewport dimensions in logical pixels.
        /// @param[in] from Previous gesture center.
        /// @param[in] to Current gesture center.
        /// @param[in] factor Ratio of current to previous finger separation.
        /// @param[in] roll View rotation in degrees.
        static void transform(vtkCamera *camera, QSize size, QPointF from, QPointF to, double factor = 1.,
                              double roll = 0.);
        void setFlight(bool enabled) { m_flight = enabled; }

    signals:
        void changed();
        void tapped(QPointF position);
        void doubleTapped();
        void held(QPointF position);

    private:
        bool eventFilter(QObject *object, QEvent *event) override;

        vtkCamera *m_camera;
        bool m_flight = false;
        bool m_active = false;
        int m_first = -1;
        int m_second = -1;
        QLineF m_previous;
        double m_twist = 0.;
        QTimer m_hold;
        QElapsedTimer m_lastTap;
        QPointF m_tapPosition;
    };
}
