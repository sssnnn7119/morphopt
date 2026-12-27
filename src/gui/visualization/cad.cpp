// Include TBB before Qt defines its emit keyword.
#include <vtkImplicitPolyDataDistance.h>

#include "cad.h"

#include "application/definitions.h"
#include "application/kernel.h"
#include "scene.h"
#include "widgets/file_dialogs.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QProgressDialog>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QThread>

#include <vtkCleanPolyData.h>
#include <vtkFeatureEdges.h>
#include <vtkMassProperties.h>
#include <vtkNew.h>
#include <vtkPolyDataConnectivityFilter.h>
#include <vtkPolyDataNormals.h>
#include <vtkReverseSense.h>
#include <vtkSTLWriter.h>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <vector>

namespace morphopt::gui
{
    QByteArray previewRequest(const QJsonObject &part, const QString &baseDirectory)
    {
        auto local = relocate(part, baseDirectory);
        QJsonArray children;
        for (const QJsonValue child : local.value("children").toArray())
        {
            if (child["kind"] != "instance")
            {
                children.append(child);
            }
        }
        local.insert("children", children);
        return QJsonDocument(QJsonObject{{"part", local}, {"geometry", QJsonArray{}}}).toJson(QJsonDocument::Compact);
    }

    QJsonObject readPreview(const QByteArray &request)
    {
        QTemporaryDir temporary;
        const auto input = temporary.filePath("part.json");
        const auto output = temporary.filePath("preview.json");
        QFile file(input);
        if (!temporary.isValid() || !file.open(QIODevice::WriteOnly) || file.write(request) != request.size())
        {
            throw std::runtime_error("Cannot write CAD preview request.");
        }
        file.close();
        QProcess process;
        process.setWorkingDirectory(temporary.path());
        process.start(desktopExecutable(), {"--worker", "preview", input, output});
        QDeadlineTimer deadline(120000);
        while (!process.waitForFinished(100))
        {
            if (QThread::currentThread()->isInterruptionRequested() || deadline.hasExpired() ||
                process.error() != QProcess::Timedout)
            {
                const auto error = process.errorString();
                process.kill();
                process.waitForFinished();
                throw std::runtime_error(error.toStdString());
            }
        }
        QFile data(output);
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 || !data.open(QIODevice::ReadOnly))
        {
            const auto message = process.readAllStandardError().trimmed();
            throw std::runtime_error(message.isEmpty() ? "The CAD preview could not be generated."
                                                       : message.constData());
        }
        return QJsonDocument::fromJson(data.readAll()).object();
    }

    namespace
    {
        void checkCancellation()
        {
            if (QThread::currentThread()->isInterruptionRequested())
            {
                throw std::runtime_error("CAD conversion cancelled.");
            }
        }

        QJsonObject splitShells(const QJsonObject &part, const QString &baseDirectory, const QTemporaryDir &temporary)
        {
            if (!temporary.isValid())
            {
                throw std::runtime_error(temporary.errorString().toStdString());
            }
            const auto params = part["params"].toObject();
            if (params["type"] != "CADPart")
            {
                throw std::runtime_error("Select a CAD part to convert.");
            }
            const auto region = previewMesh(readPreview(previewRequest(part, baseDirectory)));
            checkCancellation();
            if (!region.mesh || !region.mesh->GetNumberOfPolys())
            {
                throw std::runtime_error("No CAD solid to convert.");
            }
            vtkNew<vtkCleanPolyData> clean;
            clean->SetInputData(region.mesh);
            vtkNew<vtkPolyDataConnectivityFilter> components;
            components->SetInputConnection(clean->GetOutputPort());
            components->SetExtractionModeToAllRegions();
            components->Update();
            const int count = components->GetNumberOfExtractedRegions();
            if (!count)
            {
                throw std::runtime_error("No connected CAD shells found.");
            }
            components->SetExtractionModeToSpecifiedRegions();
            struct Shell
            {
                vtkSmartPointer<vtkPolyData> mesh;
                double volume;
            };
            std::vector<Shell> shells;
            for (int i = 0; i < count; ++i)
            {
                checkCancellation();
                components->InitializeSpecifiedRegionList();
                components->AddSpecifiedRegion(i);
                vtkNew<vtkCleanPolyData> compact;
                compact->SetInputConnection(components->GetOutputPort());
                vtkNew<vtkFeatureEdges> edges;
                edges->SetInputConnection(compact->GetOutputPort());
                edges->FeatureEdgesOff();
                edges->ManifoldEdgesOff();
                edges->BoundaryEdgesOn();
                edges->NonManifoldEdgesOn();
                edges->Update();
                if (edges->GetOutput()->GetNumberOfCells())
                {
                    throw std::runtime_error("CAD conversion requires closed manifold shells.");
                }
                vtkNew<vtkPolyDataNormals> normals;
                normals->SetInputConnection(compact->GetOutputPort());
                normals->SplittingOff();
                normals->ConsistencyOn();
                normals->AutoOrientNormalsOn();
                normals->ComputeCellNormalsOn();
                vtkNew<vtkMassProperties> mass;
                mass->SetInputConnection(normals->GetOutputPort());
                mass->Update();
                if (!(mass->GetVolume() > 0.))
                {
                    throw std::runtime_error("A CAD shell has zero volume.");
                }
                shells.push_back({normals->GetOutput(), mass->GetVolume()});
            }
            std::ranges::stable_sort(shells, std::greater<>(), &Shell::volume);
            vtkNew<vtkImplicitPolyDataDistance> distance;
            distance->SetInput(shells.front().mesh);
            for (size_t i = 1; i < shells.size(); ++i)
            {
                auto &cavity = shells[i].mesh;
                for (vtkIdType j = 0; j < cavity->GetNumberOfPoints(); ++j)
                {
                    if (j % 1024 == 0)
                    {
                        checkCancellation();
                    }
                    double point[3];
                    cavity->GetPoint(j, point);
                    if (!(distance->EvaluateFunction(point) < 0.))
                    {
                        throw std::runtime_error("All cavities must lie inside one exterior shell.");
                    }
                }
                // A solid's boundary points out of the material, into the cavity.
                vtkNew<vtkReverseSense> reverse;
                reverse->SetInputData(cavity);
                reverse->ReverseCellsOn();
                reverse->ReverseNormalsOn();
                reverse->Update();
                cavity = reverse->GetOutput();
            }
            QJsonArray nodes;
            for (const QJsonValue child : part["children"].toArray())
            {
                if (child["kind"] == "instance")
                {
                    nodes.append(child);
                }
            }
            for (size_t i = 0; i < shells.size(); ++i)
            {
                checkCancellation();
                const auto name = "surface_" + QString::number(i);
                const auto path = temporary.filePath(name + ".stl");
                vtkNew<vtkSTLWriter> writer;
                writer->SetFileName(path.toUtf8().constData());
                writer->SetFileTypeToBinary();
                writer->SetInputData(shells[i].mesh);
                if (!writer->Write() || writer->GetErrorCode())
                {
                    throw std::runtime_error("Cannot write an STL boundary.");
                }
                nodes.append(QJsonObject{
                    {"kind", "surface"},
                    {"name", name},
                    {"children", QJsonArray{}},
                    {"params", QJsonObject{{"type", "mesh_surface"}, {"path_stl", path}, {"is_updatable", false}}}});
            }
            return {{"kind", "part"},
                    {"name", part["name"]},
                    {"children", nodes},
                    {"params", QJsonObject{{"type", "BoundaryPart"},
                                           {"exterior_surface", "surface_0_All"},
                                           {"fea_seed_size", params["mesh_size"]},
                                           {"mesh_order", params["mesh_order"].toInt(1)}}}};
        }

        QJsonObject commitShells(QJsonObject part, const QString &assetDirectory)
        {
            QDir assets(assetDirectory);
            if (assetDirectory.isEmpty() || !assets.mkpath("."))
            {
                throw std::runtime_error("Cannot create the STL folder.");
            }
            auto prefix =
                part["name"].toString().trimmed().replace(QRegularExpression(R"([<>:"/\\|?*\x00-\x1f])"), "_");
            prefix.remove(QRegularExpression("[. ]+$"));
            if (prefix.isEmpty())
            {
                prefix = "problem";
            }
            static const QRegularExpression reserved(R"(^(CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|(?:COM|LPT)[1-9¹²³])$)",
                                                     QRegularExpression::CaseInsensitiveOption);
            if (reserved.match(prefix.section('.', 0, 0).trimmed()).hasMatch())
            {
                prefix.prepend('_');
            }

            // Rename on the target filesystem only. Until every rename succeeds, temporary files
            // own their final paths and automatically roll back this transaction on failure.
            std::vector<std::unique_ptr<QTemporaryFile>> created;
            auto nodes = part["children"].toArray();
            for (qsizetype i = 0; i < nodes.size(); ++i)
            {
                auto node = nodes.at(i).toObject();
                if (node["kind"] != "surface")
                {
                    continue;
                }
                auto params = node["params"].toObject();
                QFile source(params["path_stl"].toString());
                if (!source.open(QIODevice::ReadOnly))
                {
                    throw std::runtime_error(source.errorString().toStdString());
                }
                const auto data = source.readAll();
                if (data.isEmpty() || source.error() != QFile::NoError)
                {
                    throw std::runtime_error("Cannot read the saved STL boundary.");
                }
                const auto digest = QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().left(16);
                const auto path = assets.absoluteFilePath(prefix + "_" + node["name"].toString() + "_" +
                                                          QString::fromLatin1(digest) + ".stl");
                QFile existing(path);
                if (existing.exists())
                {
                    if (!existing.open(QIODevice::ReadOnly) || existing.readAll() != data)
                    {
                        throw std::runtime_error(("An unrelated file already occupies " + path).toStdString());
                    }
                }
                else
                {
                    auto file = std::make_unique<QTemporaryFile>(assets.filePath(".morphopt-XXXXXX"));
                    if (!file->open() || file->write(data) != data.size() || !file->flush() || !file->rename(path))
                    {
                        throw std::runtime_error(file->errorString().toStdString());
                    }
                    created.push_back(std::move(file));
                }
                params["path_stl"] = path;
                node["params"] = params;
                nodes[i] = node;
            }
            part["children"] = nodes;
            for (const auto &file : created)
            {
                file->setAutoRemove(false);
            }
            return part;
        }
    }

    QJsonObject convertCad(const QJsonObject &part, const QString &baseDirectory, const QString &assetDirectory)
    {
        QTemporaryDir temporary;
        return commitShells(splitShells(part, baseDirectory, temporary), assetDirectory);
    }

    QJsonObject convertCadInteractive(QWidget *parent, const QJsonObject &part, const QString &baseDirectory,
                                      bool chinese)
    {
        const QString title = chinese ? "转换为 BoundaryPart" : "Convert to BoundaryPart";
        QProgressDialog progress(chinese ? "正在拆分 CAD 壳体并生成固定 STL 曲面…"
                                         : "Splitting CAD shells and creating fixed STL surfaces…",
                                 chinese ? "取消" : "Cancel", 0, 0, parent);
        progress.setWindowTitle(title);
        progress.setWindowModality(Qt::ApplicationModal);
        progress.setMinimumDuration(0);
        QTemporaryDir temporary;
        QJsonObject boundary;
        std::exception_ptr error;
        std::unique_ptr<QThread> worker(QThread::create(
            [&, part, baseDirectory]
            {
                try
                {
                    boundary = splitShells(part, baseDirectory, temporary);
                }
                catch (...)
                {
                    error = std::current_exception();
                }
            }));
        QObject::connect(worker.get(), &QThread::finished, &progress, &QDialog::accept);
        worker->start();
        if (progress.exec() != QDialog::Accepted || progress.wasCanceled())
        {
            worker->requestInterruption();
            worker->wait();
            return {};
        }
        worker->wait();
        if (error)
        {
            std::rethrow_exception(error);
        }
        const auto folder = FileDialog::getExistingDirectory(parent, title, {});
        return folder.isEmpty() ? QJsonObject{} : commitShells(boundary, folder);
    }
}
