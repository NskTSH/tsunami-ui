#pragma once

#include "LoadControl.h"

#include <QJsonObject>
#include <QString>
#include <QPointF>
#include <QVector>

struct PreparedMeshTriangle;

// Validates only the regular, land-preserving Gmsh 2.2 ASCII lattice emitted by
// prepare-domain: ordered nodes, outer boundary lines, then ordered CCW triangle
// pairs. This is intentionally not an arbitrary user-mesh importer. The hash is
// computed from the exact bounded bytes that are subsequently parsed.
bool validatePreparedMesh(const QString& path, const QJsonObject& metadata,
    int rows, int columns, double xllCorner, double yllCorner, double cellSize,
    QString* error = nullptr, const LoadControl& control = {});

// Parses a hash-bound V2 mesh through the shared strict topology reader and
// exposes its actual geometry for preview and native DG scenario admission.
bool loadPreparedConformingMesh(const QString& path, const QJsonObject& metadata,
    int rows, int columns, double xllCorner, double yllCorner, double cellSize,
    QVector<QPointF>& nodes, QVector<PreparedMeshTriangle>& triangles,
    QString* error = nullptr, const LoadControl& control = {});
