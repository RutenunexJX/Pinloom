#include "pinloom/clip/ClipRepository.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QScopeGuard>
#include <QHash>
#include <QSettings>
#include <QSqlError>
#include <QSqlQuery>
#include <filesystem>

namespace Pinloom {
namespace {

constexpr int FrontmatterVersion = 2;

struct ParsedFrontmatter {
    bool managed = false;
    QMap<QString, QString> values;
    QMap<QString, QStringList> lists;
    QString body;
    QString error;
};

QString normalizedArchiveDirectory(const QString &directory)
{
    const QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(directory.trimmed()));
    if (cleaned.isEmpty() || cleaned == QLatin1String(".")) {
        return QStringLiteral("Pinloom Clips");
    }
    if (QDir::isAbsolutePath(cleaned)
        || cleaned == QLatin1String("..")
        || cleaned.startsWith(QStringLiteral("../"))) {
        return {};
    }
    return cleaned;
}

QString scalarFromYamlValue(QString value)
{
    value = value.trimmed();
    if (value.size() >= 2 && value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"'))) {
        const QByteArray json = QByteArrayLiteral("[") + value.toUtf8() + QByteArrayLiteral("]");
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
        if (parseError.error == QJsonParseError::NoError
            && document.isArray()
            && document.array().size() == 1
            && document.array().first().isString()) {
            return document.array().first().toString();
        }
    }
    if (value.size() >= 2 && value.startsWith(QLatin1Char('\'')) && value.endsWith(QLatin1Char('\''))) {
        value = value.mid(1, value.size() - 2);
        return value.replace(QStringLiteral("''"), QStringLiteral("'"));
    }
    return value;
}

QStringList listFromYamlValue(const QString &value, bool identityValues)
{
    const QString trimmed = value.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(trimmed.toUtf8(), &parseError);
    if (parseError.error == QJsonParseError::NoError && document.isArray()) {
        QStringList values;
        for (const QJsonValue &item : document.array()) {
            if (!item.isString()) {
                continue;
            }
            const QString parsed = item.toString();
            if (!parsed.trimmed().isEmpty()
                && (identityValues || !values.contains(parsed.trimmed(), Qt::CaseInsensitive))) {
                values.append(identityValues ? parsed : parsed.trimmed());
            }
        }
        return values;
    }

    QStringList values;
    for (const QString &item : trimmed.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString parsed = scalarFromYamlValue(item);
        if (!parsed.trimmed().isEmpty()
            && (identityValues
                || !values.contains(parsed.trimmed(), Qt::CaseInsensitive))) {
            values.append(identityValues ? parsed : parsed.trimmed());
        }
    }
    return values;
}
ParsedFrontmatter parseFrontmatter(const QString &contents)
{
    ParsedFrontmatter parsed;
    const int firstLineEnd = contents.indexOf(QLatin1Char('\n'));
    if (firstLineEnd < 0 || contents.left(firstLineEnd).trimmed() != QLatin1String("---")) {
        return parsed;
    }

    int lineStart = firstLineEnd + 1;
    int closingStart = -1;
    int bodyStart = contents.size();
    while (lineStart <= contents.size()) {
        int lineEnd = contents.indexOf(QLatin1Char('\n'), lineStart);
        if (lineEnd < 0) {
            lineEnd = contents.size();
        }
        if (contents.mid(lineStart, lineEnd - lineStart).trimmed() == QLatin1String("---")) {
            closingStart = lineStart;
            bodyStart = lineEnd < contents.size() ? lineEnd + 1 : contents.size();
            break;
        }
        if (lineEnd >= contents.size()) {
            break;
        }
        lineStart = lineEnd + 1;
    }

    if (closingStart < 0) {
        if (contents.contains(QStringLiteral("pinloom_type:"), Qt::CaseInsensitive))
            parsed.error = QStringLiteral("Unterminated Pinloom Clip frontmatter");
        return parsed;
    }

    const QString metadata = contents.mid(firstLineEnd + 1, closingStart - firstLineEnd - 1);
    QString currentListKey;
    for (QString line : metadata.split(QLatin1Char('\n'), Qt::KeepEmptyParts)) {
        if (line.endsWith(QLatin1Char('\r'))) {
            line.chop(1);
        }
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('#'))) {
            continue;
        }
        if (!currentListKey.isEmpty() && trimmed.startsWith(QLatin1Char('-'))) {
            const QString item = scalarFromYamlValue(trimmed.mid(1));
            if (!item.trimmed().isEmpty()) {
                parsed.lists[currentListKey].append(
                    currentListKey == QLatin1String("aliases") ? item : item.trimmed());
            }
            continue;
        }

        currentListKey.clear();
        const int separator = trimmed.indexOf(QLatin1Char(':'));
        if (separator <= 0) {
            continue;
        }
        const QString key = trimmed.left(separator).trimmed().toLower();
        const QString value = trimmed.mid(separator + 1).trimmed();
        if ((key == QLatin1String("aliases") || key == QLatin1String("tags")) && value.isEmpty()) {
            currentListKey = key;
            parsed.lists.insert(key, {});
        } else if (key == QLatin1String("aliases") || key == QLatin1String("tags")) {
            parsed.lists.insert(key,
                                listFromYamlValue(value, key == QLatin1String("aliases")));
        } else {
            parsed.values.insert(key, scalarFromYamlValue(value));
        }
    }

    const QString type = parsed.values.value(QStringLiteral("pinloom_type"));
    if (type.compare(QStringLiteral("clip"), Qt::CaseInsensitive) != 0) {
        parsed.error.clear();
        return parsed;
    }

    parsed.managed = true;
    parsed.body = contents.mid(bodyStart);
    return parsed;
}

struct LegacyNote {
    ParsedFrontmatter metadata;
    QFileInfo file;
    bool forgotten = false;
};

bool readLegacyNotes(const QString &archive, QMap<QString, LegacyNote> &notes, QString &error)
{
    namespace fs = std::filesystem;
    std::error_code ioError;
    const fs::path archivePath = QFileInfo(archive).filesystemFilePath();
    fs::recursive_directory_iterator it(archivePath, ioError), end;
    while (!ioError && it != end) {
        const QFileInfo file(it->path());
        if (file.isSymLink() || file.isJunction()) {
            it.disable_recursion_pending();
        } else if (file.isFile() && file.suffix().compare("md", Qt::CaseInsensitive) == 0) {
            QFile input(file.absoluteFilePath());
            if (!input.open(QIODevice::ReadOnly)) {
                error = file.absoluteFilePath() + ": " + input.errorString();
                return false;
            }
            const auto bytes = input.readAll();
            const QFileInfo after(input.fileName());
            if (input.error() != QFileDevice::NoError || !after.exists()
                || bytes.size() != file.size() || after.size() != file.size()
                || after.lastModified() != file.lastModified()) {
                error = QStringLiteral("Could not read a stable copy of %1").arg(file.absoluteFilePath());
                return false;
            }
            auto metadata = parseFrontmatter(QString::fromUtf8(bytes));
            if (!metadata.error.isEmpty()) {
                error = file.absoluteFilePath() + ": " + metadata.error;
                return false;
            }
            if (metadata.managed) {
                const int version = metadata.values.value("pinloom_version").toInt();
                const QString id = metadata.values.value("pinloom_id").trimmed();
                const QString state = metadata.values.value("pinloom_state").trimmed().toLower();
                const bool forgotten = state == "forgotten";
                if (id.isEmpty() || version < 1 || version > FrontmatterVersion
                    || (!state.isEmpty() && state != "saved" && state != "deleted" && !forgotten)
                    || (!forgotten && metadata.body.trimmed().isEmpty())) {
                    error = QStringLiteral("Invalid managed Clip note in %1").arg(file.absoluteFilePath());
                    return false;
                }
                if (notes.contains(id)) {
                    error = QStringLiteral("Duplicate pinloom_id %1 in %2").arg(id, file.absoluteFilePath());
                    return false;
                }
                notes.insert(id, {std::move(metadata), file, forgotten});
            }
        }
        it.increment(ioError);
    }
    if (!ioError) return true;
    error = QStringLiteral("Cannot read legacy Clip archive %1 (%2)").arg(
        QDir::toNativeSeparators(archive), QString::fromStdString(ioError.message()));
    return false;
}

enum EditedField {
    Body = 1, Name = 2, Aliases = 4, Tags = 8, Pinned = 16, Action = 32, State = 64,
    SourceApp = 128, SourceWindow = 256, SourceUri = 512, Created = 1024, EntireClip = -1
};

struct LocalEdits {
    int fields = 0;
    QDateTime originalUpdatedAt;
};

int changedFields(const Clip &old, const Clip &updated)
{
    int fields = 0;
    if (updated.text != old.text) fields |= Body;
    if (updated.name != old.name) fields |= Name;
    if (updated.aliases != old.aliases) fields |= Aliases;
    if (updated.tags != old.tags) fields |= Tags;
    if (updated.pinned != old.pinned) fields |= Pinned;
    if (updated.actionType != old.actionType) fields |= Action;
    if (updated.state != old.state) fields |= State;
    if (updated.sourceApp != old.sourceApp) fields |= SourceApp;
    if (updated.sourceWindowTitle != old.sourceWindowTitle) fields |= SourceWindow;
    if (updated.sourceUri != old.sourceUri) fields |= SourceUri;
    if (updated.createdAt != old.createdAt) fields |= Created;
    return fields;
}

Clip mergedClip(const QString &id, const LegacyNote &note, const std::optional<Clip> &cached,
                const LocalEdits &edits)
{
    const auto &fields = note.metadata.values;
    const auto &lists = note.metadata.lists;
    auto noteTime = QDateTime::fromString(fields.value("updated"), Qt::ISODateWithMs).toUTC();
    const auto fileTime = note.file.lastModified().toUTC();
    if (!noteTime.isValid() || fileTime > noteTime) noteTime = fileTime;
    const auto cacheTime = edits.originalUpdatedAt.isValid() ? edits.originalUpdatedAt
                                                            : (cached ? cached->updatedAt : QDateTime{});
    if (cached && cacheTime > noteTime) return *cached;

    Clip result = cached.value_or(Clip{});
    result.id = id;
    // Preserve cached Trash and explicit local restores when merging the archive.
    const bool deleted = fields.value("pinloom_state").trimmed().compare("deleted", Qt::CaseInsensitive) == 0;
    if (!(edits.fields & State))
        result.state = result.state == ClipState::Deleted || deleted ? ClipState::Deleted : ClipState::Saved;
    if (!(edits.fields & Body))
        result.text = note.metadata.body;
    if (!(edits.fields & Name))
        result.name = fields.value("name", cached ? result.name : note.file.completeBaseName());
    if (!(edits.fields & Aliases))
        result.aliases = lists.value("aliases", result.aliases);
    if (!(edits.fields & Tags))
        result.tags = lists.value("tags", result.tags);
    if (!(edits.fields & Pinned) && fields.contains("pinned"))
        result.pinned = fields.value("pinned").compare("true", Qt::CaseInsensitive) == 0;
    if (!(edits.fields & Action) && fields.contains("action_type")) {
        result.actionType = fields.value("action_type").compare("open_web_url", Qt::CaseInsensitive) == 0
            ? ClipActionType::OpenWebUrl : ClipActionType::InsertText;
    } else if (!cached && result.tags.contains("wb", Qt::CaseInsensitive)) {
        result.actionType = ClipActionType::OpenWebUrl;
    }
    const auto created = QDateTime::fromString(fields.value("created"), Qt::ISODateWithMs).toUTC();
    if (!(edits.fields & Created) && created.isValid()) result.createdAt = created;
    if (!result.createdAt.isValid()) result.createdAt = fileTime;
    result.updatedAt = cached && cached->updatedAt > noteTime ? cached->updatedAt : noteTime;
    if (!(edits.fields & SourceApp))
        result.sourceApp = fields.value("source_app", result.sourceApp);
    if (!(edits.fields & SourceWindow))
        result.sourceWindowTitle = fields.value("source_window_title", result.sourceWindowTitle);
    if (!(edits.fields & SourceUri))
        result.sourceUri = fields.value("source_uri", result.sourceUri);
    return result;
}

} // namespace

bool SqliteClipRepository::protectLocalClipId(const QString &id)
{
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("INSERT INTO clip_legacy_changes(id, fields) SELECT ?, -1 "
                                 "WHERE NOT EXISTS (SELECT 1 FROM clip_legacy_migration WHERE complete=1) "
                                 "ON CONFLICT(id) DO UPDATE SET fields=-1, original_updated_at=NULL"));
    query.addBindValue(id);
    if (query.exec()) return true;
    setLastError(query.lastError().text());
    return false;
}

bool SqliteClipRepository::recordLocalClipEdit(const Clip &updated)
{
    const QString id = updated.id.trimmed();
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT 1 WHERE NOT EXISTS "
                                 "(SELECT 1 FROM clip_legacy_migration WHERE complete=1) "
                                 "AND NOT EXISTS (SELECT 1 FROM clip_legacy_changes WHERE id=? AND fields=-1)"));
    query.addBindValue(id);
    if (!query.exec()) {
        setLastError(query.lastError().text());
        return false;
    }
    if (!query.next()) return true;
    query.finish();
    const auto cached = findClip(id);
    if (!lastError_.isEmpty()) return false;
    if (!cached || cached->state == ClipState::Temporary) return protectLocalClipId(id);
    // Keep the pre-edit timestamp and every field edited across offline sessions.
    query.prepare(QStringLiteral("INSERT INTO clip_legacy_changes(id,fields,original_updated_at) VALUES(?,?,?) "
                                 "ON CONFLICT(id) DO UPDATE SET fields=fields | excluded.fields"));
    query.addBindValue(id);
    query.addBindValue(changedFields(*cached, updated));
    query.addBindValue(cached->updatedAt.toUTC().toString(Qt::ISODateWithMs));
    if (query.exec()) return true;
    setLastError(query.lastError().text());
    return false;
}

bool SqliteClipRepository::migrateLegacySavedClips(const QSettings &settings)
{
    lastError_.clear();
    QSqlQuery state(database_);
    lastIdentityConflict_.reset();
    auto queryFailed = [this](const QSqlQuery &query) {
        setLastError(query.lastError().isValid() ? query.lastError().text()
                                                 : QStringLiteral("Missing Clip migration state"));
        return false;
    };
    if (!state.exec(QStringLiteral("SELECT archive_path, complete FROM clip_legacy_migration WHERE id = 1")))
        return queryFailed(state);
    const bool started = state.next();
    if (started && state.value(1).toBool()) return true;
    QString archive = started ? state.value(0).toString() : QString();
    state.finish();
    if (archive.isEmpty()) {
        const QString vault = settings.value("obsidian/vaultPath").toString().trimmed();
        const QString relative = normalizedArchiveDirectory(settings.value("obsidian/archiveDirectory").toString());
        if (!vault.isEmpty() && relative.isEmpty()) {
            setLastError(QStringLiteral("Invalid legacy Clip archive directory"));
            return false;
        }
        if (!vault.isEmpty()) archive = QDir(vault).absoluteFilePath(relative);
        if (!state.exec(QStringLiteral("SELECT 1 FROM clips WHERE storage_backend = 'obsidian' LIMIT 1")))
            return queryFailed(state);
        const bool needsSource = started || state.next();
        state.finish();
        // Persist the source before touching any files, including on the first offline launch.
        state.prepare(QStringLiteral("INSERT INTO clip_legacy_migration(id,archive_path,complete) VALUES(1,?,?) "
                                     "ON CONFLICT(id) DO UPDATE SET archive_path=excluded.archive_path"));
        state.addBindValue(archive.isEmpty() ? QStringLiteral("") : archive);
        state.addBindValue(archive.isEmpty() && !needsSource ? 1 : 0);
        if (!state.exec()) return queryFailed(state);
        if (archive.isEmpty()) {
            if (needsSource) setLastError(QStringLiteral("The legacy Clip archive location is unavailable"));
            return !needsSource;
        }
    }

    QMap<QString, LegacyNote> notes;
    QString error;
    if (!readLegacyNotes(archive, notes, error)) {
        setLastError(error);
        return false;
    }
    if (!execute(QStringLiteral("BEGIN IMMEDIATE"))) return false;
    auto rollback = qScopeGuard([this] { database_.rollback(); });
    if (!state.exec(QStringLiteral("SELECT complete FROM clip_legacy_migration WHERE id=1"))
        || !state.next()) return queryFailed(state);
    if (state.value(0).toBool()) return true;
    state.finish();
    QHash<QString, LocalEdits> changes;
    if (!state.exec(QStringLiteral("SELECT id,fields,original_updated_at FROM clip_legacy_changes")))
        return queryFailed(state);
    while (state.next()) {
        changes.insert(state.value(0).toString(), {state.value(1).toInt(),
            QDateTime::fromString(state.value(2).toString(), Qt::ISODateWithMs)});
    }
    state.finish();

    QList<Clip> imports;
    QStringList forgotten;
    QList<GlobalIdentityObject> release;
    for (auto it = notes.cbegin(); it != notes.cend(); ++it) {
        const QString &id = it.key();
        const LocalEdits edits = changes.value(id);
        if (edits.fields == EntireClip) continue;
        const auto cached = findClip(id);
        if (!lastError_.isEmpty()) return false;
        if (cached && cached->state == ClipState::Temporary) continue;
        if (it->forgotten && cached && edits.fields != 0) {
            // A legacy tombstone cannot discard edits made while the archive was offline.
            if (!protectLocalClipId(id)) return false;
            continue;
        }
        if (it->forgotten) forgotten.append(id);
        else imports.append(mergedClip(id, *it, cached, edits));

        // Release old names together so two legacy notes can exchange names in this transaction.
        if (cached && cached->state == ClipState::Saved) {
            GlobalIdentityObject identity;
            identity.owner.objectType = GlobalIdentityObjectType::Clip;
            identity.owner.objectId = id;
            identity.active = false;
            release.append(identity);
        }
    }
    if (!release.isEmpty() && !replaceSqliteGlobalIdentityObjects(database_, release, nullptr, &error)) {
        setLastError(error);
        return false;
    }
    for (const auto &id : forgotten) {
        if (!deletePersistentClipRows(id) || !protectLocalClipId(id)) return false;
    }
    for (const auto &clip : imports) {
        if (!writePersistentClip(clip) || !protectLocalClipId(clip.id)) return false;
    }
    if (!execute(QStringLiteral("UPDATE clips SET storage_backend='local' WHERE storage_backend='obsidian' "
                                "AND id IN (SELECT id FROM clip_legacy_changes WHERE fields=-1)"))) return false;
    if (!state.exec(QStringLiteral("SELECT count(*) FROM clips WHERE storage_backend='obsidian' "
                                   "AND state IN ('saved','deleted')"))) return queryFailed(state);
    if (!state.next()) return queryFailed(state);
    const int missing = state.value(0).toInt();
    state.finish();
    if (!missing && (!execute(QStringLiteral("UPDATE clip_legacy_migration SET complete=1 WHERE id=1"))
                     || !execute(QStringLiteral("DELETE FROM clip_legacy_changes")))) return false;
    if (!database_.commit()) {
        setLastError(database_.lastError().text());
        return false;
    }
    rollback.dismiss();
    if (missing) setLastError(QStringLiteral("%1 cached Clip(s) still await their legacy notes in %2")
                                  .arg(missing).arg(QDir::toNativeSeparators(archive)));
    return missing == 0;
}

} // namespace Pinloom
