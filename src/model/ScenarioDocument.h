#pragma once

#include "ProjectMountLease.h"
#include "LoadControl.h"

#include <QJsonObject>
#include <QStringList>
#include <QVector>

struct ScenarioField
{
    enum class Kind { Text, Number, Integer, Boolean };
    QString path;
    QString label;
    QString section;
    Kind kind = Kind::Text;
    QStringList choices;
    bool optional = false;
};

struct ScenarioGeometry
{
    bool available = false;
    double columns = 0, rows = 0, dx = 0, dy = 0;
    double west = 0, east = 0, south = 0, north = 0;
    double interfaceColumn = 0, refinementRatio = 0, localTimeRatio = 0;
    QString summary;
};

// A lossless JSON editor for RunConfig v1. Checks JSON structure and editable
// value types only; tsunami-config and the chosen backend own admission.
class ScenarioDocument
{
public:
    bool load(const QString& path, QString* error = nullptr);
    bool save(const QString& path, QString* error = nullptr, const LoadControl& control = {});
    // An in-place worker save may commit an older snapshot while this draft
    // receives edits. Advance its disk revision without adopting that draft.
    void noteSavedRevision(const ScenarioDocument& captured, const ScenarioDocument& saved);
    bool setConfiguration(const QJsonObject& configuration, QString* error = nullptr);
    const QJsonObject& configuration() const { return configuration_; }
    QString filePath() const { return filePath_; }
    ProjectMountLeaseSet sourceLifetime() const { return sourceLifetime_; }
    bool isDirty() const { return dirty_; }
    bool isLoaded() const { return !configuration_.isEmpty(); }

    QJsonValue value(const QString& path) const;
    bool setValue(const QString& path, const QJsonValue& value, QString* error = nullptr);
    bool removeValue(const QString& path, QString* error = nullptr);
    bool setSectionEnabled(const QString& section, bool enabled, QString* error = nullptr);
    bool bindRasterInput(const QString& raster, const QString& path,
                         const QString& sha256, QString* error = nullptr);
    ScenarioGeometry geometry() const;
    QString geometrySummary() const { return geometry().summary; }

    static QJsonObject newCoastalConfiguration();
    static QJsonObject resolveInputPaths(const QJsonObject& configuration,
                                         const QString& baseDirectory);
    static const QVector<ScenarioField>& fields();
    static QString validateStructure(const QJsonObject& configuration);

private:
    QJsonObject configuration_;
    QString filePath_;
    QString sourceSha256_;
    ProjectMountLeaseSet sourceLifetime_;
    bool dirty_ = false;
};
