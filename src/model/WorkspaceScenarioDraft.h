#pragma once

#include "WorkspaceSourceBinding.h"

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

struct WorkspaceScenarioRasterInput
{
    // topobathymetry, roughness, structures. bathymetry is an interchange alias
    // of topobathymetry and never a second terrain reference here.
    QString role;
    QString layerId;
    bool operator==(const WorkspaceScenarioRasterInput&) const = default;
};

// Temporary value projection of existing layers, NEVER another persisted
// catalogue. The producer copies the layer locator and expected binding.
struct WorkspaceScenarioAsset
{
    QString layerId;
    QString sourcePath;
    WorkspaceSourceBinding binding;
};

struct WorkspaceScenarioDraft
{
    static constexpr int SchemaVersion = 1;
    static constexpr int WorkspaceSchemaVersion = 6;
    static constexpr qsizetype MaximumDocumentBytes = 16 * 1024 * 1024;
    static constexpr qsizetype MaximumInputRecords = 4096;
    static constexpr qsizetype MaximumRasterBindings = 3;

    QString scenarioId;
    // Lossless unexposed JSON. For registered bound raster aliases ONLY,
    // path/sha256 are empty projection slots; a layer owns the sole locator.
    QJsonObject configuration;
    QVector<WorkspaceScenarioRasterInput> rasterInputs;

    bool validate(QString* error = nullptr) const;
    bool validateBindings(const QVector<WorkspaceScenarioAsset>& assets,
                          QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue& value, WorkspaceScenarioDraft& output,
                         QString* error = nullptr);
    QByteArray fingerprint() const;
    bool operator==(const WorkspaceScenarioDraft& other) const;

    // Pure import after a WORKER has resolved/admitted the source locators.
    // Supplied declared aliases must equal those locators and original SHA.
    // Does not open files or claim numerical/provider admission.
    static bool adoptCanonical(const QString& scenarioId,
                               const QJsonObject& canonical,
                               const QVector<WorkspaceScenarioRasterInput>& inputs,
                               const QVector<WorkspaceScenarioAsset>& assets,
                               WorkspaceScenarioDraft& output,
                               QString* error = nullptr);
    // Pure projection into ordinary RunConfig. Source I/O, leases, fresh SHA,
    // runner byte limits and physical capability admission remain mandatory
    // on the worker. An unfinished draft may serialize with no terrain, but
    // materialization for execution requires exactly one bound terrain.
    bool materialize(const QVector<WorkspaceScenarioAsset>& assets,
                     QJsonObject& output, QString* error = nullptr) const;
};
