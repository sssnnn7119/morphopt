#include "component_export.h"
#include "inp_export.h"
#include "application/definitions.h"
#include "postprocess/sample.h"
#include "postprocess/step_export.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTemporaryDir>

#include <vtkCellData.h>
#include <vtkDataSetSurfaceFilter.h>
#include <vtkDoubleArray.h>
#include <vtkImageData.h>
#include <vtkOBJWriter.h>
#include <vtkPointData.h>
#include <vtkSTLWriter.h>
#include <vtkThreshold.h>
#include <vtkXMLImageDataReader.h>
#include <vtkXMLImageDataWriter.h>
#include <vtkXMLPolyDataReader.h>

#include <cmath>
#include <stdexcept>

namespace morphopt::ui
{
    namespace
    {
        void require(bool ok, const QString &message)
        {
            if (!ok)
            {
                throw std::runtime_error(message.toStdString());
            }
        }

        void copyFile(const QString &source, const QString &destination)
        {
            QFile in(source);
            QSaveFile out(destination);
            require(in.open(QIODevice::ReadOnly), source);
            require(out.open(QIODevice::WriteOnly), destination);
            while (!in.atEnd())
            {
                auto chunk = in.read(1024 * 1024);
                require(!chunk.isEmpty() && out.write(chunk) == chunk.size(), destination);
            }
            require(out.commit(), destination);
        }

        /// Read only the archived JSON task. User scripts must never be imported for export.
        QJsonObject componentSettings(const QString &directory, const QString &kind, const QString &name)
        {
            QFile file(directory + "/scripts/MAIN_SCRIPT_FOR_RESTART.morph");
            if (!file.exists())
            {
                file.setFileName(directory + "/MAIN_SCRIPT_FOR_RESTART.morph");
            }
            if (file.open(QIODevice::ReadOnly))
            {
                const auto root = QJsonDocument::fromJson(file.readAll()).object().value("root");
                for (const QJsonValue section : root["children"].toArray())
                {
                    if (section["kind"].toString() != kind)
                    {
                        continue;
                    }
                    for (const QJsonValue item : section["children"].toArray())
                    {
                        if (item["name"].toString() == name)
                        {
                            return item.toObject();
                        }
                    }
                }
            }
            return {};
        }
    }

    void exportArchive(const QStringList &args)
    {
        if (args.size() == 3 && args[0] == "step")
        {
            export_step(QFileInfo(args[1]).filesystemFilePath(), QFileInfo(args[2]).filesystemFilePath());
        }
        else if (args.size() == 3 && args[0] == "sample")
        {
            QFile file(args[1]);
            require(file.open(QIODevice::ReadOnly), args[1]);
            sample(Json::parse(file.readAll().toStdString()), QFileInfo(args[2]).filesystemFilePath());
        }
        else if (args.size() >= 3 && args[0] == "inp")
        {
            const bool linear = args.size() > 3 && args.last() == "--linear";
            require(args.size() - int(linear) <= 4, "Expected one load case or --parts.");
            exportInp(args[1], args[2], args.size() - int(linear) == 4 ? args[3] : QString(), linear);
        }
        else
        {
            throw std::invalid_argument("Invalid export request");
        }
    }

    QFileInfoList surfaceCheckpoints(const QString &directory, int iteration)
    {
        // The solve uses the control net from before this iteration's update.
        const auto stem = QString("Surface-*_iter-%1").arg(iteration - 1);
        const QDir geometry(directory + "/log/geometry");
        QFileInfoList files;
        for (const auto &part : geometry.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks))
        {
            const QDir folder(geometry.filePath(part));
            files.append(folder.entryInfoList({stem + ".cpgeo", stem + ".npz"}, QDir::Files | QDir::NoSymLinks));
        }
        return files;
    }

    QString ComponentExport::surfaceCheckpoint(int index) const
    {
        if (!files.contains("net_" + QString::number(index)))
        {
            return {};
        }
        const auto stem = QString("%1/log/geometry/%2/Surface-%3_iter-%4")
                              .arg(directory, files.value("name").toString())
                              .arg(index)
                              .arg(iteration - 1);
        for (const auto suffix : {".cpgeo", ".npz"})
        {
            const auto path = stem + suffix;
            if (QFile::exists(path))
            {
                return path;
            }
        }
        return {};
    }

    void ComponentExport::write(const QString &destination, const std::function<void(const QStringList &)> &run) const
    {
        QTemporaryDir staging;
        require(staging.isValid(), staging.errorString());
        QDir target(staging.filePath("files"));
        require(target.mkpath("."), target.path());
        const auto name = files.value("name").toString();
        const auto sample = [&](const QJsonObject &request, const QString &filename)
        {
            const auto input = staging.filePath("request.json");
            writeJson(input, request);
            const auto output = staging.filePath(filename);
            run({"sample", input, output});
            return output;
        };

        if (files.contains("mesh_0"))
        {
            const auto settings = componentSettings(directory, "materials", name).value("params").toObject();
            const auto source = files.value("mesh_0").toString();
            const auto checkpoint =
                QString("%1/log/materials/%2/simp_material_iter_%3.npz").arg(directory, name).arg(iteration);
            auto output = target.filePath("density.vti");
            if (!voxelSize && (settings.isEmpty() || !QFile::exists(checkpoint)))
            {
                // A view-only archive has no material definition, but still contains the saved VTI.
                copyFile(source, output);
            }
            else
            {
                QJsonObject request{{"checkpoint", checkpoint}};
                vtkNew<vtkXMLImageDataReader> input;
                if (voxelSize)
                {
                    request["voxel_size"] = voxelSize;
                }
                else
                {
                    input->SetFileName(source.toUtf8().constData());
                    input->Update();
                    const auto image = input->GetOutput();
                    auto limit = image->GetFieldData()->GetArray("density_max");
                    require(limit && image->GetNumberOfPoints() > 0, source);
                    auto triple = [](auto *data) { return QJsonArray{data[0], data[1], data[2]}; };
                    request["shape"] = triple(image->GetDimensions());
                    request["origin"] = triple(image->GetOrigin());
                    request["spacing"] = triple(image->GetSpacing());
                    request["density_max"] = limit->GetTuple1(0);
                    request["simp_ratio_min"] = settings.value("simp_ratio_min");
                    request["materialpenalty"] = settings.value("materialpenalty");
                }
                QFile raw(sample(request, "volume.raw"));
                require(raw.open(QIODevice::ReadOnly), raw.fileName());
                int32_t shape[3];
                double bounds[6];
                auto read = [&](void *data, qint64 size)
                { require(raw.read(static_cast<char *>(data), size) == size, "Incomplete material volume"); };
                read(shape, sizeof(shape));
                read(bounds, sizeof(bounds));
                auto count = vtkIdType(shape[0]) * shape[1] * shape[2];
                vtkNew<vtkDoubleArray> density;
                density->SetName("density");
                density->SetNumberOfValues(count);
                read(density->GetPointer(0), count * sizeof(double));
                if (!voxelSize)
                {
                    auto image = input->GetOutput();
                    image->GetPointData()->SetScalars(density);
                    vtkNew<vtkXMLImageDataWriter> writer;
                    writer->SetFileName(output.toUtf8().constData());
                    writer->SetInputData(image);
                    require(writer->Write() && QFileInfo(output).size() > 0, output);
                }
                else
                {
                    vtkNew<vtkImageData> grid;
                    grid->SetDimensions(shape[0] + 1, shape[1] + 1, shape[2] + 1);
                    grid->SetOrigin(bounds[0], bounds[2], bounds[4]);
                    grid->SetSpacing((bounds[1] - bounds[0]) / shape[0], (bounds[3] - bounds[2]) / shape[1],
                                     (bounds[5] - bounds[4]) / shape[2]);
                    grid->GetCellData()->SetScalars(density);
                    vtkNew<vtkThreshold> keep;
                    keep->SetInputData(grid);
                    keep->SetInputArrayToProcess(0, 0, 0, vtkDataObject::FIELD_ASSOCIATION_CELLS, "density");
                    keep->SetUpperThreshold(std::nextafter(threshold, 2.));
                    keep->SetThresholdFunction(vtkThreshold::THRESHOLD_UPPER);
                    vtkNew<vtkDataSetSurfaceFilter> surface;
                    surface->SetInputConnection(keep->GetOutputPort());
                    surface->Update();
                    require(surface->GetOutput()->GetNumberOfCells() > 0,
                            "No voxel has a relative density above the selected threshold.");
                    vtkNew<vtkOBJWriter> writer;
                    output = target.filePath("voxels.obj");
                    writer->SetInputConnection(surface->GetOutputPort());
                    writer->SetFileName(output.toUtf8().constData());
                    require(writer->Write() && QFileInfo(output).size() > 0, output);
                }
            }
        }
        else
        {
            const auto settings = componentSettings(directory, "geometry", name).value("children").toArray();
            QList<double> seeds;
            for (const QJsonValue item : settings)
            {
                if (item["kind"] == "surface")
                {
                    seeds.append(item["params"]["seed_size"].toDouble());
                }
            }
            for (int i = 0; i < formats.size(); ++i)
            {
                const auto id = QString("surface_%1").arg(i);
                const auto checkpoint = surfaceCheckpoint(i);
                const auto path = target.filePath(id + "." + formats[i]);
                if (formats[i] == "stp")
                {
                    run({"step", checkpoint, path});
                    continue;
                }
                auto source = files.value(id).toString();
                if (checkpoint.endsWith(".cpgeo") && seeds.value(i) > 0)
                {
                    source = sample({{"checkpoint", checkpoint}, {"seed_size", seeds[i]}}, id + ".vtp");
                }
                vtkNew<vtkXMLPolyDataReader> mesh;
                mesh->SetFileName(source.toUtf8().constData());
                mesh->Update();
                require(mesh->GetOutput()->GetNumberOfCells() > 0, source);
                vtkNew<vtkSTLWriter> writer;
                writer->SetInputData(mesh->GetOutput());
                writer->SetFileName(path.toUtf8().constData());
                writer->SetFileTypeToBinary();
                require(writer->Write() && QFileInfo(path).size() > 84, path);
            }
        }
        const QDir folder(destination);
        require(folder.mkpath("."), destination);
        for (const auto &filename : target.entryList(QDir::Files))
        {
            copyFile(target.filePath(filename), folder.filePath(filename));
        }
    }
}
