#include "pinloom/clip/PersistentClipService.h"

#include "pinloom/clip/ClipAction.h"

#include <QDateTime>
#include <utility>

namespace Pinloom {

PersistentClipService::PersistentClipService(InMemoryClipRepository &repository)
    : PersistentClipService([&repository]() { return repository.clips(); },
                            [&repository](const QString &id) { return repository.findClip(id); },
                            [&repository](const Clip &clip) {
                                return repository.upsertPersistentClip(clip);
                            },
                            [&repository](const QString &id) {
                                return repository.permanentlyDeleteClip(id);
                            },
                            [&repository]() { return repository.lastError(); })
{
    validatesIdentityOnWrite_ = true;
}

PersistentClipService::PersistentClipService(SqliteClipRepository &repository)
    : PersistentClipService([&repository]() { return repository.clips(); },
                            [&repository](const QString &id) { return repository.findClip(id); },
                            [&repository](const Clip &clip) {
                                return repository.upsertPersistentClip(clip);
                            },
                            [&repository](const QString &id) {
                                return repository.permanentlyDeleteClip(id);
                            },
                            [&repository]() { return repository.lastError(); })
{
    validatesIdentityOnWrite_ = true;
}

PersistentClipService::PersistentClipService(ListCallback list,
                                             FindCallback find,
                                             UpsertCallback upsert,
                                             RemoveCallback remove,
                                             ErrorCallback repositoryError)
    : list_(std::move(list))
    , find_(std::move(find))
    , upsert_(std::move(upsert))
    , remove_(std::move(remove))
    , repositoryError_(std::move(repositoryError))
{
}

QList<Clip> PersistentClipService::clips() const
{
    return list_ ? list_() : QList<Clip>{};
}

std::optional<Clip> PersistentClipService::findClip(const QString &clipId) const
{
    return find_ ? find_(clipId) : std::nullopt;
}

bool PersistentClipService::saveClip(Clip clip, QString *error) const
{
    const std::optional<Clip> existingIndex = findClip(clip.id);
    if (clip.state == ClipState::Deleted
        || (existingIndex && existingIndex->state == ClipState::Deleted)) {
        return fail(error, QStringLiteral("Restore the Clip before editing it"));
    }
    if (!existingIndex && clip.state != ClipState::Temporary) {
        return fail(error, QStringLiteral("The edited Clip no longer exists"));
    }
    clip.state = ClipState::Saved;
    if (clip.name.trimmed().isEmpty()) {
        clip.name = clip.preview.trimmed();
    }
    if (!validatesIdentityOnWrite_) {
        const auto identity = validateClipIdentity(clips(), clip.id, clip.name, clip.aliases);
        if (!identity.valid) return fail(error, identity.error);
    }

    clip.updatedAt = QDateTime::currentDateTimeUtc();
    clip.expiresAt = {};
    if (!existingIndex.has_value() || existingIndex->state == ClipState::Temporary) {
        clip.actionType = taggedActionForTags(clip.tags);
    }
    if (existingIndex) {
        clip.usedAt = existingIndex->usedAt;
    }
    return upsertPersistentClip(clip, error);
}

bool PersistentClipService::upsertPersistentClip(const Clip &clip, QString *error) const
{
    if (!upsert_ || !upsert_(clip)) {
        return fail(error, repositoryError(QStringLiteral("Unable to update the Saved Clip index")));
    }
    if (error) error->clear();
    return true;
}

bool PersistentClipService::changeState(const QString &clipId,
                                        ClipState state,
                                        QString *error) const
{
    const std::optional<Clip> existing = findClip(clipId);
    if (!existing.has_value() || existing->state == ClipState::Temporary) {
        return fail(error, QStringLiteral("Saved Clip was not found"));
    }
    if (state != ClipState::Saved && state != ClipState::Deleted) {
        return fail(error, QStringLiteral("Unsupported persistent Clip state"));
    }

    Clip updated = existing.value();
    updated.state = state;
    updated.updatedAt = QDateTime::currentDateTimeUtc();
    updated.expiresAt = {};
    return upsertPersistentClip(updated, error);
}

bool PersistentClipService::permanentlyRemove(const QString &clipId, QString *error) const
{
    const std::optional<Clip> existing = findClip(clipId);
    if (!existing.has_value() || existing->state != ClipState::Deleted) {
        return fail(error, QStringLiteral("Only a Clip in Trash can be removed permanently"));
    }
    if (!remove_ || !remove_(clipId)) {
        return fail(error, repositoryError(QStringLiteral("Unable to remove Saved Clip")));
    }
    if (error) error->clear();
    return true;
}

bool PersistentClipService::fail(QString *error, const QString &message) const
{
    if (error) {
        *error = message.trimmed().isEmpty() ? QStringLiteral("Clip operation failed") : message.trimmed();
    }
    return false;
}

QString PersistentClipService::repositoryError(const QString &fallback) const
{
    const QString detail = repositoryError_ ? repositoryError_().trimmed() : QString();
    return detail.isEmpty() ? fallback : detail;
}

} // namespace Pinloom
