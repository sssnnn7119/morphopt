#include "analysis_export.h"

#include "application/definitions.h"
#include "application/kernel.h"
#include "postprocess/fea_archive.h"
#include "widgets/file_dialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QThread>
#include <QSet>
#include <QVBoxLayout>

#include <zip.h>

#include <algorithm>
#include <cstring>
#include <utility>
#include <array>
#include <memory>
#include <optional>
#include <stdexcept>

namespace morphopt::gui
{
    namespace
    {
        struct Location
        {
            QString key;
            QString suffix;
            QString chinese;
            QString english;
            QByteArrayList identifiers;
        };

        const std::array<Location, 3> locations{{{"nodes", ".csv", "节点", "Nodes", {"instance", "node_id"}},
                                                 {"reference_points",
                                                  ".reference_points.csv",
                                                  "参考点",
                                                  "Reference points",
                                                  {"reference_point_id", "reference_point"}},
                                                 {"elements",
                                                  ".elements.csv",
                                                  "单元／高斯点",
                                                  "Elements / integration points",
                                                  {"instance", "element_block", "element_id", "integration_point"}}}};

        struct Field
        {
            int location;
            QString key;
            QString chinese;
            QString english;
            QByteArrayList columns;
        };

        const QList<Field> fields{
            {0, "coordinates", "原始节点坐标 X、Y、Z", "Reference node coordinates X, Y, Z", {"X", "Y", "Z"}},
            {0,
             "displacement",
             "节点位移 U1、U2、U3 及模长 U",
             "Nodal displacement U1, U2, U3 and magnitude U",
             {"U1", "U2", "U3", "U"}},
            {0, "deformed_coordinates", "变形后节点坐标 x、y、z", "Deformed node coordinates x, y, z", {"x", "y", "z"}},
            {1, "rp_coordinates", "参考点原始坐标 X、Y、Z", "Reference-point coordinates X, Y, Z", {"X", "Y", "Z"}},
            {1,
             "rp_displacement",
             "参考点位移 U1、U2、U3 及模长 U",
             "Reference-point displacement U1, U2, U3 and magnitude U",
             {"U1", "U2", "U3", "U"}},
            {1,
             "rp_rotation",
             "参考点转角向量 UR1、UR2、UR3 及模长 UR（rad）",
             "Reference-point rotation vector UR1, UR2, UR3 and magnitude UR (rad)",
             {"UR1", "UR2", "UR3", "UR"}},
            {1,
             "rp_deformed_coordinates",
             "参考点变形后坐标 x、y、z",
             "Deformed reference-point coordinates x, y, z",
             {"x", "y", "z"}},
            {2,
             "element_coordinates",
             "单元节点平均坐标 CX、CY、CZ",
             "Element node-average coordinates CX, CY, CZ",
             {"CX", "CY", "CZ"}},
            {2, "gauss_coordinates", "高斯点坐标 X、Y、Z", "Integration-point coordinates X, Y, Z", {"X", "Y", "Z"}},
            {2,
             "energy",
             "高斯点应变能密度与应变能",
             "Integration-point strain energy density and energy",
             {"strain_energy_density", "reference_volume", "strain_energy"}},
            {2,
             "stress",
             "高斯点 Cauchy 应力与 Mises 应力",
             "Integration-point Cauchy and von Mises stress",
             {"S11", "S22", "S33", "S12", "S13", "S23", "S_Mises"}},
            {2,
             "strain",
             "高斯点 Green–Lagrange 应变",
             "Integration-point Green–Lagrange strain",
             {"E11", "E22", "E33", "E12", "E13", "E23"}}};

        void require(bool p_ok, const QString &p_error)
        {
            if (!p_ok)
            {
                throw std::runtime_error(p_error.toStdString());
            }
        }

        bool portable(const QString &p_name)
        {
            static const QRegularExpression invalid(R"([<>:"/\\|?*\x00-\x1f])");
            static const QRegularExpression reserved(R"(^(CON|AUX|PRN|NUL|CONIN\$|CONOUT\$|(?:COM|LPT)[1-9¹²³])$)",
                                                     QRegularExpression::CaseInsensitiveOption);
            return !p_name.isEmpty() && p_name == p_name.trimmed() && !p_name.endsWith('.') &&
                   !p_name.contains(invalid) && !p_name.section('.', 0, 0).trimmed().contains(reserved);
        }

        /// Read an RFC 4180 row without losing quoting in instance and block names.
        QByteArrayList readRow(QFile &p_file)
        {
            QByteArrayList cells;
            QByteArray cell;
            bool quoted = false;
            do
            {
                const auto line = p_file.readLine();
                require(!line.isEmpty(), p_file.errorString());
                for (char ch : line)
                {
                    if (ch == '"')
                    {
                        quoted = !quoted;
                    }
                    if (!quoted && ch == ',')
                    {
                        cells.append(cell);
                        cell.clear();
                    }
                    else if (quoted || (ch != '\r' && ch != '\n'))
                    {
                        cell += ch;
                    }
                }
            } while (quoted);
            cells.append(cell);
            return cells;
        }

        /// Serialize typed, one-dimensional NumPy columns. Metadata is a scalar Unicode array.
        struct Column
        {
            QByteArray name;
            QByteArray type;
            QByteArray bytes;
            QList<QString> strings;

            explicit Column(const QByteArray &p_name) : name(p_name)
            {
                if (name == "instance" || name == "element_block" || name == "reference_point" ||
                    name == "__metadata__")
                {
                    type = "<U";
                }
                else if (name.endsWith("_id") || name == "integration_point")
                {
                    type = "<i8";
                }
                else
                {
                    type = "<f8";
                }
            }

            void append(const QByteArray &p_value)
            {
                if (type == "<U")
                {
                    strings.append(QString::fromUtf8(
                        p_value.startsWith('"') ? p_value.mid(1, p_value.size() - 2).replace("\"\"", "\"") : p_value));
                    return;
                }
                bool ok;
                if (type == "<i8")
                {
                    const auto number = p_value.toLongLong(&ok);
                    bytes.append(reinterpret_cast<const char *>(&number), sizeof(number));
                }
                else
                {
                    const auto number = p_value.toDouble(&ok);
                    bytes.append(reinterpret_cast<const char *>(&number), sizeof(number));
                }
                require(ok, "Invalid number in " + QString::fromUtf8(name));
            }

            void encode(qsizetype p_rows)
            {
                if (type == "<U")
                {
                    qsizetype width = 1;
                    for (const auto &text : std::as_const(strings))
                    {
                        width = std::max(width, text.toUcs4().size());
                    }
                    type += QByteArray::number(width);
                    bytes.resize(strings.size() * width * 4, 0);
                    for (qsizetype i = 0; i < strings.size(); ++i)
                    {
                        const auto points = strings.at(i).toUcs4();
                        std::memcpy(bytes.data() + 4 * i * width, points.constData(), points.size() * 4);
                    }
                    strings.clear();
                }
                const auto shape = name == "__metadata__" ? QByteArray() : QByteArray::number(p_rows) + ",";
                QByteArray header = "{'descr': '" + type + "', 'fortran_order': False, 'shape': (" + shape + "), }";
                header += QByteArray(63 - (10 + header.size()) % 64, ' ') + '\n';
                QByteArray prefix("\x93NUMPY\x01\0", 8);
                prefix += char(header.size() & 255);
                prefix += char(header.size() >> 8);
                bytes.prepend(prefix + header);
            }
        };

        /// Publish the ZIP only after the compressed arrays are complete.
        void saveNpz(QSaveFile &p_file, QList<Column> p_columns, qsizetype p_rows, const QJsonObject &p_metadata)
        {
            p_columns.emplaceBack("__metadata__")
                .strings.append(QString::fromUtf8(QJsonDocument(p_metadata).toJson(QJsonDocument::Compact)));
            QTemporaryDir folder;
            require(folder.isValid(), folder.errorString());
            const auto path = folder.filePath("table.npz");
            std::unique_ptr<zip_t, decltype(&zip_discard)> archive(
                zip_open(path.toUtf8().constData(), ZIP_CREATE | ZIP_TRUNCATE, nullptr), zip_discard);
            require(bool(archive), "Cannot create NPZ archive");
            for (auto &column : p_columns)
            {
                column.encode(p_rows);
                auto source = zip_source_buffer(archive.get(), column.bytes.constData(), column.bytes.size(), 0);
                require(source != nullptr, zip_strerror(archive.get()));
                if (zip_file_add(archive.get(), (column.name + ".npy").constData(), source, 0) < 0)
                {
                    zip_source_free(source);
                    throw std::runtime_error(zip_strerror(archive.get()));
                }
            }
            require(zip_close(archive.get()) == 0, "Cannot finish NPZ archive");
            archive.release();
            QFile input(path);
            require(input.open(QIODevice::ReadOnly), input.errorString());
            while (!input.atEnd())
            {
                const auto bytes = input.read(1024 * 1024);
                require(!bytes.isEmpty() && p_file.write(bytes) == bytes.size(), p_file.errorString());
            }
        }
    }

    AnalysisExport::AnalysisExport(QWidget *p_parent) : QGroupBox(p_parent)
    {
        auto layout = new QVBoxLayout(this);
        auto row = new QHBoxLayout;
        m_label = new QLabel;
        row->addWidget(m_label);
        m_location = new QComboBox;
        m_location->setObjectName("exportLocation");
        for (const auto &location : locations)
        {
            m_location->addItem(location.english, location.key);
        }
        row->addWidget(m_location, 1);
        layout->addLayout(row);
        for (const auto &field : fields)
        {
            auto check = new QCheckBox;
            check->setObjectName(field.key);
            check->setChecked(true);
            layout->addWidget(check);
            m_fields.append(check);
        }
        m_notice = new QLabel;
        m_notice->setProperty("textRole", "muted");
        m_notice->setWordWrap(true);
        layout->addWidget(m_notice);
        m_data = new QPushButton;
        m_data->setObjectName("exportFields");
        layout->addWidget(m_data);
        m_hint = new QLabel;
        m_hint->setProperty("textRole", "muted");
        m_hint->setWordWrap(true);
        layout->addWidget(m_hint);
        m_native = new QPushButton;
        m_native->setObjectName("exportNative");
        layout->addWidget(m_native);
        connect(m_location, &QComboBox::currentIndexChanged, this, &AnalysisExport::updateFields);
        connect(m_data, &QPushButton::clicked, this, &AnalysisExport::chooseTable);
        connect(m_native, &QPushButton::clicked, this, &AnalysisExport::chooseBundle);
        setLanguage(false);
    }

    void AnalysisExport::setLanguage(bool p_chinese)
    {
        m_chinese = p_chinese;
        setTitle(p_chinese ? "结果数据导出" : "Result data export");
        m_label->setText(p_chinese ? "导出位置" : "Export location");
        for (int i = 0; i < 3; ++i)
        {
            m_location->setItemText(i, p_chinese ? locations[i].chinese : locations[i].english);
        }
        for (int i = 0; i < fields.size(); ++i)
        {
            m_fields[i]->setText(p_chinese ? fields[i].chinese : fields[i].english);
        }
        m_hint->setText(
            p_chinese
                ? "所选物理量按编号向右合并到一个文件。节点和参考点每行一个点；单元有高斯点时每行一个高斯点。没有高斯点"
                  "的单元仅输出单元数据。坐标和张量采用全局坐标轴，编号从 1 开始；参考点转角向量单位为 rad。"
                : "Selected quantities become columns in one file. Nodes and reference points use one row per point, "
                  "elements with integration points use one row per integration point. Elements without integration "
                  "points contain only element data. Global axes and 1-based identifiers are used. Reference-point "
                  "rotation vectors are in radians.");
        m_data->setText(p_chinese ? "导出所选数据…" : "Export selected data…");
        m_native->setText(p_chinese ? "导出模型与全部结果（TorchFEA）…" : "Export model and all results (TorchFEA)…");
        m_native->setToolTip(
            p_chinese ? "导出当前迭代的一份模型、全部原工况及已完成的有限元结果。指定前缀后，文件命名为“前缀_femodel."
                        "tfea”“前缀_case0.tres”“前缀_analysis1.tres”等；各结果的载荷参数保存在结果中。"
                      : "Export one iteration model, all original cases and completed analyses. Choose a prefix for "
                        "prefix_femodel.tfea, prefix_case0.tres, prefix_analysis1.tres, etc. Each result retains its "
                        "load parameters.");
        updateFields();
    }

    void AnalysisExport::setResult(const QString &p_folder, int p_step, const QString &p_output, const QString &p_case,
                                   const QJsonObject &report)
    {
        if (m_folder != p_folder || m_step != p_step)
        {
            m_analyses.clear();
        }
        m_folder = p_folder;
        m_step = p_step;
        m_output = p_output;
        m_case = p_case;
        m_archive = p_output.isEmpty() ? QJsonObject{} : report["archive"].toObject();
        updateFields();
    }

    void AnalysisExport::setAnalyses(const QStringList &p_prefixes)
    {
        m_analyses = p_prefixes;
    }

    void AnalysisExport::updateFields()
    {
        const auto index = m_location->currentIndex();
        QFile file(m_output + locations[index].suffix);
        const bool deferred = !m_archive.isEmpty();
        const bool loaded = deferred || (!m_output.isEmpty() && file.open(QIODevice::ReadOnly));
        const auto columns = file.isOpen() ? file.readLine().trimmed().split(',') : QByteArrayList{};
        const bool rows = deferred ? m_archive[locations[index].key].toBool() : loaded && !file.atEnd();
        for (int i = 0; i < fields.size(); ++i)
        {
            const auto &field = fields[i];
            const bool available = !loaded || (rows && (deferred || columns.contains(field.columns.front())));
            m_fields[i]->setVisible(index == field.location && available);
            m_fields[i]->setEnabled(available);
        }
        m_notice->setText(
            index == 1
                ? (m_chinese ? "当前模型没有可导出的参考点。" : "The current model has no reference points to export.")
                : (m_chinese ? "当前模型没有可用的高斯点数据，仅提供单元数据。"
                             : "This model has no available integration-point data. Only element data is offered."));
        const bool gauss = deferred || columns.contains("integration_point");
        m_notice->setVisible(loaded && ((index == 1 && !rows) || (index == 2 && (!rows || !gauss))));
        m_data->setEnabled(rows);
        m_native->setEnabled(!m_folder.isEmpty() &&
                             QFileInfo(QDir(m_folder).filePath(QString("femodel_%1.tfea").arg(m_step))).isFile());
    }

    /// A worker reads an immutable selection, never a live editor or tree item.
    struct AnalysisExport::Request
    {
        QString m_folder, m_output, m_case;
        QJsonObject archive;
        QStringList m_analyses;
        int m_step, index;
        bool m_chinese;
        QSet<QString> selected;
        void writeTable(const QString &p_path) const;
        QString writeBundle(const QString &p_directory, const QString &p_name) const;
    };

    AnalysisExport::Request AnalysisExport::selection() const
    {
        Request result{m_folder,  m_output, m_case, m_archive, m_analyses, m_step, m_location->currentIndex(),
                       m_chinese, {}};
        for (auto *field : m_fields)
        {
            if (field->isChecked() && field->isEnabled())
            {
                result.selected.insert(field->objectName());
            }
        }
        return result;
    }

    void AnalysisExport::writeTable(const QString &path) const
    {
        selection().writeTable(path);
    }
    QString AnalysisExport::writeBundle(const QString &directory, const QString &name) const
    {
        return selection().writeBundle(directory, name);
    }

    void AnalysisExport::Request::writeTable(const QString &p_path) const
    {
        const auto &location = locations[index];
        std::optional<QTemporaryDir> workspace;
        QFile input(m_output + location.suffix);
        if (!archive.isEmpty())
        {
            // Keep the cached mesh immutable. Canceling the export discards only these temporary files.
            const auto verify = [&]
            {
                require(fea::sourceStamp(archive) == archive["stamp"].toString(),
                        m_chinese ? "模型或结果文件已更改，请重新加载后再导出。"
                                  : "The model or result changed. Reload the iteration before exporting.");
            };
            verify();
            workspace.emplace();
            require(workspace->isValid(), workspace->errorString());
            const auto path = workspace->filePath("request.json");
            const auto prefix = workspace->filePath("table");
            auto request = archive;
            request["table"] = location.key;
            writeJson(path, request);
            QProcess worker;
            worker.start(desktopExecutable(), {"--worker", "analyze", path, prefix});
            if (!worker.waitForStarted())
            {
                throw std::runtime_error(worker.errorString().toStdString());
            }
            while (worker.state() != QProcess::NotRunning)
            {
                if (QThread::currentThread()->isInterruptionRequested())
                {
                    worker.kill();
                    worker.waitForFinished();
                    return;
                }
                worker.waitForFinished(100);
            }
            const auto error = kernelText(worker.readAllStandardError()).trimmed();
            require(worker.exitStatus() == QProcess::NormalExit && worker.exitCode() == 0,
                    error.isEmpty() ? worker.errorString() : error);
            verify();
            input.setFileName(prefix + location.suffix);
        }
        require(input.open(QIODevice::ReadOnly), input.errorString());
        const auto header = readRow(input);
        auto names = location.identifiers;
        if (index == 2 && !header.contains("integration_point"))
        {
            names.removeLast();
        }
        QJsonArray selection;
        for (int i = 0; i < fields.size(); ++i)
        {
            const auto &field = fields[i];
            if (index == field.location && selected.contains(field.key))
            {
                names.append(field.columns);
                selection.append(QJsonObject{{"key", field.key}, {"description", field.english}});
            }
        }
        require(!selection.isEmpty(), m_chinese ? "请至少选择一种导出数据。" : "Select at least one result field.");
        const bool npz = p_path.endsWith(".npz", Qt::CaseInsensitive);
        QList<int> indices;
        QList<Column> columns;
        QJsonArray titles;
        for (const auto &name : std::as_const(names))
        {
            const auto column = header.indexOf(name);
            require(column >= 0, "Missing field " + QString::fromUtf8(name));
            indices.append(column);
            titles.append(QString::fromUtf8(name));
            if (npz)
            {
                columns.emplaceBack(name);
            }
        }
        QSaveFile output(p_path);
        require(output.open(QIODevice::WriteOnly), output.errorString());
        const auto write = [&](const QByteArrayList &row)
        {
            const auto contents = row.join(',') + "\r\n";
            require(output.write(contents) == contents.size(), output.errorString());
        };
        if (!npz)
        {
            write(names);
        }
        qsizetype rows = 0;
        while (!input.atEnd())
        {
            if ((rows & 1023) == 0 && QThread::currentThread()->isInterruptionRequested())
            {
                return;
            }
            const auto row = readRow(input);
            require(row.size() == header.size(), "Incomplete result table");
            QByteArrayList selected;
            for (int i = 0; i < indices.size(); ++i)
            {
                const auto &value = row[indices[i]];
                if (npz)
                {
                    columns[i].append(value);
                }
                else
                {
                    selected.append(value);
                }
            }
            if (!npz)
            {
                write(selected);
            }
            ++rows;
        }
        if (npz)
        {
            const auto number = m_analyses.indexOf(m_output) + 1;
            QJsonObject source{{"folder", QDir(m_folder + "/../..").absolutePath()},
                               {"iteration", m_step},
                               {"case", m_case},
                               {"result_type", number ? "finite_element" : "original"},
                               {"result_id", number ? QString("analysis_%1").arg(number) : "original_" + m_case}};
            if (number)
            {
                source["analysis_number"] = int(number);
                source["created_at"] = QFileInfo(m_output + ".tres").lastModified().toString(Qt::ISODateWithMs);
            }
            const QJsonObject metadata{{"schema_version", 2},
                                       {"location", location.key},
                                       {"units", "model consistent units"},
                                       {"index_base", 1},
                                       {"coordinate_frame", "global assembly axes"},
                                       {"step", m_case},
                                       {"source", source},
                                       {"fields", selection},
                                       {"columns", titles}};
            saveNpz(output, std::move(columns), rows, metadata);
        }
        if (!QThread::currentThread()->isInterruptionRequested())
        {
            require(output.commit(), output.errorString());
        }
    }

    QString AnalysisExport::Request::writeBundle(const QString &p_directory, const QString &p_name) const
    {
        require(portable(p_name), m_chinese ? "请输入有效的文件名前缀。" : "Enter a valid filename prefix.");
        QDir destination(p_directory);
        QTemporaryDir staging(destination.filePath(".morphopt-XXXXXX"));
        require(staging.isValid(), staging.errorString());
        const auto copy = [&](const QString &source, const QString &name)
        {
            require(!QThread::currentThread()->isInterruptionRequested(), "Export canceled");
            require(portable(name), "Invalid export filename");
            QFile file(source);
            if (!file.copy(staging.filePath(name)))
            {
                throw std::runtime_error(file.errorString().toStdString());
            }
        };
        const auto model = p_name + "_femodel.tfea";
        const QDir folder(m_folder);
        copy(folder.filePath(QString("femodel_%1.tfea").arg(m_step)), model);
        QFile list(folder.filePath("load_cases.json"));
        QJsonArray cases;
        if (list.exists())
        {
            require(list.open(QIODevice::ReadOnly), list.errorString());
            cases = QJsonDocument::fromJson(list.readAll()).array();
        }
        QJsonArray records;
        for (const auto entry : cases)
        {
            const auto name = entry.toString();
            const auto file = folder.filePath(QString("result_%1_iter_%2.tres").arg(name).arg(m_step));
            if (!QFileInfo(file).isFile())
            {
                continue;
            }
            const auto target = p_name + "_case" + name + ".tres";
            copy(file, target);
            records.append(QJsonObject{{"key", "original_" + name},
                                       {"model", model},
                                       {"result", target},
                                       {"case", name},
                                       {"analysis_number", QJsonValue::Null},
                                       {"created_at", QJsonValue::Null}});
        }
        auto analyses = m_analyses;
        if (!m_output.isEmpty() && !analyses.contains(m_output) && QFileInfo(m_output + ".tres").isFile())
        {
            analyses.append(m_output);
        }
        for (int i = 0; i < analyses.size(); ++i)
        {
            const auto &prefix = analyses[i];
            const auto stem = p_name + "_analysis" + QString::number(i + 1);
            const auto result = prefix + ".tres";
            copy(result, stem + ".tres");
            QFile report(prefix + ".json");
            require(report.open(QIODevice::ReadOnly), report.errorString());
            const auto metadata = QJsonDocument::fromJson(report.readAll()).object();
            const auto name = metadata["case"].toString(metadata["summary"].toString().section("  ·  ", 0, 0));
            auto definition = model;
            // A disabled load changes the model identity. Retain the private definition in that case.
            const auto loads = metadata["loads"].toArray();
            for (const QJsonValue load : loads)
            {
                if (!load["enabled"].toBool(true))
                {
                    definition = stem + ".tfea";
                    copy(prefix + ".tfea", definition);
                    break;
                }
            }
            records.append(QJsonObject{{"key", QString("analysis_%1").arg(i + 1)},
                                       {"model", definition},
                                       {"result", stem + ".tres"},
                                       {"case", name},
                                       {"analysis_number", i + 1},
                                       {"created_at", QFileInfo(result).lastModified().toString(Qt::ISODateWithMs)}});
        }
        const QJsonObject manifest{{"format", "torchfea"},
                                   {"version", 1},
                                   {"source", QDir(m_folder + "/../..").absolutePath()},
                                   {"name", p_name},
                                   {"iteration", m_step},
                                   {"model", model},
                                   {"results", records},
                                   {"restore_work_conditions", true}};
        QSaveFile metadata(staging.filePath(p_name + "_manifest.json"));
        const auto bytes = QJsonDocument(manifest).toJson();
        require(metadata.open(QIODevice::WriteOnly) && metadata.write(bytes) == bytes.size() && metadata.commit(),
                metadata.errorString());
        for (int i = 1;; ++i)
        {
            const auto target = destination.filePath(i == 1 ? p_name : p_name + "_" + QString::number(i));
            if (QFileInfo::exists(target))
            {
                continue;
            }
            if (QThread::currentThread()->isInterruptionRequested())
            {
                return {};
            }
            require(destination.rename(staging.path(), target), "Cannot publish " + target);
            staging.setAutoRemove(false);
            return target;
        }
    }

    void AnalysisExport::chooseTable()
    {
        const auto index = m_location->currentIndex();
        bool selected = false;
        for (int i = 0; i < fields.size(); ++i)
        {
            selected |= fields[i].location == index && m_fields[i]->isEnabled() && m_fields[i]->isChecked();
        }
        if (!selected)
        {
            QMessageBox::information(this, title(),
                                     m_chinese ? "请至少选择一种导出数据。" : "Select at least one result field.");
            return;
        }
        const auto number = m_analyses.indexOf(m_output) + 1;
        const auto key = number ? QString("analysis_%1").arg(number) : "original_" + m_case;
        const auto name = QString("fea_iter_%1_%2_%3").arg(m_step).arg(key, locations[index].key);
        QString format;
        auto path = FileDialog::getSaveFileName(
            this, title(), QDir(m_folder + "/../..").filePath(name),
            m_chinese ? "CSV 表格 (*.csv);;NumPy 数据 (*.npz)" : "CSV table (*.csv);;NumPy data (*.npz)", &format);
        if (path.isEmpty())
        {
            return;
        }
        if (QFileInfo(path).suffix().isEmpty())
        {
            path += format.contains("*.npz") ? ".npz" : ".csv";
        }
        start(path);
    }

    void AnalysisExport::chooseBundle()
    {
        bool ok = false;
        const auto name =
            QInputDialog::getText(this, m_native->text(),
                                  m_chinese ? "文件名前缀（例如 actuator）" : "Filename prefix (for example actuator)",
                                  QLineEdit::Normal, QString("iteration_%1").arg(m_step), &ok)
                .trimmed();
        if (!ok)
        {
            return;
        }
        if (!portable(name))
        {
            QMessageBox::warning(this, m_native->text(),
                                 m_chinese ? "请输入有效的文件名前缀。不能包含路径分隔符、控制字符或保留名称。"
                                           : "Enter a valid filename prefix without path separators, control "
                                             "characters or reserved system names.");
            return;
        }
        const auto directory =
            FileDialog::getExistingDirectory(this, m_native->text(), QDir(m_folder + "/../..").absolutePath());
        if (directory.isEmpty())
        {
            return;
        }
        start(directory, name);
    }

    AnalysisExport::~AnalysisExport()
    {
        cancel(true);
    }

    void AnalysisExport::cancel(bool wait)
    {
        if (m_worker)
        {
            m_worker->requestInterruption();
            if (wait)
            {
                m_worker->wait();
            }
        }
    }

    void AnalysisExport::start(const QString &path, const QString &name)
    {
        if (busy())
        {
            return;
        }
        struct Result
        {
            QString destination, error;
            bool canceled = false;
        };
        auto result = std::make_shared<Result>();
        m_worker = QThread::create(
            [path, name, result, request = selection()]
            {
                try
                {
                    if (name.isEmpty())
                    {
                        request.writeTable(path);
                        result->destination = path;
                    }
                    else
                    {
                        result->destination = request.writeBundle(path, name);
                    }
                }
                catch (const std::exception &e)
                {
                    result->error = QString::fromUtf8(e.what());
                }
                result->canceled = QThread::currentThread()->isInterruptionRequested();
            });
        m_worker->setParent(this);
        connect(m_worker, &QThread::finished, this,
                [this, result]
                {
                    m_worker->wait();
                    m_worker->deleteLater();
                    m_worker = nullptr;
                    emit busyChanged(false);
                    if (result->canceled)
                    {
                        emit failed({});
                    }
                    else if (!result->error.isEmpty())
                    {
                        emit failed(result->error);
                    }
                    else
                    {
                        emit exported(result->destination);
                    }
                });
        m_worker->start();
        emit busyChanged(true);
    }
}
