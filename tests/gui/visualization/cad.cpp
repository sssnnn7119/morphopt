#include "visualization/cad.h"
#include "visualization/scene.h"
#include "visualization/viewport.h"
#include "application/kernel.h"
#include "application/editor_bindings.h"
#include "widgets/definition_editor.h"
#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QProgressDialog>
#include <QSettings>
#include <QTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QVTKOpenGLNativeWidget.h>
#include <stdexcept>

/// Rebuild a box with a spherical cavity and retain its instance pose.
/// @return Zero if both closed STL surfaces can be read after conversion.
int main(int argc, char **argv)
{
    using namespace morphopt::gui;
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication app(argc, argv);
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    app.setOrganizationName("MorphOptTest");
    app.setApplicationName("CAD");
    DefinitionEditor editor;
    Viewport view;
    view.setLanguage(false);
    const auto part = QJsonDocument::fromJson(R"({
        "name":"housing", "kind":"part","params":{"type":"CADPart","mesh_size":0.4,"mesh_order":1,"exterior_surface":"extern"},
        "children":[
            {"kind":"instance","name":"body-1","params":{"translation":[1,2,3],"rotation":[0,0,0]},"children":[]},
            {"kind":"cad_operation","name":"block","params":{"operation_type":"Box","operation_id":"block",
                "x":0,"y":0,"z":0,"dx":4,"dy":3,"dz":2},"children":[]},
            {"kind":"cad_operation","name":"void","params":{"operation_type":"Sphere","operation_id":"void",
                "x":1,"y":1,"z":1,"radius":0.5},"children":[]},
            {"kind":"cad_operation","name":"cut","params":{"operation_type":"Cut","operation_id":"cut",
                "object_id":"block","tool_id":"void"},"children":[]}
        ]})")
                          .object();
    const auto patches = previewMesh(QJsonDocument::fromJson(R"({
        "vertices":[[0,0,0],[1,0,0],[0,1,0],[0,0,1]], "triangles":[[0,1,2],[0,3,1]], "tags":[14,3]
    })")
                                         .object());
    if (patches.cadFaceCount != 2 || patches.cellNames != QStringList{"face_1", "face_0"} || !patches.accent ||
        !patches.accent->GetNumberOfCells() || patches.mesh->GetNumberOfPoints() != 6)
    {
        throw std::runtime_error("CAD tessellation did not map sparse tags to independent zero-based faces");
    }
    int faceCount = 0;
    QObject::connect(&view, &Viewport::partPreviewReady, &view,
                     [&](const QString &name, int count)
                     {
                         if (name == "housing")
                         {
                             faceCount = count;
                         }
                     });
    const auto housing = QJsonObject{
        {"root",
         QJsonObject{{"children", QJsonArray{QJsonObject{{"kind", "geometry"}, {"children", QJsonArray{part}}}}}}}};
    editor.attachPreview(&view);
    auto doc = DefinitionEditor::blankDocument();
    doc = definition::put(doc, definition::section(doc, "geometry") + "/children", QJsonArray{part});
    const auto materials = definition::section(doc, "materials");
    doc = definition::put(doc, materials + "/children",
                          QJsonArray{definition::node("material", "density", "SIMP_BSPFieldMaterials")});
    editor.setDocument(doc, dir.path());
    editor.selectPath(materials);
    view.showDefinition(housing, dir.path());
    auto *chooser = editor.findChild<QComboBox *>("part_name");
    if (!chooser || chooser->findData("housing") < 0)
    {
        throw std::runtime_error("Missing SIMP part selector");
    }
    chooser->setCurrentIndex(chooser->findData("housing"));
    auto *housingTask = view.findChild<QProcess *>();
    if (!housingTask || !housingTask->waitForFinished(30000) || faceCount != 7)
    {
        throw std::runtime_error("CAD face metadata must include the six box sides and its cavity");
    }
    if (definition::get(editor.document(), materials + "/children/0/params/bounding_box").toArray() !=
        QJsonArray{0, 4, 0, 3, 0, 2})
    {
        throw std::runtime_error("Pending SIMP bounds must use the CAD preview in part coordinates");
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    view.showPartSet("housing", "nodes", "face_0_nodes");
    if (!view.message().contains("Node set: face_0_nodes"))
    {
        throw std::runtime_error("Cannot highlight an OCC face's node set without a solver");
    }
    const auto converted = morphopt::gui::convertCad(part, dir.path(), dir.filePath("assets"));
    const auto children = converted["children"].toArray();
    if (converted["params"]["type"] != "BoundaryPart" || children.size() != 3 ||
        children.first() != part["children"].toArray().first())
    {
        throw std::runtime_error("CAD conversion lost the solid, its cavity or its pose");
    }
    double exterior = 0.;
    for (int i = 1; i < 3; ++i)
    {
        const auto params = children.at(i)["params"].toObject();
        const auto path = params["path_stl"].toString();
        if (params["is_updatable"].toBool(true) || !QFileInfo(path).isFile())
        {
            throw std::runtime_error("Expected fixed STL boundaries with persistent assets");
        }
        const auto scene = morphopt::gui::meshScene(path, {});
        if (scene.layers.size() != 1)
        {
            throw std::runtime_error("Cannot reload converted geometry");
        }
        const auto length = scene.layers.front().mesh->GetLength();
        const auto [points, cells] = view.showAsset(children.at(i).toObject(), dir.path());
        if (points != scene.layers.front().mesh->GetNumberOfPoints() ||
            cells != scene.layers.front().mesh->GetNumberOfCells())
        {
            throw std::runtime_error("STL asset counts do not match the mesh");
        }
        if (i == 1)
        {
            exterior = length;
        }
        else if (length >= exterior)
        {
            throw std::runtime_error("Expected exterior first");
        }
    }

    // Both stages are cancellable. No persistent file is created before the directory is accepted.
    const auto interactive = [&](bool cancelProgress, bool cancelDestination)
    {
        bool reported = false;
        bool choseFolder = false;
        QTimer inspect;
        QObject::connect(&inspect, &QTimer::timeout, &view,
                         [&]
                         {
                             auto *modal = QApplication::activeModalWidget();
                             if (auto *progress = qobject_cast<QProgressDialog *>(modal))
                             {
                                 reported = progress->windowTitle() == "Convert to BoundaryPart";
                                 if (cancelProgress)
                                 {
                                     progress->cancel();
                                 }
                             }
                             else if (auto *picker = qobject_cast<QFileDialog *>(modal))
                             {
                                 choseFolder = true;
                                 if (cancelDestination || cancelProgress)
                                 {
                                     picker->reject();
                                 }
                                 else
                                 {
                                     picker->setDirectory(dir.filePath("output"));
                                     static_cast<QDialog *>(picker)->accept();
                                 }
                             }
                         });
        inspect.start(5);
        const auto result = convertCadInteractive(&view, part, dir.path(), false);
        if (!reported || choseFolder == cancelProgress || result.isEmpty() != (cancelProgress || cancelDestination))
        {
            throw std::runtime_error("Unexpected order or outcome of CAD conversion dialogs");
        }
        return result;
    };
    const QDir destination(dir.filePath("output"));
    QDir().mkpath(destination.path());
    interactive(true, false);
    interactive(false, true);
    if (!destination.entryList(QDir::Files).empty())
    {
        throw std::runtime_error("Cancelled CAD conversion published an STL");
    }
    const auto saved = interactive(false, false);
    if (destination.entryList({"housing_surface_*.stl"}, QDir::Files).size() != 2 ||
        !QFileInfo::exists(saved["children"].toArray().at(1)["params"]["path_stl"].toString()))
    {
        throw std::runtime_error("The selected folder did not receive the fixed boundaries");
    }

    // A conflicting second surface must not leave a new exterior in the user's folder.
    const auto output = saved["children"].toArray();
    QFile exteriorFile(output.at(1)["params"]["path_stl"].toString());
    QFile occupied(output.at(2)["params"]["path_stl"].toString());
    if (!exteriorFile.remove() || !occupied.open(QIODevice::WriteOnly) || occupied.write("preserve") != 8)
    {
        throw std::runtime_error("Cannot prepare the temporary destination collision");
    }
    occupied.close();
    bool rejected = false;
    try
    {
        convertCad(part, dir.path(), destination.path());
    }
    catch (const std::runtime_error &)
    {
        rejected = true;
    }
    if (!rejected || exteriorFile.exists() || !occupied.open(QIODevice::ReadOnly) || occupied.readAll() != "preserve")
    {
        throw std::runtime_error("CAD conversion failed to roll back a destination collision");
    }

    // Exercise both STEP storage forms without checking in a binary model.
    QFile request(dir.filePath("input.json"));
    if (!request.open(QIODevice::WriteOnly) || request.write(previewRequest(part, dir.path())) <= 0)
    {
        throw std::runtime_error("Cannot save CAD test input");
    }
    request.close();
    QFile step(dir.filePath("asset.step"));
    if (QProcess::execute(desktopExecutable(), {"--worker", "cad-step", request.fileName(), step.fileName()}) != 0 ||
        !step.open(QIODevice::ReadOnly))
    {
        throw std::runtime_error("Could not write STEP asset");
    }
    QJsonObject operation{{"kind", "cad_operation"}, {"name", "asset"}, {"children", QJsonArray{}}};
    QJsonObject params{{"operation_type", "StepImport"}, {"operation_id", "source"}, {"file", "asset.step"}};
    operation["params"] = params;
    const auto counts = view.showAsset(operation, dir.path());
    params.remove("file");
    params["data"] = QString::fromLatin1(step.readAll().toBase64());
    operation["params"] = params;
    if (counts.first <= 0 || counts.second <= 0 || view.showAsset(operation, dir.path()) != counts)
    {
        throw std::runtime_error("STEP preview differs between embedded and referenced assets");
    }

    QFile deck(dir.filePath("tetrahedron.inp"));
    if (!deck.open(QIODevice::WriteOnly))
    {
        throw std::runtime_error("Cannot create INP test asset");
    }
    deck.write("*Part, name=tet\n*Node\n1,0,0,0\n2,1,0,0\n3,0,1,0\n4,0,0,1\n"
               "*Element, type=C3D4\n1,1,2,3,4\n*Nset, nset=tip\n4\n"
               "*Elset,elset=all\n1\n*Surface,type=ELEMENT,name=base\nall,S1\n"
               "*Surface,type=ELEMENT,name=pair\nall,S1\nall,S2\n"
               "*Solid Section,elset=all,material=rubber\n,\n*End Part\n"
               "*Material,name=rubber\n*Hyperelastic, neo hooke\n0.5,0.2\n");
    deck.close();
    const auto imported = QJsonDocument::fromJson(R"({
        "kind":"part","name":"tet","children":[],"params":{"type":"INPPart","mesh_file":"tetrahedron.inp","inp_part_name":"tet"}
    })")
                              .object();
    const auto overlap = previewMesh(readPreview(previewRequest(imported, dir.path())));
    const auto shared = overlap.cellNames.indexOf("base");
    if (shared < 0 || overlap.overlaps.value(shared) != QStringList{"base", "pair"} || !overlap.hasFace("pair") ||
        faceMesh(overlap, "pair")->GetNumberOfCells() != 2 ||
        faceMesh(overlap, "pair", overlap.cellNames.indexOf("pair"))->GetNumberOfCells() != 1)
    {
        throw std::runtime_error("Picking an INP face and selecting a whole overlapping set must be distinct");
    }
    if (view.showAsset(imported, dir.path()) != std::pair<qsizetype, qsizetype>{4, 4})
    {
        throw std::runtime_error("INP asset did not retain the tetrahedron");
    }
    const auto definition = QJsonObject{
        {"root",
         QJsonObject{{"children", QJsonArray{QJsonObject{{"kind", "geometry"}, {"children", QJsonArray{imported}}}}}}}};
    view.showDefinition(definition, dir.path());
    auto *preview = view.findChild<QProcess *>();
    if (!preview || !preview->waitForFinished(30000) || view.layerCount() != 1)
    {
        throw std::runtime_error(view.message().toStdString());
    }
    view.showPartSet("tet", "nodes", "tip");
    if (!view.message().contains("Node set: tip"))
    {
        throw std::runtime_error(view.message().toStdString());
    }
    view.showPartSet("tet", "surfaces", "base");
    if (!view.message().contains("Surface set: base"))
    {
        throw std::runtime_error(view.message().toStdString());
    }

    // Sparse labels, nested membership and a shared facet must survive a multi-part import.
    if (!deck.open(QIODevice::WriteOnly))
    {
        throw std::runtime_error("Cannot update test INP");
    }
    deck.write("*Part,name=unused\n*End Part\n*Part,name=tet\n*Node,nset=vertices\n"
               "10,0,0,0\n20,1,0,0\n30,0,1,0\n40,0,0,1\n50,0,0,-1\n"
               "*Element,type=C3D4,elset=body\n99,10,20,30,40\n18,10,30,20,50\n"
               "*Nset,nset=rim,generate\n10,30,10\n*Nset,nset=selection\nrim,50\n"
               "*Elset,elset=alias\nbody\n*Surface,type=ELEMENT,name=sides\nalias,S2\n*End Part\n");
    deck.close();
    auto data = QJsonDocument::fromJson(previewRequest(imported, dir.path())).object();
    const auto skin = readPreview(QJsonDocument(data).toJson());
    data["sets"] = true;
    const auto sets = readPreview(QJsonDocument(data).toJson());
    if (skin["triangles"].toArray().size() != 6 || skin["tags"].toArray().toVariantList().count("sides") != 2 ||
        sets["node_sets"]["selection"].toArray() != QJsonArray{0, 1, 2, 4} ||
        sets["surfaces"]["sides"].toArray().size() != 2)
    {
        throw std::runtime_error("INP part selection, named sets or interface cancellation failed");
    }

    // Abaqus can wrap quadratic connectivity across lines.
    if (!deck.open(QIODevice::WriteOnly))
    {
        throw std::runtime_error("Cannot update test INP");
    }
    deck.write("*Part,name=tet\n*Node\n1,0,0,0\n2,1,0,0\n3,0,1,0\n4,0,0,1\n"
               "5,0.5,0,0\n6,0.5,0.5,0\n7,0,0.5,0\n8,0,0,0.5\n9,0.5,0,0.5\n10,0,0.5,0.5\n"
               "*Element,type=C3D10\n1,1,2,3,4,5,6,\n7,8,9,10\n*Surface,name=cap,type=ELEMENT\n1,S1\n*End Part\n");
    deck.close();
    const auto quadratic = readPreview(previewRequest(imported, dir.path()));
    if (quadratic["vertices"].toArray().size() != 10 || quadratic["triangles"].toArray().size() != 16 ||
        quadratic["tags"].toArray().toVariantList().count("cap") != 4)
    {
        throw std::runtime_error("Quadratic INP surface lost its midside points");
    }

    const auto box = QJsonDocument::fromJson(R"({
        "kind":"part","name":"block","children":[],
        "params":{"type":"BoxPart","length":4,"height":2,"depth":3,"mesh_size":1,"exterior_surface":"outer"}
    })")
                         .object();
    const auto faces =
        readPreview(QJsonDocument(QJsonObject{{"part", box}, {"sets", true}, {"selection", "nodes_xmin"}}).toJson());
    if (faces["vertices"].toArray().size() != 12 || faces["node_sets"]["nodes_xmin"].toArray().size() != 12)
    {
        throw std::runtime_error("Structured box nodes were not selected from the local base lattice");
    }
}
