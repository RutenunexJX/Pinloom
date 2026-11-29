#pragma once

#include "pinloom/core/AnchorLocator.h"
#include "pinloom/core/Resource.h"
#include "pinloom/core/ResourceUsage.h"

#include <algorithm>

namespace Pinloom {

inline bool isValidAnchorLibraryAnchor(const Anchor &anchor)
{
    return hasAnchorIdentity(anchor);
}

inline bool hasValidAnchorLibraryAnchor(const Resource &resource, bool includeDeleted)
{
    return std::any_of(resource.anchors.cbegin(), resource.anchors.cend(),
                       [includeDeleted](const Anchor &anchor) {
                           return isValidAnchorLibraryAnchor(anchor)
                               && (includeDeleted || !anchor.deleted);
                       });
}

inline bool hasAnchorLibraryUserMarker(const Resource &resource,
                                       const ResourceUsage &usage)
{
    Q_UNUSED(usage)
    const auto hasText = [](const QStringList &values) {
        return std::any_of(values.cbegin(), values.cend(),
                           [](const QString &value) { return !value.trimmed().isEmpty(); });
    };
    return hasText(resource.aliases) || hasText(resource.tags);
}

inline bool shouldProvideAnchorLibraryResource(const Resource &resource,
                                               const ResourceUsage &usage)
{
    return resource.deleted
        || hasValidAnchorLibraryAnchor(resource, true)
        || hasAnchorLibraryUserMarker(resource, usage);
}

inline bool shouldCleanupAnchorLibraryResource(const Resource &resource,
                                               const ResourceUsage &usage)
{
    return resource.anchors.isEmpty()
        && resource.aliases.isEmpty()
        && resource.tags.isEmpty()
        && !usage.pinned
        && !resource.explicitlyRetained;
}

} // namespace Pinloom
