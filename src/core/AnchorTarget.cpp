#include "pinloom/core/AnchorTarget.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUrl>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <sys/stat.h>
#endif

namespace Pinloom {

QString resourceLocationKey(const QString &location)
{
    const QString target = localPathFromAnchorTarget(location);
    if (target.isEmpty()) return {};
    const QUrl url(target, QUrl::StrictMode);
    if (!QDir::isAbsolutePath(target) && !url.scheme().isEmpty() && !url.isLocalFile())
        return QStringLiteral("url:") + (url.isValid() ? url.toString(QUrl::FullyEncoded) : target);
    const QString path = QDir::cleanPath(QFileInfo(target).absoluteFilePath());
#ifdef Q_OS_WIN
    const auto native = QDir::toNativeSeparators(path);
    HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        FILE_ID_INFO identity{};
        if (GetFileInformationByHandleEx(handle, FileIdInfo, &identity, sizeof(identity))) {
            const QByteArray id(reinterpret_cast<const char *>(identity.FileId.Identifier), sizeof(identity.FileId.Identifier));
            if (id != QByteArray(id.size(), '\0')) {
                CloseHandle(handle);
                return QStringLiteral("file:%1:%2").arg(identity.VolumeSerialNumber).arg(QString::fromLatin1(id.toHex()));
            }
        }
        BY_HANDLE_FILE_INFORMATION info{};
        const bool identified = GetFileInformationByHandle(handle, &info) && (info.nFileIndexHigh || info.nFileIndexLow);
        CloseHandle(handle);
        if (identified) return QStringLiteral("index:%1:%2:%3").arg(info.dwVolumeSerialNumber)
            .arg(info.nFileIndexHigh).arg(info.nFileIndexLow);
    }
#else
    struct stat info{};
    if (::stat(QFile::encodeName(path).constData(), &info) == 0)
        return QStringLiteral("file:%1:%2").arg(qulonglong(info.st_dev)).arg(qulonglong(info.st_ino));
#endif
    // An inaccessible path cannot establish that two differently cased names are the same file.
    return QStringLiteral("path:") + path;
}

bool ResolvedAnchorTarget::hasValue() const
{
    return !value.trimmed().isEmpty();
}

bool ResolvedAnchorTarget::isOverride() const
{
    return source == AnchorTargetSource::AnchorFile
        || source == AnchorTargetSource::AnchorUri
        || source == AnchorTargetSource::Locator;
}

QString localPathFromAnchorTarget(const QString &target)
{
    const QString trimmed = target.trimmed();
    if (QDir::isAbsolutePath(trimmed)) return trimmed;
    const QUrl url(trimmed);
    return url.isValid() && url.isLocalFile() ? url.toLocalFile() : trimmed;
}

ResolvedAnchorTarget resolveAnchorTarget(const Anchor &anchor,
                                         const QStringList &locatorCandidates,
                                         const QString &resourceLocation)
{
    ResolvedAnchorTarget result;
    const QString targetFile = anchor.targetFile.trimmed();
    const QString targetUri = anchor.targetUri.trimmed();
    result.conflictingExplicitTargets = !targetFile.isEmpty()
        && !targetUri.isEmpty()
        && resourceLocationKey(targetFile) != resourceLocationKey(targetUri);

    if (!targetFile.isEmpty()) {
        result.value = targetFile;
        result.source = AnchorTargetSource::AnchorFile;
        return result;
    }
    if (!targetUri.isEmpty()) {
        result.value = localPathFromAnchorTarget(targetUri);
        result.source = AnchorTargetSource::AnchorUri;
        return result;
    }
    for (const QString &candidate : locatorCandidates) {
        if (!candidate.trimmed().isEmpty()) {
            result.value = localPathFromAnchorTarget(candidate);
            result.source = AnchorTargetSource::Locator;
            return result;
        }
    }
    if (!resourceLocation.trimmed().isEmpty()) {
        result.value = localPathFromAnchorTarget(resourceLocation);
        result.source = AnchorTargetSource::Resource;
    }
    return result;
}

} // namespace Pinloom
