#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

struct RfNormativeReference
{
    QString id;
    QString designation;
    QString edition;
    QStringList amendments;
    QStringList clauses;
    QString sourceUrl;
    QString sourceSha256;
    QString applicability = QStringLiteral("needs_review");
    QString justification;

    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue& value, RfNormativeReference& output,
                         QString* error = nullptr);
    bool operator==(const RfNormativeReference&) const = default;
};

struct RfDesignCase
{
    QString id;
    QString name;
    QString description;
    std::optional<double> directionDegrees;
    std::optional<double> waterLevel;

    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue& value, RfDesignCase& output,
                         QString* error = nullptr);
    bool operator==(const RfDesignCase&) const = default;
};

// A versioned authoring profile. Status is always "draft": recording an
// applicability choice or a reviewer never certifies a structural result.
struct RfDesignProfile
{
    static constexpr qsizetype MaximumReferences = 64;
    static constexpr qsizetype MaximumCases = 128;

    RfDesignProfile();
    QString profileId = QStringLiteral("rf-tsunami-buildings-draft");
    QString profileVersion = QStringLiteral("1");
    QString jurisdiction = QStringLiteral("RU");
    QString objectKind = QStringLiteral("ordinary_coastal_building");
    QString projectStage;
    QString projectDate;
    QString applicationBasis;
    QString classificationSystem;
    QString objectClass;
    QString reviewedBy;
    QString reviewedOn;
    QString catalogCheckedOn = QStringLiteral("2026-11-06");
    QString notes;
    QVector<RfNormativeReference> references;
    QVector<RfDesignCase> cases;

    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue& value, RfDesignProfile& output,
                         QString* error = nullptr);
    bool operator==(const RfDesignProfile&) const = default;
};
