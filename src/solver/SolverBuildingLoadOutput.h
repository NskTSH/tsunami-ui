#pragma once

#include "model/LoadControl.h"
#include "nsktsh_solver_api_v3.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <memory>

// Copies the complete request geometry before a provider can run and consumes
// each borrowed load sample synchronously. No gauge/raster substitute exists.
class SolverBuildingLoadOutput final
{
public:
    static constexpr quint64 MaximumBytes = 192ULL * 1024 * 1024;
    SolverBuildingLoadOutput(const nsktsh_solver_input_v3& input,
                             QString horizontalCrs, QString verticalDatum,
                             quint64 maximumBytes = MaximumBytes);
    ~SolverBuildingLoadOutput();
    SolverBuildingLoadOutput(const SolverBuildingLoadOutput&) = delete;
    SolverBuildingLoadOutput& operator=(const SolverBuildingLoadOutput&) = delete;
    bool enabled() const;
    quint64 bytesWritten() const;
    void setByteLimit(quint64 maximumBytes);
    const nsktsh_solver_grid_v1& root() const;
    bool begin(const QString& stagingDirectory, QString* error = nullptr,
               const LoadControl& control = {});
    bool append(const nsktsh_solver_object_load_sample_v3& sample,
                QString* error = nullptr, const LoadControl& control = {});
    bool finish(QJsonArray& artifacts, QStringList& datasetLines, int datasetIndex,
                QJsonObject& loadMetadata, QString* error = nullptr,
                const LoadControl& control = {});
private:
    struct State;
    std::unique_ptr<State> state_;
};
