#include "application/kernel.h"
#include "postprocess/component_export.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <cpgeo.hpp>
#include <zip.h>

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace
{
    void check(bool ok, const QString &message)
    {
        if (!ok)
        {
            throw std::runtime_error(message.toStdString());
        }
    }

    /// Write a flat SIMP field without Python, NumPy or the optimization engine.
    QByteArray array(const char *dtype, auto values)
    {
        QByteArray header = QByteArray("{'descr': '") + dtype + "', 'fortran_order': False, 'shape': (" +
                            QByteArray::number(values.size()) + ",), }";
        header += QByteArray(63 - (10 + header.size()) % 64, ' ') + '\n';
        return QByteArray("\x93NUMPY\x01\0", 8) + char(header.size()) + '\0' + header +
               QByteArray(reinterpret_cast<const char *>(values.data()), values.size() * sizeof(values[0]));
    }

    void save(const QString &path, const QMap<QByteArray, QByteArray> &data)
    {
        check(QDir().mkpath(QFileInfo(path).absolutePath()), path);
        auto *file = zip_open(path.toUtf8(), ZIP_CREATE | ZIP_TRUNCATE, nullptr);
        check(file, path);
        for (auto it = data.begin(); it != data.end(); ++it)
        {
            auto *source = zip_source_buffer(file, it.value().constData(), it.value().size(), 0);
            check(source && zip_file_add(file, it.key() + ".npy", source, 0) >= 0, path);
        }
        check(zip_close(file) == 0, path);
    }
}

/// Exercise the desktop export workers against both geometry and half-precision SIMP controls.
int main(int argc, char **argv)
{
    using namespace morphopt::gui;
    QCoreApplication app(argc, argv);
    QTemporaryDir root;
    check(root.isValid(), root.errorString());
    qputenv("MORPHOPT_EXECUTABLE", root.filePath("missing-engine").toUtf8());
    qputenv("MORPHOPT_PYTHON", root.filePath("missing-python").toUtf8());
    const auto worker = [](const QStringList &args)
    {
        QProcess process;
        process.start(desktopExecutable(), QStringList{"--worker"} + args);
        const bool ok =
            process.waitForFinished(30000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
        check(ok, QString::fromUtf8(process.readAllStandardError()));
    };
    const auto destination = root.filePath("export");
    save(root.filePath("log/materials/body/simp_material_iter_1.npz"),
         {{"degree", array("<i8", std::array<int64_t, 1>{1})},
          {"bounding_box", array("<f8", std::array<double, 6>{0, 4, 0, 4, 0, 4})},
          {"bsp_size", array("<i8", std::array<int64_t, 3>{2, 2, 2})},
          {"cps",
           array("<f2", std::array<uint16_t, 8>{0x4000, 0x4000, 0x4000, 0x4000, 0xc000, 0xc000, 0xc000, 0xc000})}});
    const ComponentExport material{root.path(), 1, {{"name", "body"}, {"mesh_0", ""}}, {}, 2, .5};
    material.write(destination, worker);
    QFile obj(destination + "/voxels.obj");
    check(obj.open(QIODevice::ReadOnly), obj.fileName());
    int vertices = 0;
    while (!obj.atEnd())
    {
        const auto line = obj.readLine().simplified().split(' ');
        if (line.first() == "v")
        {
            check(line.size() == 4 && (line[1].toDouble() == 0 || line[1].toDouble() == 2), "Incorrect SIMP threshold");
            ++vertices;
        }
    }
    check(vertices > 0, "Missing voxel geometry");

    std::vector<double> reference;
    for (int i = 0; i < 80; ++i)
    {
        const auto z = 1 - 2 * (i + .5) / 80., r = std::sqrt(1 - z * z);
        const auto a = (i + .5) * std::numbers::pi * (3 - std::sqrt(5.));
        reference.insert(reference.end(), {r * std::cos(a), r * std::sin(a), z});
    }
    const auto mesh = cpgeo::api::triangulate_reference(reference);
    const QFileInfo geometry(root.filePath("log/geometry/body/Surface-0_iter-0.cpgeo"));
    check(QDir().mkpath(geometry.absolutePath()), geometry.absolutePath());
    const cpgeo::api::CPGEO sphere(cpgeo::api::MeshView::from(*mesh), {}, reference);
    sphere.save(geometry.filesystemFilePath());
    QFile task(root.filePath("MAIN_SCRIPT_FOR_RESTART.morph"));
    check(task.open(QIODevice::WriteOnly), task.fileName());
    task.write(R"({"root":{"children":[{"kind":"geometry","children":[{"name":"body","children":[
        {"kind":"surface","params":{"type":"cpgeo_sphere","seed_size":0.4}}]}]}]}})");
    task.close();
    ComponentExport surface{root.path(), 1, {{"name", "body"}, {"net_0", ""}}, {"stl"}};
    surface.write(destination, worker);
    check(QFileInfo(destination + "/surface_0.stl").size() > 84, "Missing triangulation");
    surface.formats = {"stp"};
    surface.write(destination, worker);
    QFile step(destination + "/surface_0.stp");
    check(step.open(QIODevice::ReadOnly) && step.readAll().contains("MANIFOLD_SOLID_BREP"), "Missing STEP solid");
}
