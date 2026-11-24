#pragma once

#include "RasterSource.h"

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <optional>

// Expected content/interpretation, not proof that a file has been opened.
// The owning WorkspaceLayerData::sourcePath is the ONLY persistent locator.
// These value operations perform no filesystem, lease or solver operation.
enum class WorkspaceInputQuantity
{
    BedElevation,
    ManningCoefficient,
    ImpermeableFaceMask,
    FluidPlanAreaPorosity,
};

struct WorkspaceTerrainSource
{
    RasterSourceMetadata metadata;
    // Explicitly declared context; empty means unknown, never inferred.
    QString horizontalCrs;
    QString verticalDatum;
    bool operator==(const WorkspaceTerrainSource& other) const;
};

struct WorkspaceSourceBinding
{
    static constexpr int SchemaVersion = 1;
    static constexpr qsizetype MaximumMetadataBytes = 64 * 1024;

    WorkspaceInputQuantity quantity = WorkspaceInputQuantity::BedElevation;
    QString sourceSha256; // SHA-256 of every original encoded byte, lowercase.
    quint64 encodedBytes = 0;
    QString format;
    // Present ONLY for BedElevation. Opaque auxiliary assets have no terrain
    // sign/vertical/NODATA normalization or claim of decoded value admission.
    std::optional<WorkspaceTerrainSource> terrain;

    QString quantityId() const;
    QString units() const;
    QString kindId() const;
    bool acceptsRole(const QString& canonicalRole) const;
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue& value, WorkspaceSourceBinding& output,
                         QString* error = nullptr);
    QByteArray fingerprint() const;
    bool operator==(const WorkspaceSourceBinding& other) const;
};
