#include "pinloom/application/DeskGridPdfTarget.h"
#include "pinloom/application/CommandService.h"
#include "pinloom/core/AnchorLocator.h"
#include "pinloom/core/AnchorTarget.h"
#include "pinloom/core/PdfAnnotatedCopy.h"
#include "pinloom/core/SqliteLibraryRepository.h"
#include "pinloom/core/SumatraPdfCommand.h"

#include <QDateTime>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QVariant>
#include <cmath>

namespace Pinloom {
QJsonObject resolveDeskGridPdfTarget(const QJsonObject &parameters, const QString &defaultLibrary)
{
    const QFileInfo pdf(parameters.value("target").toString());
    QFile file(pdf.absoluteFilePath());
    if (!pdf.isAbsolute() || !pdf.isFile() || pdf.suffix().compare("pdf", Qt::CaseInsensitive)
        || !file.open(QIODevice::ReadOnly) || !file.read(1024).contains("%PDF-"))
        return commandError("target_unavailable", "The target must be an absolute path to a readable PDF.", 3);
    const QString path = pdf.canonicalFilePath();
    const QString size = QString::number(pdf.size());
    const QString modified = QString::number(pdf.lastModified().toMSecsSinceEpoch());
    QString library = defaultLibrary;
    QJsonObject position{{"protocol", "pinloom-reader/v1"}, {"method", "page"}, {"page", 1},
                         {"file", path}, {"documentSize", size}, {"documentModifiedMs", modified}};
    if (parameters.contains("locator")) {
        const auto input = parameters.value("locator");
        const auto locator = input.isString() ? QJsonDocument::fromJson(input.toString().toUtf8()).object() : input.toObject();
        library = locator.value("library").toString();
        const auto id = locator.value("anchorId").toString().trimmed();
        const auto resource = locator.value("resourceId");
        if (!QDir::isAbsolutePath(library) || id.isEmpty()
            || (!resource.isUndefined() && (!resource.isString() || resource.toString().trimmed().isEmpty())))
            return commandError("invalid_locator", "A PDF locator requires an absolute library directory and anchorId.", 2);
        QString error;
        const auto record = SqliteLibraryRepository::readActiveAnchorTarget(
            QDir(library).filePath("pinloom.sqlite3"), id, resource.toString(), error);
        if (!record) return commandError("anchor_unavailable", error, 3);
        position.insert("anchorId", record->anchor.id);
        position.insert("resourceId", record->resourceId);
        const auto target = resolveAnchorTarget(record->anchor, {}, record->location);
        if (target.conflictingExplicitTargets || resourceLocationKey(target.value) != resourceLocationKey(path))
            return commandError("target_mismatch", "This anchor belongs to a different PDF.", 3);
        const auto stored = anchorLocatorObject(record->anchor);
        bool validPage = false;
        const double page = stored.value("page").toVariant().toDouble(&validPage);
        if (!validPage || !std::isfinite(page) || page < 1 || page > 1000000 || page != std::floor(page))
            return commandError("invalid_locator", "The PDF anchor contains an invalid page number.", 3);
        const auto located = buildSumatraPdfCommand(record->anchor, record->location);
        if (!located.success()) return commandError("invalid_locator", located.error, 3);
        const auto type = anchorLocatorType(record->anchor);
        const bool text = type == "sumatrapdf.text";
        const bool region = text || type == "sumatrapdf.rect" || type == "pdf.region";
        if (!region && type != "sumatrapdf.page" && type != "pdf.page")
            return commandError("invalid_locator", "This node requires a PDF page or selection anchor.", 3);
        auto doc = stored.value("document").toObject();
        if ((region && stored.value("version").toInt() == 3) || doc.contains("sha256")
            || doc.contains("size") || doc.contains("modifiedMilliseconds")) {
            if (!verifyPdfLocatorDocument(path, doc).isEmpty()
                || (!doc.value("identity").toString().isEmpty() && resourceLocationKey(doc.value("identity").toString()) != resourceLocationKey(path)))
                return commandError("target_changed", "The PDF has changed since capture. Recapture the anchor.", 3);
            position.insert("documentModifiedMs", doc.value("modifiedMilliseconds"));
        }
        position.insert("page", located.command.page);
        if (located.command.zoom > 0) position.insert("zoom", located.command.zoom);
        if (region) {
            if (stored.value("version").toInt() == 3
                && (stored.value("coordinateSpace") != "page-top-left" || stored.value("unit") != "pt"))
                return commandError("invalid_locator", "The PDF selection coordinate space is unsupported.", 3);
            const auto rect = text ? anchorLocatorRegion(record->anchor).value_or(QRectF{}) : located.command.highlightRect;
            if (!rect.isValid()) return commandError("invalid_locator", "The PDF selection is empty.", 3);
            position.insert("rect", QJsonArray{rect.left(), rect.top(), rect.right(), rect.bottom()});
            position.insert("method", text ? "open-text" : "open");
            if (text) {
                position.insert("selection", stored.value("selection"));
                position.insert("text", stored.value("text"));
            }
        }
    }
    const QString root = QDir(library).absolutePath();
    const auto profileKey = QCryptographicHash::hash((root.toCaseFolded() + QChar::Null + path.toCaseFolded()).toUtf8(),
                                                     QCryptographicHash::Sha256).toHex();
    const QDir profiles(QFileInfo(root).isDir() && QFileInfo(root).isWritable() ? root
                        : QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    const QJsonObject result{{"contract", "deskgrid.pinloom/v1"}, {"library", root},
        {"profile", profiles.filePath("deskgrid-reader-profiles/" + QString::fromLatin1(profileKey))},
        {"position", QString::fromUtf8(QJsonDocument(position).toJson(QJsonDocument::Compact))}};
    return {{"protocol", "pinloom-cli/v1"}, {"ok", true}, {"exitCode", 0}, {"result", result}};
}
}
