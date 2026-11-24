#pragma once

#include "BuildingModel.h"
#include "RfDesignProfile.h"
#include "EngineeringAuthoring.h"

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QVector>

// One project-owned authoring state. Empty domainPreparation denotes a legacy
// project that has not used the builder; it does not invent default geometry.
struct ModelDraft
{
    static constexpr int SchemaVersion = 1;
    static constexpr qsizetype MaximumBuildings = 1024;
    static constexpr qsizetype MaximumTotalVertices = 65536;
    static constexpr qsizetype MaximumDocumentBytes = 4 * 1024 * 1024;

    QJsonObject domainPreparation;
    QVector<BuildingModel> buildings;
    RfDesignProfile rfProfile;
    std::optional<EngineeringDraft> engineering; // Absent retains legacy JSON/fingerprint.

    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue& value, ModelDraft& output,
                         QString* error = nullptr);
    // Pending UI/worker projection only. Cross-model engineering refs are
    // checked after all edits/transforms by strict validate/Workspace/Project.
    QJsonObject toAuthoringJson(QString* error = nullptr) const;
    static bool fromAuthoringJson(const QJsonValue& value, ModelDraft& output, QString* error = nullptr);
    QByteArray fingerprint() const;
    bool operator==(const ModelDraft& other) const;
    static bool validateDomainPreparation(const QJsonObject& value,
                                          QString* error = nullptr);
private:
    bool validateAuthoringParts(QString* error) const;
};
