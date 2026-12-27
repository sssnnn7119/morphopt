#pragma once

#include <QDialog>
#include <functional>
#include <memory>

class QComboBox;
class QCheckBox;
class QFontComboBox;
class QDoubleSpinBox;
class QSpinBox;
class QTabWidget;
class QPushButton;
class QLabel;
class QProgressBar;

namespace morphopt::gui
{
    class Viewport;
    class HistoryExport final : public QDialog
    {
    public:
        HistoryExport(QWidget *parent, Viewport *view, const QString &directory, int step, int last, bool chinese,
                      const QStringList &componentPath, bool singleFrame);
        ~HistoryExport() override;
        int first() const;
        int last() const;
        int fps() const;
        bool transparent() const;
        QSize dimensions() const;
        /// Capture the current frame with the export-specific options scaled to the requested size.
        QImage capture(QSize size) const;
        void preview();
        std::function<QString(int)> showFrame;
        std::function<bool(const QString &)> saveAnimation;

    private:
        class Camera;
        std::unique_ptr<Camera> m_camera;
        Viewport *m_scene;
        QString m_directory;
        bool m_chinese;
        QTabWidget *m_tabs;
        QPushButton *m_export;
        QProgressBar *m_progress;
        QString m_destination;
        void run(const QStringList &arguments);
        QSpinBox *m_first, *m_last, *m_fps, *m_width, *m_height;
        QComboBox *m_resolution, *m_format;
        QCheckBox *m_transparent, *m_legend, *m_axes;
        QFontComboBox *m_font;
        QSpinBox *m_fontSize;
        QLabel *m_preview, *m_error;
        std::function<bool()> m_components, m_inp;
        void components(int step, int last, const QStringList &initial);
        void inp(int step, int last);
        void resizeEvent(QResizeEvent *) override;
        bool eventFilter(QObject *object, QEvent *event) override;
        QPoint m_drag;
    };
}
