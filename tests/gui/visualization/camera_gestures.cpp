#include "visualization/camera_gestures.h"

#include <QApplication>
#include <QPointingDevice>
#include <QStyleHints>
#include <QTouchEvent>
#include <QWidget>

#include <vtkCamera.h>
#include <vtkMatrix4x4.h>
#include <vtkNew.h>
#include <cmath>
#include <stdexcept>

/// Exercise touch navigation in the offscreen CI jobs without creating a render window.
int main(int argc, char **argv)
{
    using namespace morphopt::gui;
    QApplication app(argc, argv);
    QWidget canvas;
    canvas.resize(400, 300);
    vtkNew<vtkCamera> camera;
    CameraGestures gestures(&canvas, camera);
    QPointingDevice screen("Screen", 102, QInputDevice::DeviceType::TouchScreen, QPointingDevice::PointerType::Finger,
                           QInputDevice::Capability::Position, 5, 0);
    const auto finger = [&](int id, QEventPoint::State state, QPointF p)
    { return QEventPoint(id, state, p, canvas.mapToGlobal(p)); };
    const auto send = [&](QEvent::Type type, const QList<QEventPoint> &points)
    {
        QTouchEvent event(type, &screen, Qt::NoModifier, points);
        QApplication::sendEvent(&canvas, &event);
        if (!event.isAccepted())
        {
            throw std::runtime_error("Gesture leaked to the mouse handler");
        }
    };

    // Two contacts can be reported in either order. The initial focal point should follow their midpoint.
    for (bool parallel : {true, false})
    {
        camera->SetPosition(0., 0., 10.);
        camera->SetFocalPoint(0., 0., 0.);
        camera->SetViewUp(0., 1., 0.);
        camera->SetParallelProjection(parallel);
        camera->SetParallelScale(1.);
        send(QEvent::TouchBegin,
             {finger(1, QEventPoint::Pressed, {160, 150}), finger(2, QEventPoint::Pressed, {240, 150})});
        send(QEvent::TouchUpdate,
             {finger(2, QEventPoint::Updated, {320, 100}), finger(1, QEventPoint::Updated, {160, 100})});
        const auto checkAnchor = [&]
        {
            double origin[] = {0., 0., 0., 1.}, clip[4];
            camera->GetCompositeProjectionTransformMatrix(4. / 3., 0., 1.)->MultiplyPoint(origin, clip);
            const QPointF pixel(200. * (1. + clip[0] / clip[3]), 150. * (1. - clip[1] / clip[3]));
            if (QLineF(pixel, {240, 100}).length() > 1.e-6)
            {
                throw std::runtime_error("The model slipped under the moving pinch");
            }
        };
        checkAnchor();
        if (std::abs(camera->GetRoll()) > 1.e-6 ||
            std::abs(parallel ? camera->GetParallelScale() - .5 : camera->GetDistance() - 5.) > 1.e-6)
        {
            throw std::runtime_error("A parallel pinch should double the magnification without rolling");
        }
        send(QEvent::TouchUpdate,
             {finger(1, QEventPoint::Updated, {240, 20}), finger(2, QEventPoint::Updated, {240, 180})});
        checkAnchor();
        if (std::abs(camera->GetRoll()) < 80.)
        {
            throw std::runtime_error("A deliberate twist must rotate the view");
        }
        send(QEvent::TouchCancel, {});
    }

    int taps = 0, fits = 0, holds = 0;
    QObject::connect(&gestures, &CameraGestures::tapped, [&] { ++taps; });
    QObject::connect(&gestures, &CameraGestures::doubleTapped, [&] { ++fits; });
    QObject::connect(&gestures, &CameraGestures::held, [&] { ++holds; });
    for (int i = 0; i < 2; ++i)
    {
        send(QEvent::TouchBegin, {finger(1, QEventPoint::Pressed, {100, 80})});
        send(QEvent::TouchEnd, {finger(1, QEventPoint::Released, {101, 80})});
    }
    app.styleHints()->setMousePressAndHoldInterval(10);
    send(QEvent::TouchBegin, {finger(1, QEventPoint::Pressed, {100, 80})});
    QEventLoop loop;
    QObject::connect(&gestures, &CameraGestures::held, &loop, &QEventLoop::quit);
    QTimer::singleShot(1000, &loop, &QEventLoop::quit);
    loop.exec();
    send(QEvent::TouchEnd, {finger(1, QEventPoint::Released, {100, 80})});
    if (taps != 1 || fits != 1 || holds != 1)
    {
        throw std::runtime_error("Double-tap and hold must not generate additional picks");
    }
}
