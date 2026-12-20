#pragma once

#include <QFont>
#include <QImage>
#include <QJsonObject>
#include <QWidget>
#include <memory>
#include <utility>

namespace morphopt::ui
{
    struct RenderSettings;

    /// Per-export overrides. The legend font is sized in output pixels.
    struct FrameStyle
    {
        QFont legendFont;
        bool legend;
        bool axes;
        bool transparent;
    };

    struct AnalysisModel
    {
        QString vtpPath;
        double opacity = 1.;
        bool lighting = true;
        bool contour = true;
        bool edges = false;
    };

    /// Interactive geometry, optimization history and finite-element viewer.
    class Viewport final : public QWidget
    {
        Q_OBJECT
    public:
        explicit Viewport(QWidget *parent = nullptr);
        ~Viewport() override;
        /// Preview, apply and persist the visualization preferences shared by desktop viewports.
        static void editSettings(QWidget *parent, bool chinese);
        static void refreshSettings();
        void setLanguage(bool chinese);
        void showDefinition(const QJsonObject &document, const QString &baseDirectory);
        /// Show a local INP, STL or STEP input and return its vertex and face counts.
        std::pair<qsizetype, qsizetype> showAsset(const QJsonObject &node, const QString &baseDirectory);
        /// Switch to the owning part and display a named surface or a set of mesh nodes.
        void showPartSet(const QString &partName, const QString &kind, const QString &name);
        void selectObject(const QString &name);
        /// Embed the layer editor in the results sidebar.
        QWidget *layerControls() const;
        void setResultComponent(const QString &name);
        void showAnalysis(const QList<AnalysisModel> &models, const QString &field, bool deformed);
        void showResult(const QString &runDirectory, int iteration);
        void showMesh(const QString &filePath, const QString &scalarName = {}, double scale = 1.);
        void clear();
        int layerCount() const;
        QString message() const;
        QImage screenshot() const;
        /// Whether a visible layer uses the scalar color map, regardless of legend visibility.
        bool hasContours() const;
        /// Read defaults from the current viewport without changing its layer settings.
        FrameStyle frameStyle() const;
        /// Render a preview or animation frame and restore the interactive viewport.
        QImage screenshot(const QSize &size, const FrameStyle &style) const;
        bool exportMesh(const QString &filePath) const;

    signals:
        void facePicked(const QString &name);
        void partFaceCountChanged(const QString &partName, int faceCount);

    protected:
        bool eventFilter(QObject *watched, QEvent *event) override;
        void closeEvent(QCloseEvent *event) override;

    private:
        void previewSettings();
        void configure(const RenderSettings &settings);
        struct State;
        std::unique_ptr<State> m_state;
    };
}
