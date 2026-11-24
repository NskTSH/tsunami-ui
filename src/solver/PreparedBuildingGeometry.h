#pragma once

#include "model/LoadControl.h"
#include "nsktsh_solver_api_v3.h"

#include <QJsonObject>
#include <QString>
#include <QPointF>
#include <QVector>
#include <memory>

struct ModelDraft;
class PreparedSolverInput;

// Shared ABI-only identities for snapshots and results. These check bounded
// array shapes/pointers and finite numbers; topology admission remains the
// responsibility of the caller. Cadence and the self-reported SHA are excluded.
QString SolverStructuresRootBindingSha256(const nsktsh_solver_grid_v1& root,
    const QString& horizontalCrs, const QString& verticalDatum,
    QString* error = nullptr, const LoadControl& control = {});
QString SolverStructuresGeometrySha256(const nsktsh_solver_grid_v1& root,
    const nsktsh_solver_structures_v3& structures,
    const QString& horizontalCrs, const QString& verticalDatum,
    QString* error = nullptr, const LoadControl& control = {});

// Owns a sealed_rigid_cells_v1 numerical snapshot, separate from terrain
// validity. This first method supports one static regular grid, sealed walls,
// no overtopping, and no flow through openings or beneath raised floors.
class PreparedBuildingGeometry final
{
public:
    static constexpr quint64 DefaultMaximumBytes = 64ULL * 1024 * 1024;
    static constexpr quint64 MaximumRootCells = 1000000;
    static constexpr quint64 MaximumOccupiedCells = 100000;
    static constexpr quint64 MaximumFaces = 100000;
    static constexpr quint64 MaximumGeometryOperations = 32000000;

    static std::shared_ptr<PreparedBuildingGeometry> prepare(
        const ModelDraft& draft, const PreparedSolverInput& numericalInput,
        QString* error = nullptr, const LoadControl& control = {},
        quint64 maximumBytes = DefaultMaximumBytes);
    // The caller owns an immutable root snapshot for this synchronous call.
    // No root pointer is retained. Uses the same numerical method as prepare;
    // a UI preview is solver-bound only when its root/catalog identities agree.
    static std::shared_ptr<PreparedBuildingGeometry> prepareRoot(
        const ModelDraft& draft, const nsktsh_solver_grid_v1& root,
        const QString& horizontalCrs, const QString& verticalDatum, bool georeferenced,
        QString* error = nullptr, const LoadControl& control = {},
        quint64 maximumBytes = DefaultMaximumBytes);
    // Exact supported metric declarations; never transforms/relabels a CRS.
    static bool metricCrsSupported(const QString& horizontalCrs);
    static QVector<QPointF> canonicalObjectFootprint(const QVector<QPointF>&,
        QString* error = nullptr, const LoadControl& control = {});
    ~PreparedBuildingGeometry();
    PreparedBuildingGeometry(const PreparedBuildingGeometry&) = delete;
    PreparedBuildingGeometry& operator=(const PreparedBuildingGeometry&) = delete;

    // All pointers remain owned by this object, independent of the draft/input.
    // The parent can copy this view and choose its load cadence (default 1).
    const nsktsh_solver_structures_v3& abi() const;
    QJsonObject metadata() const;
    QString geometrySha256() const;
    QString rootBindingSha256() const;
    QString catalogSha256() const;

private:
    PreparedBuildingGeometry();
    struct Storage;
    std::unique_ptr<Storage> storage_;
};
