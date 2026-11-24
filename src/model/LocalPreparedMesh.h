#pragma once

#include "PreparedDomain.h"
#include <QByteArray>
#include <QJsonObject>
#include <optional>

struct LocalPreparedMesh
{
    QByteArray bytes;
    QJsonObject descriptor;
    QJsonObject statistics;
};

// Data preparation only. Geometry is generated locally from the admitted grid;
// this module does not load or execute any numerical solver.
std::optional<LocalPreparedMesh> buildLocalPreparedMesh(
    const PreparedDomain& grid, const QJsonObject& adaptation,
    bool schemaTwo, QString* error, const LoadControl& control = {});
