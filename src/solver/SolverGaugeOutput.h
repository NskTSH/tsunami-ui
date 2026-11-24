#pragma once

#include "model/LoadControl.h"
#include "nsktsh_solver_api_v2.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <memory>

// Consumes transient native observations in request order. The application
// owns the canonical CSV; no raster interpolation substitutes for this port.
class SolverGaugeOutput final
{
public:
    static constexpr quint64 MaximumBytes = 64ULL * 1024 * 1024;
    SolverGaugeOutput(const nsktsh_solver_input_v2& input, quint32 evaluationMethod,
                      QString horizontalCrs, QString verticalDatum,
                      quint64 maximumBytes = MaximumBytes);
    ~SolverGaugeOutput();
    SolverGaugeOutput(const SolverGaugeOutput&) = delete;
    SolverGaugeOutput& operator=(const SolverGaugeOutput&) = delete;

    bool enabled() const;
    quint64 bytesWritten() const;
    // Before interleaving another package stream, the caller can supply
    // bytesWritten()+its remaining shared budget. Every write checks this cap.
    void setByteLimit(quint64 maximumBytes);
    bool begin(const QString& stagingDirectory, QString* error = nullptr,
               const LoadControl& control = {});
    bool append(const nsktsh_solver_gauge_sample_v2& sample, QString* error = nullptr,
                const LoadControl& control = {});
    bool finish(QJsonArray& artifacts, QStringList& datasetLines, int datasetIndex,
                QJsonObject& observationMetadata, QString* error = nullptr,
                const LoadControl& control = {});

private:
    struct State;
    std::unique_ptr<State> state_;
};
