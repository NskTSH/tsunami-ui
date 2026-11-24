#pragma once

#include "model/LoadControl.h"
#include "nsktsh_solver_api_v3.h"

#include <QJsonObject>
#include <QString>
#include <memory>

// Host-owned persistence. A DLL supplies only transient numeric frame buffers.
// A new final package becomes visible only after normal reader admission.
class SolverResultPackage
{
public:
    SolverResultPackage(QString destination, QString runId, QString solverId,
                        QString solverVersion, QString horizontalCrs, QString verticalDatum,
                        const nsktsh_solver_input_v1& input, quint64 maximumFrameBytes,
                        quint64 maximumStagingBytes, LoadControl control);
    SolverResultPackage(QString destination, QString runId, QString solverId,
                        QString solverVersion, QString horizontalCrs, QString verticalDatum,
                        const nsktsh_solver_input_v2& input, uint32_t gaugeEvaluationMethod,
                        quint64 maximumFrameBytes, quint64 maximumStagingBytes, LoadControl control);
    SolverResultPackage(QString destination, QString runId, QString solverId,
                        QString solverVersion, QString horizontalCrs, QString verticalDatum,
                        const nsktsh_solver_input_v3& input, uint32_t gaugeEvaluationMethod,
                        quint64 maximumFrameBytes, quint64 maximumStagingBytes, LoadControl control);
    ~SolverResultPackage();
    SolverResultPackage(const SolverResultPackage&) = delete;
    SolverResultPackage& operator=(const SolverResultPackage&) = delete;

    bool begin(QString* error);
    bool appendFrame(const nsktsh_solver_frame_v1& frame, QString* error);
    bool appendGauge(const nsktsh_solver_gauge_sample_v2& sample, QString* error);
    bool appendBuildingLoad(const nsktsh_solver_object_load_sample_v3& sample, QString* error);
    bool appendGeometry(const nsktsh_solver_geometry_v2& geometry, QString* error);
    bool appendNativeField(const nsktsh_solver_native_field_v2& field, QString* error);
    // Immutable journal/execution identity, written as a required ledger artifact.
    bool setHostRunBinding(const QJsonObject& binding, QString* error);
    bool finish(const QJsonObject& settings, QString* error);
    int frameCount() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};
