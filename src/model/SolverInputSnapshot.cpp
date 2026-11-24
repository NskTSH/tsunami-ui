#include "SolverInputSnapshot.h"
#include "CartesianCrsDeclaration.h"
#include "solver/PreparedBuildingGeometry.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <exception>
#include <limits>
#include <utility>
#include <vector>

namespace {
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
constexpr qint64 MaximumManifestBytes = 8LL * 1024 * 1024;
constexpr qint64 MaximumSettingsBytes = 1024 * 1024;
constexpr int MaximumDomains = 1024;
constexpr quint64 ChunkBytes = 64 * 1024;
const QString ManifestName = QStringLiteral("manifest.json");

bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }

bool Sensitive(const QString& path)
{
    for (const auto& part : QDir::fromNativeSeparators(path).split('/')) {
        const auto lower = part.toCaseFolded();
        if (lower == "secrets" || lower == ".env" || lower.startsWith(".env.") ||
            lower.endsWith(".key") || lower.endsWith(".pem") || lower.endsWith(".pfx")) return true;
    }
    return false;
}

bool NoLinks(const QString& path)
{
    QString current = QFileInfo(path).absoluteFilePath();
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        const QString parent = info.absolutePath();
        if (parent == current) return true;
        current = parent;
    }
    return false;
}

bool SafeDirectory(const QString& path, bool writable)
{
    const QFileInfo info(path);
    const QString absolute = QDir::fromNativeSeparators(info.absoluteFilePath());
    return !path.isEmpty() && !Sensitive(absolute) && NoLinks(path) &&
        (!writable || !absolute.startsWith("W:/", Qt::CaseInsensitive)) &&
        (writable ? info.absoluteDir().exists() && !info.exists() : info.isDir());
}

bool Space(const QString& directory, quint64 additional)
{
    constexpr quint64 reserve = 64ULL * 1024 * 1024;
    QStorageInfo volume(directory);
    volume.refresh();
    return volume.isValid() && volume.isReady() && volume.bytesAvailable() >= 0 &&
        additional <= std::numeric_limits<quint64>::max() - reserve &&
        static_cast<quint64>(volume.bytesAvailable()) >= reserve + additional;
}

bool Keys(const QJsonObject& object, const QStringList& keys)
{
    if (object.size() != keys.size()) return false;
    for (const auto& key : keys) if (!object.contains(key)) return false;
    return true;
}

QString Decimal(quint64 value) { return QString::number(value); }

bool Unsigned(const QJsonValue& value, quint64& result, bool positive = false)
{
    if (!value.isString()) return false;
    const QString text = value.toString();
    if (text.isEmpty() || text.size() > 20 || (text.size() > 1 && text.startsWith('0'))) return false;
    for (const auto character : text) if (character < '0' || character > '9') return false;
    bool ok = false;
    result = text.toULongLong(&ok);
    return ok && (!positive || result > 0) && Decimal(result) == text;
}

QString Bits(double value)
{
    char bytes[8];
    qToLittleEndian<quint64>(std::bit_cast<quint64>(value), bytes);
    return QString::fromLatin1(QByteArray(bytes, 8).toHex());
}

bool Number(const QJsonValue& value, double& result)
{
    if (!value.isString()) return false;
    const QString text = value.toString();
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{16}$"));
    if (!pattern.match(text).hasMatch()) return false;
    const QByteArray bytes = QByteArray::fromHex(text.toLatin1());
    result = std::bit_cast<double>(qFromLittleEndian<quint64>(bytes.constData()));
    return std::isfinite(result);
}

bool Text(const QString& text, qsizetype maximum, bool nonempty = true)
{
    const auto utf8 = text.toUtf8();
    if ((nonempty && text.isEmpty()) || utf8.size() > maximum || QString::fromUtf8(utf8) != text) return false;
    for (const auto character : text)
        if (character.isNull() || character.category() == QChar::Other_Control) return false;
    return true;
}

bool String(nsktsh_solver_string_v1 value, QByteArray& result, qint64 maximum)
{
    if (!value.data || value.size == 0 || value.size > static_cast<uint64_t>(maximum)) return false;
    result = QByteArray(value.data, static_cast<qsizetype>(value.size));
    return QString::fromUtf8(result).toUtf8() == result && !result.contains('\0');
}

bool Coordinates(const QJsonObject& coordinates)
{
    return Keys(coordinates, {"georeferenced", "horizontal_crs", "vertical_datum", "horizontal_units", "vertical_units"}) &&
        coordinates.value("georeferenced").isBool() && coordinates.value("horizontal_crs").isString() &&
        coordinates.value("vertical_datum").isString() && Text(coordinates.value("horizontal_crs").toString(), 512) &&
        Text(coordinates.value("vertical_datum").toString(), 512) &&
        CartesianCrsDeclaration::validate(coordinates.value("horizontal_crs").toString()) &&
        coordinates.value("horizontal_units") == QJsonValue("m") && coordinates.value("vertical_units") == QJsonValue("m");
}

bool Settings(const QByteArray& bytes, const QJsonObject& coordinates)
{
    if (bytes.isEmpty() || bytes.size() > MaximumSettingsBytes || bytes.contains('\0') || QString::fromUtf8(bytes).toUtf8() != bytes) return false;
    QJsonParseError error;
    const auto json = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !json.isObject()) return false;
    const auto recorded = json.object().value("coordinates");
    return recorded.isUndefined() || (recorded.isObject() && recorded.toObject() == coordinates);
}

struct Budget {
    quint64 maximum = 0, used = 0;
    bool take(quint64 count, quint64 stride)
    {
        if (!stride || count > (maximum - used) / stride) return false;
        used += count * stride;
        return true;
    }
};

struct Grid {
    QByteArray id;
    nsktsh_solver_grid_v1 view{};
    std::vector<double> depth;
    std::vector<uint8_t> valid;
};
struct Mesh {
    QByteArray id;
    nsktsh_solver_mesh_v1 view{};
    std::vector<double> xy, depth;
    std::vector<uint64_t> triangles;
};
struct StructureObject {
    QByteArray id;
    nsktsh_solver_object_v3 view{};
    std::vector<double> footprint;
};
struct Data {
    nsktsh_solver_input_v1 input{};
    nsktsh_solver_input_v2 inputV2{};
    bool hasV2 = false;
    nsktsh_solver_input_v3 inputV3{};
    bool hasV3 = false;
    QByteArray geometryHash;
    std::vector<StructureObject> objects;
    std::vector<nsktsh_solver_object_v3> objectViews;
    std::vector<uint32_t> cellOwners;
    std::vector<nsktsh_solver_structure_face_v3> faces;
    QByteArray settings;
    QJsonObject coordinates, manifest;
    QString manifestSha;
    std::vector<Grid> grids;
    std::vector<Mesh> meshes;
    std::vector<nsktsh_solver_grid_v1> gridViews;
    std::vector<nsktsh_solver_mesh_v1> meshViews;
    std::vector<QByteArray> gaugeIds;
    std::vector<nsktsh_solver_gauge_point_v2> gaugeViews;
};

nsktsh_solver_string_v1 View(const QByteArray& bytes)
{ return {bytes.constData(), static_cast<uint64_t>(bytes.size())}; }

bool GridHeader(const nsktsh_solver_grid_v1& grid, quint64 index, Budget& budget)
{
    return grid.struct_size == sizeof(grid) && grid.rows > 0 && grid.columns > 0 &&
        grid.rows <= static_cast<uint64_t>(std::numeric_limits<int>::max()) && grid.columns <= static_cast<uint64_t>(std::numeric_limits<int>::max()) &&
        grid.rows <= std::numeric_limits<uint64_t>::max() / grid.columns && grid.value_count == grid.rows * grid.columns &&
        (index == 0 ? grid.parent_index == -1 : grid.parent_index >= 0 && static_cast<quint64>(grid.parent_index) < index) &&
        std::isfinite(grid.xll_corner) && std::isfinite(grid.yll_corner) && std::isfinite(grid.spacing_x) && std::isfinite(grid.spacing_y) &&
        grid.spacing_x > 0 && grid.spacing_y > 0 &&
        std::isfinite(grid.xll_corner + static_cast<double>(grid.columns) * grid.spacing_x) &&
        std::isfinite(grid.yll_corner + static_cast<double>(grid.rows) * grid.spacing_y) &&
        budget.take(grid.value_count, sizeof(double) + sizeof(uint8_t));
}

bool MeshHeader(const nsktsh_solver_mesh_v1& mesh, Budget& budget)
{
    return mesh.struct_size == sizeof(mesh) && mesh.reserved == 0 && mesh.node_count >= 3 && mesh.triangle_count > 0 &&
        mesh.node_count <= static_cast<uint64_t>(std::vector<double>().max_size() / 2) &&
        mesh.triangle_count <= static_cast<uint64_t>(std::vector<uint64_t>().max_size() / 3) &&
        budget.take(mesh.node_count, 3 * sizeof(double)) && budget.take(mesh.triangle_count, 3 * sizeof(uint64_t));
}

bool Validate(const nsktsh_solver_input_v1& input, const QJsonObject& coordinates,
              Budget& budget, QString* error, const LoadControl& control)
{
    if (input.abi_version != NSKTSH_SOLVER_ABI_V1 || input.struct_size != sizeof(input) ||
        !input.grids || input.grid_count == 0 || input.grid_count > MaximumDomains || input.mesh_count > MaximumDomains ||
        (input.mesh_count && !input.meshes) || !input.steps || !std::isfinite(input.step_seconds) || input.step_seconds <= 0 ||
        !std::isfinite(input.step_seconds * static_cast<double>(input.steps)) || !Coordinates(coordinates))
        return Fail(error, QStringLiteral("Prepared snapshot ABI, time or coordinates are invalid."));
    QByteArray settings;
    if (!String(input.settings_json, settings, MaximumSettingsBytes) || !Settings(settings, coordinates) || !budget.take(static_cast<quint64>(settings.size()), 1))
        return Fail(error, QStringLiteral("Prepared snapshot settings are invalid, inconsistent or oversized."));
    QSet<QString> ids;
    for (uint64_t index = 0; index < input.grid_count; ++index) {
        const auto& grid = input.grids[index];
        QByteArray id;
        if (!String(grid.id, id, 128) || !Text(QString::fromUtf8(id), 128) || ids.contains(QString::fromUtf8(id)) ||
            !GridHeader(grid, index, budget) || !grid.depth || !grid.valid)
            return Fail(error, QStringLiteral("Prepared snapshot grid identity, parent, shape or byte budget is invalid."));
        ids.insert(QString::fromUtf8(id));
        for (uint64_t cell = 0; cell < grid.value_count; ++cell) {
            if ((cell & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot operation cancelled."));
            if (!std::isfinite(grid.depth[cell]) || grid.valid[cell] > 1)
                return Fail(error, QStringLiteral("Prepared snapshot grid contains a non-finite value or non-binary mask."));
        }
    }
    ids.clear();
    for (uint64_t index = 0; index < input.mesh_count; ++index) {
        const auto& mesh = input.meshes[index];
        QByteArray id;
        if (!String(mesh.id, id, 128) || !Text(QString::fromUtf8(id), 128) || ids.contains(QString::fromUtf8(id)) ||
            !MeshHeader(mesh, budget) || !mesh.xy || !mesh.node_depth || !mesh.triangles)
            return Fail(error, QStringLiteral("Prepared snapshot mesh identity, shape or byte budget is invalid."));
        ids.insert(QString::fromUtf8(id));
        for (uint64_t node = 0; node < mesh.node_count; ++node) {
            if ((node & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot operation cancelled."));
            if (!std::isfinite(mesh.xy[node * 2]) || !std::isfinite(mesh.xy[node * 2 + 1]) || !std::isfinite(mesh.node_depth[node]))
                return Fail(error, QStringLiteral("Prepared snapshot mesh contains a non-finite value."));
        }
        for (uint64_t triangle = 0; triangle < mesh.triangle_count; ++triangle) {
            if ((triangle & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot operation cancelled."));
            const uint64_t a = mesh.triangles[triangle * 3], b = mesh.triangles[triangle * 3 + 1], c = mesh.triangles[triangle * 3 + 2];
            if (a >= mesh.node_count || b >= mesh.node_count || c >= mesh.node_count || a == b || b == c || a == c)
                return Fail(error, QStringLiteral("Prepared snapshot mesh connectivity is invalid."));
            const double area = (mesh.xy[b * 2] - mesh.xy[a * 2]) * (mesh.xy[c * 2 + 1] - mesh.xy[a * 2 + 1]) -
                (mesh.xy[b * 2 + 1] - mesh.xy[a * 2 + 1]) * (mesh.xy[c * 2] - mesh.xy[a * 2]);
            if (!std::isfinite(area) || area == 0) return Fail(error, QStringLiteral("Prepared snapshot mesh contains a degenerate triangle."));
        }
    }
    return !control.isCancelled() || Fail(error, QStringLiteral("Prepared snapshot operation cancelled."));
}

constexpr quint64 EtaMask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
constexpr quint64 RasterMask = EtaMask | NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X) |
    NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y);
constexpr quint64 QuantityMask = (UINT64_C(1) << 7) - 1;
constexpr quint64 BasisMask = (UINT64_C(1) << 3) - 1;
constexpr quint64 CapabilityMask = (UINT64_C(1) << 8) - 1;
constexpr quint64 MaximumGaugePoints = 1024;

bool GaugeId(const QByteArray& id)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9._-]{1,256}$"));
    return pattern.match(QString::fromUtf8(id)).hasMatch();
}

bool PortMasks(quint64 raster, quint64 quantities, quint64 bases, quint32 dynamic, quint64 capabilities)
{
    return dynamic <= 1 && (raster & EtaMask) != 0 && !(raster & ~RasterMask) &&
        !(quantities & ~QuantityMask) && !(bases & ~BasisMask) && !(capabilities & ~CapabilityMask) &&
        (quantities ? bases != 0 && (quantities & raster) == raster : bases == 0 && dynamic == 0) &&
        (!(capabilities & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) || (quantities != 0 && dynamic == 1));
}

bool ValidatePorts(const nsktsh_solver_input_v2& input, Budget& budget,
                   QString* error, const LoadControl& control)
{
    const auto& gauges = input.gauges;
    const auto& native = input.native_output;
    if (input.abi_version != NSKTSH_SOLVER_ABI_V2 || input.struct_size != sizeof(input) ||
        gauges.struct_size != sizeof(gauges) || gauges.quantity != NSKTSH_SOLVER_QUANTITY_ETA ||
        gauges.point_count > MaximumGaugePoints || (gauges.point_count && !gauges.points) ||
        (gauges.point_count ? !gauges.sample_interval_steps : gauges.sample_interval_steps != 0) ||
        native.struct_size != sizeof(native) ||
        !PortMasks(input.raster_quantity_mask, native.quantity_mask, native.basis_mask,
                   native.allow_dynamic_mesh, input.required_capabilities) ||
        !budget.take(gauges.point_count, sizeof(nsktsh_solver_gauge_point_v2)))
        return Fail(error, QStringLiteral("Prepared snapshot ABI v2 ports, masks, counts or byte budget are invalid."));
    quint64 required = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    if (input.base.grid_count > 1) required |= NSKTSH_SOLVER_CAP_GRID_HIERARCHY;
    if (input.base.mesh_count) required |= NSKTSH_SOLVER_CAP_TRIANGLE_MESH;
    if (gauges.point_count) required |= NSKTSH_SOLVER_CAP_GAUGE_OUTPUT;
    if (native.quantity_mask) required |= NSKTSH_SOLVER_CAP_NATIVE_OUTPUT;
    if ((input.required_capabilities & required) != required)
        return Fail(error, QStringLiteral("Prepared snapshot required capabilities do not cover its ABI v2 requests."));
    QSet<QByteArray> ids;
    for (quint64 index = 0; index < gauges.point_count; ++index) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot operation cancelled."));
        const auto& point = gauges.points[index];
        QByteArray id;
        if (point.struct_size != sizeof(point) || point.reserved != 0 || !String(point.id, id, 256) ||
            !GaugeId(id) || ids.contains(id) || !std::isfinite(point.x_m) || !std::isfinite(point.y_m) ||
            !budget.take(static_cast<quint64>(id.size()), 1))
            return Fail(error, QStringLiteral("Prepared snapshot gauge identity, coordinates or byte budget are invalid."));
        ids.insert(id);
    }
    return true;
}

QJsonObject Ports(const nsktsh_solver_input_v2& input)
{
    QJsonArray points;
    for (quint64 index = 0; index < input.gauges.point_count; ++index) {
        const auto& point = input.gauges.points[index];
        points.append(QJsonObject{{"id", QString::fromUtf8(point.id.data, static_cast<qsizetype>(point.id.size))},
            {"x_m_f64le", Bits(point.x_m)}, {"y_m_f64le", Bits(point.y_m)}});
    }
    return {{"gauges", QJsonObject{{"quantity", static_cast<int>(input.gauges.quantity)},
                {"point_count", Decimal(input.gauges.point_count)}, {"sample_interval_steps", Decimal(input.gauges.sample_interval_steps)},
                {"points", points}}},
        {"native_output", QJsonObject{{"allow_dynamic_mesh", input.native_output.allow_dynamic_mesh != 0},
                {"quantity_mask", Decimal(input.native_output.quantity_mask)}, {"basis_mask", Decimal(input.native_output.basis_mask)}}},
        {"raster_quantity_mask", Decimal(input.raster_quantity_mask)}, {"required_capabilities", Decimal(input.required_capabilities)}};
}

bool ReadPorts(const QJsonObject& object, Data& data, Budget& budget,
               QString* error, const LoadControl& control)
{
    const auto gauges = object.value("gauges").toObject();
    const auto native = object.value("native_output").toObject();
    quint64 count = 0, interval = 0, quantity = 0, bases = 0, raster = 0, capabilities = 0;
    if (!Keys(object, {"gauges", "native_output", "raster_quantity_mask", "required_capabilities"}) ||
        !Keys(gauges, {"quantity", "point_count", "sample_interval_steps", "points"}) ||
        gauges.value("quantity") != QJsonValue(static_cast<int>(NSKTSH_SOLVER_QUANTITY_ETA)) ||
        !Unsigned(gauges.value("point_count"), count) || count > MaximumGaugePoints ||
        !Unsigned(gauges.value("sample_interval_steps"), interval) || (count ? !interval : interval != 0) ||
        !gauges.value("points").isArray() || static_cast<quint64>(gauges.value("points").toArray().size()) != count ||
        !Keys(native, {"allow_dynamic_mesh", "quantity_mask", "basis_mask"}) || !native.value("allow_dynamic_mesh").isBool() ||
        !Unsigned(native.value("quantity_mask"), quantity) || !Unsigned(native.value("basis_mask"), bases) ||
        !Unsigned(object.value("raster_quantity_mask"), raster) || !Unsigned(object.value("required_capabilities"), capabilities) ||
        !PortMasks(raster, quantity, bases, native.value("allow_dynamic_mesh").toBool() ? 1U : 0U, capabilities) ||
        !budget.take(count, sizeof(nsktsh_solver_gauge_point_v2)))
        return Fail(error, QStringLiteral("Prepared snapshot ABI v2 port metadata is invalid or oversized."));
    data.inputV2.abi_version = NSKTSH_SOLVER_ABI_V2;
    data.inputV2.struct_size = static_cast<uint32_t>(sizeof(data.inputV2));
    data.inputV2.gauges = {static_cast<uint32_t>(sizeof(data.inputV2.gauges)), NSKTSH_SOLVER_QUANTITY_ETA,
        nullptr, count, interval};
    data.inputV2.native_output = {static_cast<uint32_t>(sizeof(data.inputV2.native_output)),
        native.value("allow_dynamic_mesh").toBool() ? 1U : 0U, quantity, bases};
    data.inputV2.raster_quantity_mask = raster;
    data.inputV2.required_capabilities = capabilities;
    data.gaugeIds.reserve(static_cast<std::size_t>(count));
    data.gaugeViews.reserve(static_cast<std::size_t>(count));
    QSet<QByteArray> ids;
    for (const auto& value : gauges.value("points").toArray()) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot operation cancelled."));
        const auto point = value.toObject();
        nsktsh_solver_gauge_point_v2 view{};
        if (!Keys(point, {"id", "x_m_f64le", "y_m_f64le"}) || !point.value("id").isString())
            return Fail(error, QStringLiteral("Prepared snapshot gauge record is invalid."));
        const QByteArray id = point.value("id").toString().toUtf8();
        if (!GaugeId(id) || ids.contains(id) || !budget.take(static_cast<quint64>(id.size()), 1) ||
            !Number(point.value("x_m_f64le"), view.x_m) || !Number(point.value("y_m_f64le"), view.y_m))
            return Fail(error, QStringLiteral("Prepared snapshot gauge identity, coordinates or byte budget are invalid."));
        ids.insert(id);
        view.struct_size = static_cast<uint32_t>(sizeof(view));
        data.gaugeIds.push_back(id);
        data.gaugeViews.push_back(view);
    }
    return true;
}

constexpr quint64 MaximumStructureObjects = 1024;
constexpr quint64 MaximumStructureVertices = 65536;
constexpr quint64 MaximumObjectVertices = 4096;
constexpr quint64 MaximumStructureFaces = 100000;

bool StructureId(const QByteArray& id)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,127}$"));
    return pattern.match(QString::fromUtf8(id)).hasMatch();
}

bool SimpleFootprint(const nsktsh_solver_object_v3& object, const LoadControl& control)
{
    const auto* xy = object.footprint_xy;
    const auto count = object.vertex_count;
    const auto cross = [&](quint64 a, quint64 b, quint64 c) {
        return (static_cast<long double>(xy[b * 2]) - xy[a * 2]) * (static_cast<long double>(xy[c * 2 + 1]) - xy[a * 2 + 1]) -
            (static_cast<long double>(xy[b * 2 + 1]) - xy[a * 2 + 1]) * (static_cast<long double>(xy[c * 2]) - xy[a * 2]);
    };
    const auto on = [&](quint64 a, quint64 b, quint64 c) {
        return xy[c * 2] >= std::min(xy[a * 2], xy[b * 2]) && xy[c * 2] <= std::max(xy[a * 2], xy[b * 2]) &&
            xy[c * 2 + 1] >= std::min(xy[a * 2 + 1], xy[b * 2 + 1]) && xy[c * 2 + 1] <= std::max(xy[a * 2 + 1], xy[b * 2 + 1]);
    };
    long double area = 0;
    QSet<QPair<double, double>> vertices;
    for (quint64 i = 0; i < count; ++i) {
        if (control.isCancelled() || !std::isfinite(xy[i * 2]) || !std::isfinite(xy[i * 2 + 1])) return false;
        const QPair<double, double> point{xy[i * 2], xy[i * 2 + 1]};
        if (vertices.contains(point)) return false;
        vertices.insert(point);
        const auto next = (i + 1) % count;
        area += (static_cast<long double>(xy[i * 2]) - xy[0]) * (static_cast<long double>(xy[next * 2 + 1]) - xy[1]) -
            (static_cast<long double>(xy[next * 2]) - xy[0]) * (static_cast<long double>(xy[i * 2 + 1]) - xy[1]);
    }
    if (!std::isfinite(area) || area == 0) return false;
    for (quint64 a = 0; a < count; ++a) {
        if (control.isCancelled()) return false;
        const auto b = (a + 1) % count;
        for (quint64 c = a + 1; c < count; ++c) {
            const auto d = (c + 1) % count;
            if (b == c || d == a) continue;
            const auto x1 = cross(a, b, c), x2 = cross(a, b, d), x3 = cross(c, d, a), x4 = cross(c, d, b);
            if (!std::isfinite(x1) || !std::isfinite(x2) || !std::isfinite(x3) || !std::isfinite(x4) ||
                (((x1 > 0 && x2 < 0) || (x1 < 0 && x2 > 0)) && ((x3 > 0 && x4 < 0) || (x3 < 0 && x4 > 0))) ||
                (x1 == 0 && on(a, b, c)) || (x2 == 0 && on(a, b, d)) ||
                (x3 == 0 && on(c, d, a)) || (x4 == 0 && on(c, d, b))) return false;
        }
    }
    return true;
}

bool FaceCoordinate(double value, double expected, double spacing)
{
    return std::isfinite(value) && std::isfinite(expected) &&
        std::abs(value - expected) <= std::max(std::abs(spacing) * 1e-12,
            4 * std::numeric_limits<double>::epsilon() * std::abs(expected));
}

bool ValidateStructures(const nsktsh_solver_input_v3& input, const QJsonObject& coordinates,
                        Budget& budget, QString* error, const LoadControl& control)
{
    const auto& structures = input.structures;
    if (input.abi_version != NSKTSH_SOLVER_ABI_V3 || input.struct_size != sizeof(input) ||
        structures.struct_size != sizeof(structures) || structures.reserved != 0 || structures.grid_index != 0)
        return Fail(error, QStringLiteral("Prepared snapshot ABI v3 structure header is invalid."));
    if (structures.method == 0) {
        return (!structures.objects && !structures.object_count && !structures.cell_owners && !structures.cell_owner_count &&
            !structures.faces && !structures.face_count && !structures.sample_interval_steps && !structures.geometry_sha256.size &&
            !structures.geometry_sha256.data) || Fail(error, QStringLiteral("Disabled snapshot structures must have no borrowed fields or requests."));
    }
    const auto& base = input.base.base;
    QByteArray digest;
    static const QRegularExpression hashPattern(QStringLiteral("^[0-9a-f]{64}$"));
    if (structures.method != NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1 ||
        base.grid_count != 1 || base.mesh_count != 0 || input.base.native_output.quantity_mask != 0 ||
        !coordinates.value("georeferenced").toBool() || structures.object_count == 0 ||
        structures.object_count > MaximumStructureObjects || !structures.objects || !structures.cell_owners ||
        structures.cell_owner_count != base.grids[0].value_count || structures.cell_owner_count > 1000000 ||
        !structures.faces || structures.face_count == 0 || structures.face_count > MaximumStructureFaces ||
        structures.geometry_sha256.size != 64 || !String(structures.geometry_sha256, digest, 64) ||
        !hashPattern.match(QString::fromLatin1(digest)).hasMatch() ||
        !budget.take(structures.object_count, sizeof(nsktsh_solver_object_v3)) ||
        !budget.take(structures.cell_owner_count, sizeof(uint32_t) + sizeof(uint8_t)) ||
        !budget.take(structures.face_count, sizeof(nsktsh_solver_structure_face_v3)))
        return Fail(error, QStringLiteral("Prepared snapshot structure method, counts, hash or byte budget is invalid."));
    QSet<QByteArray> ids;
    quint64 vertexCount = 0;
    for (quint64 index = 0; index < structures.object_count; ++index) {
        const auto& object = structures.objects[index];
        QByteArray id;
        if (control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot operation cancelled."));
        if (object.struct_size != sizeof(object) || object.reserved || !String(object.id, id, 128) || !StructureId(id) || ids.contains(id) ||
            !object.footprint_xy || object.vertex_count < 3 || object.vertex_count > MaximumObjectVertices ||
            object.vertex_count > MaximumStructureVertices - vertexCount || !budget.take(object.vertex_count, 2 * sizeof(double)) ||
            !budget.take(static_cast<quint64>(id.size()), 1) || !std::isfinite(object.base_elevation) ||
            !std::isfinite(object.top_elevation) || object.top_elevation <= object.base_elevation ||
            !std::isfinite(object.reference_x) || !std::isfinite(object.reference_y) || !std::isfinite(object.reference_z) ||
            !SimpleFootprint(object, control))
            return Fail(error, QStringLiteral("Prepared snapshot structure identity, footprint, elevations or reference is invalid."));
        vertexCount += object.vertex_count;
        ids.insert(id);
    }
    const auto& grid = base.grids[0];
    std::vector<uint8_t> seen(static_cast<std::size_t>(structures.cell_owner_count), 0);
    std::vector<uint8_t> occupied(static_cast<std::size_t>(structures.object_count), 0);
    for (quint64 cell = 0; cell < structures.cell_owner_count; ++cell) {
        if ((cell & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot operation cancelled."));
        const auto owner = structures.cell_owners[cell];
        if (owner > structures.object_count) return Fail(error, QStringLiteral("Prepared snapshot solid-cell owner is out of range."));
        if (!owner) continue;
        const auto row = cell / grid.columns, column = cell % grid.columns;
        if (!grid.valid[cell] || row == 0 || column == 0 || row + 1 == grid.rows || column + 1 == grid.columns)
            return Fail(error, QStringLiteral("Prepared snapshot solid cells require a valid interior root-grid halo."));
        occupied[owner - 1] = 1;
        for (int dr = -1; dr <= 1; ++dr) for (int dc = -1; dc <= 1; ++dc) {
            const auto neighbour = static_cast<quint64>(static_cast<qint64>(cell) + dr * static_cast<qint64>(grid.columns) + dc);
            if (!grid.valid[neighbour] || (structures.cell_owners[neighbour] != 0 && structures.cell_owners[neighbour] != owner))
                return Fail(error, QStringLiteral("Prepared snapshot objects need a valid separating fluid halo."));
        }
    }
    if (std::find(occupied.begin(), occupied.end(), 0) != occupied.end())
        return Fail(error, QStringLiteral("Prepared snapshot object has no owned root cells."));
    for (quint64 index = 0; index < structures.face_count; ++index) {
        if ((index & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot operation cancelled."));
        const auto& face = structures.faces[index];
        if (face.struct_size != sizeof(face) || face.object_index >= structures.object_count ||
            face.solid_cell >= structures.cell_owner_count || face.fluid_cell >= structures.cell_owner_count ||
            structures.cell_owners[face.solid_cell] != face.object_index + 1 || structures.cell_owners[face.fluid_cell] != 0 ||
            !grid.valid[face.fluid_cell]) return Fail(error, QStringLiteral("Prepared snapshot structure face ownership is invalid."));
        const auto row = face.solid_cell / grid.columns, column = face.solid_cell % grid.columns;
        const auto fluidRow = face.fluid_cell / grid.columns, fluidColumn = face.fluid_cell % grid.columns;
        int nx = 0, ny = 0;
        uint8_t direction = 0;
        if (row == fluidRow && column == fluidColumn + 1) { nx = -1; direction = 1; }
        else if (row == fluidRow && column + 1 == fluidColumn) { nx = 1; direction = 2; }
        else if (column == fluidColumn && row == fluidRow + 1) { ny = 1; direction = 4; }
        else if (column == fluidColumn && row + 1 == fluidRow) { ny = -1; direction = 8; }
        else return Fail(error, QStringLiteral("Prepared snapshot structure face is not a cardinal root-cell interface."));
        const auto& object = structures.objects[face.object_index];
        const double bottom = std::max({object.base_elevation, -grid.depth[face.solid_cell], -grid.depth[face.fluid_cell]});
        const double x = grid.xll_corner + (static_cast<double>(column) + 0.5 + nx * 0.5) * grid.spacing_x;
        const double y = grid.yll_corner + (static_cast<double>(grid.rows - row) - 0.5 + ny * 0.5) * grid.spacing_y;
        if ((seen[face.solid_cell] & direction) || face.normal_x != nx || face.normal_y != ny ||
            !FaceCoordinate(face.center_x, x, grid.spacing_x) || !FaceCoordinate(face.center_y, y, grid.spacing_y) ||
            face.length != (nx ? grid.spacing_y : grid.spacing_x) || face.bottom_elevation != bottom || bottom >= object.top_elevation)
            return Fail(error, QStringLiteral("Prepared snapshot structure face geometry, normal or height is invalid."));
        seen[face.solid_cell] |= direction;
    }
    for (quint64 cell = 0; cell < structures.cell_owner_count; ++cell) {
        if ((cell & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot operation cancelled."));
        if (!structures.cell_owners[cell]) continue;
        const std::array<quint64, 4> neighbours{cell - 1, cell + 1, cell - grid.columns, cell + grid.columns};
        for (std::size_t side = 0; side < neighbours.size(); ++side)
            if ((structures.cell_owners[neighbours[side]] == 0) != ((seen[cell] & (1U << side)) != 0))
                return Fail(error, QStringLiteral("Prepared snapshot exterior faces are incomplete."));
    }
    const QString expected = SolverStructuresGeometrySha256(grid, structures,
        coordinates.value("horizontal_crs").toString(), coordinates.value("vertical_datum").toString(), error, control);
    return (!expected.isEmpty() && expected.toLatin1() == digest) ||
        Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Prepared snapshot structure geometry SHA-256 mismatch."));
}

QString GridPath(quint64 index, const char* suffix)
{ return QStringLiteral("grid-%1-%2.bin").arg(index, 6, 10, QLatin1Char('0')).arg(QLatin1String(suffix)); }
QString MeshPath(quint64 index, const char* suffix)
{ return QStringLiteral("mesh-%1-%2.bin").arg(index, 6, 10, QLatin1Char('0')).arg(QLatin1String(suffix)); }
QString ObjectPath(quint64 index)
{ return QStringLiteral("object-%1-footprint.bin").arg(index, 6, 10, QLatin1Char('0')); }

QJsonArray Shape(std::initializer_list<quint64> shape)
{ QJsonArray result; for (const auto count : shape) result.append(Decimal(count)); return result; }

QJsonObject Blob(const QString& path, const QString& dtype, const QJsonArray& shape, quint64 bytes, const QString& hash)
{ return {{"path", path}, {"dtype", dtype}, {"shape", shape}, {"size_bytes", Decimal(bytes)}, {"sha256", hash}}; }

template <typename Fill>
bool WriteBlob(const QString& directory, const QString& path, const QString& dtype,
               const QJsonArray& shape, quint64 count, quint64 stride, const Fill& fill,
               QJsonObject& result, QString* error, const LoadControl& control)
{
    QFile file(QDir(directory).filePath(path));
    if (!Space(directory, ChunkBytes)) return Fail(error, QStringLiteral("Insufficient free space for prepared snapshot and its reserve."));
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Fail(error, file.errorString());
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 completed = 0;
    const quint64 perBlock = ChunkBytes / stride;
    while (completed < count) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot write cancelled."));
        const quint64 values = std::min(perBlock, count - completed);
        if (!Space(directory, values * stride)) return Fail(error, QStringLiteral("Prepared snapshot write would consume its disk reserve."));
        QByteArray bytes(static_cast<qsizetype>(values * stride), Qt::Uninitialized);
        if (!fill(completed, values, bytes.data()) || file.write(bytes) != bytes.size()) return Fail(error, QStringLiteral("Cannot write prepared snapshot array."));
        hash.addData(bytes);
        completed += values;
        control.report({QStringLiteral("prepared_snapshot_write"), path, completed * stride, count * stride, 0, 0});
    }
    if (!file.flush() || control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot write failed or cancelled."));
    result = Blob(path, dtype, shape, count * stride, QString::fromLatin1(hash.result().toHex()));
    return true;
}

bool WriteF64(const QString& directory, const QString& path, const QJsonArray& shape,
              const double* data, quint64 count, QJsonObject& result, QString* error, const LoadControl& control)
{
    return WriteBlob(directory, path, "float64-le", shape, count, 8,
        [&](quint64 start, quint64 length, char* output) {
            for (quint64 index = 0; index < length; ++index) {
                const double value = data[start + index];
                if (!std::isfinite(value)) return false;
                qToLittleEndian<quint64>(std::bit_cast<quint64>(value), output + static_cast<qsizetype>(index * 8));
            }
            return true;
        }, result, error, control);
}

bool WriteStructures(const QString& directory, const nsktsh_solver_input_v3& input,
                     QJsonObject& result, QString* error, const LoadControl& control)
{
    const auto& structures = input.structures;
    QJsonArray objects;
    QJsonObject owners, topology, geometry;
    for (quint64 index = 0; index < structures.object_count; ++index) {
        const auto& object = structures.objects[index];
        QJsonObject footprint;
        if (!WriteF64(directory, ObjectPath(index), Shape({object.vertex_count, 2}), object.footprint_xy,
                object.vertex_count * 2, footprint, error, control)) return false;
        objects.append(QJsonObject{{"id", QString::fromUtf8(object.id.data, static_cast<qsizetype>(object.id.size))},
            {"vertex_count", Decimal(object.vertex_count)}, {"footprint", footprint},
            {"base_elevation_f64le", Bits(object.base_elevation)}, {"top_elevation_f64le", Bits(object.top_elevation)},
            {"reference_x_f64le", Bits(object.reference_x)}, {"reference_y_f64le", Bits(object.reference_y)},
            {"reference_z_f64le", Bits(object.reference_z)}});
    }
    if (structures.method) {
        const auto& root = input.base.base.grids[0];
        if (!WriteBlob(directory, "structures-owners.bin", "uint32-le", Shape({root.rows, root.columns}),
                structures.cell_owner_count, 4, [&](quint64 start, quint64 count, char* output) {
                    for (quint64 i = 0; i < count; ++i) {
                        const auto owner = structures.cell_owners[start + i];
                        if (owner > structures.object_count) return false;
                        qToLittleEndian<uint32_t>(owner, output + static_cast<qsizetype>(i * 4));
                    }
                    return true;
                }, owners, error, control) ||
            !WriteBlob(directory, "structures-face-topology.bin", "uint64-le", Shape({structures.face_count, 3}),
                structures.face_count * 3, 8, [&](quint64 start, quint64 count, char* output) {
                    for (quint64 i = 0; i < count; ++i) {
                        const auto flat = start + i;
                        const auto& face = structures.faces[flat / 3];
                        const quint64 value = flat % 3 == 0 ? face.object_index : flat % 3 == 1 ? face.solid_cell : face.fluid_cell;
                        qToLittleEndian<quint64>(value, output + static_cast<qsizetype>(i * 8));
                    }
                    return true;
                }, topology, error, control) ||
            !WriteBlob(directory, "structures-face-geometry.bin", "float64-le", Shape({structures.face_count, 6}),
                structures.face_count * 6, 8, [&](quint64 start, quint64 count, char* output) {
                    for (quint64 i = 0; i < count; ++i) {
                        const auto flat = start + i;
                        const auto& face = structures.faces[flat / 6];
                        const std::array<double, 6> values{face.normal_x, face.normal_y, face.center_x, face.center_y, face.length, face.bottom_elevation};
                        const auto value = values[flat % 6];
                        if (!std::isfinite(value)) return false;
                        qToLittleEndian<quint64>(std::bit_cast<quint64>(value), output + static_cast<qsizetype>(i * 8));
                    }
                    return true;
                }, geometry, error, control)) return false;
    }
    result = {{"method", static_cast<int>(structures.method)}, {"grid_index", static_cast<int>(structures.grid_index)},
        {"geometry_sha256", structures.method ? QString::fromLatin1(structures.geometry_sha256.data, 64) : QString()},
        {"object_count", Decimal(structures.object_count)}, {"objects", objects},
        {"cell_owner_count", Decimal(structures.cell_owner_count)}, {"face_count", Decimal(structures.face_count)},
        {"sample_interval_steps", Decimal(structures.sample_interval_steps)},
        {"cell_owners", structures.method ? QJsonValue(owners) : QJsonValue(QJsonValue::Null)},
        {"face_topology", structures.method ? QJsonValue(topology) : QJsonValue(QJsonValue::Null)},
        {"face_geometry", structures.method ? QJsonValue(geometry) : QJsonValue(QJsonValue::Null)}};
    return true;
}

bool Inventory(const QString& directory, const QSet<QString>& names)
{
    const auto files = QDir(directory).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    if (files.size() != names.size()) return false;
    for (const auto& file : files)
        if (!names.contains(file.fileName()) || !file.isFile() || file.isSymLink() || file.isJunction() || !NoLinks(file.absoluteFilePath())) return false;
    return true;
}

bool ReadBytes(const QString& directory, const QString& name, quint64 expected, QByteArray& bytes,
               QString* error, const LoadControl& control, qint64 maximum)
{
    const QString path = QDir(directory).filePath(name);
    const QFileInfo before(path);
    if (!before.isFile() || !NoLinks(path) || before.size() < 0 || static_cast<quint64>(before.size()) != expected ||
        expected > static_cast<quint64>(maximum)) return Fail(error, QStringLiteral("Prepared snapshot metadata size or path is invalid."));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return Fail(error, file.errorString());
    bytes.clear();
    quint64 completed = 0;
    while (completed < expected) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot read cancelled."));
        const QByteArray block = file.read(static_cast<qint64>(std::min(ChunkBytes, expected - completed)));
        if (block.isEmpty()) return Fail(error, QStringLiteral("Prepared snapshot metadata was truncated."));
        bytes.append(block); completed += static_cast<quint64>(block.size());
        control.report({QStringLiteral("prepared_snapshot_read"), name, completed, expected, 0, 0});
    }
    const QFileInfo after(path);
    return (!control.isCancelled() && file.read(1).isEmpty() && file.error() == QFile::NoError &&
        file.size() == before.size() && after.lastModified() == before.lastModified() && NoLinks(path)) ||
        Fail(error, QStringLiteral("Prepared snapshot metadata changed or read was cancelled."));
}

bool Binding(const QJsonObject& record, const QString& path, const QString& dtype,
             const QJsonArray& shape, quint64 expected, QString& hash, QSet<QString>& names)
{
    quint64 bytes = 0;
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{64}$"));
    hash = record.value("sha256").toString();
    if (!Keys(record, {"path", "dtype", "shape", "size_bytes", "sha256"}) || record.value("path") != QJsonValue(path) ||
        record.value("dtype") != QJsonValue(dtype) || record.value("shape") != QJsonValue(shape) ||
        !Unsigned(record.value("size_bytes"), bytes) || bytes != expected || !pattern.match(hash).hasMatch() || names.contains(path)) return false;
    names.insert(path);
    return true;
}

bool PreflightBlob(const QString& directory, const QJsonObject& record, const QString& name,
                   const QString& dtype, const QJsonArray& shape, quint64 count, quint64 stride,
                   QString* error)
{
    QSet<QString> temporary;
    QString hash;
    if (count > std::numeric_limits<quint64>::max() / stride ||
        !Binding(record, name, dtype, shape, count * stride, hash, temporary))
        return Fail(error, QStringLiteral("Prepared snapshot array dtype, shape, size or path binding is invalid."));
    const QFileInfo file(QDir(directory).filePath(name));
    return (file.isFile() && file.size() >= 0 && static_cast<quint64>(file.size()) == count * stride && NoLinks(file.absoluteFilePath())) ||
        Fail(error, QStringLiteral("Prepared snapshot array file is missing, truncated or unsafe."));
}

template <typename Decode>
bool ReadBlob(const QString& directory, const QJsonObject& record, const QString& name,
              const QString& dtype, const QJsonArray& shape, quint64 count, quint64 stride,
              const Decode& decode, QSet<QString>& names, QString* error, const LoadControl& control)
{
    QString expectedHash;
    if (count > std::numeric_limits<quint64>::max() / stride ||
        !Binding(record, name, dtype, shape, count * stride, expectedHash, names))
        return Fail(error, QStringLiteral("Prepared snapshot array dtype, shape, size or path binding is invalid."));
    const QString path = QDir(directory).filePath(name);
    const QFileInfo before(path);
    if (!before.isFile() || before.size() < 0 || static_cast<quint64>(before.size()) != count * stride || !NoLinks(path))
        return Fail(error, QStringLiteral("Prepared snapshot array file is missing, truncated or unsafe."));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return Fail(error, file.errorString());
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 completed = 0;
    while (completed < count) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot read cancelled."));
        const quint64 values = std::min(ChunkBytes / stride, count - completed);
        const QByteArray bytes = file.read(static_cast<qint64>(values * stride));
        if (static_cast<quint64>(bytes.size()) != values * stride || !decode(completed, values, bytes.constData()))
            return Fail(error, QStringLiteral("Prepared snapshot array is truncated or contains invalid values."));
        hash.addData(bytes); completed += values;
        control.report({QStringLiteral("prepared_snapshot_read"), name, completed * stride, count * stride, 0, 0});
    }
    const QFileInfo after(path);
    if (control.isCancelled() || !file.read(1).isEmpty() || file.error() != QFile::NoError || file.size() != before.size() ||
        after.lastModified() != before.lastModified() || !NoLinks(path) || QString::fromLatin1(hash.result().toHex()) != expectedHash)
        return Fail(error, QStringLiteral("Prepared snapshot array SHA-256 mismatch, changed source or cancellation."));
    return true;
}

bool ReadF64(const QString& directory, const QJsonObject& record, const QString& name,
             const QJsonArray& shape, std::vector<double>& values, QSet<QString>& names,
             QString* error, const LoadControl& control)
{
    return ReadBlob(directory, record, name, "float64-le", shape, static_cast<quint64>(values.size()), 8,
        [&](quint64 start, quint64 count, const char* bytes) {
            for (quint64 index = 0; index < count; ++index) {
                const double value = std::bit_cast<double>(qFromLittleEndian<quint64>(bytes + static_cast<qsizetype>(index * 8)));
                if (!std::isfinite(value)) return false;
                values[static_cast<std::size_t>(start + index)] = value;
            }
            return true;
        }, names, error, control);
}

bool ReadStructures(const QString& directory, const QJsonObject& record, Data& data,
                    Budget& budget, QSet<QString>& names, QString* error, const LoadControl& control)
{
    quint64 objects = 0, owners = 0, faces = 0, interval = 0;
    if (!Keys(record, {"method", "grid_index", "geometry_sha256", "object_count", "objects", "cell_owner_count", "face_count",
            "sample_interval_steps", "cell_owners", "face_topology", "face_geometry"}) ||
        (record.value("method") != QJsonValue(0) && record.value("method") != QJsonValue(1)) || record.value("grid_index") != QJsonValue(0) ||
        !record.value("geometry_sha256").isString() || !Unsigned(record.value("object_count"), objects) || objects > MaximumStructureObjects ||
        !record.value("objects").isArray() || static_cast<quint64>(record.value("objects").toArray().size()) != objects ||
        !Unsigned(record.value("cell_owner_count"), owners) || owners > 1000000 || !Unsigned(record.value("face_count"), faces) ||
        faces > MaximumStructureFaces || !Unsigned(record.value("sample_interval_steps"), interval))
        return Fail(error, QStringLiteral("Prepared snapshot structure metadata is invalid or oversized."));
    data.inputV3.abi_version = NSKTSH_SOLVER_ABI_V3;
    data.inputV3.struct_size = static_cast<uint32_t>(sizeof(data.inputV3));
    auto& structures = data.inputV3.structures;
    structures.struct_size = static_cast<uint32_t>(sizeof(structures));
    structures.method = static_cast<uint32_t>(record.value("method").toInt());
    structures.object_count = objects; structures.cell_owner_count = owners;
    structures.face_count = faces; structures.sample_interval_steps = interval;
    data.geometryHash = record.value("geometry_sha256").toString().toLatin1();
    if (!structures.method) {
        return (!objects && !owners && !faces && !interval && data.geometryHash.isEmpty() &&
            record.value("cell_owners").isNull() && record.value("face_topology").isNull() && record.value("face_geometry").isNull()) ||
            Fail(error, QStringLiteral("Disabled snapshot structures contain nonempty requests."));
    }
    if (!objects || !owners || owners != data.grids[0].view.value_count || !faces || data.geometryHash.size() != 64 ||
        !budget.take(objects, sizeof(nsktsh_solver_object_v3)) || !budget.take(owners, sizeof(uint32_t) + sizeof(uint8_t)) ||
        !budget.take(faces, sizeof(nsktsh_solver_structure_face_v3)))
        return Fail(error, QStringLiteral("Prepared snapshot structure counts or byte budget are invalid."));
    data.objects.reserve(static_cast<std::size_t>(objects));
    quint64 totalVertices = 0;
    for (const auto& value : record.value("objects").toArray()) {
        const auto metadata = value.toObject();
        StructureObject object;
        auto& view = object.view;
        quint64 vertices = 0;
        if (!Keys(metadata, {"id", "vertex_count", "footprint", "base_elevation_f64le", "top_elevation_f64le",
                "reference_x_f64le", "reference_y_f64le", "reference_z_f64le"}) || !metadata.value("id").isString() ||
            !Text(metadata.value("id").toString(), 128) || !Unsigned(metadata.value("vertex_count"), vertices) ||
            vertices < 3 || vertices > MaximumObjectVertices || vertices > MaximumStructureVertices - totalVertices ||
            !budget.take(vertices, 2 * sizeof(double)) || !budget.take(static_cast<quint64>(metadata.value("id").toString().toUtf8().size()), 1) ||
            !Number(metadata.value("base_elevation_f64le"), view.base_elevation) ||
            !Number(metadata.value("top_elevation_f64le"), view.top_elevation) ||
            !Number(metadata.value("reference_x_f64le"), view.reference_x) || !Number(metadata.value("reference_y_f64le"), view.reference_y) ||
            !Number(metadata.value("reference_z_f64le"), view.reference_z))
            return Fail(error, QStringLiteral("Prepared snapshot object metadata, footprint count or byte budget is invalid."));
        totalVertices += vertices;
        view.struct_size = static_cast<uint32_t>(sizeof(view)); view.vertex_count = vertices;
        object.id = metadata.value("id").toString().toUtf8();
        const auto path = ObjectPath(static_cast<quint64>(data.objects.size()));
        if (!PreflightBlob(directory, metadata.value("footprint").toObject(), path,
                "float64-le", Shape({vertices, 2}), vertices * 2, 8, error)) return false;
        object.footprint.resize(static_cast<std::size_t>(vertices * 2));
        if (!ReadF64(directory, metadata.value("footprint").toObject(), path, Shape({vertices, 2}),
                object.footprint, names, error, control)) return false;
        data.objects.push_back(std::move(object));
    }
    const auto& grid = data.grids[0].view;
    if (!PreflightBlob(directory, record.value("cell_owners").toObject(), "structures-owners.bin", "uint32-le",
            Shape({grid.rows, grid.columns}), owners, 4, error) ||
        !PreflightBlob(directory, record.value("face_topology").toObject(), "structures-face-topology.bin", "uint64-le",
            Shape({faces, 3}), faces * 3, 8, error) ||
        !PreflightBlob(directory, record.value("face_geometry").toObject(), "structures-face-geometry.bin", "float64-le",
            Shape({faces, 6}), faces * 6, 8, error)) return false;
    data.cellOwners.resize(static_cast<std::size_t>(owners));
    data.faces.resize(static_cast<std::size_t>(faces));
    for (auto& face : data.faces) face.struct_size = static_cast<uint32_t>(sizeof(face));
    if (!ReadBlob(directory, record.value("cell_owners").toObject(), "structures-owners.bin", "uint32-le",
            Shape({grid.rows, grid.columns}), owners, 4, [&](quint64 start, quint64 count, const char* bytes) {
                for (quint64 i = 0; i < count; ++i) {
                    const auto owner = qFromLittleEndian<uint32_t>(bytes + static_cast<qsizetype>(i * 4));
                    if (owner > objects) return false;
                    data.cellOwners[static_cast<std::size_t>(start + i)] = owner;
                }
                return true;
            }, names, error, control) ||
        !ReadBlob(directory, record.value("face_topology").toObject(), "structures-face-topology.bin", "uint64-le",
            Shape({faces, 3}), faces * 3, 8, [&](quint64 start, quint64 count, const char* bytes) {
                for (quint64 i = 0; i < count; ++i) {
                    const auto flat = start + i;
                    const auto value = qFromLittleEndian<quint64>(bytes + static_cast<qsizetype>(i * 8));
                    auto& face = data.faces[static_cast<std::size_t>(flat / 3)];
                    if (flat % 3 == 0) { if (value >= objects) return false; face.object_index = static_cast<uint32_t>(value); }
                    else if (flat % 3 == 1) { if (value >= owners) return false; face.solid_cell = value; }
                    else { if (value >= owners) return false; face.fluid_cell = value; }
                }
                return true;
            }, names, error, control) ||
        !ReadBlob(directory, record.value("face_geometry").toObject(), "structures-face-geometry.bin", "float64-le",
            Shape({faces, 6}), faces * 6, 8, [&](quint64 start, quint64 count, const char* bytes) {
                for (quint64 i = 0; i < count; ++i) {
                    const auto flat = start + i;
                    const double value = std::bit_cast<double>(qFromLittleEndian<quint64>(bytes + static_cast<qsizetype>(i * 8)));
                    if (!std::isfinite(value)) return false;
                    auto& face = data.faces[static_cast<std::size_t>(flat / 6)];
                    const std::array<double*, 6> fields{&face.normal_x, &face.normal_y, &face.center_x, &face.center_y, &face.length, &face.bottom_elevation};
                    *fields[flat % 6] = value;
                }
                return true;
            }, names, error, control)) return false;
    return true;
}

void Finalize(Data& data)
{
    data.gridViews.clear(); data.meshViews.clear();
    data.gridViews.reserve(data.grids.size()); data.meshViews.reserve(data.meshes.size());
    for (auto& grid : data.grids) {
        grid.view.id = View(grid.id); grid.view.depth = grid.depth.data(); grid.view.valid = grid.valid.data();
        data.gridViews.push_back(grid.view);
    }
    for (auto& mesh : data.meshes) {
        mesh.view.id = View(mesh.id); mesh.view.xy = mesh.xy.data(); mesh.view.node_depth = mesh.depth.data(); mesh.view.triangles = mesh.triangles.data();
        data.meshViews.push_back(mesh.view);
    }
    data.input.abi_version = NSKTSH_SOLVER_ABI_V1; data.input.struct_size = static_cast<uint32_t>(sizeof(data.input));
    data.input.grids = data.gridViews.data(); data.input.grid_count = static_cast<uint64_t>(data.gridViews.size());
    data.input.meshes = data.meshViews.data(); data.input.mesh_count = static_cast<uint64_t>(data.meshViews.size());
    data.input.settings_json = View(data.settings);
    if (data.hasV2) {
        for (std::size_t index = 0; index < data.gaugeViews.size(); ++index)
            data.gaugeViews[index].id = View(data.gaugeIds[index]);
        data.inputV2.base = data.input;
        data.inputV2.gauges.points = data.gaugeViews.empty() ? nullptr : data.gaugeViews.data();
    }
    if (data.hasV3) {
        data.objectViews.clear(); data.objectViews.reserve(data.objects.size());
        for (auto& object : data.objects) {
            object.view.id = View(object.id); object.view.footprint_xy = object.footprint.data();
            data.objectViews.push_back(object.view);
        }
        data.inputV3.base = data.inputV2;
        auto& structures = data.inputV3.structures;
        structures.geometry_sha256 = data.geometryHash.isEmpty() ? nsktsh_solver_string_v1{nullptr, 0} : View(data.geometryHash);
        structures.objects = data.objectViews.empty() ? nullptr : data.objectViews.data();
        structures.cell_owners = data.cellOwners.empty() ? nullptr : data.cellOwners.data();
        structures.faces = data.faces.empty() ? nullptr : data.faces.data();
    }
}
} // namespace

struct SolverInputSnapshot::Storage { Data data; };
SolverInputSnapshot::SolverInputSnapshot() : storage_(std::make_unique<Storage>()) {}
SolverInputSnapshot::~SolverInputSnapshot() = default;
const nsktsh_solver_input_v1& SolverInputSnapshot::abi() const { return storage_->data.input; }
const nsktsh_solver_input_v2* SolverInputSnapshot::abiV2() const
{
    if (storage_->data.hasV3) return &storage_->data.inputV3.base;
    return storage_->data.hasV2 ? &storage_->data.inputV2 : nullptr;
}
const nsktsh_solver_input_v3* SolverInputSnapshot::abiV3() const
{ return storage_->data.hasV3 ? &storage_->data.inputV3 : nullptr; }
QJsonObject SolverInputSnapshot::coordinates() const { return storage_->data.coordinates; }
QJsonObject SolverInputSnapshot::manifest() const { return storage_->data.manifest; }
QString SolverInputSnapshot::manifestSha256() const { return storage_->data.manifestSha; }

namespace {
bool WriteSnapshot(const QString& directory, const nsktsh_solver_input_v1& input,
                   const nsktsh_solver_input_v2* inputV2, const nsktsh_solver_input_v3* inputV3, const QJsonObject& coordinates,
                   QString* error, const LoadControl& control, quint64 maximumBytes)
try
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot write cancelled."));
    Budget budget{maximumBytes};
    if (!SafeDirectory(directory, true) || !Validate(input, coordinates, budget, error, control) ||
        (inputV2 && !ValidatePorts(*inputV2, budget, error, control)) ||
        (inputV3 && !ValidateStructures(*inputV3, coordinates, budget, error, control))) {
        if (error && error->isEmpty()) *error = QStringLiteral("Prepared snapshot destination must be a new regular directory.");
        return false;
    }
    const QFileInfo destination(directory);
    if (budget.used > std::numeric_limits<quint64>::max() - static_cast<quint64>(MaximumManifestBytes) ||
        !Space(destination.absolutePath(), budget.used + static_cast<quint64>(MaximumManifestBytes)))
        return Fail(error, QStringLiteral("Insufficient free space for prepared snapshot and its reserve."));
    QTemporaryDir staging(destination.absoluteDir().filePath(QStringLiteral(".solver-input-XXXXXX")));
    if (!staging.isValid()) return Fail(error, QStringLiteral("Cannot create a private prepared-input staging directory."));
    QJsonArray grids, meshes;
    for (uint64_t index = 0; index < input.grid_count; ++index) {
        const auto grid = input.grids[index];
        QByteArray id;
        if (!String(grid.id, id, 128)) return Fail(error, QStringLiteral("Prepared grid ID changed during snapshot write."));
        QJsonObject depth, valid;
        const QJsonArray shape = Shape({grid.rows, grid.columns});
        if (!WriteF64(staging.path(), GridPath(index, "depth"), shape, grid.depth, grid.value_count, depth, error, control) ||
            !WriteBlob(staging.path(), GridPath(index, "valid"), "uint8", shape, grid.value_count, 1,
                [&](quint64 start, quint64 count, char* output) {
                    for (quint64 cell = 0; cell < count; ++cell) {
                        if (grid.valid[start + cell] > 1) return false;
                        output[static_cast<qsizetype>(cell)] = static_cast<char>(grid.valid[start + cell]);
                    }
                    return true;
                }, valid, error, control)) return false;
        grids.append(QJsonObject{{"id", QString::fromUtf8(id)}, {"parent_index", grid.parent_index},
            {"rows", Decimal(grid.rows)}, {"columns", Decimal(grid.columns)},
            {"registration", QJsonObject{{"xll_corner_f64le", Bits(grid.xll_corner)}, {"yll_corner_f64le", Bits(grid.yll_corner)},
                {"spacing_x_f64le", Bits(grid.spacing_x)}, {"spacing_y_f64le", Bits(grid.spacing_y)}}}, {"depth", depth}, {"valid", valid}});
    }
    for (uint64_t index = 0; index < input.mesh_count; ++index) {
        const auto mesh = input.meshes[index];
        QByteArray id;
        if (!String(mesh.id, id, 128)) return Fail(error, QStringLiteral("Prepared mesh ID changed during snapshot write."));
        QJsonObject xy, depth, triangles;
        if (!WriteF64(staging.path(), MeshPath(index, "xy"), Shape({mesh.node_count, 2}), mesh.xy, mesh.node_count * 2, xy, error, control) ||
            !WriteF64(staging.path(), MeshPath(index, "depth"), Shape({mesh.node_count}), mesh.node_depth, mesh.node_count, depth, error, control) ||
            !WriteBlob(staging.path(), MeshPath(index, "triangles"), "uint64-le", Shape({mesh.triangle_count, 3}), mesh.triangle_count * 3, 8,
                [&](quint64 start, quint64 count, char* output) {
                    for (quint64 value = 0; value < count; ++value) {
                        if (mesh.triangles[start + value] >= mesh.node_count) return false;
                        qToLittleEndian<quint64>(mesh.triangles[start + value], output + static_cast<qsizetype>(value * 8));
                    }
                    return true;
                }, triangles, error, control)) return false;
        meshes.append(QJsonObject{{"id", QString::fromUtf8(id)}, {"node_count", Decimal(mesh.node_count)},
            {"triangle_count", Decimal(mesh.triangle_count)}, {"xy", xy}, {"node_depth", depth}, {"triangles", triangles}});
    }
    QByteArray settings;
    if (!String(input.settings_json, settings, MaximumSettingsBytes) || !Settings(settings, coordinates))
        return Fail(error, QStringLiteral("Prepared settings changed during snapshot write."));
    QFile settingsFile(QDir(staging.path()).filePath("settings.json"));
    if (!Space(staging.path(), static_cast<quint64>(settings.size()))) return Fail(error, QStringLiteral("Prepared snapshot settings would consume its disk reserve."));
    if (!settingsFile.open(QIODevice::WriteOnly | QIODevice::NewOnly) || settingsFile.write(settings) != settings.size() || !settingsFile.flush())
        return Fail(error, QStringLiteral("Cannot write prepared snapshot settings."));
    settingsFile.close();
    const auto settingsBinding = Blob("settings.json", "utf8-json", Shape({static_cast<quint64>(settings.size())}),
        static_cast<quint64>(settings.size()), QString::fromLatin1(QCryptographicHash::hash(settings, QCryptographicHash::Sha256).toHex()));
    const int version = inputV3 ? 3 : inputV2 ? 2 : 1;
    QJsonObject manifest{{"format", "nsktsh-solver-input"}, {"schema_version", version}, {"abi_version", version},
        {"coordinates", coordinates}, {"time", QJsonObject{{"step_seconds_f64le", Bits(input.step_seconds)},
            {"steps", Decimal(input.steps)}, {"snapshot_interval_steps", Decimal(input.snapshot_interval_steps)}}},
        {"settings", settingsBinding}, {"grids", grids}, {"meshes", meshes}};
    if (inputV2) manifest.insert("ports", Ports(*inputV2));
    if (inputV3) {
        QJsonObject structures;
        if (!WriteStructures(staging.path(), *inputV3, structures, error, control)) return false;
        manifest.insert("structures", structures);
    }
    const QByteArray bytes = QJsonDocument(manifest).toJson(QJsonDocument::Compact);
    if (bytes.size() > MaximumManifestBytes) return Fail(error, QStringLiteral("Prepared snapshot manifest exceeds its byte limit."));
    if (!Space(staging.path(), static_cast<quint64>(bytes.size()))) return Fail(error, QStringLiteral("Prepared snapshot manifest would consume its disk reserve."));
    QSaveFile file(QDir(staging.path()).filePath(ManifestName));
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || control.isCancelled() || !file.commit())
        return Fail(error, QStringLiteral("Cannot publish prepared snapshot manifest or write was cancelled."));
    // Prove the written v3 bytes, not merely the caller's earlier borrowed
    // views, before this directory can become request/effective evidence.
    if (inputV3 && !SolverInputSnapshot::load(staging.path(), error, control, maximumBytes)) return false;
    if (!SafeDirectory(directory, true) || control.isCancelled()) return Fail(error, QStringLiteral("Prepared snapshot destination changed or write was cancelled."));
    const QString stagingName = QFileInfo(staging.path()).fileName();
    if (!destination.absoluteDir().rename(stagingName, destination.fileName()))
        return Fail(error, QStringLiteral("Cannot atomically publish the prepared-input directory."));
    staging.setAutoRemove(false);
    return true;
}
catch (const std::exception& exception)
{ return Fail(error, QStringLiteral("Prepared snapshot write failed: %1").arg(QString::fromUtf8(exception.what()))); }
catch (...) { return Fail(error, QStringLiteral("Prepared snapshot write failed.")); }
} // namespace

bool SolverInputSnapshot::write(const QString& directory, const nsktsh_solver_input_v1& input,
                               const QJsonObject& coordinates, QString* error,
                               const LoadControl& control, quint64 maximumBytes)
{ return WriteSnapshot(directory, input, nullptr, nullptr, coordinates, error, control, maximumBytes); }

bool SolverInputSnapshot::writeV2(const QString& directory, const nsktsh_solver_input_v2& input,
                                 const QJsonObject& coordinates, QString* error,
                                 const LoadControl& control, quint64 maximumBytes)
{ return WriteSnapshot(directory, input.base, &input, nullptr, coordinates, error, control, maximumBytes); }

bool SolverInputSnapshot::writeV3(const QString& directory, const nsktsh_solver_input_v3& input,
                                 const QJsonObject& coordinates, QString* error,
                                 const LoadControl& control, quint64 maximumBytes)
{ return WriteSnapshot(directory, input.base.base, &input.base, &input, coordinates, error, control, maximumBytes); }

std::shared_ptr<SolverInputSnapshot> SolverInputSnapshot::load(const QString& directory, QString* error,
    const LoadControl& control, quint64 maximumBytes)
try
{
    if (error) error->clear();
    const auto reject = [&](const QString& message) -> std::shared_ptr<SolverInputSnapshot> { Fail(error, message); return {}; };
    if (!SafeDirectory(directory, false) || control.isCancelled()) return reject(QStringLiteral("Prepared snapshot directory is unsafe or read was cancelled."));
    const QFileInfo manifestInfo(QDir(directory).filePath(ManifestName));
    if (!manifestInfo.isFile() || manifestInfo.size() <= 0 || manifestInfo.size() > MaximumManifestBytes)
        return reject(QStringLiteral("Prepared snapshot manifest is missing or oversized."));
    QByteArray manifestBytes;
    if (!ReadBytes(directory, ManifestName, static_cast<quint64>(manifestInfo.size()), manifestBytes, error, control, MaximumManifestBytes)) return {};
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(manifestBytes, &parseError);
    const auto manifest = document.object();
    const bool v3 = manifest.value("schema_version") == QJsonValue(3) && manifest.value("abi_version") == QJsonValue(3);
    const bool v2 = v3 || (manifest.value("schema_version") == QJsonValue(2) && manifest.value("abi_version") == QJsonValue(2));
    QStringList fields{"format", "schema_version", "abi_version", "coordinates", "time", "settings", "grids", "meshes"};
    if (v2) fields.append("ports");
    if (v3) fields.append("structures");
    if (parseError.error != QJsonParseError::NoError || !document.isObject() || document.toJson(QJsonDocument::Compact) != manifestBytes ||
        !Keys(manifest, fields) || manifest.value("format") != QJsonValue("nsktsh-solver-input") ||
        (!v2 && (manifest.value("schema_version") != QJsonValue(1) || manifest.value("abi_version") != QJsonValue(1))) ||
        (v2 && !manifest.value("ports").isObject()) || (v3 && !manifest.value("structures").isObject()) || !manifest.value("coordinates").isObject() ||
        !manifest.value("grids").isArray() || !manifest.value("meshes").isArray())
        return reject(QStringLiteral("Prepared snapshot format, version or fields are unsupported."));
    auto snapshot = std::shared_ptr<SolverInputSnapshot>(new SolverInputSnapshot);
    auto& data = snapshot->storage_->data;
    data.hasV2 = v2;
    data.hasV3 = v3;
    data.manifest = manifest; data.coordinates = manifest.value("coordinates").toObject();
    if (!Coordinates(data.coordinates)) return reject(QStringLiteral("Prepared snapshot coordinates are invalid."));
    const auto time = manifest.value("time").toObject();
    quint64 steps = 0, interval = 0;
    if (!Keys(time, {"step_seconds_f64le", "steps", "snapshot_interval_steps"}) ||
        !Number(time.value("step_seconds_f64le"), data.input.step_seconds) || data.input.step_seconds <= 0 ||
        !Unsigned(time.value("steps"), steps, true) || !Unsigned(time.value("snapshot_interval_steps"), interval) ||
        !std::isfinite(data.input.step_seconds * static_cast<double>(steps))) return reject(QStringLiteral("Prepared snapshot time is invalid."));
    data.input.steps = static_cast<uint64_t>(steps); data.input.snapshot_interval_steps = static_cast<uint64_t>(interval);
    Budget budget{maximumBytes};
    if (v2 && !ReadPorts(manifest.value("ports").toObject(), data, budget, error, control)) return {};
    QSet<QString> names{ManifestName};
    const auto settingsRecord = manifest.value("settings").toObject();
    quint64 settingsSize = 0;
    QString settingsHash;
    if (!Unsigned(settingsRecord.value("size_bytes"), settingsSize, true) || settingsSize > static_cast<quint64>(MaximumSettingsBytes) ||
        !budget.take(settingsSize, 1) || !Binding(settingsRecord, "settings.json", "utf8-json", Shape({settingsSize}), settingsSize, settingsHash, names) ||
        !ReadBytes(directory, "settings.json", settingsSize, data.settings, error, control, MaximumSettingsBytes))
        return reject(error && !error->isEmpty() ? *error : QStringLiteral("Prepared snapshot settings binding is invalid."));
    if (QString::fromLatin1(QCryptographicHash::hash(data.settings, QCryptographicHash::Sha256).toHex()) != settingsHash || !Settings(data.settings, data.coordinates))
        return reject(QStringLiteral("Prepared snapshot settings SHA-256 or JSON/coordinate binding is invalid."));
    const auto grids = manifest.value("grids").toArray(), meshes = manifest.value("meshes").toArray();
    if (grids.isEmpty() || grids.size() > MaximumDomains || meshes.size() > MaximumDomains)
        return reject(QStringLiteral("Prepared snapshot domain count is invalid."));
    data.grids.reserve(static_cast<std::size_t>(grids.size()));
    for (qsizetype index = 0; index < grids.size(); ++index) {
        const auto record = grids[index].toObject();
        Grid grid;
        quint64 rows = 0, columns = 0;
        const double parent = record.value("parent_index").toDouble(-2);
        if (!Keys(record, {"id", "parent_index", "rows", "columns", "registration", "depth", "valid"}) ||
            !record.value("id").isString() || !Text(record.value("id").toString(), 128) || !record.value("parent_index").isDouble() ||
            !std::isfinite(parent) || std::floor(parent) != parent || parent < -1 || parent >= static_cast<double>(index) ||
            !Unsigned(record.value("rows"), rows, true) || !Unsigned(record.value("columns"), columns, true))
            return reject(QStringLiteral("Prepared snapshot grid record is invalid."));
        grid.id = record.value("id").toString().toUtf8();
        grid.view.struct_size = static_cast<uint32_t>(sizeof(grid.view)); grid.view.parent_index = static_cast<int32_t>(parent);
        grid.view.rows = rows; grid.view.columns = columns;
        if (rows > std::numeric_limits<quint64>::max() / columns) return reject(QStringLiteral("Prepared snapshot grid shape overflows."));
        grid.view.value_count = rows * columns;
        const auto registration = record.value("registration").toObject();
        if (!Keys(registration, {"xll_corner_f64le", "yll_corner_f64le", "spacing_x_f64le", "spacing_y_f64le"}) ||
            !Number(registration.value("xll_corner_f64le"), grid.view.xll_corner) || !Number(registration.value("yll_corner_f64le"), grid.view.yll_corner) ||
            !Number(registration.value("spacing_x_f64le"), grid.view.spacing_x) || !Number(registration.value("spacing_y_f64le"), grid.view.spacing_y) ||
            !GridHeader(grid.view, static_cast<quint64>(index), budget) || grid.view.value_count > std::vector<double>().max_size())
            return reject(QStringLiteral("Prepared snapshot grid registration or byte budget is invalid."));
        if (!PreflightBlob(directory, record.value("depth").toObject(), GridPath(static_cast<quint64>(index), "depth"),
                "float64-le", Shape({rows, columns}), grid.view.value_count, 8, error) ||
            !PreflightBlob(directory, record.value("valid").toObject(), GridPath(static_cast<quint64>(index), "valid"),
                "uint8", Shape({rows, columns}), grid.view.value_count, 1, error)) return {};
        grid.depth.resize(static_cast<std::size_t>(grid.view.value_count)); grid.valid.resize(static_cast<std::size_t>(grid.view.value_count));
        if (!ReadF64(directory, record.value("depth").toObject(), GridPath(static_cast<quint64>(index), "depth"), Shape({rows, columns}), grid.depth, names, error, control) ||
            !ReadBlob(directory, record.value("valid").toObject(), GridPath(static_cast<quint64>(index), "valid"), "uint8", Shape({rows, columns}), grid.view.value_count, 1,
                [&](quint64 start, quint64 count, const char* bytes) {
                    for (quint64 cell = 0; cell < count; ++cell) {
                        const auto value = static_cast<unsigned char>(bytes[static_cast<qsizetype>(cell)]);
                        if (value > 1) return false;
                        grid.valid[static_cast<std::size_t>(start + cell)] = value;
                    }
                    return true;
                }, names, error, control)) return {};
        data.grids.push_back(std::move(grid));
    }
    data.meshes.reserve(static_cast<std::size_t>(meshes.size()));
    for (qsizetype index = 0; index < meshes.size(); ++index) {
        const auto record = meshes[index].toObject();
        Mesh mesh;
        quint64 nodes = 0, triangles = 0;
        if (!Keys(record, {"id", "node_count", "triangle_count", "xy", "node_depth", "triangles"}) ||
            !record.value("id").isString() || !Text(record.value("id").toString(), 128) ||
            !Unsigned(record.value("node_count"), nodes, true) || !Unsigned(record.value("triangle_count"), triangles, true))
            return reject(QStringLiteral("Prepared snapshot mesh record is invalid."));
        mesh.id = record.value("id").toString().toUtf8(); mesh.view.struct_size = static_cast<uint32_t>(sizeof(mesh.view));
        mesh.view.node_count = nodes; mesh.view.triangle_count = triangles;
        if (!MeshHeader(mesh.view, budget)) return reject(QStringLiteral("Prepared snapshot mesh shape or byte budget is invalid."));
        if (!PreflightBlob(directory, record.value("xy").toObject(), MeshPath(static_cast<quint64>(index), "xy"),
                "float64-le", Shape({nodes, 2}), nodes * 2, 8, error) ||
            !PreflightBlob(directory, record.value("node_depth").toObject(), MeshPath(static_cast<quint64>(index), "depth"),
                "float64-le", Shape({nodes}), nodes, 8, error) ||
            !PreflightBlob(directory, record.value("triangles").toObject(), MeshPath(static_cast<quint64>(index), "triangles"),
                "uint64-le", Shape({triangles, 3}), triangles * 3, 8, error)) return {};
        mesh.xy.resize(static_cast<std::size_t>(nodes * 2)); mesh.depth.resize(static_cast<std::size_t>(nodes)); mesh.triangles.resize(static_cast<std::size_t>(triangles * 3));
        if (!ReadF64(directory, record.value("xy").toObject(), MeshPath(static_cast<quint64>(index), "xy"), Shape({nodes, 2}), mesh.xy, names, error, control) ||
            !ReadF64(directory, record.value("node_depth").toObject(), MeshPath(static_cast<quint64>(index), "depth"), Shape({nodes}), mesh.depth, names, error, control) ||
            !ReadBlob(directory, record.value("triangles").toObject(), MeshPath(static_cast<quint64>(index), "triangles"), "uint64-le", Shape({triangles, 3}), triangles * 3, 8,
                [&](quint64 start, quint64 count, const char* bytes) {
                    for (quint64 value = 0; value < count; ++value) {
                        const quint64 vertex = qFromLittleEndian<quint64>(bytes + static_cast<qsizetype>(value * 8));
                        if (vertex >= nodes) return false;
                        mesh.triangles[static_cast<std::size_t>(start + value)] = vertex;
                    }
                    return true;
                }, names, error, control)) return {};
        data.meshes.push_back(std::move(mesh));
    }
    if (v3 && !ReadStructures(directory, manifest.value("structures").toObject(), data, budget, names, error, control)) return {};
    Finalize(data);
    Budget validationBudget{maximumBytes};
    if (!Validate(data.input, data.coordinates, validationBudget, error, control) ||
        (v2 && !ValidatePorts(data.inputV2, validationBudget, error, control)) ||
        (v3 && !ValidateStructures(data.inputV3, data.coordinates, validationBudget, error, control))) return {};
    if (!Inventory(directory, names)) return reject(QStringLiteral("Prepared snapshot directory contains unlisted or unsafe entries."));
    QByteArray after;
    if (!ReadBytes(directory, ManifestName, static_cast<quint64>(manifestBytes.size()), after, error, control, MaximumManifestBytes) || after != manifestBytes)
        return reject(error && !error->isEmpty() ? *error : QStringLiteral("Prepared snapshot manifest changed during admission."));
    data.manifestSha = QString::fromLatin1(QCryptographicHash::hash(manifestBytes, QCryptographicHash::Sha256).toHex());
    return snapshot;
}
catch (const std::exception& exception)
{ Fail(error, QStringLiteral("Prepared snapshot load failed: %1").arg(QString::fromUtf8(exception.what()))); return {}; }
catch (...) { Fail(error, QStringLiteral("Prepared snapshot load failed.")); return {}; }

bool SolverInputSnapshot::verify(const QString& directory, QJsonObject& manifest, QString* error,
                                 const LoadControl& control, quint64 maximumBytes)
{
    const auto snapshot = load(directory, error, control, maximumBytes);
    if (!snapshot) return false;
    manifest = snapshot->manifest();
    return true;
}
