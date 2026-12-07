#include "pinloom/core/InboxFileCapture.h"
#include "pinloom/core/AnchorTarget.h"

#include "pinloom/core/GlobalIdentity.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace Pinloom {

namespace {

constexpr const char *InboxResourcePrefix = "inbox:file:";

bool containsValueCaseInsensitive(const QStringList &values, const QString &needle)
{
    return std::any_of(values.cbegin(), values.cend(), [&](const QString &value) {
        return value.compare(needle, Qt::CaseInsensitive) == 0;
    });
}

void appendUniqueValue(QStringList &values, const QString &value)
{
    const QString trimmed = value.trimmed();
    if (!trimmed.isEmpty() && !containsValueCaseInsensitive(values, trimmed)) {
        values.append(trimmed);
    }
}

QString cleanTag(QString tag)
{
    tag = tag.trimmed();
    while (tag.startsWith(QLatin1Char('#'))) {
        tag.remove(0, 1);
        tag = tag.trimmed();
    }
    return tag;
}

QStringList cleanedValues(const QStringList &source, bool tags = false)
{
    QStringList values;
    for (const QString &value : source) {
        appendUniqueValue(values, tags ? cleanTag(value) : value);
    }
    return values;
}

void appendRequestedIdentityValues(QStringList &stored, const QStringList &requested)
{
    QSet<QString> preexisting;
    for (const QString &value : std::as_const(stored)) {
        const QString key = normalizedGlobalIdentity(value);
        if (!key.isEmpty()) {
            preexisting.insert(key);
        }
    }
    for (const QString &value : requested) {
        const QString key = normalizedGlobalIdentity(value);
        if (!key.isEmpty() && !preexisting.contains(key)) {
            stored.append(value);
        }
    }
}

QString pathKeyForId(const QString &filePath)
{
    QString key = normalizedInboxFilePath(filePath);
#ifdef Q_OS_WIN
    key = key.toCaseFolded();
#endif
    return key;
}

bool samePath(const QString &left, const QString &right)
{
    const auto a = normalizedInboxFilePath(left), b = normalizedInboxFilePath(right);
    return a == b || resourceLocationKey(a) == resourceLocationKey(b);
}

bool moveFileWithFallback(const QString &source, const QString &destination)
{
    if (QFile::rename(source, destination)) {
        return true;
    }
    if (!QFile::copy(source, destination)) {
        return false;
    }
    if (QFile::remove(source)) {
        return true;
    }
    QFile::remove(destination);
    return false;
}

bool identicalFileContents(const QString &source, const QString &destination)
{
    QFile first(source), second(destination);
    if (!first.open(QIODevice::ReadOnly) || !second.open(QIODevice::ReadOnly)
        || first.size() != second.size()) return false;
    QCryptographicHash a(QCryptographicHash::Sha256), b(QCryptographicHash::Sha256);
    return a.addData(&first) && b.addData(&second) && a.result() == b.result();
}

ResourceKind resourceKindForPath(const QFileInfo &info)
{
    if (info.isDir()) {
        return ResourceKind::Folder;
    }
    return info.suffix().compare(QStringLiteral("pdf"), Qt::CaseInsensitive) == 0
        ? ResourceKind::Pdf
        : ResourceKind::File;
}

} // namespace

bool InboxFileSaveResult::success() const
{
    return ok;
}

QString normalizedInboxFilePath(const QString &filePath)
{
    const QString trimmed = filePath.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }

    QString path = QDir::isAbsolutePath(trimmed) ? trimmed : QFileInfo(trimmed).absoluteFilePath();
    path = QDir::cleanPath(path);
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return path;
}

QString inboxResourceIdForPath(const QString &filePath)
{
    const QString key = pathKeyForId(filePath);
    if (key.isEmpty()) {
        return {};
    }

    const QByteArray digest =
        QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("%1%2").arg(QString::fromLatin1(InboxResourcePrefix),
                                      QString::fromLatin1(digest.left(32)));
}

bool isInboxResourceId(const QString &resourceId)
{
    return resourceId.startsWith(QString::fromLatin1(InboxResourcePrefix), Qt::CaseInsensitive);
}

std::optional<Resource> findFileResource(const ILibraryRepository &repository, const QString &filePath)
{
    auto known = repository.findResource(inboxResourceIdForPath(filePath));
    if (known && !samePath(localPathFromAnchorTarget(known->location), filePath)) known.reset();
    if (known && !known->deleted) return known;
    const QString key = pathKeyForId(filePath);
    if (key.isEmpty()) return std::nullopt;
    QString activeId;
    QString deletedId;
    for (const auto &location : repository.resourceLocations()) {
        const QString path = localPathFromAnchorTarget(location.location);
        if (!QDir::isAbsolutePath(path) || pathKeyForId(path) != key || !samePath(path, filePath)) continue;
        QString &match = location.deleted ? deletedId : activeId;
        if (match.isEmpty() || location.resourceId < match) match = location.resourceId;
    }
    if (!activeId.isEmpty()) return repository.findResource(activeId);
    if (known || deletedId.isEmpty()) return known;
    return repository.findResource(deletedId);
}

bool isInboxResource(const Resource &resource)
{
    return isInboxResourceId(resource.id)
        || (resource.explicitlyRetained && QDir::isAbsolutePath(localPathFromAnchorTarget(resource.location)));
}

QString defaultInboxFileName(const QString &filePath)
{
    const QFileInfo info(filePath.trimmed());
    const QString baseName = info.isDir()
        ? info.fileName().trimmed()
        : info.completeBaseName().trimmed();
    if (!baseName.isEmpty()) {
        return baseName;
    }
    const QString fileName = info.fileName().trimmed();
    if (!fileName.isEmpty()) {
        return fileName;
    }
    return normalizedInboxFilePath(filePath);
}

QString managedInboxFilePath(const QString &filePath, const QString &managedLibraryDirectory)
{
    const QString source = normalizedInboxFilePath(filePath);
    const QString managedRoot = normalizedInboxFilePath(managedLibraryDirectory);
    const QFileInfo sourceInfo(source);
    if (source.isEmpty() || managedRoot.isEmpty() || !sourceInfo.isFile()) {
        return {};
    }
    const QByteArray digest =
        QCryptographicHash::hash(pathKeyForId(source).toUtf8(), QCryptographicHash::Sha256).toHex();
    return normalizedInboxFilePath(
        QDir(managedRoot).filePath(QStringLiteral("files/%1/%2")
                                      .arg(QString::fromLatin1(digest.left(16)), sourceInfo.fileName())));
}

QString inboxFileSaveRequestError(const InboxFileSaveRequest &request)
{
    const QString normalizedPath = normalizedInboxFilePath(request.filePath);
    if (normalizedPath.isEmpty()) {
        return QStringLiteral("Inbox file path is required");
    }

    const QFileInfo info(normalizedPath);
    if (!info.exists()) {
        return QStringLiteral("Inbox item does not exist");
    }
    if (!info.isFile() && !info.isDir()) {
        return QStringLiteral("Inbox supports files and folders only");
    }
    if (info.isDir() && request.mode != InboxFileArchiveMode::Link) {
        return QStringLiteral("Folders can only remain in their original location");
    }
    if (!request.anchorName.trimmed().isEmpty() && !info.isFile())
        return QStringLiteral("A file anchor requires a regular file");
    if (request.mode != InboxFileArchiveMode::Link
        && managedInboxFilePath(normalizedPath, request.managedLibraryDirectory).isEmpty()) {
        return QStringLiteral("A managed Pinloom library directory is required");
    }

    return {};
}

Resource preparedInboxResource(const ILibraryRepository &repository, const std::optional<Resource> &existing,
                               const InboxFileSaveRequest &request, const QString &storedPath)
{
    Resource resource = existing.value_or(Resource{});
    if (!existing) {
        const auto baseId = inboxResourceIdForPath(storedPath);
        resource.id = baseId;
        // Relinking keeps the old identity. A new item at the vacated path needs its own ID.
        for (int suffix = 2; repository.findResource(resource.id); ++suffix)
            resource.id = baseId + QLatin1Char(':') + QString::number(suffix);
        resource.kind = resourceKindForPath(QFileInfo(storedPath));
        resource.location = storedPath;
    }
    if (!request.name.trimmed().isEmpty()) resource.title = request.name;
    else if (resource.title.trimmed().isEmpty()) resource.title = defaultInboxFileName(storedPath);
    if (request.replaceMetadata) {
        resource.aliases.clear();
        resource.tags.clear();
    }
    appendRequestedIdentityValues(resource.aliases, request.aliases);
    for (const QString &tag : cleanedValues(request.tags, true)) appendUniqueValue(resource.tags, tag);
    resource.explicitlyRetained = true;
    resource.updatedAt = QDateTime::currentDateTimeUtc();
    const QString anchorName = request.anchorName.trimmed();
    if (!anchorName.isEmpty()) {
        const auto alreadySaved = std::any_of(resource.anchors.cbegin(), resource.anchors.cend(),
            [&](const Anchor &anchor) {
                return !anchor.deleted && anchor.locatorType == QStringLiteral("file.open")
                    && normalizedGlobalIdentity(anchor.name) == normalizedGlobalIdentity(anchorName)
                    && samePath(anchor.targetFile.isEmpty() ? resource.location : anchor.targetFile, storedPath);
            });
        if (!alreadySaved) {
            Anchor anchor;
            anchor.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            anchor.name = anchorName;
            anchor.targetApp = QStringLiteral("System");
            anchor.targetFile = storedPath;
            anchor.locatorType = QStringLiteral("file.open");
            anchor.locatorJson = QStringLiteral("{\"type\":\"file.open\"}");
            anchor.createdAt = anchor.updatedAt = resource.updatedAt;
            resource.anchors.append(anchor);
        }
    }
    return resource;
}

InboxFileSaveResult saveInboxFile(ILibraryRepository &repository, const InboxFileSaveRequest &request)
{
    InboxFileSaveResult result;
    const QString error = inboxFileSaveRequestError(request);
    if (!error.isEmpty()) {
        result.status = error;
        return result;
    }

    const QString sourcePath = normalizedInboxFilePath(request.filePath);
    const QString storedPath = request.mode == InboxFileArchiveMode::Link
        ? sourcePath : managedInboxFilePath(sourcePath, request.managedLibraryDirectory);
    const auto existing = findFileResource(repository, storedPath);
    if (existing && existing->deleted) {
        result.status = QStringLiteral("Restore this file from Trash before editing it");
        return result;
    }
    bool copiedFile = false;
    bool movedFile = false;
    if (request.mode != InboxFileArchiveMode::Link) {
        if (!samePath(sourcePath, storedPath)) {
            const QFileInfo destinationInfo(storedPath);
            if (!QDir().mkpath(destinationInfo.absolutePath())) {
                result.status = QStringLiteral("Unable to create the managed Pinloom library directory");
                return result;
            }
            if (destinationInfo.exists()) {
                if (request.mode == InboxFileArchiveMode::Move) {
                    result.status = QStringLiteral("The managed Pinloom file already exists");
                    return result;
                }
                if (!destinationInfo.isFile() || !identicalFileContents(sourcePath, storedPath)) {
                    result.filePath = storedPath;
                    result.status = QStringLiteral("Cannot reuse the existing managed file: contents differ or could not be verified. File: %1")
                                        .arg(QDir::toNativeSeparators(storedPath));
                    return result;
                }
            } else if (request.mode == InboxFileArchiveMode::Copy) {
                if (!QFile::copy(sourcePath, storedPath)) {
                    result.status = QStringLiteral("Unable to copy the file into the Pinloom library");
                    return result;
                }
                copiedFile = true;
            } else if (!moveFileWithFallback(sourcePath, storedPath)) {
                result.status = QStringLiteral("Unable to move the file into the Pinloom library");
                return result;
            } else {
                movedFile = true;
            }
        }
    }

    const Resource resource = preparedInboxResource(repository, existing, request, storedPath);

    LibraryBatchMutation mutation;
    mutation.upserts = {resource};
    if (request.pinned || request.replaceMetadata) mutation.resourcePinUpdates = {{resource.id, request.pinned}};
    if (!repository.applyBatch(mutation)) {
        result.status = repository.lastError().trimmed().isEmpty()
            ? QStringLiteral("Unable to save Inbox file")
            : repository.lastError();
        if ((movedFile && !moveFileWithFallback(storedPath, sourcePath))
            || (copiedFile && !QFile::remove(storedPath))) {
            result.filePath = storedPath;
            result.status += QStringLiteral("\nRollback failed. Check the managed file at %1 and the original location %2.")
                                 .arg(QDir::toNativeSeparators(storedPath), QDir::toNativeSeparators(sourcePath));
        }
        return result;
    }

    result.ok = true;
    result.resourceId = resource.id;
    result.filePath = resource.location;
    result.displayName = resource.title;
    result.saveStatus = existing.has_value() ? InboxFileSaveStatus::Updated : InboxFileSaveStatus::Created;
    result.status = existing.has_value()
        ? QStringLiteral("Updated Inbox item \"%1\"").arg(resource.title)
        : QStringLiteral("Saved Inbox item \"%1\"").arg(resource.title);
    return result;
}

} // namespace Pinloom
