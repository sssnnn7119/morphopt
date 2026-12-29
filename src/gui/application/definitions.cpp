#include "application/definitions.h"

#include <QDir>
#include <QFileInfo>
#include "utils/platform.h"

namespace morphopt::gui
{
    TaskFile readTask(const QString &path)
    {
        std::string bytes;
        const auto document = model::read(QFileInfo(path).filesystemAbsoluteFilePath(), &bytes);
        return {path, QByteArray::fromStdString(bytes), definition::toQt(document)};
    }

    QJsonObject relocate(QJsonObject document, const QString &base, const QString &destination)
    {
        auto task = definition::fromQt(document);
        model::relocate(task, QDir(base).filesystemAbsolutePath(),
                        destination.isEmpty() ? std::filesystem::path{} : QDir(destination).filesystemAbsolutePath());
        return definition::toQt(task);
    }

    static Json orderedDocument(const QJsonObject &document, const QByteArray &original, const QStringList &steps)
    {
        return model::ordered_document(definition::fromQt(document), {original.constData(), size_t(original.size())},
                                       definition::toStrings(steps));
    }

    QByteArray taskSource(const QJsonObject &document, const QByteArray &original, const QStringList &steps,
                          const QString &previewDirectory)
    {
        auto task = orderedDocument(document, original, steps);
        if (!previewDirectory.isEmpty())
        {
            task = model::preview_document(std::move(task), QDir(previewDirectory).filesystemAbsolutePath());
        }
        return QByteArray::fromStdString(model::serialize(task));
    }

    void writeJson(const QString &path, const QJsonObject &document, const QByteArray &original,
                   const QStringList &steps)
    {
        model::write(QFileInfo(path).filesystemAbsoluteFilePath(), orderedDocument(document, original, steps));
    }

    TaskBundle collectAssets(const QJsonObject &document, const QString &base, const QString &destination,
                             AssetScope scope)
    {
        auto doc = definition::fromQt(document);
        const auto bundle = model::collect_assets(
            doc, QDir(base).filesystemAbsolutePath(),
            destination.isEmpty() ? std::filesystem::path{} : QDir(destination).filesystemAbsolutePath(), scope);
        TaskBundle result{definition::toQt(bundle.document), {}};
        for (const auto &asset : bundle.assets)
        {
            const auto name = QString::fromStdString(asset.name);
            result.assets.append({name, QString::fromStdString(detail::utf8(asset.source)),
                                  QFileInfo(name).suffix().toLower(), QByteArray::fromStdString(asset.bytes()),
                                  definition::strings(asset.references), definition::toQt(doc.at(asset.owner))});
        }
        return result;
    }

    QJsonObject exportTask(const QString &path, const QJsonObject &document, const QString &base,
                           const QByteArray &original, const QStringList &steps, AssetScope scope)
    {
        return definition::toQt(model::save(orderedDocument(document, original, steps),
                                            QDir(base).filesystemAbsolutePath(),
                                            QFileInfo(path).filesystemAbsoluteFilePath(), scope));
    }
}

namespace morphopt::gui::definition
{
    std::pair<QJsonObject, QStringList> importDocument(const QJsonObject &document, bool chinese)
    {
        const auto [task, notices] = model::import_document(fromQt(document), chinese);
        return {toQt(task), strings(notices)};
    }
}
