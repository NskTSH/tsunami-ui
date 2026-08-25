#pragma once

#include <QtGlobal>

enum class VersionedDocumentAdmission {
    Valid,
    Missing,
    Unsafe,
    Corrupt,
    UnsupportedOlder,
    UnsupportedNewer,
    PolicyRejected
};

constexpr VersionedDocumentAdmission ClassifySchemaVersion(
    const qint64 actual, const qint64 supported)
{
    if (actual == supported) return VersionedDocumentAdmission::Valid;
    return actual < supported
        ? VersionedDocumentAdmission::UnsupportedOlder
        : VersionedDocumentAdmission::UnsupportedNewer;
}

constexpr bool IsUnsupportedVersion(
    const VersionedDocumentAdmission admission)
{
    return admission == VersionedDocumentAdmission::UnsupportedOlder ||
        admission == VersionedDocumentAdmission::UnsupportedNewer;
}
