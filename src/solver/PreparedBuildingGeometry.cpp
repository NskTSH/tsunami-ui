#include "PreparedBuildingGeometry.h"
#include "PreparedSolverInput.h"
#include "model/ModelDraft.h"

#include <QByteArrayView>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace {
using Point = QPointF;
using Triangle = std::array<Point, 3>;

void Require(bool value, const char* message)
{ if (!value) throw std::runtime_error(message); }

void Check(const LoadControl& control)
{ Require(!control.isCancelled(), "Building geometry preparation was cancelled."); }

bool Text(const QString& value)
{
    if (value.isEmpty() || value.size() > 1024) return false;
    for (const QChar c : value) if (c.unicode() < 32 || c.unicode() == 127) return false;
    return true;
}

bool MetricCrs(const QString& crs)
{
    if (crs == QStringLiteral("LOCAL_METRES") || crs == QStringLiteral("LOCAL_CARTESIAN_METRES")) return true;
    if (!crs.startsWith(QStringLiteral("EPSG:"))) return false;
    bool ok = false;
    const int code = crs.mid(5).toInt(&ok);
    if (!ok || crs != QStringLiteral("EPSG:") + QString::number(code)) return false;
    return code == 3857 || (code >= 32601 && code <= 32660) || (code >= 32701 && code <= 32760);
}

struct Budget {
    quint64 maximum, used = 0;
    void take(quint64 count, quint64 stride = 1)
    {
        Require(used <= maximum && (stride == 0 || count <= (maximum - used) / stride),
                "Building geometry exceeds its byte budget.");
        used += count * stride;
    }
};

struct Work {
    const LoadControl& control;
    quint64 used = 0;
    void take(quint64 count = 1)
    {
        Require(count <= PreparedBuildingGeometry::MaximumGeometryOperations - used,
                "Building geometry exceeds its operation budget.");
        used += count;
        if ((used & 1023U) == 0 || count > 1023) Check(control);
    }
};

// Explicit little-endian scalar encoding, length-prefixed UTF-8 strings. No
// struct padding, file names, locale, JSON number formatting or allocators enter
// either identity. Values preserve their finite IEEE-754 representation.
class Digest
{
public:
    explicit Digest(const QByteArray& domain) { bytes(domain); }
    void bytes(QByteArrayView value)
    {
        buffer_.append(value.data(), value.size());
        if (buffer_.size() >= 64 * 1024) flush();
    }
    void u64(quint64 value)
    { std::array<char, 8> b{}; qToLittleEndian<quint64>(value, b.data()); bytes(QByteArrayView(b.data(), 8)); }
    void u32(quint32 value)
    { std::array<char, 4> b{}; qToLittleEndian<quint32>(value, b.data()); bytes(QByteArrayView(b.data(), 4)); }
    void f64(double value)
    { Require(std::isfinite(value), "Building numerical identity contains a non-finite value."); u64(std::bit_cast<quint64>(value)); }
    void string(QByteArrayView value) { u64(static_cast<quint64>(value.size())); bytes(value); }
    QString finish() { flush(); return QString::fromLatin1(hash_.result().toHex()); }
private:
    void flush() { hash_.addData(buffer_); buffer_.clear(); }
    QByteArray buffer_;
    QCryptographicHash hash_{QCryptographicHash::Sha256};
};

quint64 RootShape(const nsktsh_solver_grid_v1& root, const QString& crs, const QString& datum)
{
    Require(root.struct_size == sizeof(root) && root.parent_index == -1 && root.rows > 0 && root.columns > 0 &&
            root.rows <= PreparedBuildingGeometry::MaximumRootCells / root.columns &&
            root.value_count == root.rows * root.columns && root.depth && root.valid && Text(crs) && Text(datum),
            "Building geometry requires a bounded registered numerical root and declared CRS/datum.");
    Require(std::isfinite(root.xll_corner) && std::isfinite(root.yll_corner) &&
            std::isfinite(root.spacing_x) && std::isfinite(root.spacing_y) && root.spacing_x > 0 && root.spacing_y > 0 &&
            std::isfinite(root.xll_corner + static_cast<double>(root.columns) * root.spacing_x) &&
            std::isfinite(root.yll_corner + static_cast<double>(root.rows) * root.spacing_y),
            "Building root registration is not finite.");
    return root.value_count;
}

QString RootDigest(const nsktsh_solver_grid_v1& root, const QString& crs, const QString& datum, const LoadControl& control)
{
    const quint64 count = RootShape(root, crs, datum);
    Digest digest(QByteArrayLiteral("nsktsh-sealed-rigid-root-v1"));
    digest.u64(root.rows); digest.u64(root.columns);
    digest.f64(root.xll_corner); digest.f64(root.yll_corner); digest.f64(root.spacing_x); digest.f64(root.spacing_y);
    digest.string(crs.toUtf8()); digest.string(datum.toUtf8());
    for (quint64 i = 0; i < count; ++i) {
        if ((i & 4095U) == 0) Check(control);
        Require(root.valid[i] <= 1, "Building root validity mask is not binary.");
        digest.f64(root.depth[i]);
        const char valid = static_cast<char>(root.valid[i]);
        digest.bytes(QByteArrayView(&valid, 1));
    }
    Check(control);
    return digest.finish();
}

bool StableId(QByteArrayView id)
{
    if (id.size() < 1 || id.size() > 128) return false;
    for (qsizetype i = 0; i < id.size(); ++i) {
        const char c = id[i];
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!alnum && (i == 0 || (c != '.' && c != '_' && c != '-'))) return false;
    }
    return true;
}

QString GeometryDigest(const nsktsh_solver_grid_v1& root, const nsktsh_solver_structures_v3& structures,
                       const QString& crs, const QString& datum, const LoadControl& control)
{
    Check(control);
    const quint64 cells = RootShape(root, crs, datum);
    Require(structures.struct_size == sizeof(structures) &&
            structures.method == NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1 && structures.grid_index == 0 &&
            structures.reserved == 0 && structures.object_count > 0 && structures.object_count <= 1024 && structures.objects &&
            structures.cell_owner_count == cells && structures.cell_owners && structures.face_count > 0 &&
            structures.face_count <= PreparedBuildingGeometry::MaximumFaces && structures.faces,
            "Building structures have invalid bounded array shapes or pointers.");
    // Inspect every shape before walking any variable-sized payload.
    quint64 vertices = 0;
    for (quint64 i = 0; i < structures.object_count; ++i) {
        const auto& object = structures.objects[i];
        Require(object.struct_size == sizeof(object) && object.reserved == 0 && object.id.data &&
                object.id.size > 0 && object.id.size <= 128 && object.vertex_count >= 3 && object.vertex_count <= 4096 &&
                object.footprint_xy && object.vertex_count <= 65536 - vertices,
                "Building object has an invalid ID, footprint shape or pointer.");
        vertices += object.vertex_count;
    }
    const QString binding = RootDigest(root, crs, datum, control);
    Digest digest(QByteArrayLiteral("nsktsh-sealed-rigid-geometry-v1"));
    digest.bytes(QByteArray::fromHex(binding.toLatin1()));
    digest.u32(structures.method); digest.u32(structures.grid_index); digest.u64(structures.object_count);
    QByteArray previous;
    for (quint64 i = 0; i < structures.object_count; ++i) {
        Check(control);
        const auto& object = structures.objects[i];
        const QByteArrayView id(object.id.data, static_cast<qsizetype>(object.id.size));
        Require(StableId(id) && (i == 0 || previous < QByteArray(id.data(), id.size())),
                "Building object IDs must be unique and sorted.");
        previous = QByteArray(id.data(), id.size());
        Require(std::isfinite(object.base_elevation) && std::isfinite(object.top_elevation) &&
                object.top_elevation > object.base_elevation, "Building object elevations are invalid.");
        digest.string(id); digest.u64(object.vertex_count);
        for (quint64 vertex = 0; vertex < object.vertex_count * 2; ++vertex) digest.f64(object.footprint_xy[vertex]);
        digest.f64(object.base_elevation); digest.f64(object.top_elevation);
        digest.f64(object.reference_x); digest.f64(object.reference_y); digest.f64(object.reference_z);
    }
    digest.u64(cells);
    for (quint64 i = 0; i < cells; ++i) {
        if ((i & 4095U) == 0) Check(control);
        Require(structures.cell_owners[i] <= structures.object_count, "Building cell owner is out of range.");
        digest.u32(structures.cell_owners[i]);
    }
    digest.u64(structures.face_count);
    for (quint64 i = 0; i < structures.face_count; ++i) {
        if ((i & 1023U) == 0) Check(control);
        const auto& face = structures.faces[i];
        Require(face.struct_size == sizeof(face) && face.object_index < structures.object_count &&
                face.solid_cell < cells && face.fluid_cell < cells, "Building face has an invalid shape or index.");
        digest.u32(face.object_index); digest.u64(face.solid_cell); digest.u64(face.fluid_cell);
        digest.f64(face.normal_x); digest.f64(face.normal_y); digest.f64(face.center_x); digest.f64(face.center_y);
        digest.f64(face.length); digest.f64(face.bottom_elevation);
    }
    Check(control);
    return digest.finish();
}

long double Cross(const Point& a, const Point& b, const Point& c)
{
    return (static_cast<long double>(b.x()) - a.x()) * (static_cast<long double>(c.y()) - a.y()) -
           (static_cast<long double>(b.y()) - a.y()) * (static_cast<long double>(c.x()) - a.x());
}

long double TwiceArea(const QVector<Point>& polygon)
{
    long double result = 0;
    for (qsizetype i = 1; i + 1 < polygon.size(); ++i) result += Cross(polygon.front(), polygon[i], polygon[i + 1]);
    return result;
}

QVector<Point> CanonicalPolygon(QVector<Point> polygon, Work& work)
{
    // Ignore redundant straight vertices in numerical geometry, preserving the
    // original authoring catalog separately. Reject a folded adjacent edge.
    bool removed = true;
    while (removed && polygon.size() > 3) {
        removed = false;
        for (qsizetype i = 0; i < polygon.size(); ++i) {
            work.take();
            const Point a = polygon[(i + polygon.size() - 1) % polygon.size()];
            const Point b = polygon[i], c = polygon[(i + 1) % polygon.size()];
            if (Cross(a, b, c) != 0) continue;
            Require(b.x() >= std::min(a.x(), c.x()) && b.x() <= std::max(a.x(), c.x()) &&
                    b.y() >= std::min(a.y(), c.y()) && b.y() <= std::max(a.y(), c.y()),
                    "Building footprint contains a folded adjacent edge.");
            polygon.removeAt(i); removed = true; break;
        }
    }
    Require(TwiceArea(polygon) != 0, "Building footprint has zero numerical area.");
    if (TwiceArea(polygon) < 0) std::reverse(polygon.begin(), polygon.end());
    const auto first = std::min_element(polygon.begin(), polygon.end(), [](const Point& a, const Point& b) {
        return a.x() < b.x() || (a.x() == b.x() && a.y() < b.y());
    });
    std::rotate(polygon.begin(), first, polygon.end());
    return polygon;
}

std::vector<Triangle> Triangulate(const QVector<Point>& polygon, Work& work)
{
    std::vector<qsizetype> indices(static_cast<std::size_t>(polygon.size()));
    std::iota(indices.begin(), indices.end(), qsizetype{0});
    std::vector<Triangle> triangles;
    triangles.reserve(indices.size() - 2);
    while (indices.size() > 3) {
        bool found = false;
        for (std::size_t i = 0; i < indices.size(); ++i) {
            work.take();
            const auto ia = indices[(i + indices.size() - 1) % indices.size()];
            const auto ib = indices[i], ic = indices[(i + 1) % indices.size()];
            const Point a = polygon[ia], b = polygon[ib], c = polygon[ic];
            if (Cross(a, b, c) <= 0) continue;
            bool inside = false;
            for (const auto index : indices) {
                work.take();
                if (index == ia || index == ib || index == ic) continue;
                const auto p = polygon[index];
                if (Cross(a, b, p) >= 0 && Cross(b, c, p) >= 0 && Cross(c, a, p) >= 0) { inside = true; break; }
            }
            if (inside) continue;
            triangles.push_back({a, b, c});
            indices.erase(indices.begin() + static_cast<std::ptrdiff_t>(i));
            found = true; break;
        }
        Require(found, "Building footprint cannot be triangulated without degenerate geometry.");
    }
    triangles.push_back({polygon[indices[0]], polygon[indices[1]], polygon[indices[2]]});
    return triangles;
}

double IntersectionArea(const Triangle& triangle, double x, double y, double dx, double dy, Work& work)
{
    std::array<Point, 12> current{}, next{};
    int count = 3;
    for (int i = 0; i < 3; ++i) current[static_cast<std::size_t>(i)] = {(triangle[static_cast<std::size_t>(i)].x() - x) / dx,
                                                                                    (triangle[static_cast<std::size_t>(i)].y() - y) / dy};
    for (int plane = 0; plane < 4 && count != 0; ++plane) {
        int nextCount = 0;
        const auto coordinate = [plane](const Point& p) { return plane < 2 ? p.x() : p.y(); };
        const double boundary = (plane & 1) ? 1.0 : 0.0;
        const auto inside = [&](const Point& p) { return (plane & 1) ? coordinate(p) <= boundary : coordinate(p) >= boundary; };
        Point previous = current[static_cast<std::size_t>(count - 1)];
        bool previousInside = inside(previous);
        for (int i = 0; i < count; ++i) {
            work.take();
            const Point point = current[static_cast<std::size_t>(i)];
            const bool pointInside = inside(point);
            if (pointInside != previousInside) {
                const double t = (boundary - coordinate(previous)) / (coordinate(point) - coordinate(previous));
                Require(nextCount < 12 && std::isfinite(t), "Building cell clipping exceeded its numerical bounds.");
                Point intersection = previous + (point - previous) * t;
                if (plane < 2) intersection.setX(boundary); else intersection.setY(boundary);
                next[static_cast<std::size_t>(nextCount++)] = intersection;
            }
            if (pointInside) {
                Require(nextCount < 12, "Building cell clipping exceeded its numerical bounds.");
                next[static_cast<std::size_t>(nextCount++)] = point;
            }
            previous = point; previousInside = pointInside;
        }
        current = next; count = nextCount;
    }
    long double area = 0;
    for (int i = 1; i + 1 < count; ++i)
        area += Cross(current[0], current[static_cast<std::size_t>(i)], current[static_cast<std::size_t>(i + 1)]);
    return static_cast<double>(std::abs(area) / 2);
}

Point Centroid(const QVector<Point>& polygon)
{
    const Point origin = polygon.front();
    long double x = 0, y = 0, area = 0;
    for (qsizetype i = 0; i < polygon.size(); ++i) {
        const Point a = polygon[i] - origin, b = polygon[(i + 1) % polygon.size()] - origin;
        const long double cross = static_cast<long double>(a.x()) * b.y() - static_cast<long double>(a.y()) * b.x();
        area += cross; x += (static_cast<long double>(a.x()) + b.x()) * cross;
        y += (static_cast<long double>(a.y()) + b.y()) * cross;
    }
    const Point result(origin.x() + static_cast<double>(x / (3 * area)), origin.y() + static_cast<double>(y / (3 * area)));
    Require(std::isfinite(result.x()) && std::isfinite(result.y()), "Building reference centroid is not finite.");
    return result;
}
} // namespace

struct PreparedBuildingGeometry::Storage {
    struct Object { QByteArray id; std::vector<double> xy; };
    std::vector<Object> ownedObjects;
    std::vector<nsktsh_solver_object_v3> objects;
    std::vector<uint32_t> owners;
    std::vector<nsktsh_solver_structure_face_v3> faces;
    QByteArray geometryHash;
    QString rootHash, catalogHash;
    QJsonObject metadata;
    nsktsh_solver_structures_v3 view{};
};

QString SolverStructuresRootBindingSha256(const nsktsh_solver_grid_v1& root, const QString& crs,
    const QString& datum, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    try { Check(control); return RootDigest(root, crs, datum, control); }
    catch (const std::exception& e) { if (error) *error = QString::fromUtf8(e.what()); return {}; }
}

QString SolverStructuresGeometrySha256(const nsktsh_solver_grid_v1& root, const nsktsh_solver_structures_v3& structures,
    const QString& crs, const QString& datum, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    try { return GeometryDigest(root, structures, crs, datum, control); }
    catch (const std::exception& e) { if (error) *error = QString::fromUtf8(e.what()); return {}; }
}

PreparedBuildingGeometry::PreparedBuildingGeometry() : storage_(std::make_unique<Storage>()) {}
PreparedBuildingGeometry::~PreparedBuildingGeometry() = default;
const nsktsh_solver_structures_v3& PreparedBuildingGeometry::abi() const { return storage_->view; }
QJsonObject PreparedBuildingGeometry::metadata() const { return storage_->metadata; }
QString PreparedBuildingGeometry::geometrySha256() const { return QString::fromLatin1(storage_->geometryHash); }
QString PreparedBuildingGeometry::rootBindingSha256() const { return storage_->rootHash; }
QString PreparedBuildingGeometry::catalogSha256() const { return storage_->catalogHash; }
bool PreparedBuildingGeometry::metricCrsSupported(const QString& horizontalCrs) { return MetricCrs(horizontalCrs); }

std::shared_ptr<PreparedBuildingGeometry> PreparedBuildingGeometry::prepare(const ModelDraft& draft,
    const PreparedSolverInput& numericalInput, QString* error, const LoadControl& control, quint64 maximumBytes)
{
    if (error) error->clear();
    try {
        Check(control);
        Require(maximumBytes >= sizeof(Storage) + sizeof(PreparedBuildingGeometry),
                "Building geometry exceeds its byte budget.");
        const auto& input = numericalInput.abi();
        Require(input.abi_version == NSKTSH_SOLVER_ABI_V1 && input.struct_size == sizeof(input) &&
                input.grid_count == 1 && input.grids && input.mesh_count == 0,
                "sealed_rigid_cells_v1 supports one static regular root, without hierarchy or meshes.");
        Require(input.settings_json.data && input.settings_json.size > 0 && input.settings_json.size <= 4 * 1024 * 1024,
                "Building preparation requires bounded solver settings.");
        QJsonParseError parseError;
        const auto settings = QJsonDocument::fromJson(QByteArray(input.settings_json.data, static_cast<qsizetype>(input.settings_json.size)), &parseError);
        Require(parseError.error == QJsonParseError::NoError && settings.isObject() &&
                settings.object().value("solver").toObject().value("options").toObject().value("adaptation").toString() != QStringLiteral("dynamic"),
                "sealed_rigid_cells_v1 does not support dynamic mesh adaptation.");
        return prepareRoot(draft, input.grids[0], numericalInput.horizontalCrs(), numericalInput.verticalDatum(),
                           numericalInput.isGeoreferenced(), error, control, maximumBytes);
    } catch (const std::exception& e) { if (error) *error = QString::fromUtf8(e.what()); return {}; }
}

std::shared_ptr<PreparedBuildingGeometry> PreparedBuildingGeometry::prepareRoot(const ModelDraft& draft,
    const nsktsh_solver_grid_v1& root, const QString& crs, const QString& datum, bool georeferenced,
    QString* error, const LoadControl& control, quint64 maximumBytes)
{
    if (error) error->clear();
    try {
        Check(control);
        Budget budget{std::min(maximumBytes, DefaultMaximumBytes)};
        budget.take(sizeof(Storage) + sizeof(PreparedBuildingGeometry));
        Work work{control};
        Require(!draft.buildings.isEmpty() && draft.buildings.size() <= ModelDraft::MaximumBuildings,
                "Building preparation requires a nonempty bounded catalog.");
        quint64 vertices = 0;
        for (const auto& building : draft.buildings) {
            const quint64 count = static_cast<quint64>(building.footprint.size());
            Require(count >= 3 && count <= 4096 && count <= 65536 - vertices, "Building vertex budget is exceeded.");
            vertices += count;
            work.take(count * (count - 1) / 2); // Bound existing authoring intersection validation before entering it.
        }
        QString validation;
        if (!draft.validate(&validation)) throw std::runtime_error(validation.toStdString());
        Check(control);
        Require(georeferenced && metricCrsSupported(crs) && Text(datum) &&
                datum != QStringLiteral("simulation_input_unspecified"),
                "Buildings require an accurately registered metric CRS (LOCAL_METRES, LOCAL_CARTESIAN_METRES or supported EPSG) and vertical datum; geographic or unspecified coordinates are not accepted.");
        const quint64 cells = RootShape(root, crs, datum);
        Require(root.rows >= 3 && root.columns >= 3, "Buildings require an interior fluid halo.");
        const double xmax = root.xll_corner + static_cast<double>(root.columns) * root.spacing_x;
        const double ymax = root.yll_corner + static_cast<double>(root.rows) * root.spacing_y;
        Require(root.xll_corner + root.spacing_x > root.xll_corner && xmax - root.spacing_x < xmax &&
                root.yll_corner + root.spacing_y > root.yll_corner && ymax - root.spacing_y < ymax &&
                std::isfinite(root.spacing_x * root.spacing_y),
                "Building grid spacing cannot be resolved at the declared coordinate magnitude.");
        if (!draft.domainPreparation.isEmpty()) {
            const auto& domain = draft.domainPreparation;
            Require(domain.value("horizontal_crs").toString() == crs && domain.value("vertical_datum").toString() == datum,
                    "Building authoring domain CRS/datum differs from the numerical root.");
        }
        budget.take(cells, sizeof(uint32_t));
        budget.take(vertices, sizeof(double) * 4 + sizeof(Point) * 4);
        budget.take(static_cast<quint64>(draft.buildings.size()), sizeof(Storage::Object) + sizeof(nsktsh_solver_object_v3) + 4096);
        auto result = std::shared_ptr<PreparedBuildingGeometry>(new PreparedBuildingGeometry);
        auto& value = *result->storage_;
        value.rootHash = RootDigest(root, crs, datum, control);
        value.owners.resize(static_cast<std::size_t>(cells), 0);
        QVector<BuildingModel> sorted = draft.buildings;
        std::sort(sorted.begin(), sorted.end(), [](const BuildingModel& a, const BuildingModel& b) { return a.id < b.id; });
        value.ownedObjects.reserve(static_cast<std::size_t>(sorted.size()));
        value.objects.reserve(static_cast<std::size_t>(sorted.size()));
        QJsonArray catalog, objectsMetadata;
        quint64 occupied = 0;
        std::vector<quint64> ownedCells;
        for (qsizetype objectIndex = 0; objectIndex < sorted.size(); ++objectIndex) {
            Check(control);
            const auto& building = sorted[objectIndex];
            Require(building.representation == QStringLiteral("rigid_obstacle") && building.openingsFraction == 0,
                    "sealed_rigid_cells_v1 requires rigid_obstacle with zero openings; barriers and porous approximations need another provider method.");
            Require((building.horizontalCrs.isEmpty() || building.horizontalCrs == crs) &&
                    (building.verticalDatum.isEmpty() || building.verticalDatum == datum),
                    "Building CRS or datum differs from the numerical root; no implicit transformation is performed.");
            const QVector<Point> polygon = CanonicalPolygon(building.footprint, work);
            const auto triangles = Triangulate(polygon, work);
            double minx = polygon.front().x(), maxx = minx, miny = polygon.front().y(), maxy = miny;
            for (const auto p : polygon) {
                minx = std::min(minx, p.x()); maxx = std::max(maxx, p.x());
                miny = std::min(miny, p.y()); maxy = std::max(maxy, p.y());
            }
            Require(minx > root.xll_corner && maxx < xmax && miny > root.yll_corner && maxy < ymax,
                    "Building footprint is outside or touches the prepared/cropped domain boundary.");
            const auto c0 = static_cast<quint64>(std::floor((minx - root.xll_corner) / root.spacing_x));
            const auto c1 = std::min(root.columns, static_cast<quint64>(std::ceil((maxx - root.xll_corner) / root.spacing_x)));
            const auto s0 = static_cast<quint64>(std::floor((miny - root.yll_corner) / root.spacing_y));
            const auto s1 = std::min(root.rows, static_cast<quint64>(std::ceil((maxy - root.yll_corner) / root.spacing_y)));
            const quint64 before = occupied;
            double groundMin = std::numeric_limits<double>::max(), groundMax = std::numeric_limits<double>::lowest();
            for (quint64 southRow = s0; southRow < s1; ++southRow) for (quint64 column = c0; column < c1; ++column) {
                work.take();
                double area = 0;
                const double x = root.xll_corner + static_cast<double>(column) * root.spacing_x;
                const double y = root.yll_corner + static_cast<double>(southRow) * root.spacing_y;
                for (const auto& triangle : triangles) area += IntersectionArea(triangle, x, y, root.spacing_x, root.spacing_y, work);
                if (!(area > 0)) continue;
                const quint64 row = root.rows - 1 - southRow, index = row * root.columns + column;
                Require(row > 0 && row + 1 < root.rows && column > 0 && column + 1 < root.columns,
                        "Building rasterization reaches a boundary cell; retain a complete fluid-cell halo.");
                Require(value.owners[static_cast<std::size_t>(index)] == 0, "Building footprints overlap or map to a shared cell; refine the grid or separate objects.");
                Require(root.valid[index] == 1 && std::isfinite(root.depth[index]), "Building footprint intersects NODATA terrain.");
                Require(occupied < MaximumOccupiedCells, "Building occupied-cell budget is exceeded.");
                budget.take(1, sizeof(quint64));
                ownedCells.push_back(index);
                value.owners[static_cast<std::size_t>(index)] = static_cast<uint32_t>(objectIndex + 1);
                ++occupied;
                const double ground = -root.depth[index];
                groundMin = std::min(groundMin, ground); groundMax = std::max(groundMax, ground);
                Require(building.baseElevation <= ground && building.baseElevation + building.height > ground,
                        "Building base is above terrain or its roof is at/below terrain; sealed walls must contact valid terrain.");
            }
            Require(occupied > before, "Building footprint does not resolve to any positive-area root cell.");
            Storage::Object owned;
            owned.id = building.id.toUtf8();
            owned.xy.reserve(static_cast<std::size_t>(polygon.size()) * 2);
            for (const auto p : polygon) { owned.xy.push_back(p.x()); owned.xy.push_back(p.y()); }
            value.ownedObjects.push_back(std::move(owned));
            const auto& stable = value.ownedObjects.back();
            const Point reference = Centroid(polygon);
            nsktsh_solver_object_v3 object{};
            object.struct_size = static_cast<uint32_t>(sizeof(object));
            object.id = {stable.id.constData(), static_cast<uint64_t>(stable.id.size())};
            object.footprint_xy = stable.xy.data(); object.vertex_count = static_cast<uint64_t>(polygon.size());
            object.base_elevation = building.baseElevation; object.top_elevation = building.baseElevation + building.height;
            object.reference_x = reference.x(); object.reference_y = reference.y(); object.reference_z = building.baseElevation;
            value.objects.push_back(object);
            catalog.append(building.toJson());
            objectsMetadata.append(QJsonObject{{"id", building.id}, {"name", building.name},
                {"base_elevation", object.base_elevation}, {"top_elevation", object.top_elevation},
                {"floor_elevation", building.floorElevation ? QJsonValue(*building.floorElevation) : QJsonValue(QJsonValue::Null)},
                {"ground_minimum", groundMin}, {"ground_maximum", groundMax}, {"reference_x", reference.x()},
                {"reference_y", reference.y()}, {"reference_z", object.reference_z},
                {"original_area", static_cast<double>(TwiceArea(polygon) / 2)},
                {"mapped_area", static_cast<double>(occupied - before) * root.spacing_x * root.spacing_y}});
            control.report({QStringLiteral("building_geometry_objects"), building.id, budget.used, budget.maximum,
                static_cast<quint64>(objectIndex + 1), static_cast<quint64>(sorted.size())});
        }
        std::sort(ownedCells.begin(), ownedCells.end());
        for (quint64 index : ownedCells) {
            work.take();
            const quint64 row = index / root.columns, column = index % root.columns;
            const uint32_t owner = value.owners[static_cast<std::size_t>(index)];
            const auto& object = value.objects[owner - 1];
            for (int dr = -1; dr <= 1; ++dr) for (int dc = -1; dc <= 1; ++dc) {
                const quint64 neighbor = static_cast<quint64>(static_cast<qint64>(row) + dr) * root.columns +
                                         static_cast<quint64>(static_cast<qint64>(column) + dc);
                Require(root.valid[neighbor] == 1 && std::isfinite(root.depth[neighbor]), "Building fluid halo intersects NODATA terrain.");
                const uint32_t other = value.owners[static_cast<std::size_t>(neighbor)];
                Require(other == 0 || other == owner, "Different buildings touch in the rasterized geometry; retain a fluid-cell gap.");
            }
            // Deterministic row-major solids, then west/east/south/north faces.
            const std::array<quint64, 4> neighbors{index - 1, index + 1, index + root.columns, index - root.columns};
            const std::array<double, 4> nx{-1, 1, 0, 0}, ny{0, 0, -1, 1};
            const double centerX = root.xll_corner + (static_cast<double>(column) + .5) * root.spacing_x;
            const double centerY = root.yll_corner + (static_cast<double>(root.rows - row) - .5) * root.spacing_y;
            for (std::size_t side = 0; side < 4; ++side) {
                const quint64 neighbor = neighbors[side];
                if (value.owners[static_cast<std::size_t>(neighbor)] == owner) continue;
                Require(value.faces.size() < MaximumFaces, "Building exterior-face budget is exceeded.");
                budget.take(1, sizeof(nsktsh_solver_structure_face_v3));
                nsktsh_solver_structure_face_v3 face{};
                face.struct_size = static_cast<uint32_t>(sizeof(face)); face.object_index = owner - 1;
                face.solid_cell = index; face.fluid_cell = neighbor;
                face.normal_x = nx[side]; face.normal_y = ny[side];
                face.center_x = centerX + nx[side] * root.spacing_x / 2;
                face.center_y = centerY + ny[side] * root.spacing_y / 2;
                face.length = side < 2 ? root.spacing_y : root.spacing_x;
                face.bottom_elevation = std::max({object.base_elevation, -root.depth[index], -root.depth[neighbor]});
                Require(face.bottom_elevation < object.top_elevation, "Building exterior face is buried above its roof by adjacent terrain.");
                value.faces.push_back(face);
            }
        }
        const QByteArray catalogBytes = QJsonDocument(catalog).toJson(QJsonDocument::Compact);
        budget.take(static_cast<quint64>(catalogBytes.size()), 2);
        value.catalogHash = QString::fromLatin1(QCryptographicHash::hash(catalogBytes, QCryptographicHash::Sha256).toHex());
        value.view.struct_size = static_cast<uint32_t>(sizeof(value.view));
        value.view.method = NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1;
        value.view.objects = value.objects.data(); value.view.object_count = static_cast<uint64_t>(value.objects.size());
        value.view.cell_owners = value.owners.data(); value.view.cell_owner_count = cells;
        value.view.faces = value.faces.data(); value.view.face_count = static_cast<uint64_t>(value.faces.size());
        value.view.sample_interval_steps = 1;
        value.geometryHash = GeometryDigest(root, value.view, crs, datum, control).toLatin1();
        value.view.geometry_sha256 = {value.geometryHash.constData(), static_cast<uint64_t>(value.geometryHash.size())};
        value.metadata = {{"format", "nsktsh-prepared-buildings"}, {"schema_version", 1}, {"method", "sealed_rigid_cells_v1"},
            {"horizontal_crs", crs}, {"vertical_datum", datum}, {"horizontal_units", "m"}, {"vertical_units", "m"},
            {"orientation", "north_first"}, {"rasterization", "positive_area_intersection_whole_cell_v1"},
            {"floor_semantics", "interior_metadata_no_underfloor_flow"}, {"overtopping", "unsupported_reject"},
            {"catalog_sha256", value.catalogHash}, {"root_binding_sha256", value.rootHash},
            {"geometry_sha256", QString::fromLatin1(value.geometryHash)}, {"occupied_cells", static_cast<qint64>(occupied)},
            {"object_count", static_cast<qint64>(value.objects.size())}, {"face_count", static_cast<qint64>(value.faces.size())},
            {"objects", objectsMetadata}};
        budget.take(static_cast<quint64>(QJsonDocument(value.metadata).toJson(QJsonDocument::Compact).size()));
        Check(control);
        return result;
    } catch (const std::exception& e) { if (error) *error = QString::fromUtf8(e.what()); return {}; }
}

QVector<QPointF> PreparedBuildingGeometry::canonicalObjectFootprint(
    const QVector<QPointF>& polygon, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    try {
        Check(control);
        Require(polygon.size() >= 3 && polygon.size() <= 4096,
                "Canonical footprint vertex count is invalid.");
        for (const auto& point : polygon)
            Require(std::isfinite(point.x()) && std::isfinite(point.y()),
                    "Canonical footprint contains nonfinite coordinates.");
        Work work{control};
        auto result = CanonicalPolygon(polygon, work);
        Check(control); return result;
    } catch (const std::exception& exception) {
        if (error) *error = QString::fromUtf8(exception.what());
        return {};
    }
}
