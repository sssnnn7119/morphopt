#include "postprocess/animation.h"
#include "postprocess/history.h"
#include "postprocess/history_export.h"
#include "postprocess/history_plot.h"
#include "postprocess/live_log.h"
#include "postprocess/results_page.h"
#include "visualization/viewport.h"
#include "widgets/analysis_export.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFontComboBox>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QGroupBox>
#include <QListWidget>
#include <QLabel>
#include <QStackedWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QTextBlock>

#include <zip.h>

#include <cmath>
#include <stdexcept>

namespace
{
    void require(bool p_ok, const char *p_reason)
    {
        if (!p_ok)
        {
            throw std::runtime_error(p_reason);
        }
    }

    void write(const QString &p_path, const QByteArray &p_bytes, QIODevice::OpenMode p_mode = QIODevice::Truncate)
    {
        QFile stream(p_path);
        require(stream.open(QIODevice::WriteOnly | p_mode) && stream.write(p_bytes) == p_bytes.size(),
                "Cannot prepare test archive");
    }

    void checkDesignRewind()
    {
        using namespace morphopt::gui;
        QTemporaryDir run;
        const QDir views(run.filePath("log/views"));
        require(run.isValid() && views.mkpath("."), "Cannot create design archive");
        const auto history = run.filePath("log/history_record.csv");
        const auto second = views.filePath("iteration_000002.vtm");
        const QByteArray first = "iteration,objective\n1,5\n";
        const QByteArray surface = R"(<VTKFile><vtkMultiBlockDataSet><Block name="Part"><Block name="body">
            <Block name="BoundaryPart"><DataSet name="surface_0" file="face.stl"/></Block>
            </Block></Block></vtkMultiBlockDataSet></VTKFile>)";
        write(views.filePath("face.stl"),
              "solid face\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\n"
              "endloop\nendfacet\nendsolid face\n");
        write(views.filePath("iteration_000001.vtm"), surface);
        write(second, surface);
        write(history, first + "2,4\n");
        ResultsPage page;
        require(page.openDirectory(run.path()), "Cannot open design archive");
        page.findChild<QListWidget *>("observerOptions")->setCurrentRow(2);
        auto *view = page.findChild<Viewport *>();
        auto *opacity = page.findChild<QDoubleSpinBox *>("viewportOpacity");
        require(view && opacity && page.iteration() == 2 && view->layerCount() == 2,
                "Expected a surface and its wireframe");
        opacity->setValue(.4);

        write(history, first);
        page.refresh();
        require(page.iteration() == 1 && opacity->value() == .4, "Rewinding reset the layer settings");
        auto revised = surface;
        revised.replace("file=\"face.stl\"/>", R"(file="face.stl"/><DataSet name="net_0" file="face.stl"/>)");
        write(second, revised);
        write(history, "2,3\n", QIODevice::Append);
        page.refresh();
        require(page.iteration() == 2 && view->layerCount() == 3 && opacity->value() == .4,
                "Recomputed iteration must show its new control net and preserve the surface opacity");
    }

    /// Exercise reader state across append, drag and bounded document updates.
    void checkReadingPosition(const QDir &p_root)
    {
        const auto path = p_root.filePath("log/morphopt.log");
        QByteArray lines;
        for (int i = 0; i < 200; ++i)
        {
            lines += "entry " + QByteArray::number(i) + ": " + QByteArray("details ").repeated(40) + '\n';
        }
        write(path, lines);
        morphopt::gui::LiveLog log(nullptr);
        log.resize(800, 400);
        log.show();
        log.refresh(p_root.path());
        QApplication::processEvents();
        auto text = log.findChild<QPlainTextEdit *>("resultLogText");
        auto follow = log.findChild<QCheckBox *>();
        auto scroll = text->verticalScrollBar();
        auto append = [&](int count = 1)
        {
            write(path, QByteArray("new entry\n").repeated(count), QIODevice::Append);
            log.refresh(p_root.path());
        };
        require(scroll->maximum() > 0 && scroll->value() == scroll->maximum(), "Initial log must follow its tail");
        follow->setChecked(false);
        scroll->setValue(0);
        append();
        require(scroll->value() == 0 && text->toPlainText().endsWith("new entry\n"), "Disabled auto-scroll moved");
        follow->setChecked(true);
        require(scroll->value() == scroll->maximum(), "Enabling follow did not return to the tail");
        auto position = scroll->value();
        scroll->setSliderDown(true);
        append();
        scroll->setSliderDown(false);
        require(scroll->value() == position && position < scroll->maximum(), "Dragged log scrollbar moved");

        QTextCursor cursor(text->document()->lastBlock().previous());
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        text->setTextCursor(cursor);
        scroll->setValue(scroll->maximum());
        position = scroll->value();
        append();
        require(scroll->value() == position && position < scroll->maximum() &&
                    text->textCursor().selectedText() == "new entry",
                "Log updates must preserve the selection at the bottom");
        cursor.clearSelection();
        text->setTextCursor(cursor);
        text->setMaximumBlockCount(50);
        scroll->setValue(scroll->maximum() / 2);
        auto horizontal = text->horizontalScrollBar();
        horizontal->setValue(horizontal->maximum() / 2);
        const auto x = horizontal->value();
        auto visible = [&] { return text->cursorForPosition(QPoint()).block().text(); };
        const auto first = visible();
        append(10);
        require(text->blockCount() == 50 && x > 0 && horizontal->value() == x && visible() == first,
                "Log trimming lost the current line or horizontal position");
        write(p_root.filePath("log/long.log"), QByteArray(1024 * 1024 + 32, 'x') + "tail");
        log.refresh(p_root.path());
        auto *files = log.findChild<QComboBox *>("resultLogFiles");
        require(files->currentText() == "morphopt.log", "A new log stole the current selection");
        files->setCurrentText("long.log");
        require(text->toPlainText().endsWith("tail") && text->toPlainText().size() == 1024 * 1024,
                "An oversized single-line log must retain its latest text");
    }
}

/// Check the live archive reader without solving, evaluating a script or requiring a display.
int main(int argc, char **argv)
{
    using namespace morphopt::gui;
    QApplication app(argc, argv);
    const QByteArray header = "iteration,objective,metrics,time,num_elements,num_nodes,optimizers\r\n";
    const QByteArray first = R"(1,-3.5,"{""x,y"":[1,2]}","{""fea"":3.1}",210,51,"{""actuator"":{""iterations"":17}}")"
                             "\r\n";
    const QByteArray second = R"(2,0,"{""other"":-1.5e-5}",{},220,61,{})"
                              "\r\n";
    const QByteArray third = "3,-2,{}, {},230,71,{}\r\n";
    History history;
    require(history.load(header + first + second), "Cannot read CSV with JSON objects and arrays");
    const auto metric = history.column("metrics.x,y.1");
    require(history.step(1) == 2 && history.value(0, metric) == 2. && std::isnan(history.value(1, metric)) &&
                history.numeric(metric) && history.value(1, history.column("metrics.other")) == -1.5e-5 &&
                history.value(0, history.column("optimizers.actuator.iterations")) == 17.,
            "Incorrect numeric or missing history values");
    require(!history.load(header + first + second + "3,4,\"{") && history.rowCount() == 2,
            "A partial write must not replace valid rows");
    QBuffer csv;
    require(csv.open(QIODevice::WriteOnly) && history.writeCsv(csv) && csv.data().contains("\"metrics.x,y.1\""),
            "Flattened CSV export must quote commas");
    history.setLanguage(false);
    const auto custom =
        R"(iteration,objective,Objective,diagnostics,vector,status
1,4,7,"{""residual"":0.1}","[[1,2]]","""running"""
2,3,6,"{""new_value"":3}","[[2,4]]","""finished"""
)";
    require(history.load(custom) && history.columnCount() == 8 &&
                history.headerData(1, Qt::Horizontal) == history.headerData(2, Qt::Horizontal) &&
                history.value(0, 1) == 4 && history.value(0, 2) == 7 &&
                history.value(1, history.column("vector.0.1")) == 4 &&
                std::isnan(history.value(1, history.column("diagnostics.residual"))) &&
                history.value(1, history.column("diagnostics.new_value")) == 3 &&
                !history.numeric(history.column("status")),
            "Repeated curve titles, sparse custom fields and text columns must keep independent values");
    require(history.load(R"(iteration,objective,id
1,2,"""001"""
)") && !history.numeric(2) &&
                history.index(0, 2).data() == "001",
            "A numeric-looking text identifier was treated as a measurement");

    QTemporaryDir temp;
    QDir root(temp.path() + "/测试 run");
    require(temp.isValid() && root.mkpath("log/views") && root.mkpath("scripts"), "Cannot create temporary directory");
    const auto path = root.filePath("log/history_record.csv");
    write(path, header + first + second);
    const auto log = root.filePath("log/morphopt.log");
    const auto utf8 = QString("完成").toUtf8();
    write(log, utf8.left(2));
    write(root.filePath("scripts/MAIN_SCRIPT_FOR_RESTART.morph"), "{}");
    write(
        root.filePath("log/views/iteration_000002.vtm"),
        R"(<VTKFile><vtkMultiBlockDataSet><Block name="Part"><Block name="actuator"><Block name="BoundaryPart"/></Block></Block>
        <Block name="Material"><Block name="body"><Block name="SIMP_BSPFieldMaterials"/></Block></Block>
        </vtkMultiBlockDataSet></VTKFile>)");
    ResultsPage page;
    write(QDir(temp.path()).filePath("MAIN_SCRIPT_FOR_RESTART.morph"), "{}");
    require(page.openDirectory(temp.path()) && page.reset() && page.directory().isEmpty(),
            "An archive with only a root-level restart task must be recognized");
    auto analysis = new QWidget;
    page.setAnalysisPage(analysis);
    page.setLanguage(false);
    require(page.openDirectory(root.path()) && page.lastIteration() == 2 && page.iteration() == 2,
            "The latest committed step was not selected");
    require(!page.openDirectory(root.filePath("scripts/empty")) && page.iteration() == 2,
            "Invalid directories must preserve the selection");
    auto slider = page.findChild<QSlider *>("historySlider");
    auto follow = page.findChild<QCheckBox *>("followLatest");
    auto curve = page.findChild<QComboBox *>("historyCurve");
    auto logText = page.findChild<QPlainTextEdit *>("resultLogText");
    auto options = page.findChild<QListWidget *>("observerOptions");
    auto iterations = page.findChild<QGroupBox *>("historyControls");
    auto stack = page.findChild<QStackedWidget *>("observationPages");
    require(slider && follow && curve && logText && options && iterations && stack, "Missing iteration controls");
    require(options->count() == 4 && options->item(2)->text() == "Design variables" && iterations->isHidden() &&
                stack->currentIndex() == 0,
            "Unexpected metrics workspace");
    auto *previous = page.findChild<QPushButton *>("historyPrevious");
    auto *next = page.findChild<QPushButton *>("historyNext");
    auto *table = page.findChild<QTableView *>("resultHistory");
    require(previous && next && previous->isEnabled() && !next->isEnabled() && table,
            "Iteration navigation must stop at the last row");
    table->activated(table->model()->index(0, metric));
    require(page.iteration() == 1 && !previous->isEnabled() && next->isEnabled() &&
                curve->currentData() == "metrics.x,y.1" && curve->toolTip().contains("metrics.x,y.1"),
            "Activating a numeric table cell did not select its curve and iteration");
    page.findChild<HistoryPlot *>()->rowSelected(1);
    require(page.iteration() == 2 && table->currentIndex() == table->model()->index(1, metric),
            "Selecting the plotted iteration must reveal the matching table cell");
    previous->click();
    next->click();
    require(page.iteration() == 2, "Step buttons did not move between committed rows");
    write(root.filePath("log/extra.log"), "available");
    options->setCurrentRow(1);
    require(stack->currentIndex() == 1 && iterations->isHidden() &&
                page.findChild<QComboBox *>("resultLogFiles")->count() == 2,
            "Opening logs must immediately refresh the file list");
    int analyses = 0;
    QObject::connect(&page, &ResultsPage::analysisRequested, [&analyses](const QString &, int) { ++analyses; });
    page.showCases();
    page.showCases();
    require(!iterations->isHidden() && stack->currentWidget() == analysis && analyses == 1,
            "Selecting FEA should load the analysis only once");
    require(root.mkpath("log/geometry/part") && root.mkpath("log/views/iteration_000002"), "Missing test directories");
    write(root.filePath("log/geometry/part/Surface-0_iter-1.cpgeo"), {});
    write(root.filePath("log/geometry/part/Surface-0_iter-2.cpgeo"), {});
    write(root.filePath("log/geometry/part/Surface-1_iter-1.npz"), {});
    write(root.filePath("log/geometry/part/Surface-1_iter-2.npz"), {});
    write(root.filePath("log/views/iteration_000002/material.vti"), {});
    auto files = page.exportMenu()->findChild<QMenu *>("archivedFiles");
    require(files && QMetaObject::invokeMethod(files, "aboutToShow"), "Missing export menu");
    QStringList names;
    for (auto action : files->actions())
    {
        names.append(action->text());
    }
    require(names == QStringList{"density_material.vti", "part_Surface-0_iter-1.cpgeo", "part_Surface-1_iter-1.npz"},
            "Display row 2 must expose density image 2 and both CPGEO and BSP surfaces from step 1");
    curve->setCurrentIndex(curve->findData("metrics.other"));
    follow->setChecked(false);
    slider->setSliderDown(true);
    slider->setValue(1);
    slider->setValue(2);
    slider->setValue(1);
    require(analyses == 1, "Intermediate drag positions started redundant analyses");
    slider->setSliderDown(false);
    require(page.iteration() == 1 && analyses == 2, "Slider release did not select the final frame");
    write(path, third, QIODevice::Append);
    write(log, utf8.mid(2), QIODevice::Append);
    page.refresh();
    page.setLanguage(true);
    require(!follow->isChecked() && page.iteration() == 1 && page.lastIteration() == 3 &&
                curve->currentData().toString() == "metrics.other",
            "Refreshing the history lost the pinned step or selected metric");
    require(logText->toPlainText() == "完成", "Incremental UTF-8 log decoding failed");
    require(analyses == 2 && page.findChild<QLabel *>("historyIteration")->text() == "1 / 3",
            "Pinned analysis must not reload");
    options->setCurrentRow(0);
    require(iterations->isHidden(), "Metrics layout must hide the iteration box");
    follow->setChecked(true);
    require(page.iteration() == 3, "Following did not jump to the last step");
    write(path, header + first);
    write(log, "ok");
    page.refresh();
    require(slider->maximum() == 1 && page.iteration() == 1 && logText->toPlainText() == "ok",
            "A rewind must discard stale metrics, log text and iteration indices");
    auto plot = page.findChild<HistoryPlot *>();
    require(plot && plot->save(root.filePath("chart.svg")) && plot->save(root.filePath("chart.png")),
            "Curve export failed");
    checkReadingPosition(root);
    checkDesignRewind();

    const auto prefix = root.filePath("report");
    const auto folder = root.filePath("log/femodel&results");
    require(root.mkpath("log/femodel&results"), "Missing FEA directory");
    write(folder + "/femodel_1.tfea", "model");
    write(folder + "/load_cases.json", R"(["case1"])");
    write(folder + "/result_case1_iter_1.tres", "result");
    write(prefix + ".csv", "instance,node_id,X,Y,Z,U1,U2,U3,U,x,y,z\n\"body,1\",1,0,0,0,1,2,2,3,1,2,2\n");
    write(prefix + ".reference_points.csv", "reference_point_id,reference_point,X,Y,Z\n");
    AnalysisExport editor;
    editor.setResult(folder, 1, prefix, "case1");
    editor.findChild<QCheckBox *>("coordinates")->setChecked(false);
    editor.findChild<QCheckBox *>("deformed_coordinates")->setChecked(false);
    editor.writeTable(root.filePath("displacements.csv"));
    QFile selected(root.filePath("displacements.csv"));
    require(selected.open(QIODevice::ReadOnly) &&
                selected.readAll() == "instance,node_id,U1,U2,U3,U\r\n\"body,1\",1,1,2,2,3\r\n",
            "Export selected fields in record order and retain quoting");
    const auto npz = root.filePath("node.npz");
    editor.writeTable(npz);
    auto archive = zip_open(npz.toUtf8().constData(), ZIP_RDONLY, nullptr);
    require(archive && zip_get_num_entries(archive, 0) == 7 && zip_name_locate(archive, "__metadata__.npy", 0) >= 0 &&
                zip_name_locate(archive, "U.npy", 0) >= 0 && zip_name_locate(archive, "X.npy", 0) < 0,
            "Incorrect NumPy columns");
    zip_discard(archive);
    editor.findChild<QComboBox *>("exportLocation")->setCurrentIndex(1);
    require(!editor.findChild<QPushButton *>("exportFields")->isEnabled(), "An empty reference table is unavailable");
    write(prefix + ".tfea", "private model");
    write(prefix + ".tres", "private result");
    write(prefix + ".json", R"({"summary":"case1  ·  1 node","loads":[{"enabled":false}]})");
    editor.setAnalyses({prefix});
    auto bundle = editor.writeBundle(root.path(), "iteration");
    QFile manifest(bundle + "/iteration_manifest.json");
    require(manifest.open(QIODevice::ReadOnly), "Missing native export manifest");
    const auto results = QJsonDocument::fromJson(manifest.readAll()).object()["results"].toArray();
    require(results.size() == 2 && results.at(1)["model"] == "iteration_analysis1.tfea" &&
                QFile::exists(bundle + "/iteration_analysis1.tfea") &&
                QFile::exists(bundle + "/iteration_casecase1.tres") &&
                QFile::exists(bundle + "/iteration_analysis1.tres") &&
                editor.writeBundle(root.path(), "iteration") == bundle + "_2",
            "Preserve archived conditions and disabled-load model identity without overwriting earlier exports");

    {
        write(folder + "/load_cases.json", R"(["case1","case2"])");
        write(folder + "/result_case2_iter_1.tres", "second result");
        write(root.filePath("log/views/iteration_000001.vtm"),
              R"(<VTKFile><Block name="Part"><Block name="body"><Block name="BoundaryPart">
              <DataSet name="surface_0" file="face.vtp"/></Block></Block></Block>
              <Block name="Material"><Block name="body"><Block name="SIMP">
              <DataSet name="mesh_0" file="density.vti"/></Block></Block></Block></VTKFile>)");
        Viewport viewport;
        HistoryExport dialog(nullptr, &viewport, root.path(), 1, 2, false, {"Part", "body"}, false);
        auto *format = dialog.findChild<QComboBox *>("animationFormat");
        auto *alpha = dialog.findChild<QCheckBox *>("transparentBackground");
        auto *legend = dialog.findChild<QCheckBox *>("showColorBar");
        auto *axes = dialog.findChild<QCheckBox *>("showAxes");
        auto *font = dialog.findChild<QFontComboBox *>("colorBarFont");
        auto *size = dialog.findChild<QSpinBox *>("colorBarFontSize");
        require(format && alpha && legend && axes && font && size && format->currentData() == "mp4" &&
                    !alpha->isEnabledTo(alpha->parentWidget()) && !dialog.transparent(),
                "MP4 must default to a solid background");
        format->setCurrentIndex(format->findData("gif"));
        alpha->setChecked(true);
        axes->setChecked(false);
        require(alpha->isEnabledTo(alpha->parentWidget()) && dialog.transparent() && !axes->isChecked() &&
                    !legend->isEnabledTo(legend->parentWidget()) && !legend->isChecked() &&
                    !font->isEnabledTo(font->parentWidget()) && !size->isEnabledTo(size->parentWidget()),
                "Without contours the legend must be unavailable independently of the axes and transparency");
        format->setCurrentIndex(format->findData("mp4"));
        require(!dialog.transparent() && !alpha->isChecked(), "MP4 must clear the GIF transparency setting");
        auto *tabs = dialog.findChild<QTabWidget *>();
        tabs->setCurrentIndex(1);
        auto *mode = dialog.findChild<QComboBox *>("componentMode");
        auto *component = dialog.findChild<QComboBox *>("exportComponent");
        require(component && component->count() == 2 && mode && mode->currentData() == "all_surfaces",
                "A material must not shadow the selected part with the same name");
        component->setCurrentIndex(1);
        require(mode->findData("voxel_obj") >= 0, "Missing material export options");
        mode->setCurrentIndex(mode->findData("voxel_obj"));
        tabs->setCurrentIndex(2);
        auto *cases = dialog.findChild<QComboBox *>("inpCase");
        auto *kind = dialog.findChild<QComboBox *>("inpKind");
        require(kind && cases && cases->count() == 2, "Missing input deck options");
        cases->setCurrentIndex(1);
        kind->setCurrentIndex(1);
        kind->setCurrentIndex(0);
        tabs->setCurrentIndex(1);
        require(mode->currentData() == "voxel_obj", "Changing export tabs lost the material format");
        tabs->setCurrentIndex(2);
        require(cases->currentText() == "case2", "Changing export tabs lost the chosen load case");
        tabs->setCurrentIndex(1);
        component->setCurrentIndex(0);
        tabs->setCurrentIndex(0);
        tabs->setCurrentIndex(1);
        require(mode->currentData() == "all_surfaces", "Changing tabs selected the wrong component category");
    }
    const auto destination = root.filePath("playback.gif");
    Animation animation(destination, 10);
    QImage image(321, 170, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y)
    {
        for (int x = 0; x < image.width(); ++x)
        {
            image.setPixel(x, y, x < 64 && y < 64 ? qRgb(15, 22, 31) : qRgb(x, y, (y * x) % 256));
        }
    }
    animation.append(image);
    image.fill(Qt::red);
    animation.append(image);
    animation.finish();
    const auto transparent = root.filePath("transparent.gif");
    Animation overlay(transparent, 10, true);
    QImage moving(64, 64, QImage::Format_RGBA8888);
    for (int x : {5, 55})
    {
        moving.fill(Qt::transparent);
        moving.setPixelColor(x, 32, Qt::blue);
        overlay.append(moving);
    }
    overlay.finish();
    if (QImageReader::supportedImageFormats().contains("gif"))
    {
        QImageReader decoder(destination);
        const auto frame = decoder.read();
        require(decoder.imageCount() == 2 && frame.size() == image.size() &&
                    decoder.read().pixelColor(16, 16) == QColor(Qt::red),
                "Invalid animation");
        for (int x = 1; x < 64; ++x)
        {
            require(frame.pixel(x, 22) == frame.pixel(0, 22), "Solid backgrounds must not acquire dither noise");
        }
        QImageReader alpha(transparent);
        const auto first = alpha.read();
        const auto second = alpha.read();
        require(first.pixelColor(5, 32) == Qt::blue && first.pixelColor(55, 32).alpha() == 0 &&
                    second.pixelColor(5, 32).alpha() == 0 && second.pixelColor(55, 32) == Qt::blue,
                "Transparent GIF frames must clear the previous position");
    }
    const auto video = root.filePath("movie.mp4");
    write(video, "previous export");
    {
        Animation interrupted(video, 8);
        interrupted.append(image);
    }
    QFile mp4(video);
    require(mp4.open(QIODevice::ReadOnly) && mp4.readAll() == "previous export", "Canceled export replaced a file");
    mp4.close();
    Animation movie(video, 8);
    movie.append(image);
    image.fill(Qt::blue);
    movie.append(image);
    movie.finish();
    require(mp4.open(QIODevice::ReadOnly) && mp4.read(8).endsWith("ftyp") && mp4.readAll().contains("avc1"),
            "Expected an H.264 MP4 for odd input dimensions");
}
