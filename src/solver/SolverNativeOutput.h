#pragma once

#include "model/LoadControl.h"
#include "nsktsh_solver_api_v2.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <memory>
#include <vector>

struct NativeRasterProjection
{
    uint32_t quantity = 0;
    quint64 step = 0;
    double timeSeconds = 0;
    quint64 rows = 0, columns = 0;
    std::vector<double> values; // Owned, row-major north-first.
};

class SolverNativeOutput final
{
public:
    SolverNativeOutput(const nsktsh_solver_input_v2& input, QString crs, QString datum,
                       quint64 maximumMemoryBytes, quint64 maximumStagingBytes);
    ~SolverNativeOutput();
    SolverNativeOutput(const SolverNativeOutput&) = delete;
    SolverNativeOutput& operator=(const SolverNativeOutput&) = delete;
    bool begin(const QString& stagingDirectory, QString* error = nullptr,
               const LoadControl& control = {});
    bool setRemainingBudget(quint64 available, QString* error = nullptr);
    bool appendGeometry(const nsktsh_solver_geometry_v2& geometry, QString* error = nullptr,
                        const LoadControl& control = {});
    bool appendField(const nsktsh_solver_native_field_v2& field,
                     QList<NativeRasterProjection>& projections, QString* error = nullptr,
                     const LoadControl& control = {});
    // Appends native-owned ledger entries, preserving caller raster/gauge entries.
    bool finish(QJsonArray& artifacts, QJsonObject& nativeMetadata, QString* error = nullptr,
                const LoadControl& control = {});
    quint64 bytesWritten() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};
