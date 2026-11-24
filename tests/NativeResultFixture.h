#pragma once

#include "solver/SolverNativeOutput.h"
#include "model/NativeResultIndex.h"
#include "model/TerminalRunManifest.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace NativeFixture {
inline QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
inline bool Write(const QString& path, const QByteArray& data)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(data) == data.size(); }
inline QString Hash(const QByteArray& data)
{ return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()); }
inline QJsonObject Object(const QString& path) { return QJsonDocument::fromJson(Read(path)).object(); }
inline QString Path(const QString& parent, const QString& name) { return QDir(parent).filePath(name); }

struct Input {
    std::array<double, 4> depth{2, 4, 8, 16};
    std::array<uint8_t, 4> valid{1, 1, 1, 1};
    nsktsh_solver_grid_v1 grid{};
    nsktsh_solver_input_v2 value{};
    Input()
    {
        grid.struct_size = sizeof(grid); grid.parent_index = -1; grid.rows = 2; grid.columns = 2;
        grid.xll_corner = 0; grid.yll_corner = 0; grid.spacing_x = 2; grid.spacing_y = 1;
        grid.depth = depth.data(); grid.valid = valid.data(); grid.value_count = 4;
        value.abi_version = NSKTSH_SOLVER_ABI_V2; value.struct_size = sizeof(value);
        value.base.abi_version = NSKTSH_SOLVER_ABI_V1; value.base.struct_size = sizeof(value.base);
        value.base.grids = &grid; value.base.grid_count = 1; value.base.step_seconds = 0.25; value.base.steps = 2;
        value.base.snapshot_interval_steps = 1; value.gauges.struct_size = sizeof(value.gauges);
        value.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
        value.native_output.struct_size = sizeof(value.native_output); value.native_output.allow_dynamic_mesh = 1;
        value.native_output.quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
        value.native_output.basis_mask = 7;
        value.raster_quantity_mask = value.native_output.quantity_mask;
        value.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT |
            NSKTSH_SOLVER_CAP_CANCELLATION | NSKTSH_SOLVER_CAP_NATIVE_OUTPUT;
    }
};

struct Geometry {
    std::vector<double> xy{0, 0, 4, 0, 4, 2, 0, 2};
    std::vector<double> depth{2, 4, 8, 16};
    std::vector<uint64_t> triangles{0, 1, 2, 0, 2, 3};
    std::vector<uint64_t> edges{0, 1, 1, 2, 2, 3, 3, 0};
    std::vector<uint32_t> tags{1, 2, 3, 4};
    nsktsh_solver_geometry_v2 value{};
    explicit Geometry(bool refined = false)
    {
        if (refined) { xy.insert(xy.end(), {1.3, 0.8}); depth.push_back(5);
            triangles = {0, 1, 4, 1, 2, 4, 2, 3, 4, 3, 0, 4}; }
        reset();
    }
    void reset()
    {
        value.struct_size = sizeof(value); value.xy = xy.data(); value.node_depth = depth.data(); value.node_count = depth.size();
        value.triangles = triangles.data(); value.triangle_count = triangles.size() / 3;
        value.boundary_edges = edges.data(); value.boundary_tags = tags.data(); value.boundary_edge_count = tags.size();
    }
    std::vector<double> polynomial(quint32 basis, quint64 step, bool jumps = true) const
    {
        std::vector<double> result;
        for (std::size_t e = 0; e < triangles.size() / 3; ++e) {
            const auto x = [&](std::size_t v) { return xy[static_cast<std::size_t>(triangles[e * 3 + v] * 2)]; };
            const auto y = [&](std::size_t v) { return xy[static_cast<std::size_t>(triangles[e * 3 + v] * 2 + 1)]; };
            const auto f = [&](double px, double py) { return static_cast<double>(step) + (jumps ? static_cast<double>(e) * 100 : 0) +
                (basis == 1 ? 7.0 : basis == 2 ? px + 2 * py : px * px + px * py + py * py); };
            if (basis == 1) result.push_back(f(0, 0));
            else { for (std::size_t v = 0; v < 3; ++v) result.push_back(f(x(v), y(v)));
                if (basis == 3) for (const auto pair : {std::array<std::size_t, 2>{0, 1}, {1, 2}, {2, 0}})
                    result.push_back(f((x(pair[0]) + x(pair[1])) / 2, (y(pair[0]) + y(pair[1])) / 2)); }
        }
        return result;
    }
};

inline nsktsh_solver_native_field_v2 Field(const Geometry& geometry, const Input& input,
    const std::vector<double>& values, quint32 basis, quint64 step, quint64 epoch = 0, quint32 quantity = NSKTSH_SOLVER_QUANTITY_ETA)
{
    nsktsh_solver_native_field_v2 field{}; field.struct_size = sizeof(field); field.quantity = quantity;
    field.epoch_id = epoch; field.completed_step = step; field.time_seconds = static_cast<double>(step) * input.value.base.step_seconds;
    field.basis = basis; field.element_count = geometry.value.triangle_count; field.dofs_per_element = basis == 1 ? 1 : basis == 2 ? 3 : 6;
    field.values = values.data(); field.value_count = values.size(); return field;
}

inline QJsonObject Policy(const Input& input)
{
    QByteArray bits(8, Qt::Uninitialized); qToLittleEndian<quint64>(std::bit_cast<quint64>(input.value.base.step_seconds), bits.data());
    return {{"format", "nsktsh-solver-output-request"}, {"schema_version", 1}, {"source", "project"},
        {"steps", QString::number(input.value.base.steps)}, {"step_seconds_f64le", QString::fromLatin1(bits.toHex())},
        {"snapshot_interval_steps", QString::number(input.value.base.snapshot_interval_steps)},
        {"required_capabilities", QString::number(input.value.required_capabilities)},
        {"native_request", QJsonObject{{"quantity_mask", QString::number(input.value.native_output.quantity_mask)},
            {"basis_mask", QString::number(input.value.native_output.basis_mask)},
            {"allow_dynamic_mesh", input.value.native_output.allow_dynamic_mesh != 0},
            {"require_dynamic_mesh", (input.value.required_capabilities & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) != 0}}}};
}

inline bool Manifest(const QString& path, const QJsonArray& artifacts, const QJsonObject& policy, const QString& id = QStringLiteral("native-fixture"))
{
    const QJsonObject manifest{{"schema_version", 1}, {"run_id", id}, {"build", QJsonObject{}}, {"runtime", QJsonObject{}},
        {"effective_config", QJsonObject{{"solver_output", policy}}}, {"artifacts", artifacts},
        {"started_at_utc", "2026-10-29T00:00:00Z"}, {"finished_at_utc", "2026-10-29T00:00:01Z"},
        {"terminal_outcome", QJsonObject{{"status", "completed"}, {"code", "completed"}, {"message", "native fixture"}, {"exit_code", 0}, {"details", QJsonArray{}}}}};
    return Write(Path(path, "run_manifest.json"), QJsonDocument(manifest).toJson(QJsonDocument::Compact));
}

inline bool Package(const QString& path, bool dynamic, quint32 basis, QString* error)
{
    if (!QDir().mkpath(path)) return false;
    Input input;
    SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL * 1024 * 1024, 64ULL * 1024 * 1024);
    if (!output.begin(path, error)) return false;
    Geometry initial; if (!output.appendGeometry(initial.value, error)) return false;
    Geometry refined(true);
    for (quint64 step = 0; step <= input.value.base.steps; ++step) {
        const Geometry* geometry = &initial; quint64 epoch = 0;
        if (dynamic && step >= 1) {
            if (step == 1) { refined.value.epoch_id = 1; refined.value.first_step = 1; refined.value.time_seconds = 0.25;
                if (!output.appendGeometry(refined.value, error)) return false; }
            geometry = &refined; epoch = 1;
        }
        const auto values = geometry->polynomial(basis, step);
        QList<NativeRasterProjection> projections;
        if (!output.appendField(Field(*geometry, input, values, basis, step, epoch), projections, error)) return false;
    }
    QJsonArray artifacts; QJsonObject metadata;
    return output.finish(artifacts, metadata, error) && Manifest(path, artifacts, Policy(input));
}

// Re-sign a deliberately changed artifact so the negative reaches semantic
// admission rather than stopping at the outer ledger checksum.
inline bool ReplaceArtifact(const QString& directory, const QString& artifactId, const QByteArray& bytes)
{
    auto manifest = Object(Path(directory, "run_manifest.json")); auto artifacts = manifest.value("artifacts").toArray(); bool found = false;
    for (qsizetype i = 0; i < artifacts.size(); ++i) {
        auto artifact = artifacts[i].toObject(); if (artifact.value("id").toString() != artifactId) continue;
        if (!Write(Path(directory, artifact.value("path").toString()), bytes)) return false;
        artifact.insert("sha256", Hash(bytes)); artifact.insert("size_bytes", bytes.size()); artifacts[i] = artifact; found = true;
    }
    manifest.insert("artifacts", artifacts);
    return found && Write(Path(directory, "run_manifest.json"), QJsonDocument(manifest).toJson(QJsonDocument::Compact));
}
} // namespace NativeFixture
