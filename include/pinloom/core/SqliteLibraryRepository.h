#pragma once

#include "pinloom/core/LibraryRepository.h"

#include <QHash>
#include <QSqlDatabase>

class QSqlQuery;

namespace Pinloom {

// Optional diagnostics for one search, counted at the actual read sites.
// These count hydration/usage reads, not every SQL statement in a search.
struct SqliteSearchReadCounts {
    qsizetype resourceHydrations = 0;
    qsizetype resourceUsageReads = 0;
    qsizetype anchorUsageReads = 0;
    qsizetype candidateRows = 0;
    qsizetype peakRetainedResults = 0;
    qsizetype peakCachedResources = 0;
};

class SqliteLibraryRepository final : public ILibraryRepository {
public:
    SqliteLibraryRepository();
    ~SqliteLibraryRepository() override;

    bool open(const QString &path, const QString &identityRegistryPath = {});
    struct AnchorTargetRecord {
        QString resourceId;
        QString location;
        Anchor anchor;
    };
    static std::optional<AnchorTargetRecord> readActiveAnchorTarget(const QString &databasePath,
        const QString &anchorId, const QString &resourceId, QString &error);
    bool initialize();
    bool isOpen() const;
    QString lastError() const override;
    std::optional<GlobalIdentityConflict> lastIdentityConflict() const override;
    QList<GlobalIdentityConflict> identityConflicts() const override;

    bool upsertResource(const Resource &resource) override;
    std::optional<Resource> findResource(const QString &id) const override;
    QList<SearchResult> search(const SearchQuery &query) const override;
    QList<Resource> allResources(QString *error = nullptr) const override;
    QList<Resource> allResourcesWithUsage(QHash<QString, ResourceUsage> &usage, QString *error = nullptr) const override;
    std::optional<bool> containsAnchorId(const QString &id) const override;
    QHash<QString, QHash<QString, AnchorUsage>> allAnchorUsage() const;
    QList<SearchResult> search(const SearchQuery &query, SqliteSearchReadCounts *readCounts) const;
    QList<LibraryResourceLocation> resourceLocations() const override;
    QList<LibraryAnchorLocator> anchorLocators(const QString &possibleReceiptId = {}) const override;
    bool softDeleteResource(const QString &resourceId) override;
    bool restoreResource(const QString &resourceId) override;
    bool softDeleteAnchor(const QString &resourceId, const Anchor &anchor) override;
    bool restoreAnchor(const QString &resourceId, const Anchor &anchor) override;
    bool clearResources() override;
    bool applyBatch(const LibraryBatchMutation &mutation) override;


    bool recordResourceOpen(const QString &resourceId) override;
    bool setResourcePinned(const QString &resourceId, bool pinned) override;
    std::optional<ResourceUsage> resourceUsage(const QString &resourceId) const override;
    bool recordAnchorOpen(const QString &resourceId, const Anchor &anchor) override;
    std::optional<AnchorUsage> anchorUsage(const QString &resourceId, const Anchor &anchor) const override;

    quint64 changeRevision() const override;
    quint64 contentRevision() const override;
    int addChangeListener(LibraryChangeListener listener) override;
    void removeChangeListener(int listenerId) override;

    QString databasePath() const;
    bool integrityCheck();
    bool backupDatabase(const QString &destinationPath);
    bool restoreDatabase(const QString &sourcePath, const std::function<QString()> &beforeReplace = {});

private:
    bool execute(const QString &sql);
    bool ensureAnchorLocatorColumns();
    bool ensureSoftDeleteColumns();
    bool ensureResourceRetentionColumn();
    bool migrateCanonicalAnchorSchema();
    bool migrateStableAnchorIdentitySchema();
    bool migrateLifecycleSearchSchema();
    bool rebuildGlobalIdentityRegistry();
    bool attachGlobalIdentityRegistry();
    int schemaVersion() const;
    bool recordMigration(int version, const QString &name);
    bool beginTransaction();
    bool commitTransaction();
    void rollbackTransaction();
    bool writeResource(const Resource &resource, bool searchRowsCleared);
    bool clearSearchRows(const QStringList &resourceIds);
    bool deleteResourcePermanently(const QString &resourceId);
    bool clearResourceTables();
    void notifyChange(LibraryChangeKind kind, const QStringList &resourceIds = {});
    QList<Resource> readResources(bool includeContent, bool includeDeleted = true,
                                  QHash<QString, ResourceUsage> *usage = nullptr) const;
    std::optional<Resource> findResource(const QString &id, SqliteSearchReadCounts *readCounts) const;
    std::optional<ResourceUsage> readResourceUsage(const QString &resourceId,
                                                  SqliteSearchReadCounts *readCounts) const;
    std::optional<AnchorUsage> readAnchorUsage(const QString &resourceId, const Anchor &storedAnchor,
                                              SqliteSearchReadCounts *readCounts) const;
    ResourceUsage hydrateResourceUsage(QSqlQuery &query, int offset = 0) const;
    AnchorUsage hydrateAnchorUsage(QSqlQuery &query) const;
    void setLastError(const QString &message) const;

    QString connectionName_;
    QSqlDatabase database_;
    QString identityRegistryPath_;
    mutable QString lastError_;
    mutable std::optional<GlobalIdentityConflict> lastIdentityConflict_;
    QHash<int, LibraryChangeListener> listeners_;
    quint64 revision_ = 0;
    quint64 contentRevision_ = 0;
    int nextListenerId_ = 1;
    int transactionDepth_ = 0;
    int deferredChangeDepth_ = 0;
    bool identityUpdatesDeferred_ = false;
    QStringList deferredResourceIds_;
    LibraryChangeKind deferredChangeKind_ = LibraryChangeKind::Content;
};

} // namespace Pinloom
