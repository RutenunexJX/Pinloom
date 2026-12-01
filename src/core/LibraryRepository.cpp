#include "pinloom/core/LibraryRepository.h"
#include <QSet>
#include <algorithm>

namespace Pinloom {

QList<Resource> ILibraryRepository::allResources(QString *error) const
{
    if (error) error->clear();
    SearchQuery query;
    query.includeDeleted = true;
    query.limit = 0;
    QSet<QString> seen;
    QList<Resource> resources;
    for (const auto &hit : search(query)) {
        if (seen.contains(hit.resource.id)) continue;
        seen.insert(hit.resource.id);
        if (const auto resource = findResource(hit.resource.id)) resources.append(*resource);
    }
    std::sort(resources.begin(), resources.end(), [](const auto &a, const auto &b) { return a.id < b.id; });
    return resources;
}

QList<Resource> ILibraryRepository::allResourcesWithUsage(QHash<QString, ResourceUsage> &usage, QString *error) const
{
    usage.clear();
    QString readError;
    const auto resources = allResources(&readError);
    if (error) *error = readError;
    if (!readError.isEmpty()) return {};
    for (const auto &resource : resources) {
        if (const auto item = resourceUsage(resource.id)) usage.insert(resource.id, *item);
    }
    return resources;
}

std::optional<bool> ILibraryRepository::containsAnchorId(const QString &id) const
{
    for (const auto &resource : allResources())
        for (const auto &anchor : resource.anchors)
            if (anchor.id == id) return true;
    return false;
}

QList<LibraryResourceLocation> ILibraryRepository::resourceLocations() const
{
    QList<LibraryResourceLocation> result;
    for (const auto &resource : allResources())
        result.append({resource.id, resource.location, resource.deleted});
    return result;
}

QList<LibraryAnchorLocator> ILibraryRepository::anchorLocators(const QString &) const
{
    QList<LibraryAnchorLocator> result;
    for (const auto &resource : allResources())
        for (const auto &anchor : resource.anchors)
            result.append({resource.id, anchor.id, anchor.locatorJson});
    return result;
}

QString ILibraryRepository::lastError() const
{
    return {};
}

std::optional<GlobalIdentityConflict> ILibraryRepository::lastIdentityConflict() const
{
    return std::nullopt;
}

QList<GlobalIdentityConflict> ILibraryRepository::identityConflicts() const
{
    return {};
}

quint64 ILibraryRepository::changeRevision() const
{
    return 0;
}

quint64 ILibraryRepository::contentRevision() const
{
    return changeRevision();
}

int ILibraryRepository::addChangeListener(LibraryChangeListener)
{
    return 0;
}

void ILibraryRepository::removeChangeListener(int)
{
}

} // namespace Pinloom
