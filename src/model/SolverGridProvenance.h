#pragma once

#include "LoadControl.h"
#include "nsktsh_solver_api.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <cstdint>
#include <memory>
#include <vector>

class TerminalRunManifest;

// Identity of the actual application-owned numerical root, independent of run,
// file/container, provider, cadence and unstructured discretization identities.
class SolverGridProvenance final
{
public:
    static constexpr quint64 MaximumDataBytes = 512ULL * 1024 * 1024;
    static constexpr qint64 MaximumDescriptorBytes = 64 * 1024;
    static bool write(const QString& stagingDirectory, const nsktsh_solver_grid_v1& root,
                      const QString& horizontalCrs, const QString& verticalDatum,
                      QJsonArray& artifacts, SolverGridProvenance& output,
                      QString* error = nullptr, const LoadControl& control = {},
                      quint64 maximumBytes = MaximumDataBytes);
    // Absent optional provenance is compatible with old CLI packages. Present
    // provenance is always fully checked, including actual depth/mask bytes.
    static bool load(const TerminalRunManifest& manifest, SolverGridProvenance& output,
                     QString* error = nullptr, const LoadControl& control = {});
    // Compare an admitted north-first decoded bathymetry raster to the bound
    // input payload without allocating another depth grid. Signed zero is
    // numerically equivalent; the source bytes still require their exact SHA.
    bool verifyDepth(const TerminalRunManifest& manifest, const std::vector<double>& northFirstValues,
                     QString* error = nullptr, const LoadControl& control = {}) const;

    bool isValid() const { return !identity_.isEmpty(); }
    QString gridIdentity() const { return identity_; }
    quint64 rows() const { return rows_; }
    quint64 columns() const { return columns_; }
    double xllCorner() const { return xll_; }
    double yllCorner() const { return yll_; }
    double spacingX() const { return dx_; }
    double spacingY() const { return dy_; }
    QString horizontalCrs() const { return crs_; }
    QString verticalDatum() const { return datum_; }
    QString orientation() const { return QStringLiteral("north_to_south"); }
    QJsonObject descriptor() const { return descriptor_; }
    quint64 bytesWritten() const { return bytes_; }
    // Immutable north-first mask captured during the existing strict payload
    // verification/write. No file access or ownership of the source is needed.
    std::shared_ptr<const std::vector<std::uint8_t>> validMask() const { return validMask_; }

private:
    QJsonObject descriptor_;
    QString identity_, crs_, datum_;
    quint64 rows_ = 0, columns_ = 0, bytes_ = 0;
    double xll_ = 0, yll_ = 0, dx_ = 0, dy_ = 0;
    std::shared_ptr<const std::vector<std::uint8_t>> validMask_;
};
