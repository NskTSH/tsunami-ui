#pragma once

#include "model/LoadControl.h"
#include "model/RasterSource.h"
#include "nsktsh_solver_api.h"

#include <QJsonObject>
#include <QString>
#include <memory>

// Application-owned immutable numerical snapshot. No source file, QObject or
// project lifetime is needed after prepare succeeds. Keep this object alive
// until the plugin's synchronous solve call has returned.
class PreparedSolverInput final
{
public:
    static constexpr quint64 DefaultMaximumBytes = 512ULL * 1024 * 1024;
    static std::shared_ptr<PreparedSolverInput> prepare(
        const QJsonObject& parameterSnapshot, const QString& bathymetryPath,
        const QString& canonicalConfigPath, QString* error = nullptr,
        const LoadControl& control = {}, quint64 maximumBytes = DefaultMaximumBytes,
        const RasterImportOptions& rasterImport = {});

    // Captured resolved RunConfig only: no canonicalConfigPath reread. The
    // caller keeps managed source backing alive until this call completes.
    // Same existing numeric/source checks, NOT provider capability admission.
    static std::shared_ptr<PreparedSolverInput> prepareCanonicalObject(
        const QJsonObject& resolvedConfiguration, QString* error = nullptr,
        const LoadControl& control = {}, quint64 maximumBytes = DefaultMaximumBytes);

    ~PreparedSolverInput();
    PreparedSolverInput(const PreparedSolverInput&) = delete;
    PreparedSolverInput& operator=(const PreparedSolverInput&) = delete;
    PreparedSolverInput(PreparedSolverInput&&) = delete;
    PreparedSolverInput& operator=(PreparedSolverInput&&) = delete;

    const nsktsh_solver_input_v1& abi() const;
    QString horizontalCrs() const;
    QString verticalDatum() const;
    bool isGeoreferenced() const;
    bool isCanonical() const;
    // Owned calculation output policy admitted with the numerical input.
    // Application destination/run identity are excluded; no live JSON reread.
    QJsonObject canonicalOutput() const;

private:
    static std::shared_ptr<PreparedSolverInput> prepareImpl(
        const QJsonObject& parameterSnapshot, const QString& bathymetryPath,
        const QString& canonicalConfigPath, const QJsonObject* capturedCanonical,
        QString* error, const LoadControl& control, quint64 maximumBytes,
        const RasterImportOptions& rasterImport);
    PreparedSolverInput();
    struct Storage;
    std::unique_ptr<Storage> storage_;
};
