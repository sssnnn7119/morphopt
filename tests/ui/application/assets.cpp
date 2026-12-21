#include "application/definitions.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <stdexcept>

namespace
{
    void check(bool ok, const char *message)
    {
        if (!ok)
        {
            throw std::runtime_error(message);
        }
    }

    QByteArray contents(const QString &path)
    {
        QFile file(path);
        check(file.open(QIODevice::ReadOnly), "Cannot read exported asset");
        return file.readAll();
    }
}

/// Exercise task relocation and portable export with external and embedded files.
int main(int argc, char **argv)
{
    using namespace morphopt::ui;
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    QDir root(temp.path());
    check(temp.isValid() && root.mkpath("a") && root.mkpath("b") && root.mkpath("导出/morphopt_assets"),
          "Cannot prepare the test directory");
    for (const auto &name : {"a/mesh.inp", "b/mesh.inp", "a/load.py", "b/part.stl", "导出/morphopt_assets/mesh.inp"})
    {
        QFile file(root.filePath(name));
        check(file.open(QIODevice::WriteOnly) && file.write(name) > 0, "Cannot prepare the test files");
    }
    const auto document = QJsonDocument::fromJson(R"({
        "root":{"kind":"problem","children":[
            {"mesh_file":"a/mesh.inp"}, {"mesh_file":"b/mesh.inp"},
            {"path_stl":"b/part.stl"}, {"path_stl":"b/part.stl"},
            {"operation_type":"StepImport","data":"U1RFUA==","filename":"../outside.step"},
            {"variables":{"external":{"type":"python","file":"a/load.py"},
                "inline":{"type":"python","source":"def evaluate(states): return states"}}}
        ]}})")
                              .object();
    check(relocate(relocate(document, temp.path()), temp.path(), temp.path()) == document,
          "Resolving and restoring relative paths changed the task");
#ifdef Q_OS_UNIX
    const auto alias = root.filePath("alias");
    check(root.mkpath("deep/target") && QFile::link(root.filePath("deep/target"), alias),
          "Cannot create a directory alias");
    const auto moved = relocate(document, temp.path(), alias);
    const auto mesh = moved["root"]["children"].toArray().at(0)["mesh_file"].toString();
    check(QDir::isRelativePath(mesh) && contents(QDir(alias).filePath(mesh)) == "a/mesh.inp",
          "Save As through a directory alias lost the mesh");
    check(relocate(moved, alias, temp.path()) == document && collectAssets(moved, alias).assets.size() == 6,
          "Cannot reopen assets through a directory alias");
#endif
    const auto path = root.filePath("导出/portable.morph");
    const auto saved = exportTask(path, document, temp.path());
    check(readTask(path).document == saved && !contents(path).contains(temp.path().toUtf8()), "Non-portable task file");
    check(contents(root.filePath("导出/morphopt_assets/mesh.inp")) == "导出/morphopt_assets/mesh.inp",
          "Existing file overwritten");
    check(root.rename("导出", "moved bundle"), "Cannot relocate exported bundle");
    const auto children = relocate(saved, root.filePath("moved bundle")).value("root")["children"].toArray();
    check(contents(children.at(0)["mesh_file"].toString()) == "a/mesh.inp" &&
              contents(children.at(1)["mesh_file"].toString()) == "b/mesh.inp",
          "Filename collision lost an INP file");
    check(children.at(2) == children.at(3) && contents(children.at(2)["path_stl"].toString()) == "b/part.stl",
          "STL reference was duplicated or lost");
    const auto step = children.at(4).toObject();
    check(!step.contains("data") && contents(step["file"].toString()) == "STEP" &&
              step["file"].toString().endsWith("/morphopt_assets/outside.step"),
          "Invalid portable STEP asset");
    const auto variables = children.at(5)["variables"];
    check(contents(variables["inline"]["file"].toString()) == "def evaluate(states): return states" &&
              contents(variables["external"]["file"].toString()) == "a/load.py",
          "Lost a Python variable");
    check(exportTask(root.filePath("moved bundle/again.morph"), saved, root.filePath("moved bundle")) == saved,
          "Re-export changed the paths of existing assets");
    check(!root.exists("outside.step"), "Wrote outside the selected destination");
    const auto bundle = collectAssets(document, temp.path());
    check(bundle.assets.size() == 6 && bundle.assets.at(2).references.size() == 2,
          "Expected one asset per unique name and content");
    check(bundle.assets.last().references == QStringList{"inline"} && bundle.assets.last().source.isEmpty(),
          "Lost the source of an embedded Python objective");
    const auto source = QByteArray(
        R"({"label":"task","root":{"kind":"problem","params":{"s":1.0,"step_values":{"B":{},"A":{}}},"children":[]}})");
    auto task = QJsonDocument::fromJson(source).object();
    const auto savedSource = taskSource(task, source);
    check(savedSource.contains("\"s\": 1.0") && savedSource.indexOf("\"B\"") < savedSource.indexOf("\"A\""),
          "Read-only task source lost numeric types or case ordering");
    const auto ordered = root.filePath("ordered.morph");
    writeJson(ordered, task, source, {"A", "B"});
    const auto updated = readTask(ordered);
    check(updated.document == task && updated.source.indexOf("\"A\"") < updated.source.indexOf("\"B\""),
          "Explicit load case order did not survive saving");
}
