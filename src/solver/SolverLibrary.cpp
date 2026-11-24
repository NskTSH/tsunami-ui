#include "SolverLibrary.h"

#include <QByteArrayView>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLibrary>
#include <QMap>
#include <QRegularExpression>
#include <QSet>

#include <cmath>
#include <chrono>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

namespace {
constexpr uint64_t KnownCapabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID |
    NSKTSH_SOLVER_CAP_GRID_HIERARCHY | NSKTSH_SOLVER_CAP_TRIANGLE_MESH |
    NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
constexpr uint64_t MandatoryCapabilities = NSKTSH_SOLVER_CAP_RASTER_OUTPUT |
    NSKTSH_SOLVER_CAP_CANCELLATION;
constexpr uint64_t MaximumDomains = 1024;
constexpr uint64_t MaximumValues = UINT64_C(64) * 1024 * 1024 * 1024 / sizeof(double);
constexpr uint64_t KnownV2Capabilities = KnownCapabilities | NSKTSH_SOLVER_CAP_GAUGE_OUTPUT |
    NSKTSH_SOLVER_CAP_NATIVE_OUTPUT | NSKTSH_SOLVER_CAP_DYNAMIC_MESH;
constexpr uint64_t StructureCapabilities = NSKTSH_SOLVER_CAP_RIGID_CELLS | NSKTSH_SOLVER_CAP_OBJECT_LOADS;
constexpr uint64_t KnownV3Capabilities = KnownV2Capabilities | StructureCapabilities;
constexpr uint64_t KnownBasisMask = NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P0) |
    NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P1) |
    NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P2);
constexpr uint64_t KnownQuantityMask = UINT64_C(127);
constexpr uint64_t RasterQuantityMask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA) |
    NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X) |
    NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y);

bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }

bool SafeLibraryPath(const QString& path)
{
    if (path.isEmpty()) return false;
    QString current = QFileInfo(path).absoluteFilePath();
    for (const auto& part : QDir::fromNativeSeparators(current).split('/', Qt::SkipEmptyParts)) {
        const QString lower = part.toCaseFolded();
        if (lower == QStringLiteral("secrets") || lower.startsWith(QStringLiteral(".env")) ||
            lower.endsWith(QStringLiteral(".pfx")) || lower.endsWith(QStringLiteral(".key")) ||
            lower.endsWith(QStringLiteral(".pem"))) return false;
    }
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        const QString parent = info.absolutePath();
        if (parent == current) return QFileInfo(path).isFile();
        current = parent;
    }
    return false;
}

bool Text(const nsktsh_solver_string_v1& source, qsizetype maximum, QString& output)
{
    if (!source.data || source.size == 0 || source.size > static_cast<uint64_t>(maximum)) return false;
    const QByteArray bytes(source.data, static_cast<qsizetype>(source.size));
    const QString decoded = QString::fromUtf8(bytes);
    if (decoded.toUtf8() != bytes) return false;
    for (const auto character : decoded)
        if (character.unicode() < 32 || character.unicode() == 127) return false;
    output = decoded;
    return true;
}

std::shared_ptr<std::mutex> ModuleMutex(QString path)
{
#ifdef Q_OS_WIN
    path = path.toCaseFolded();
#endif
    static std::mutex registryMutex;
    static QMap<QString, std::weak_ptr<std::mutex>> registry;
    const std::lock_guard lock(registryMutex);
    for (auto entry = registry.begin(); entry != registry.end();) {
        if (entry.value().expired()) entry = registry.erase(entry);
        else ++entry;
    }
    auto result = registry.value(path).lock();
    if (!result) { result = std::make_shared<std::mutex>(); registry.insert(path, result); }
    return result;
}

QString PluginError(const nsktsh_solver_error_v1& value)
{
    const void* end = std::memchr(value.message, 0, sizeof(value.message));
    if (!end) return QStringLiteral("The solver returned an unterminated error message.");
    const auto length = static_cast<const char*>(end) - value.message;
    const QByteArray bytes(value.message, static_cast<qsizetype>(length));
    const QString decoded = QString::fromUtf8(bytes);
    if (decoded.toUtf8() != bytes) return QStringLiteral("The solver returned an invalid UTF-8 error message.");
    return decoded;
}
}

SolverLibrary::SolverLibrary() : library_(std::make_unique<QLibrary>()) {}
SolverLibrary::~SolverLibrary()
{
    // QLibrary's destructor alone retains a native library until process exit.
    // No exported code can still be running: solve() retains this owner.
    if (library_ && library_->isLoaded()) library_->unload();
}

bool SolverLibrary::validateDescriptor(const SolverCapabilityDescriptor& descriptor, QString* error)
{
    if (error) error->clear();
    const auto capabilities = descriptor.capabilities;
    const auto known = descriptor.abiVersion == NSKTSH_SOLVER_ABI_V1 ? KnownCapabilities
        : descriptor.abiVersion == NSKTSH_SOLVER_ABI_V2 ? KnownV2Capabilities : KnownV3Capabilities;
    if (descriptor.abiVersion < NSKTSH_SOLVER_ABI_V1 || descriptor.abiVersion > NSKTSH_SOLVER_ABI_V3 ||
        (capabilities & MandatoryCapabilities) != MandatoryCapabilities || (capabilities & ~known) != 0 ||
        (capabilities & (NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_TRIANGLE_MESH)) == 0)
        return Fail(error, QStringLiteral("Solver descriptor has unsupported ABI or capabilities."));
    if (descriptor.abiVersion == NSKTSH_SOLVER_ABI_V1) {
        if (descriptor.gaugeEvaluationMethod || descriptor.nativeBasisMask ||
            descriptor.rasterQuantityMask != NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA))
            return Fail(error, QStringLiteral("ABI v1 descriptor cannot advertise typed output ports."));
        return true;
    }
    const bool gauges = (capabilities & NSKTSH_SOLVER_CAP_GAUGE_OUTPUT) != 0;
    const bool native = (capabilities & NSKTSH_SOLVER_CAP_NATIVE_OUTPUT) != 0;
    const auto structures = capabilities & StructureCapabilities;
    if ((descriptor.rasterQuantityMask & ~RasterQuantityMask) != 0 ||
        (descriptor.rasterQuantityMask & NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA)) == 0 ||
        (native ? descriptor.nativeBasisMask == 0 || (descriptor.nativeBasisMask & ~KnownBasisMask) != 0 : descriptor.nativeBasisMask != 0) ||
        (!native && (capabilities & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) != 0) ||
        (gauges ? descriptor.gaugeEvaluationMethod < NSKTSH_SOLVER_GAUGE_REGULAR_STATE ||
                  descriptor.gaugeEvaluationMethod > NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE : descriptor.gaugeEvaluationMethod != 0) ||
        (structures && (structures != StructureCapabilities || (capabilities & NSKTSH_SOLVER_CAP_REGULAR_GRID) == 0)))
        return Fail(error, QStringLiteral("Solver descriptor has invalid typed output or structures capabilities."));
    return true;
}

std::shared_ptr<SolverLibrary> SolverLibrary::load(const QString& path,
                                                 QString* error, const QString& requiredId)
try
{
    if (error) error->clear();
    if (!SafeLibraryPath(path)) {
        Fail(error, QStringLiteral("Solver library is missing or is not a permitted regular file: %1").arg(path));
        return {};
    }
    auto result = std::shared_ptr<SolverLibrary>(new SolverLibrary);
    result->path_ = QFileInfo(path).canonicalFilePath();
    result->callMutex_ = ModuleMutex(result->path_);
    const std::unique_lock lock(*result->callMutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        Fail(error, QStringLiteral("Solver library is busy with another run; try again when it finishes."));
        return {};
    }
    result->library_->setFileName(result->path_);
    result->library_->setLoadHints(QLibrary::ResolveAllSymbolsHint);
    if (!result->library_->load()) {
        Fail(error, QStringLiteral("Cannot load solver library %1: %2").arg(path, result->library_->errorString()));
        return {};
    }
    const auto symbol = result->library_->resolve(NSKTSH_SOLVER_QUERY_SYMBOL);
    const auto symbolV2 = result->library_->resolve(NSKTSH_SOLVER_QUERY_V2_SYMBOL);
    const auto symbolV3 = result->library_->resolve(NSKTSH_SOLVER_QUERY_V3_SYMBOL);
    if (!symbol && !symbolV2 && !symbolV3) {
        Fail(error, QStringLiteral("Solver library does not export %1, %2 or %3.")
            .arg(QString::fromLatin1(NSKTSH_SOLVER_QUERY_SYMBOL), QString::fromLatin1(NSKTSH_SOLVER_QUERY_V2_SYMBOL),
                QString::fromLatin1(NSKTSH_SOLVER_QUERY_V3_SYMBOL)));
        return {};
    }
    static const QRegularExpression identity(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,127}$"));
    static const QRegularExpression version(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9.+_-]{0,63}$"));
    if (symbol) {
        static_assert(sizeof(symbol) == sizeof(nsktsh_solver_query_fn));
        nsktsh_solver_query_fn query = nullptr;
        std::memcpy(&query, &symbol, sizeof(query));
        result->api_.struct_size = static_cast<uint32_t>(sizeof(result->api_));
        const int32_t status = query(NSKTSH_SOLVER_ABI_V1,
            static_cast<uint32_t>(sizeof(result->api_)), &result->api_);
        if (status != NSKTSH_SOLVER_OK || result->api_.abi_version != NSKTSH_SOLVER_ABI_V1 ||
            result->api_.struct_size != sizeof(result->api_)) {
            Fail(error, QStringLiteral("Solver library has an incompatible ABI v1 descriptor.")); return {};
        }
        if (!Text(result->api_.solver_id, 128, result->id_) || !identity.match(result->id_).hasMatch() ||
            !Text(result->api_.solver_version, 64, result->version_) || !version.match(result->version_).hasMatch() ||
            !Text(result->api_.display_name, 256, result->displayName_) || !result->api_.solve ||
            !validateDescriptor(SolverCapabilityDescriptor{NSKTSH_SOLVER_ABI_V1, result->api_.capabilities}, error)) {
            Fail(error, QStringLiteral("Solver library returned an invalid descriptor or unsupported capabilities.")); return {};
        }
    }
    if (symbolV2) {
        static_assert(sizeof(symbolV2) == sizeof(nsktsh_solver_query_v2_fn));
        nsktsh_solver_query_v2_fn query = nullptr;
        std::memcpy(&query, &symbolV2, sizeof(query));
        auto& descriptor = result->apiV2_;
        descriptor.struct_size = static_cast<uint32_t>(sizeof(descriptor));
        const int32_t status = query(NSKTSH_SOLVER_ABI_V2, static_cast<uint32_t>(sizeof(descriptor)), &descriptor);
        if (status != NSKTSH_SOLVER_OK || descriptor.abi_version != NSKTSH_SOLVER_ABI_V2 ||
            descriptor.struct_size != sizeof(descriptor)) {
            Fail(error, QStringLiteral("Solver library has an incompatible ABI v2 descriptor; v1 fallback is not allowed.")); return {};
        }
        QString id, revision, name;
        if (!Text(descriptor.solver_id, 128, id) || !identity.match(id).hasMatch() ||
            !Text(descriptor.solver_version, 64, revision) || !version.match(revision).hasMatch() ||
            !Text(descriptor.display_name, 256, name) || !descriptor.solve || descriptor.reserved != 0 ||
            !validateDescriptor(SolverCapabilityDescriptor{NSKTSH_SOLVER_ABI_V2, descriptor.capabilities,
                descriptor.gauge_evaluation_method, descriptor.native_basis_mask, descriptor.raster_quantity_mask}, error)) {
            Fail(error, QStringLiteral("Solver library returned an invalid descriptor or unsupported ABI v2 capabilities; v1 fallback is not allowed.")); return {};
        }
        if (symbol && (id != result->id_ || revision != result->version_)) {
            Fail(error, QStringLiteral("Solver library ABI v1 and v2 identity/version disagree.")); return {};
        }
        result->id_ = id; result->version_ = revision; result->displayName_ = name;
    }
    if (symbolV3) {
        static_assert(sizeof(symbolV3) == sizeof(nsktsh_solver_query_v3_fn));
        nsktsh_solver_query_v3_fn query = nullptr;
        std::memcpy(&query, &symbolV3, sizeof(query));
        auto& descriptor = result->apiV3_;
        descriptor.struct_size = static_cast<uint32_t>(sizeof(descriptor));
        descriptor.base.struct_size = static_cast<uint32_t>(sizeof(descriptor.base));
        const int32_t status = query(NSKTSH_SOLVER_ABI_V3, static_cast<uint32_t>(sizeof(descriptor)), &descriptor);
        const auto& base = descriptor.base;
        if (status != NSKTSH_SOLVER_OK || descriptor.abi_version != NSKTSH_SOLVER_ABI_V3 ||
            descriptor.struct_size != sizeof(descriptor) || base.abi_version != NSKTSH_SOLVER_ABI_V2 ||
            base.struct_size != sizeof(base)) {
            Fail(error, QStringLiteral("Solver library has an incompatible ABI v3 descriptor; older ABI fallback is not allowed.")); return {};
        }
        QString id, revision, name;
        if (!Text(base.solver_id, 128, id) || !identity.match(id).hasMatch() ||
            !Text(base.solver_version, 64, revision) || !version.match(revision).hasMatch() ||
            !Text(base.display_name, 256, name) || !descriptor.solve || base.reserved != 0 ||
            (symbolV2 && !base.solve) || !validateDescriptor(SolverCapabilityDescriptor{NSKTSH_SOLVER_ABI_V3, base.capabilities,
                base.gauge_evaluation_method, base.native_basis_mask, base.raster_quantity_mask}, error)) {
            Fail(error, QStringLiteral("Solver library returned an invalid descriptor or unsupported ABI v3 capabilities; older ABI fallback is not allowed.")); return {};
        }
        if ((symbol || symbolV2) && (id != result->id_ || revision != result->version_)) {
            Fail(error, QStringLiteral("Solver library ABI v3 and older ABI identity/version disagree.")); return {};
        }
        result->id_ = id; result->version_ = revision; result->displayName_ = name;
    }
    if (!requiredId.isEmpty() && result->id_ != requiredId) {
        Fail(error, QStringLiteral("Solver identity mismatch: requested %1, library provides %2.").arg(requiredId, result->id_));
        return {};
    }
    // QLibrary needs no event delivery. Detach affinity after explicit loading,
    // so the final retained handle can be released by its finishing worker.
    result->library_->moveToThread(nullptr);
    return result;
}
catch (...)
{
    Fail(error, QStringLiteral("Solver library initialization failed or threw across the C ABI."));
    return {};
}

static bool ValidatePrepared(const nsktsh_solver_input_v1& input, uint64_t available, QString* error)
{
    if (error) error->clear();
    if (input.abi_version != NSKTSH_SOLVER_ABI_V1 || input.struct_size != sizeof(input) ||
        input.grid_count > MaximumDomains || input.mesh_count > MaximumDomains ||
        (input.grid_count == 0 && input.mesh_count == 0) ||
        (input.grid_count && !input.grids) || (input.mesh_count && !input.meshes) ||
        !std::isfinite(input.step_seconds) || input.step_seconds <= 0.0 ||
        input.steps == 0 ||
        !std::isfinite(input.step_seconds * static_cast<double>(input.steps)) ||
        input.settings_json.size > 4ULL * 1024 * 1024 ||
        (input.settings_json.size && !input.settings_json.data))
        return Fail(error, QStringLiteral("Prepared solver input has an invalid ABI, shape or run policy."));
    if (input.grid_count && (available & NSKTSH_SOLVER_CAP_REGULAR_GRID) == 0)
        return Fail(error, QStringLiteral("The selected solver does not support regular-grid input."));
    if (input.grid_count > 1 && (available & NSKTSH_SOLVER_CAP_GRID_HIERARCHY) == 0)
        return Fail(error, QStringLiteral("The selected solver does not support nested grid hierarchies."));
    if (input.mesh_count && (available & NSKTSH_SOLVER_CAP_TRIANGLE_MESH) == 0)
        return Fail(error, QStringLiteral("The selected solver does not support triangular meshes."));
    for (uint64_t index = 0; index < input.grid_count; ++index) {
        const auto& grid = input.grids[index];
        if (grid.struct_size != sizeof(grid) || grid.parent_index < -1 ||
            (grid.parent_index >= 0 && static_cast<uint64_t>(grid.parent_index) >= index) ||
            grid.rows == 0 || grid.columns == 0 || grid.rows > MaximumValues / grid.columns ||
            grid.value_count != grid.rows * grid.columns || !grid.depth || !grid.valid ||
            !std::isfinite(grid.xll_corner) || !std::isfinite(grid.yll_corner) ||
            !std::isfinite(grid.spacing_x) || !std::isfinite(grid.spacing_y) ||
            grid.spacing_x <= 0.0 || grid.spacing_y <= 0.0)
            return Fail(error, QStringLiteral("Prepared regular-grid buffers or registration are invalid."));
    }
    for (uint64_t index = 0; index < input.mesh_count; ++index) {
        const auto& mesh = input.meshes[index];
        if (mesh.struct_size != sizeof(mesh) || mesh.reserved != 0 || mesh.node_count == 0 ||
            mesh.node_count > MaximumValues / 2 || mesh.triangle_count == 0 ||
            mesh.triangle_count > MaximumValues / 3 || !mesh.xy || !mesh.node_depth || !mesh.triangles)
            return Fail(error, QStringLiteral("Prepared mesh buffers are invalid."));
    }
    if (input.settings_json.size) {
        const QByteArray bytes(input.settings_json.data, static_cast<qsizetype>(input.settings_json.size));
        if (QString::fromUtf8(bytes).toUtf8() != bytes || !QJsonDocument::fromJson(bytes).isObject())
            return Fail(error, QStringLiteral("Prepared calculation settings must be a UTF-8 JSON object."));
    }
    return true;
}

bool SolverLibrary::validateCapabilities(const nsktsh_solver_input_v1& input, QString* error) const
{
    if (!api_.solve) return Fail(error, QStringLiteral("The selected solver does not expose ABI v1."));
    return validateCapabilities(input, SolverCapabilityDescriptor{NSKTSH_SOLVER_ABI_V1, api_.capabilities}, error);
}

SolverCapabilityDescriptor SolverLibrary::capabilityDescriptor() const
{
    return {abiVersion(), capabilities(), gaugeEvaluationMethod(), nativeBasisMask(), rasterQuantityMask()};
}

bool SolverLibrary::validateCapabilities(const nsktsh_solver_input_v1& input,
    const SolverCapabilityDescriptor& descriptor, QString* error)
{
    if (descriptor.abiVersion != NSKTSH_SOLVER_ABI_V1)
        return Fail(error, QStringLiteral("The selected descriptor does not name ABI v1."));
    if (!validateDescriptor(descriptor, error)) return false;
    return ValidatePrepared(input, descriptor.capabilities, error);
}

static bool ValidateV2(const nsktsh_solver_input_v2& input,
    const SolverCapabilityDescriptor& descriptor, QString* error)
{
    if (error) error->clear();
    if (input.abi_version != NSKTSH_SOLVER_ABI_V2 || input.struct_size != sizeof(input) || input.base.grid_count == 0 ||
        input.gauges.struct_size != sizeof(input.gauges) || input.gauges.quantity != NSKTSH_SOLVER_QUANTITY_ETA ||
        input.native_output.struct_size != sizeof(input.native_output) || input.native_output.allow_dynamic_mesh > 1 ||
        (input.required_capabilities & ~KnownV2Capabilities) != 0 ||
        (input.required_capabilities & ~descriptor.capabilities) != 0 ||
        (input.raster_quantity_mask & ~RasterQuantityMask) != 0 ||
        (input.raster_quantity_mask & NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA)) == 0 ||
        (input.raster_quantity_mask & ~descriptor.rasterQuantityMask) != 0)
        return Fail(error, QStringLiteral("Prepared ABI v2 request or required output capabilities are unsupported."));
    if (!ValidatePrepared(input.base, descriptor.capabilities, error)) return false;
    if (input.gauges.point_count > 1024 || (input.gauges.point_count && (!input.gauges.points || !input.gauges.sample_interval_steps)) ||
        (!input.gauges.point_count && input.gauges.sample_interval_steps != 0))
        return Fail(error, QStringLiteral("Prepared gauge count, pointers or cadence are invalid."));
    if (input.gauges.point_count && (descriptor.capabilities & NSKTSH_SOLVER_CAP_GAUGE_OUTPUT) == 0)
        return Fail(error, QStringLiteral("The selected solver does not implement typed gauge observations."));
    QSet<QString> ids;
    static const QRegularExpression gaugeId(QStringLiteral("^[a-z0-9._-]+$"));
    for (uint64_t index = 0; index < input.gauges.point_count; ++index) {
        const auto& point = input.gauges.points[index];
        QString id;
        if (point.struct_size != sizeof(point) || point.reserved != 0 || !Text(point.id, 256, id) || !gaugeId.match(id).hasMatch() ||
            ids.contains(id) || !std::isfinite(point.x_m) || !std::isfinite(point.y_m))
            return Fail(error, QStringLiteral("Prepared gauge identities or coordinates are invalid."));
        ids.insert(id);
    }
    const auto& native = input.native_output;
    if ((native.quantity_mask & ~KnownQuantityMask) != 0 || (native.basis_mask & ~KnownBasisMask) != 0 ||
        (native.quantity_mask ? (descriptor.capabilities & NSKTSH_SOLVER_CAP_NATIVE_OUTPUT) == 0 ||
            !native.basis_mask || (native.basis_mask & descriptor.nativeBasisMask) == 0 ||
            (native.quantity_mask & input.raster_quantity_mask) != input.raster_quantity_mask
            : native.basis_mask != 0 || native.allow_dynamic_mesh != 0))
        return Fail(error, QStringLiteral("The native field quantities or nodal bases are invalid or unsupported."));
    return true;
}

bool SolverLibrary::validateCapabilities(const nsktsh_solver_input_v2& input, QString* error) const
{
    if (!supportsV2()) return Fail(error, QStringLiteral("The selected solver supports ABI v1 only; typed observation or native output requires ABI v2."));
    return validateCapabilities(input, SolverCapabilityDescriptor{NSKTSH_SOLVER_ABI_V2, apiV2_.capabilities,
        apiV2_.gauge_evaluation_method, apiV2_.native_basis_mask, apiV2_.raster_quantity_mask}, error);
}

bool SolverLibrary::validateCapabilities(const nsktsh_solver_input_v2& input,
    const SolverCapabilityDescriptor& descriptor, QString* error)
{
    if (descriptor.abiVersion != NSKTSH_SOLVER_ABI_V2)
        return Fail(error, QStringLiteral("The selected descriptor does not name ABI v2."));
    if (!validateDescriptor(descriptor, error)) return false;
    return ValidateV2(input, descriptor, error);
}

bool SolverLibrary::validateCapabilities(const nsktsh_solver_input_v3& input, QString* error) const
{
    if (!supportsV3()) return Fail(error, QStringLiteral("The selected solver does not expose ABI v3; rigid buildings and object loads require ABI v3."));
    return validateCapabilities(input, capabilityDescriptor(), error);
}

bool SolverLibrary::validateCapabilities(const nsktsh_solver_input_v3& input,
    const SolverCapabilityDescriptor& descriptor, QString* error)
{
    if (error) error->clear();
    if (descriptor.abiVersion != NSKTSH_SOLVER_ABI_V3)
        return Fail(error, QStringLiteral("The selected descriptor does not name ABI v3."));
    if (!validateDescriptor(descriptor, error)) return false;
    if (input.abi_version != NSKTSH_SOLVER_ABI_V3 || input.struct_size != sizeof(input) ||
        input.structures.struct_size != sizeof(input.structures) || input.structures.reserved != 0)
        return Fail(error, QStringLiteral("Prepared ABI v3 input or structures port has an invalid layout."));
    if (!ValidateV2(input.base, descriptor, error)) return false;
    const auto& request = input.structures;
    if (!request.object_count) {
        if (request.method || request.grid_index || request.geometry_sha256.data || request.geometry_sha256.size ||
            request.objects || request.cell_owners || request.cell_owner_count || request.faces || request.face_count || request.sample_interval_steps)
            return Fail(error, QStringLiteral("Disabled structures require an empty, canonical ABI v3 request."));
        return true;
    }
    const auto& base = input.base.base;
    if ((descriptor.capabilities & StructureCapabilities) != StructureCapabilities ||
        request.method != NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1 || request.grid_index != 0 ||
        base.grid_count != 1 || base.mesh_count != 0 || input.base.native_output.quantity_mask != 0 ||
        request.object_count > 1024 || !request.objects || !request.cell_owners || !request.faces || !request.face_count)
        return Fail(error, QStringLiteral("Sealed rigid cells require both v3 capabilities, one root grid, no native mesh, and complete object buffers."));
    QString geometryHash;
    static const QRegularExpression digest(QStringLiteral("^[0-9a-f]{64}$"));
    if (!Text(request.geometry_sha256, 64, geometryHash) || !digest.match(geometryHash).hasMatch())
        return Fail(error, QStringLiteral("Prepared structures geometry SHA-256 is invalid."));
    const auto& grid = base.grids[0];
    if (grid.value_count > 1000000 || request.cell_owner_count != grid.value_count ||
        request.face_count > grid.value_count * 4 || request.face_count > 100000)
        return Fail(error, QStringLiteral("Prepared structures owner map or face count exceeds its root-grid budget."));
    QSet<QString> objectIds;
    static const QRegularExpression objectId(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,127}$"));
    uint64_t totalVertices = 0;
    for (uint64_t index = 0; index < request.object_count; ++index) {
        const auto& object = request.objects[index];
        QString id;
        if (object.struct_size != sizeof(object) || object.reserved || !Text(object.id, 128, id) ||
            !objectId.match(id).hasMatch() || objectIds.contains(id) || !object.footprint_xy ||
            object.vertex_count < 3 || object.vertex_count > 4096 || object.vertex_count > 65536 - totalVertices ||
            !std::isfinite(object.base_elevation) || !std::isfinite(object.top_elevation) ||
            object.base_elevation >= object.top_elevation || !std::isfinite(object.reference_x) ||
            !std::isfinite(object.reference_y) || !std::isfinite(object.reference_z))
            return Fail(error, QStringLiteral("Prepared structure identities, footprint buffers or vertical geometry are invalid."));
        totalVertices += object.vertex_count;
        objectIds.insert(id);
        for (uint64_t vertex = 0; vertex < object.vertex_count * 2; ++vertex)
            if (!std::isfinite(object.footprint_xy[vertex]))
                return Fail(error, QStringLiteral("Prepared structure footprint contains non-finite coordinates."));
    }
    std::vector<uint64_t> owned(static_cast<std::size_t>(request.object_count), 0);
    uint64_t expectedFaces = 0;
    for (uint64_t cell = 0; cell < grid.value_count; ++cell) {
        const uint32_t owner = request.cell_owners[cell];
        if (owner > request.object_count || grid.valid[cell] > 1 || !std::isfinite(grid.depth[cell]))
            return Fail(error, QStringLiteral("Prepared structure owner indices or root terrain are invalid."));
        if (!owner) continue;
        const uint64_t row = cell / grid.columns, column = cell % grid.columns;
        if (!grid.valid[cell] || row == 0 || column == 0 || row + 1 == grid.rows || column + 1 == grid.columns)
            return Fail(error, QStringLiteral("Sealed rigid cells cannot touch the root boundary or absent terrain."));
        ++owned[owner - 1];
        for (int dr = -1; dr <= 1; ++dr) for (int dc = -1; dc <= 1; ++dc) {
            const auto neighbor = static_cast<uint64_t>(static_cast<int64_t>(cell) +
                static_cast<int64_t>(dr) * static_cast<int64_t>(grid.columns) + dc);
            if (!grid.valid[neighbor] || (request.cell_owners[neighbor] && request.cell_owners[neighbor] != owner))
                return Fail(error, QStringLiteral("Sealed objects require valid neighboring terrain and separation from other objects."));
            if ((dr == 0 || dc == 0) && (dr != 0 || dc != 0) && !request.cell_owners[neighbor]) ++expectedFaces;
        }
    }
    for (const auto count : owned) if (!count)
        return Fail(error, QStringLiteral("Every prepared structure must own at least one root-grid cell."));
    if (request.face_count != expectedFaces)
        return Fail(error, QStringLiteral("Prepared structure exterior faces are incomplete or duplicated."));
    QSet<quint64> edges;
    const auto close = [](double actual, double expected, double scale) {
        const double rounding = 8 * std::numeric_limits<double>::epsilon() * qMax(1.0, std::abs(expected));
        const double tolerance = qMin(scale * 1e-4, qMax(scale * 1e-9, rounding));
        return std::isfinite(actual) && std::isfinite(expected) && std::abs(actual - expected) <= tolerance;
    };
    for (uint64_t index = 0; index < request.face_count; ++index) {
        const auto& face = request.faces[index];
        if (face.struct_size != sizeof(face) || face.object_index >= request.object_count ||
            face.solid_cell >= grid.value_count || face.fluid_cell >= grid.value_count ||
            request.cell_owners[face.solid_cell] != face.object_index + 1 || request.cell_owners[face.fluid_cell] != 0 ||
            !grid.valid[face.fluid_cell])
            return Fail(error, QStringLiteral("Prepared structure face topology or object ownership is invalid."));
        const uint64_t row = face.solid_cell / grid.columns, column = face.solid_cell % grid.columns;
        double nx = 0, ny = 0;
        uint64_t direction = 0;
        if (face.fluid_cell + 1 == face.solid_cell && column > 0) { nx = -1; direction = 0; }
        else if (face.fluid_cell == face.solid_cell + 1 && column + 1 < grid.columns) { nx = 1; direction = 1; }
        else if (face.fluid_cell + grid.columns == face.solid_cell && row > 0) { ny = 1; direction = 2; }
        else if (face.fluid_cell == face.solid_cell + grid.columns && row + 1 < grid.rows) { ny = -1; direction = 3; }
        else return Fail(error, QStringLiteral("Prepared structure face must join cardinal neighboring root cells."));
        const double cx = grid.xll_corner + (static_cast<double>(column) + 0.5 + nx * 0.5) * grid.spacing_x;
        const double cy = grid.yll_corner + (static_cast<double>(grid.rows - row) - 0.5 + ny * 0.5) * grid.spacing_y;
        const double length = nx != 0 ? grid.spacing_y : grid.spacing_x;
        const auto& object = request.objects[face.object_index];
        const double bottom = qMax(object.base_elevation, qMax(-grid.depth[face.solid_cell], -grid.depth[face.fluid_cell]));
        const quint64 key = face.solid_cell * 4 + direction;
        if (edges.contains(key) || face.normal_x != nx || face.normal_y != ny ||
            !close(face.center_x, cx, grid.spacing_x) || !close(face.center_y, cy, grid.spacing_y) ||
            !close(face.length, length, length) || !close(face.bottom_elevation, bottom, object.top_elevation - object.base_elevation) ||
            face.bottom_elevation >= object.top_elevation)
            return Fail(error, QStringLiteral("Prepared structure face geometry, elevation or uniqueness is invalid."));
        edges.insert(key);
    }
    return true;
}

int32_t SolverLibrary::solve(const nsktsh_solver_input_v1& input,
                             const nsktsh_solver_host_v1& host, QString* error) const
try
{
    const auto retained = shared_from_this();
    (void)retained;
    if (!api_.solve) {
        Fail(error, QStringLiteral("The selected solver does not expose ABI v1."));
        return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    }
    if (!validateCapabilities(input, error)) return NSKTSH_SOLVER_INVALID_INPUT;
    if (host.abi_version != NSKTSH_SOLVER_ABI_V1 || host.struct_size != sizeof(host) ||
        !host.is_cancelled || !host.progress || !host.frame) {
        Fail(error, QStringLiteral("Solver host callbacks have an invalid ABI or are missing."));
        return NSKTSH_SOLVER_INVALID_INPUT;
    }
    std::unique_lock lock(*callMutex_, std::defer_lock);
    while (!lock.try_lock()) {
        if (host.is_cancelled(host.user)) {
            Fail(error, QStringLiteral("Solver run was cancelled while waiting for its library."));
            return NSKTSH_SOLVER_CANCELLED;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (host.is_cancelled(host.user)) {
        Fail(error, QStringLiteral("Solver run was cancelled before execution."));
        return NSKTSH_SOLVER_CANCELLED;
    }
    nsktsh_solver_error_v1 detail{};
    detail.struct_size = static_cast<uint32_t>(sizeof(detail));
    const int32_t status = api_.solve(&input, &host, &detail);
    if (detail.struct_size != sizeof(detail) || status < NSKTSH_SOLVER_OK || status > NSKTSH_SOLVER_UNSUPPORTED_ABI) {
        Fail(error, QStringLiteral("Solver returned an invalid status or error structure."));
        return NSKTSH_SOLVER_FAILED;
    }
    if (host.is_cancelled(host.user) || status == NSKTSH_SOLVER_CANCELLED) {
        Fail(error, QStringLiteral("Solver run was cancelled."));
        return NSKTSH_SOLVER_CANCELLED;
    }
    if (status != NSKTSH_SOLVER_OK || detail.code != NSKTSH_SOLVER_OK) {
        const QString message = PluginError(detail);
        Fail(error, message.isEmpty() ? QStringLiteral("Solver failed with status %1.").arg(status) : message);
        return status == NSKTSH_SOLVER_OK ? NSKTSH_SOLVER_FAILED : status;
    }
    if (error) error->clear();
    return NSKTSH_SOLVER_OK;
}
catch (...)
{
    Fail(error, QStringLiteral("Solver execution failed or threw across the C ABI."));
    return NSKTSH_SOLVER_FAILED;
}

int32_t SolverLibrary::solve(const nsktsh_solver_input_v3& input,
    const nsktsh_solver_host_v3& host, QString* error) const
try
{
    const auto retained = shared_from_this();
    (void)retained;
    if (!supportsV3()) {
        Fail(error, QStringLiteral("The selected solver does not expose ABI v3."));
        return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    }
    if (!validateCapabilities(input, error)) return NSKTSH_SOLVER_INVALID_INPUT;
    const auto& common = host.base.common;
    if (host.abi_version != NSKTSH_SOLVER_ABI_V3 || host.struct_size != sizeof(host) ||
        host.base.abi_version != NSKTSH_SOLVER_ABI_V2 || host.base.struct_size != sizeof(host.base) ||
        common.abi_version != NSKTSH_SOLVER_ABI_V1 || common.struct_size != sizeof(common) ||
        !common.is_cancelled || !common.progress || !common.frame ||
        (input.base.gauges.point_count && !host.base.gauge_sample) ||
        (input.base.native_output.quantity_mask && (!host.base.geometry_epoch || !host.base.native_field)) ||
        (input.structures.object_count && !host.object_load_sample)) {
        Fail(error, QStringLiteral("Solver host ABI v3 callbacks are incomplete or incompatible."));
        return NSKTSH_SOLVER_INVALID_INPUT;
    }
    std::unique_lock lock(*callMutex_, std::defer_lock);
    while (!lock.try_lock()) {
        if (common.is_cancelled(common.user)) {
            Fail(error, QStringLiteral("Solver run was cancelled while waiting for its library."));
            return NSKTSH_SOLVER_CANCELLED;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (common.is_cancelled(common.user)) {
        Fail(error, QStringLiteral("Solver run was cancelled before execution."));
        return NSKTSH_SOLVER_CANCELLED;
    }
    nsktsh_solver_error_v1 detail{};
    detail.struct_size = static_cast<uint32_t>(sizeof(detail));
    const int32_t status = apiV3_.solve(&input, &host, &detail);
    if (detail.struct_size != sizeof(detail) || status < NSKTSH_SOLVER_OK || status > NSKTSH_SOLVER_UNSUPPORTED_ABI) {
        Fail(error, QStringLiteral("Solver returned an invalid status or error structure."));
        return NSKTSH_SOLVER_FAILED;
    }
    if (common.is_cancelled(common.user) || status == NSKTSH_SOLVER_CANCELLED) {
        Fail(error, QStringLiteral("Solver run was cancelled."));
        return NSKTSH_SOLVER_CANCELLED;
    }
    if (status != NSKTSH_SOLVER_OK || detail.code != NSKTSH_SOLVER_OK) {
        const QString message = PluginError(detail);
        Fail(error, message.isEmpty() ? QStringLiteral("Solver failed with status %1.").arg(status) : message);
        return status == NSKTSH_SOLVER_OK ? NSKTSH_SOLVER_FAILED : status;
    }
    if (error) error->clear();
    return NSKTSH_SOLVER_OK;
}
catch (...)
{
    Fail(error, QStringLiteral("Solver execution failed or threw across the C ABI."));
    return NSKTSH_SOLVER_FAILED;
}

int32_t SolverLibrary::solve(const nsktsh_solver_input_v2& input,
                             const nsktsh_solver_host_v2& host, QString* error) const
try
{
    const auto retained = shared_from_this();
    (void)retained;
    if (!supportsV2()) {
        Fail(error, QStringLiteral("The selected solver does not expose ABI v2."));
        return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    }
    if (!validateCapabilities(input, error)) return NSKTSH_SOLVER_INVALID_INPUT;
    const auto& common = host.common;
    if (host.abi_version != NSKTSH_SOLVER_ABI_V2 || host.struct_size != sizeof(host) ||
        common.abi_version != NSKTSH_SOLVER_ABI_V1 || common.struct_size != sizeof(common) ||
        !common.is_cancelled || !common.progress || !common.frame ||
        (input.gauges.point_count && !host.gauge_sample) ||
        (input.native_output.quantity_mask && (!host.geometry_epoch || !host.native_field))) {
        Fail(error, QStringLiteral("Solver host ABI v2 callbacks are incomplete or incompatible."));
        return NSKTSH_SOLVER_INVALID_INPUT;
    }
    std::unique_lock lock(*callMutex_, std::defer_lock);
    while (!lock.try_lock()) {
        if (common.is_cancelled(common.user)) {
            Fail(error, QStringLiteral("Solver run was cancelled while waiting for its library."));
            return NSKTSH_SOLVER_CANCELLED;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (common.is_cancelled(common.user)) {
        Fail(error, QStringLiteral("Solver run was cancelled before execution."));
        return NSKTSH_SOLVER_CANCELLED;
    }
    nsktsh_solver_error_v1 detail{};
    detail.struct_size = static_cast<uint32_t>(sizeof(detail));
    const int32_t status = apiV2_.solve(&input, &host, &detail);
    if (detail.struct_size != sizeof(detail) || status < NSKTSH_SOLVER_OK || status > NSKTSH_SOLVER_UNSUPPORTED_ABI) {
        Fail(error, QStringLiteral("Solver returned an invalid status or error structure."));
        return NSKTSH_SOLVER_FAILED;
    }
    if (common.is_cancelled(common.user) || status == NSKTSH_SOLVER_CANCELLED) {
        Fail(error, QStringLiteral("Solver run was cancelled."));
        return NSKTSH_SOLVER_CANCELLED;
    }
    if (status != NSKTSH_SOLVER_OK || detail.code != NSKTSH_SOLVER_OK) {
        const QString message = PluginError(detail);
        Fail(error, message.isEmpty() ? QStringLiteral("Solver failed with status %1.").arg(status) : message);
        return status == NSKTSH_SOLVER_OK ? NSKTSH_SOLVER_FAILED : status;
    }
    if (error) error->clear();
    return NSKTSH_SOLVER_OK;
}
catch (...)
{
    Fail(error, QStringLiteral("Solver execution failed or threw across the C ABI."));
    return NSKTSH_SOLVER_FAILED;
}
