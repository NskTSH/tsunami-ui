#include "SolverModelPreflight.h"

#include "PreparedBuildingGeometry.h"
#include "PreparedSolverInput.h"
#include "PreparedSolverPorts.h"
#include "SolverHostProtocol.h"
#include "SolverLibrary.h"
#include "model/ProjectStorage.h"
#include "model/WorkspaceDocument.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtEndian>

#include <bit>
#include <cmath>
#include <exception>
#include <limits>

namespace {
constexpr quint64 MaximumBytes = 512ULL * 1024 * 1024;
constexpr quint64 MaximumExactInteger = 9007199254740991ULL;

// Stable typed little-endian numerical identity; never hashes C object layout,
// padding or pointers. This is an advisory input identity, not a run manifest.
class Digest {
public:
    explicit Digest(const LoadControl& control) : control_(control) {}
    void u64(quint64 value) { char bytes[8]; qToLittleEndian(value, bytes); hash_.addData(QByteArrayView(bytes, 8)); }
    void f64(double value) { u64(std::bit_cast<quint64>(value)); }
    void text(const QString& value) { const auto bytes = value.toUtf8(); raw(bytes.constData(), static_cast<quint64>(bytes.size())); }
    void raw(const char* values, quint64 count)
    {
        u64(count);
        for (quint64 offset = 0; offset < count && !control_.isCancelled(); offset += 65536)
            hash_.addData(QByteArrayView(values + offset, static_cast<qsizetype>(qMin<quint64>(65536, count - offset))));
    }
    void doubles(const double* values, quint64 count)
    {
        u64(count);
        QByteArray block(65536, Qt::Uninitialized);
        for (quint64 offset = 0; offset < count && !control_.isCancelled(); offset += 8192) {
            const auto size = qMin<quint64>(8192, count - offset);
            for (quint64 i = 0; i < size; ++i) qToLittleEndian(std::bit_cast<quint64>(values[offset + i]), block.data() + i * 8);
            hash_.addData(QByteArrayView(block.constData(), static_cast<qsizetype>(size * 8)));
        }
    }
    void indices(const uint64_t* values, quint64 count)
    {
        u64(count);
        QByteArray block(65536, Qt::Uninitialized);
        for (quint64 offset = 0; offset < count && !control_.isCancelled(); offset += 8192) {
            const auto size = qMin<quint64>(8192, count - offset);
            for (quint64 i = 0; i < size; ++i) qToLittleEndian<quint64>(values[offset + i], block.data() + i * 8);
            hash_.addData(QByteArrayView(block.constData(), static_cast<qsizetype>(size * 8)));
        }
    }
    QString result() const { return control_.isCancelled() ? QString{} : QString::fromLatin1(hash_.result().toHex()); }
private:
    const LoadControl& control_;
    QCryptographicHash hash_{QCryptographicHash::Sha256};
};

void gridDigest(Digest& digest, const nsktsh_solver_grid_v1& grid)
{
    digest.u64(static_cast<quint64>(grid.parent_index));
    digest.u64(grid.rows); digest.u64(grid.columns);
    digest.f64(grid.xll_corner); digest.f64(grid.yll_corner);
    digest.f64(grid.spacing_x); digest.f64(grid.spacing_y);
    digest.doubles(grid.depth, grid.value_count);
    digest.raw(reinterpret_cast<const char*>(grid.valid), grid.value_count);
}

bool numericIdentity(const PreparedSolverInput& prepared, quint64 budget, QJsonObject& report,
                     QString* error, const LoadControl& control)
{
    const auto& input = prepared.abi();
    quint64 bytes = 0, cells = 0, nodes = 0, triangles = 0;
    const auto take = [&](quint64 count, quint64 width) {
        if (width && count > (budget - qMin(bytes, budget)) / width) return false;
        bytes += count * width; return true;
    };
    if (!take(input.settings_json.size, 1)) { if (error) *error = QStringLiteral("Numerical settings exceed the preflight memory budget."); return false; }
    Digest digest(control);
    digest.text(QStringLiteral("nsktsh-preflight-numeric-v1"));
    digest.text(prepared.horizontalCrs()); digest.text(prepared.verticalDatum());
    digest.u64(prepared.isGeoreferenced() ? 1 : 0);
    digest.f64(input.step_seconds); digest.u64(input.steps); digest.u64(input.snapshot_interval_steps);
    digest.raw(input.settings_json.data, input.settings_json.size);
    digest.u64(input.grid_count);
    QJsonArray grids;
    QString rootHash;
    for (quint64 i = 0; i < input.grid_count; ++i) {
        if (control.isCancelled()) return false;
        const auto& grid = input.grids[i];
        if (!take(grid.value_count, 9) || !take(1, sizeof(grid)) || !take(grid.id.size, 1)) {
            if (error) *error = QStringLiteral("Numerical grids exceed the preflight memory budget."); return false;
        }
        cells += grid.value_count;
        digest.raw(grid.id.data, grid.id.size); gridDigest(digest, grid);
        quint64 validCells = 0;
        for (quint64 cell = 0; cell < grid.value_count; ++cell) {
            if ((cell & 4095U) == 0 && control.isCancelled()) return false;
            if (grid.valid[cell]) ++validCells;
        }
        grids.append(QJsonObject{{"id", QString::fromUtf8(grid.id.data, static_cast<qsizetype>(grid.id.size))},
            {"parent_index", grid.parent_index}, {"rows", QString::number(grid.rows)}, {"columns", QString::number(grid.columns)},
            {"cells", QString::number(grid.value_count)}, {"spacing_x", grid.spacing_x}, {"spacing_y", grid.spacing_y},
            {"xll_corner", grid.xll_corner}, {"yll_corner", grid.yll_corner},
            {"valid_cells", QString::number(validCells)}, {"absent_cells", QString::number(grid.value_count - validCells)}});
        if (i == 0) {
            Digest root(control);
            root.text(QStringLiteral("nsktsh-preflight-root-numeric-v1"));
            root.text(prepared.horizontalCrs()); root.text(prepared.verticalDatum());
            root.u64(prepared.isGeoreferenced() ? 1 : 0); gridDigest(root, grid);
            rootHash = root.result();
        }
    }
    digest.u64(input.mesh_count);
    QJsonArray meshes;
    for (quint64 i = 0; i < input.mesh_count; ++i) {
        if (control.isCancelled()) return false;
        const auto& mesh = input.meshes[i];
        if (!take(mesh.node_count, 24) || !take(mesh.triangle_count, 24) || !take(1, sizeof(mesh)) || !take(mesh.id.size, 1)) {
            if (error) *error = QStringLiteral("Numerical mesh buffers exceed the preflight memory budget."); return false;
        }
        nodes += mesh.node_count; triangles += mesh.triangle_count;
        digest.raw(mesh.id.data, mesh.id.size);
        digest.doubles(mesh.xy, mesh.node_count * 2); digest.doubles(mesh.node_depth, mesh.node_count);
        digest.indices(mesh.triangles, mesh.triangle_count * 3);
        meshes.append(QJsonObject{{"id", QString::fromUtf8(mesh.id.data, static_cast<qsizetype>(mesh.id.size))},
            {"nodes", QString::number(mesh.node_count)}, {"triangles", QString::number(mesh.triangle_count)}});
    }
    report = {{"canonical", prepared.isCanonical()}, {"georeferenced", prepared.isGeoreferenced()},
        {"horizontal_crs", prepared.horizontalCrs()}, {"vertical_datum", prepared.verticalDatum()},
        {"numeric_sha256", digest.result()}, {"root_numeric_sha256", rootHash}, {"grids", grids}, {"meshes", meshes},
        {"grid_cells", QString::number(cells)}, {"mesh_nodes", QString::number(nodes)}, {"mesh_triangles", QString::number(triangles)},
        {"numeric_payload_bytes", QString::number(bytes)}, {"steps", QString::number(input.steps)}, {"step_seconds", input.step_seconds}};
    return !control.isCancelled();
}
}

SolverModelPreflightResult SolverModelPreflight::check(const SolverRunOptions& options, const LoadControl& control)
try
{
    SolverModelPreflightResult result;
    QJsonArray stages;
    const auto stage = [&](const QString& id, const QString& status, const QString& message, const QJsonObject& details = {}) {
        stages.append(QJsonObject{{"id", id}, {"status", status}, {"message", message}, {"details", details}});
        control.report({QStringLiteral("model_preflight"), id, 0, 0, static_cast<quint64>(stages.size()), 6});
    };
    result.report = {{"format", "nsktsh-solver-model-preflight"}, {"schema_version", 1},
        {"advisory", true}, {"scope", "prepared request as checked; no solve or physical validation"},
        {"run_rechecks_owned_request", true}, {"writes_history_or_results", false}};
    const auto finish = [&](const QString& id, const QString& error) {
        result.cancelled = control.isCancelled();
        result.error = result.cancelled ? QStringLiteral("Model preflight cancelled.") : error;
        stage(id, result.cancelled ? QStringLiteral("cancelled") : QStringLiteral("failed"), result.error);
        result.report.insert("ready", false); result.report.insert("cancelled", result.cancelled);
        result.report.insert("error", result.error); result.report.insert("stages", stages);
        return result;
    };
    if (control.isCancelled()) return finish("request", {});
    RunProfile profile;
    QString error;
    if (!options.requestedProfileJson.isEmpty() && !RunProfile::fromJson(options.requestedProfileJson, &profile, &error)) return finish("request", error);
    if (!options.maximumMemoryBytes || !options.maximumStagingBytes ||
        (options.snapshotIntervalOverride && *options.snapshotIntervalOverride > MaximumExactInteger))
        return finish("request", QStringLiteral("Solver run resource policy is invalid."));
    if (options.hardTimeoutSeconds < 1 || options.hardTimeoutSeconds > 604800 ||
        options.cancellationGraceMilliseconds < 100 || options.cancellationGraceMilliseconds > 10000)
        return finish("request", QStringLiteral("Solver process timeout/grace policy is outside supported bounds."));
    if (!options.canonicalConfigPath.isEmpty() && options.snapshotIntervalOverride)
        return finish("request", QStringLiteral("Canonical RunConfig owns the snapshot interval; a profile override is not permitted."));
    profile.engine = RunEngine::SolverLibrary;
    profile.inputMode = options.canonicalConfigPath.isEmpty() ? RunInputMode::LegacyParameters : RunInputMode::CanonicalConfig;
    profile.canonicalConfigPath = options.canonicalConfigPath; profile.solverLibraryPath = options.libraryPath;
    if (!options.requiredSolverId.isEmpty()) profile.solverId = options.requiredSolverId;
    if (!options.requiredSolverVersion.isEmpty()) profile.solverVersion = options.requiredSolverVersion;
    profile.maximumMemoryBytes = options.maximumMemoryBytes; profile.maximumStagingBytes = options.maximumStagingBytes;
    if (options.hardTimeoutSeconds) profile.hardTimeoutSeconds = options.hardTimeoutSeconds;
    if (options.snapshotIntervalOverride) profile.snapshotIntervalSteps = *options.snapshotIntervalOverride;
    WorkspaceDocument request;
    if (!request.setRunProfile(profile, &error) ||
        (!options.parameterSnapshot.isEmpty() && !request.setParameterSnapshot(options.parameterSnapshot, &error)) ||
        !request.setGauges(options.gauges, &error) || !options.rasterImport.validate(&error) ||
        (options.modelDraft && !request.setModelDraft(*options.modelDraft, &error))) return finish("request", error);
    bool matchingDraft = false;
    RasterImportOptions storedImport;
    if (options.modelDraft) {
        const auto& domain = options.modelDraft->domainPreparation;
        matchingDraft = !domain.isEmpty() && ProjectStorage::sameFilePath(domain.value("source_path").toString(), options.bathymetryPath);
        if (matchingDraft && domain.contains("raster_import") &&
            !RasterImportOptions::fromJson(domain.value("raster_import").toObject(), storedImport, &error)) return finish("request", error);
    }
    if (options.canonicalConfigPath.isEmpty() && ((matchingDraft && storedImport != options.rasterImport) ||
        (options.rasterImport != RasterImportOptions{} && !matchingDraft)))
        return finish("request", QStringLiteral("Raster import options require the matching complete model draft so input interpretation can be restored."));
    QJsonObject identity{{"parameters", options.parameterSnapshot}, {"profile", profile.toJson()},
        {"model", options.modelDraft ? QJsonValue(options.modelDraft->toJson()) : QJsonValue(QJsonValue::Null)},
        {"gauges", GaugeDefinitions::toJson(options.gauges)}, {"raster_import", options.rasterImport.toJson()},
        {"bathymetry_path", options.bathymetryPath}, {"canonical_path", options.canonicalConfigPath}, {"library_path", options.libraryPath}};
    const auto requestedBytes = QJsonDocument(identity).toJson(QJsonDocument::Compact);
    if (requestedBytes.size() > SolverHostProtocol::MaximumRequestBytes)
        return finish("request", QStringLiteral("Preflight request metadata exceeds its byte budget."));
    result.report.insert("request_options_sha256", QString::fromLatin1(QCryptographicHash::hash(requestedBytes, QCryptographicHash::Sha256).toHex()));
    ProjectMountLeaseSet lifetime = options.sourceLifetime;
    if (!ProjectMountStore::retainPaths({options.bathymetryPath, options.canonicalConfigPath, options.libraryPath}, lifetime, &error, control))
        return finish("request", error);
    const quint64 maximum = qMin(options.maximumMemoryBytes, MaximumBytes);
    result.report.insert("budgets", QJsonObject{{"maximum_memory_bytes", QString::number(maximum)},
        {"maximum_staging_bytes", QString::number(options.maximumStagingBytes)}, {"provider_inspection_timeout_ms", 5000},
        {"reserved_disk_bytes", "0"}, {"note", "No disk reservation is made; Run checks owned staging and output again."}});
    stage("request", "passed", "Copied model, profile, source interpretation and resource policy admitted.");
    auto prepared = PreparedSolverInput::prepare(options.parameterSnapshot, options.bathymetryPath,
        options.canonicalConfigPath, &error, control, maximum,
        options.canonicalConfigPath.isEmpty() ? options.rasterImport : RasterImportOptions{});
    if (!prepared) return finish("numerical_input", error);
    const auto& base = prepared->abi();
    if (!std::isfinite(base.step_seconds) || base.step_seconds <= 0 || !base.steps ||
        base.steps > static_cast<quint64>(std::numeric_limits<int>::max()) || !std::isfinite(base.step_seconds * static_cast<double>(base.steps)))
        return finish("numerical_input", QStringLiteral("Solver time control is outside the supported visualization range."));
    QJsonObject numerical;
    if (!numericIdentity(*prepared, maximum, numerical, &error, control)) return finish("numerical_input", error);
    result.report.insert("numerical", numerical);
    stage("numerical_input", "passed", "Actual registered grid/mesh/settings buffers prepared by the application.", numerical);
    quint64 bytes = numerical.value("numeric_payload_bytes").toString().toULongLong();
    if (bytes >= maximum) return finish("output_ports", QStringLiteral("Numerical input leaves no preflight byte budget for output ports."));
    auto ports = PreparedSolverPorts::prepare(*prepared, options.gauges, profile, &error, control, maximum - bytes);
    if (!ports) return finish("output_ports", error);
    nsktsh_solver_input_v2 inputV2 = ports->abi();
    QJsonObject effectiveOutput = ports->effectiveOutput();
    quint64 portBytes = inputV2.gauges.point_count * (sizeof(nsktsh_solver_gauge_point_v2) + sizeof(QByteArray)) +
        static_cast<quint64>(QJsonDocument(effectiveOutput).toJson(QJsonDocument::Compact).size()) + sizeof(inputV2);
    for (quint64 i = 0; i < inputV2.gauges.point_count; ++i) portBytes += inputV2.gauges.points[i].id.size;
    if (portBytes > maximum - bytes) return finish("output_ports", QStringLiteral("Output ports exceed the preflight byte budget."));
    bytes += portBytes;
    result.report.insert("effective_output", effectiveOutput);
    stage("output_ports", "passed", "Typed observations and effective raster/native output policy admitted.", effectiveOutput);
    std::shared_ptr<PreparedBuildingGeometry> buildings;
    nsktsh_solver_input_v3 inputV3{};
    inputV3.abi_version = NSKTSH_SOLVER_ABI_V3; inputV3.struct_size = static_cast<uint32_t>(sizeof(inputV3));
    inputV3.structures.struct_size = static_cast<uint32_t>(sizeof(inputV3.structures));
    if (options.modelDraft && !options.modelDraft->buildings.isEmpty()) {
        buildings = PreparedBuildingGeometry::prepare(*options.modelDraft, *prepared, &error, control, maximum - bytes);
        if (!buildings) return finish("buildings", error);
        inputV3.structures = buildings->abi();
        inputV3.structures.sample_interval_steps = inputV2.base.snapshot_interval_steps;
        auto details = buildings->metadata();
        // The UI needs bounded totals/identities, not another copy of every
        // authoring polygon; detailed topology remains in owned worker arrays.
        details.remove("objects");
        details.insert("sample_interval_steps", QString::number(inputV3.structures.sample_interval_steps));
        const auto& structures = inputV3.structures;
        quint64 geometryBytes = structures.cell_owner_count * sizeof(uint32_t) +
            structures.face_count * sizeof(nsktsh_solver_structure_face_v3) +
            structures.object_count * sizeof(nsktsh_solver_object_v3);
        for (quint64 i = 0; i < structures.object_count; ++i)
            geometryBytes += structures.objects[i].vertex_count * 2 * sizeof(double) + structures.objects[i].id.size;
        if (geometryBytes > maximum - bytes) return finish("buildings", QStringLiteral("Building geometry exceeds the aggregate preflight byte budget."));
        bytes += geometryBytes;
        details.insert("numeric_payload_bytes", QString::number(geometryBytes));
        result.report.insert("buildings", details);
        numerical.insert("root_binding_sha256", buildings->rootBindingSha256());
        result.report.insert("numerical", numerical);
        stage("buildings", "passed", "Catalog mapped to the exact numerical root using sealed_rigid_cells_v1.", details);
    } else stage("buildings", "passed", "No buildings requested; ABI v3 uses its canonical empty structures port.");
    if (control.isCancelled()) return finish("provider", {});
    const auto inspection = SolverHostProtocol::inspect(options.libraryPath, &error, 5000, options.hostExecutablePath, control.cancelled);
    if (!inspection) return finish("provider", error);
    const QJsonObject provider{{"id", inspection->id}, {"version", inspection->version}, {"display_name", inspection->displayName},
        {"abi_version", static_cast<int>(inspection->abiVersion)}, {"capabilities", QString::number(inspection->capabilities)},
        {"gauge_evaluation_method", static_cast<int>(inspection->gaugeEvaluationMethod)}, {"native_basis_mask", QString::number(inspection->nativeBasisMask)},
        {"raster_quantity_mask", QString::number(inspection->rasterQuantityMask)}, {"isolated_inspection", true}};
    result.report.insert("provider", provider);
    if (!options.requiredSolverId.isEmpty() && inspection->id != options.requiredSolverId)
        return finish("provider", QStringLiteral("Solver identity mismatch: requested %1, library provides %2.").arg(options.requiredSolverId, inspection->id));
    if (!options.requiredSolverVersion.isEmpty() && inspection->version != options.requiredSolverVersion)
        return finish("provider", QStringLiteral("Solver library version differs from the selected run profile."));
    stage("provider", "passed", "Selected provider queried in an isolated child; no module was loaded in this process.", provider);
    if (buildings && inspection->abiVersion < NSKTSH_SOLVER_ABI_V3)
        return finish("capabilities", QStringLiteral("Buildings require solver ABI v3 with rigid-cell geometry and object-load capabilities."));
    if (inspection->abiVersion < NSKTSH_SOLVER_ABI_V2 && ports->requiresV2())
        return finish("capabilities", QStringLiteral("Requested observations, native fields or raster quantities require solver ABI v2."));
    const SolverCapabilityDescriptor descriptor{inspection->abiVersion, inspection->capabilities,
        inspection->gaugeEvaluationMethod, inspection->nativeBasisMask, inspection->rasterQuantityMask};
    inputV3.base = inputV2;
    const bool admitted = inspection->abiVersion == NSKTSH_SOLVER_ABI_V3 ? SolverLibrary::validateCapabilities(inputV3, descriptor, &error)
        : inspection->abiVersion == NSKTSH_SOLVER_ABI_V2 ? SolverLibrary::validateCapabilities(inputV2, descriptor, &error)
        : SolverLibrary::validateCapabilities(inputV2.base, descriptor, &error);
    if (!admitted) return finish("capabilities", error);
    if (inspection->abiVersion >= NSKTSH_SOLVER_ABI_V2 && inputV2.native_output.quantity_mask) {
        auto native = effectiveOutput.value("native_request").toObject();
        native.insert("basis_mask", QString::number(inputV2.native_output.basis_mask & descriptor.nativeBasisMask));
        native.insert("allow_dynamic_mesh", inputV2.native_output.allow_dynamic_mesh != 0 &&
            (descriptor.capabilities & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) != 0);
        effectiveOutput.insert("native_request", native);
    }
    auto gauges = effectiveOutput.value("gauge_request").toObject();
    gauges.insert("evaluation_method", inputV2.gauges.point_count ? static_cast<int>(descriptor.gaugeEvaluationMethod) : 0);
    effectiveOutput.insert("gauge_request", gauges);
    result.report.insert("effective_output", effectiveOutput);
    auto budgets = result.report.value("budgets").toObject();
    budgets.insert("owned_payload_bytes", QString::number(bytes));
    budgets.insert("note", "Owned numeric payload estimate; parser/allocator and isolated host overhead are separate. No disk reservation is made; Run checks owned staging and output again.");
    result.report.insert("budgets", budgets);
    identity.insert("numerical_sha256", numerical.value("numeric_sha256"));
    identity.insert("provider", provider);
    identity.insert("effective_output", effectiveOutput);
    identity.insert("buildings", result.report.value("buildings"));
    const auto requestBytes = QJsonDocument(identity).toJson(QJsonDocument::Compact);
    if (requestBytes.size() > SolverHostProtocol::MaximumRequestBytes) return finish("capabilities", QStringLiteral("Preflight identity metadata exceeds its byte budget."));
    if (control.isCancelled()) return finish("capabilities", {});
    result.report.insert("request_sha256", QString::fromLatin1(QCryptographicHash::hash(requestBytes, QCryptographicHash::Sha256).toHex()));
    stage("capabilities", "passed", "Highest advertised ABI admitted the exact prepared request; Run prepares and checks its final owned request again.");
    if (control.isCancelled()) return finish("capabilities", {});
    result.ready = true;
    result.report.insert("ready", true); result.report.insert("cancelled", false); result.report.insert("error", QString{});
    result.report.insert("stages", stages);
    return result;
}
catch (const std::exception& exception)
{
    SolverModelPreflightResult result;
    result.cancelled = control.isCancelled();
    result.error = QStringLiteral("Model preflight failed: %1").arg(QString::fromUtf8(exception.what()));
    result.report = {{"format", "nsktsh-solver-model-preflight"}, {"schema_version", 1}, {"ready", false},
        {"cancelled", result.cancelled}, {"error", result.error}, {"advisory", true}, {"writes_history_or_results", false},
        {"run_rechecks_owned_request", true}, {"stages", QJsonArray{QJsonObject{{"id", "internal"},
            {"status", result.cancelled ? "cancelled" : "failed"}, {"message", result.error}, {"details", QJsonObject{}}}}}};
    return result;
}
