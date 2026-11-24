#include "NativeResultAnalysis.h"
#include "SolverGridProvenance.h"
#include "solver/PreparedBuildingGeometry.h"
#include <QJsonArray>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace {
bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }
bool Finite(const QPointF& point) { return std::isfinite(point.x()) && std::isfinite(point.y()); }
QString PolicyName(NativeBoundaryPolicy policy)
{
    switch (policy) {
    case NativeBoundaryPolicy::RejectAmbiguous: return QStringLiteral("reject_ambiguous");
    case NativeBoundaryPolicy::LowestElementIndex: return QStringLiteral("lowest_element_index");
    case NativeBoundaryPolicy::SelectedElement: return QStringLiteral("selected_element_in_recorded_epoch");
    }
    return {};
}
QString StatusName(NativeSampleStatus status)
{
    switch (status) {
    case NativeSampleStatus::Valid: return QStringLiteral("valid");
    case NativeSampleStatus::OutsideMesh: return QStringLiteral("outside_mesh");
    case NativeSampleStatus::Masked: return QStringLiteral("absent_terrain_support");
    case NativeSampleStatus::AmbiguousBoundary: return QStringLiteral("ambiguous_element_boundary");
    case NativeSampleStatus::SelectedElementMiss: return QStringLiteral("point_outside_selected_element");
    }
    return {};
}
QString QuantityName(quint32 quantity)
{
    switch (quantity) {
    case 1: return QStringLiteral("water_surface_elevation");
    case 2: return QStringLiteral("water_depth");
    case 3: return QStringLiteral("discharge_x");
    case 4: return QStringLiteral("discharge_y");
    case 5: return QStringLiteral("bed_elevation");
    case 6: return QStringLiteral("velocity_x");
    case 7: return QStringLiteral("velocity_y");
    default: return {};
    }
}
QString QuantityUnits(quint32 quantity)
{ return quantity == 3 || quantity == 4 ? QStringLiteral("m2/s") : quantity >= 6 ? QStringLiteral("m/s") : QStringLiteral("m"); }
quint64 Dofs(quint32 basis) { return basis == 1 ? 1 : basis == 2 ? 3 : basis == 3 ? 6 : 0; }
struct Cancelled {};
void Check(const LoadControl& control) { if (control.isCancelled()) throw Cancelled{}; }
bool QueryValid(const NativePointQuery& query, quint64 epoch, quint64 elements, QString* error)
{
    if (!Finite(query.point) || PolicyName(query.boundaryPolicy).isEmpty())
        return Fail(error, QStringLiteral("Native point or element-boundary policy is invalid."));
    if (query.boundaryPolicy == NativeBoundaryPolicy::SelectedElement) {
        if (!query.elementIndex || !query.elementEpochId || *query.elementEpochId != epoch || *query.elementIndex >= elements)
            return Fail(error, QStringLiteral("A native element selection must identify an existing element in this exact mesh epoch."));
    } else if (query.elementIndex || query.elementEpochId)
        return Fail(error, QStringLiteral("Element identity requires the selected-element boundary policy."));
    return true;
}
QJsonObject QueryContext(const NativePointQuery& query)
{
    QJsonObject object{{"x", query.point.x()}, {"y", query.point.y()}, {"boundary_policy", PolicyName(query.boundaryPolicy)}};
    if (query.elementIndex) object.insert("selected_element_index", QString::number(*query.elementIndex));
    if (query.elementEpochId) object.insert("selected_element_epoch_id", QString::number(*query.elementEpochId));
    return object;
}
}

QJsonObject NativeAnalysisSample::toJson() const
{
    QJsonObject object{{"x", point.x()}, {"y", point.y()}, {"distance", distance},
        {"value", isValid() ? QJsonValue(value) : QJsonValue(QJsonValue::Null)}, {"status", StatusName(status)},
        {"boundary_policy", PolicyName(boundaryPolicy)}, {"boundary_matches", QString::number(boundaryMatches)},
        {"epoch_id", QString::number(epochId)}, {"step", QString::number(step)}, {"time_seconds", timeSeconds},
        {"basis", static_cast<int>(basis)}, {"quantity", static_cast<int>(quantity)}};
    if (elementIndex != std::numeric_limits<quint64>::max()) object.insert("element_index", QString::number(elementIndex));
    return object;
}

struct NativeAnalysisFrame::State
{
    struct Node { double minX, minY, maxX, maxY; quint64 begin, end; quint32 left = 0, right = 0; };
    NativeGeometryData geometry;
    std::vector<double> values;
    std::vector<quint64> order;
    std::vector<Node> nodes;
    NativeResultField field;
    QJsonObject provenance;
    std::shared_ptr<const SolverGridProvenance> root;
    quint64 retainedBytes = 0;

    QPointF vertex(quint64 element, quint64 corner) const
    {
        const auto index = static_cast<std::size_t>(geometry.triangles[static_cast<std::size_t>(element * 3 + corner)] * 2);
        return {geometry.xy[index], geometry.xy[index + 1]};
    }
    long double centroid(quint64 element, bool xAxis) const
    {
        const auto a = vertex(element, 0), b = vertex(element, 1), c = vertex(element, 2);
        return xAxis ? (static_cast<long double>(a.x()) + b.x() + c.x()) / 3
                     : (static_cast<long double>(a.y()) + b.y() + c.y()) / 3;
    }
    quint32 build(quint64 begin, quint64 end, const LoadControl& control)
    {
        Check(control);
        Node node{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
            -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), begin, end};
        for (quint64 i = begin; i < end; ++i) {
            if ((i & 1023U) == 0) Check(control);
            for (quint64 corner = 0; corner < 3; ++corner) {
                const auto point = vertex(order[static_cast<std::size_t>(i)], corner);
                node.minX = std::min(node.minX, point.x()); node.maxX = std::max(node.maxX, point.x());
                node.minY = std::min(node.minY, point.y()); node.maxY = std::max(node.maxY, point.y());
            }
        }
        const auto index = static_cast<quint32>(nodes.size()); nodes.push_back(node);
        if (end - begin > 8) {
            const bool xAxis = static_cast<long double>(node.maxX) - node.minX >= static_cast<long double>(node.maxY) - node.minY;
            const quint64 middle = begin + (end - begin) / 2;
            quint64 comparisons = 0;
            std::nth_element(order.begin() + static_cast<std::ptrdiff_t>(begin), order.begin() + static_cast<std::ptrdiff_t>(middle),
                order.begin() + static_cast<std::ptrdiff_t>(end), [&](quint64 a, quint64 b) {
                    if ((++comparisons & 1023U) == 0) Check(control);
                    const long double ca = centroid(a, xAxis), cb = centroid(b, xAxis);
                    return ca == cb ? a < b : ca < cb;
                });
            const auto left = build(begin, middle, control), right = build(middle, end, control);
            nodes[index].left = left; nodes[index].right = right;
        }
        return index;
    }
    bool contains(const Node& node, const QPointF& point) const
    {
        const double tolerance = 128 * std::numeric_limits<double>::epsilon() *
            std::max({1.0, std::abs(node.minX), std::abs(node.maxX), std::abs(node.minY), std::abs(node.maxY)});
        return point.x() >= node.minX - tolerance && point.x() <= node.maxX + tolerance &&
            point.y() >= node.minY - tolerance && point.y() <= node.maxY + tolerance;
    }
    bool weights(quint64 element, const QPointF& point, std::array<double, 3>& output) const
    {
        const auto a = vertex(element, 0), b = vertex(element, 1), c = vertex(element, 2);
        const long double ax = a.x(), ay = a.y(), bx = b.x(), by = b.y(), cx = c.x(), cy = c.y(), px = point.x(), py = point.y();
        const long double determinant = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        const long double u = ((bx - px) * (cy - py) - (by - py) * (cx - px)) / determinant;
        const long double v = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) / determinant;
        const long double w = 1 - u - v;
        constexpr long double tolerance = 128 * std::numeric_limits<double>::epsilon();
        if (!std::isfinite(determinant) || determinant <= 0 || !std::isfinite(u) || !std::isfinite(v) || !std::isfinite(w) ||
            u < -tolerance || v < -tolerance || w < -tolerance || u > 1 + tolerance || v > 1 + tolerance || w > 1 + tolerance) return false;
        output = {static_cast<double>(u), static_cast<double>(v), static_cast<double>(w)}; return true;
    }
    bool supported(const QPointF& point) const
    {
        if (!root) return true;
        const auto positions = [](long double value, quint64 size, std::array<quint64, 2>& indices) {
            const long double tolerance = 128 * std::numeric_limits<double>::epsilon() * std::max(1.0L, std::abs(value));
            if (value < -tolerance || value > static_cast<long double>(size) + tolerance) return false;
            value = std::clamp(value, 0.0L, static_cast<long double>(size));
            indices[0] = indices[1] = std::min(size - 1, static_cast<quint64>(std::floor(value)));
            const long double integer = std::round(value);
            if (integer > 0 && integer < static_cast<long double>(size) && std::abs(value - integer) <= tolerance) {
                indices[0] = static_cast<quint64>(integer) - 1; indices[1] = static_cast<quint64>(integer);
            }
            return true;
        };
        std::array<quint64, 2> columns{}, southRows{};
        const long double x = (static_cast<long double>(point.x()) - root->xllCorner()) / root->spacingX();
        const long double y = (static_cast<long double>(point.y()) - root->yllCorner()) / root->spacingY();
        if (!positions(x, root->columns(), columns) || !positions(y, root->rows(), southRows)) return false;
        const auto mask = root->validMask();
        for (const auto row : southRows) for (const auto column : columns)
            if (!(*mask)[static_cast<std::size_t>((root->rows() - row - 1) * root->columns() + column)]) return false;
        return true;
    }
};

NativeAnalysisFrame::NativeAnalysisFrame(std::shared_ptr<const State> state) : state_(std::move(state)) {}
QJsonObject NativeAnalysisFrame::context() const { return state_->provenance; }
quint64 NativeAnalysisFrame::workingBytes() const { return state_->retainedBytes; }

bool NativeAnalysisFrame::evaluate(const NativePointQuery& query, NativeAnalysisSample& output,
                                  QString* error, const LoadControl& control) const
try {
    if (error) error->clear(); Check(control);
    const auto& state = *state_;
    if (!QueryValid(query, state.field.epochId, state.field.elementCount, error)) return false;
    NativeAnalysisSample sample; sample.point = query.point; sample.epochId = state.field.epochId; sample.boundaryPolicy = query.boundaryPolicy;
    sample.step = state.field.step; sample.timeSeconds = state.field.timeSeconds;
    sample.basis = state.field.basis; sample.quantity = state.field.quantity;
    if (!state.contains(state.nodes.front(), query.point)) { output = sample; return true; }
    if (!state.supported(query.point)) { sample.status = NativeSampleStatus::Masked; output = sample; return true; }
    quint64 selected = std::numeric_limits<quint64>::max(), matches = 0;
    std::array<double, 3> selectedWeights{};
    if (query.boundaryPolicy == NativeBoundaryPolicy::SelectedElement) {
        if (state.weights(*query.elementIndex, query.point, selectedWeights)) { selected = *query.elementIndex; matches = 1; }
        else sample.status = NativeSampleStatus::SelectedElementMiss;
    } else {
        std::array<quint32, 64> pending{}; std::size_t count = 1; pending[0] = 0;
        quint64 visited = 0;
        while (count) {
            if ((++visited & 255U) == 0) Check(control);
            const auto& node = state.nodes[pending[--count]];
            if (!state.contains(node, query.point)) continue;
            if (node.left) { pending[count++] = node.left; pending[count++] = node.right; continue; }
            for (quint64 i = node.begin; i < node.end; ++i) {
                const auto element = state.order[static_cast<std::size_t>(i)]; std::array<double, 3> weights{};
                if (!state.weights(element, query.point, weights)) continue;
                ++matches;
                if (element < selected) { selected = element; selectedWeights = weights; }
            }
        }
    }
    Check(control); sample.boundaryMatches = matches;
    if (matches > 1 && query.boundaryPolicy == NativeBoundaryPolicy::RejectAmbiguous) {
        sample.status = NativeSampleStatus::AmbiguousBoundary; output = sample; return true;
    }
    if (!matches) { output = sample; return true; }
    const auto offset = static_cast<std::size_t>(selected * state.field.dofsPerElement);
    const auto* values = state.values.data() + offset;
    const auto a = selectedWeights[0], b = selectedWeights[1], c = selectedWeights[2];
    sample.value = state.field.basis == 1 ? values[0] : state.field.basis == 2 ? a * values[0] + b * values[1] + c * values[2]
        : a * (2 * a - 1) * values[0] + b * (2 * b - 1) * values[1] + c * (2 * c - 1) * values[2] +
            4 * a * b * values[3] + 4 * b * c * values[4] + 4 * c * a * values[5];
    if (!std::isfinite(sample.value)) return Fail(error, QStringLiteral("Native polynomial evaluation overflowed."));
    sample.elementIndex = selected; sample.status = NativeSampleStatus::Valid; output = sample; return true;
} catch (const Cancelled&) { return Fail(error, QStringLiteral("Native point analysis cancelled.")); }
catch (...) { return Fail(error, QStringLiteral("Native point analysis failed.")); }

bool NativeAnalysisFrame::element(quint64 elementIndex, NativeAnalysisElement& output, QString* error) const
try {
    if (error) error->clear(); const auto& state = *state_;
    if (elementIndex >= state.field.elementCount) return Fail(error, QStringLiteral("Unknown native element index."));
    NativeAnalysisElement element; element.elementIndex = elementIndex; element.epochId = state.field.epochId; element.basis = state.field.basis;
    for (quint64 corner = 0; corner < 3; ++corner) {
        element.vertices[static_cast<std::size_t>(corner)] = state.vertex(elementIndex, corner);
        element.nodeDepth[static_cast<std::size_t>(corner)] = state.geometry.nodeDepth[static_cast<std::size_t>(state.geometry.triangles[static_cast<std::size_t>(elementIndex * 3 + corner)])];
    }
    const auto a = element.vertices[0], b = element.vertices[1], c = element.vertices[2];
    element.area = static_cast<double>(((static_cast<long double>(b.x()) - a.x()) * (static_cast<long double>(c.y()) - a.y()) -
        (static_cast<long double>(b.y()) - a.y()) * (static_cast<long double>(c.x()) - a.x())) / 2);
    if (!std::isfinite(element.area) || element.area <= 0) return Fail(error, QStringLiteral("Native element area cannot be represented."));
    const auto offset = static_cast<std::size_t>(elementIndex * state.field.dofsPerElement);
    for (quint64 i = 0; i < state.field.dofsPerElement; ++i) element.nodalValues.append(state.values[offset + static_cast<std::size_t>(i)]);
    element.context = state.provenance; element.context.insert("element_index", QString::number(elementIndex));
    element.context.insert("operation", "raw_recorded_native_element_dofs");
    element.context.insert("element_support_policy", "raw_dofs_not_wet_dry_filtered");
    output = std::move(element); return true;
} catch (...) { return Fail(error, QStringLiteral("Native element analysis could not be allocated.")); }

struct NativeResultAnalysis::State
{
    std::shared_ptr<const NativeResultIndex> index;
    std::shared_ptr<const SolverGridProvenance> root;
    QJsonObject provenance;
};

bool NativeResultAnalysis::load(const TerminalRunManifest& manifest, std::shared_ptr<const NativeResultAnalysis>& output,
                              QString* error, const LoadControl& control)
try {
    if (error) error->clear(); Check(control);
    if (!manifest.isValid() || !manifest.succeeded() || !manifest.artifactsVerified())
        return Fail(error, QStringLiteral("Native analysis requires a successful, artifact-verified terminal manifest."));
    auto state = std::make_shared<State>();
    if (!NativeResultIndex::load(manifest, state->index, error, control)) return false;
    if (!state->index) return Fail(error, QStringLiteral("This result package has no native fields; raster projection is a separate analysis path."));
    auto root = std::make_shared<SolverGridProvenance>();
    if (!SolverGridProvenance::load(manifest, *root, error, control)) return false;
    const auto& index = *state->index;
    if (root->isValid()) {
        if (root->rows() != index.rows() || root->columns() != index.columns() || root->xllCorner() != index.xllCorner() ||
            root->yllCorner() != index.yllCorner() || root->spacingX() != index.spacingX() || root->spacingY() != index.spacingY() ||
            root->horizontalCrs() != index.horizontalCrs() || root->verticalDatum() != index.verticalDatum() || !root->validMask())
            return Fail(error, QStringLiteral("Native analysis and saved terrain support use different root registration."));
        state->root = std::move(root);
    }
    state->provenance = {{"schema_version", 1}, {"analysis_method", "native_triangle_nodal_dofs"}, {"uses_raster_projection", false},
        {"run_id", manifest.runId()}, {"source_manifest_sha256", manifest.manifestSha256()},
        {"horizontal_crs", index.horizontalCrs()}, {"vertical_datum", index.verticalDatum()},
        {"coordinate_units", PreparedBuildingGeometry::metricCrsSupported(index.horizontalCrs()) ? "m" : "declared_coordinate_unit"},
        {"time_policy", "exact_saved_physical_time_no_interpolation"},
        {"support_policy", state->root ? "all_root_cells_touching_point_must_be_valid" : "terrain_support_unavailable"},
        {"native_wet_dry_mask", "not_recorded_by_this_native_format"},
        {"outside_policy", "invalid_sample_no_extrapolation"}, {"invalid_value", "null_not_zero"},
        {"basis_order", "P0:constant; P1:a,b,c; P2:a,b,c,ab,bc,ca"}};
    if (state->root) {
        state->provenance.insert("root_grid_identity", state->root->gridIdentity());
        state->provenance.insert("terrain_valid_mask_sha256", state->root->descriptor().value("valid_sha256"));
    }
    Check(control); auto analysis = std::shared_ptr<NativeResultAnalysis>(new NativeResultAnalysis);
    analysis->state_ = std::move(state); output = std::move(analysis); return true;
} catch (const Cancelled&) { return Fail(error, QStringLiteral("Native analysis admission cancelled.")); }
catch (...) { return Fail(error, QStringLiteral("Native analysis admission failed.")); }

bool NativeResultAnalysis::loadRunPackage(const QString& directory, const QString& expectedRunId,
    std::shared_ptr<const NativeResultAnalysis>& output, QString* error, const LoadControl& control, const QString& expectedManifestSha256)
{
    const auto manifest = TerminalRunManifest::load(directory, expectedRunId, ManifestVerification::VerifyArtifacts, control);
    if (!manifest.isValid()) return Fail(error, manifest.error());
    if (!expectedManifestSha256.isEmpty() && manifest.manifestSha256() != expectedManifestSha256)
        return Fail(error, QStringLiteral("Native analysis manifest identity changed."));
    return load(manifest, output, error, control);
}
const QList<NativeResultField>& NativeResultAnalysis::fields() const { return state_->index->fields(); }
QJsonObject NativeResultAnalysis::context() const { return state_->provenance; }

bool NativeResultAnalysis::frame(qsizetype fieldIndex, std::shared_ptr<const NativeAnalysisFrame>& output,
                               QString* error, const LoadControl& control, quint64 maximumWorkingBytes) const
try {
    if (error) error->clear(); Check(control);
    if (fieldIndex < 0 || fieldIndex >= fields().size()) return Fail(error, QStringLiteral("Unknown native analysis field index."));
    const auto& field = fields()[fieldIndex]; const auto& epochs = state_->index->epochs();
    const auto epoch = std::find_if(epochs.cbegin(), epochs.cend(), [&](const auto& e) { return e.epochId == field.epochId; });
    if (epoch == epochs.cend() || field.dofsPerElement != Dofs(field.basis)) return Fail(error, QStringLiteral("Native field epoch or basis is unavailable."));
    // Upper bound for retained geometry, nodal values, element permutation and
    // balanced search nodes. Decoder/parser staging has its separate admission
    // limits in NativeResultIndex; this is not a whole-process RSS claim.
    const quint64 nodeSlots = field.elementCount / 2 + 1;
    const quint64 estimated = 16384 + epoch->nodeCount * 64 + field.elementCount * 72 +
        nodeSlots * sizeof(NativeAnalysisFrame::State::Node) + field.valueCount * 8;
    if (!maximumWorkingBytes || maximumWorkingBytes > MaximumWorkingBytes || estimated > maximumWorkingBytes)
        return Fail(error, QStringLiteral("Native analysis frame exceeds its retained-data/search byte budget."));
    auto state = std::make_shared<NativeAnalysisFrame::State>(); state->field = field; state->root = state_->root;
    if (!state_->index->readGeometry(field.epochId, state->geometry, error, control) ||
        !state_->index->readField(fieldIndex, state->values, error, control)) return false;
    state->order.resize(static_cast<std::size_t>(field.elementCount)); std::iota(state->order.begin(), state->order.end(), quint64{0});
    state->nodes.reserve(static_cast<std::size_t>(nodeSlots)); state->build(0, field.elementCount, control);
    state->retainedBytes = static_cast<quint64>(state->geometry.xy.capacity() + state->geometry.nodeDepth.capacity() + state->values.capacity()) * 8 +
        static_cast<quint64>(state->geometry.triangles.capacity() + state->geometry.boundaryEdges.capacity() + state->order.capacity()) * 8 +
        static_cast<quint64>(state->geometry.boundaryTags.capacity()) * 4 + static_cast<quint64>(state->nodes.capacity()) * sizeof(NativeAnalysisFrame::State::Node) + 16384;
    if (state->retainedBytes > maximumWorkingBytes) return Fail(error, QStringLiteral("Native analysis retained allocations exceed the byte budget."));
    state->provenance = state_->provenance;
    state->provenance.insert("field_index", QString::number(fieldIndex)); state->provenance.insert("field_artifact_id", field.artifactId);
    state->provenance.insert("field_sha256", field.sha256); state->provenance.insert("epoch_id", QString::number(field.epochId));
    state->provenance.insert("mesh_artifact_id", epoch->meshArtifactId); state->provenance.insert("mesh_sha256", epoch->meshSha256);
    state->provenance.insert("node_depth_sha256", epoch->depthSha256); state->provenance.insert("step", QString::number(field.step));
    state->provenance.insert("time_seconds", field.timeSeconds); state->provenance.insert("basis", static_cast<int>(field.basis));
    state->provenance.insert("quantity", QuantityName(field.quantity)); state->provenance.insert("value_units", QuantityUnits(field.quantity));
    Check(control); output = std::shared_ptr<const NativeAnalysisFrame>(new NativeAnalysisFrame(std::move(state))); return true;
} catch (const Cancelled&) { return Fail(error, QStringLiteral("Native analysis frame preparation cancelled.")); }
catch (...) { return Fail(error, QStringLiteral("Native analysis frame could not be allocated or prepared.")); }

bool NativeResultAnalysis::samplePolyline(qsizetype fieldIndex, const QVector<QPointF>& vertices, int sampleCount,
    NativeBoundaryPolicy policy, NativeAnalysisSamples& output, QString* error, const LoadControl& control) const
try {
    if (error) error->clear(); Check(control);
    if (vertices.size() < 2 || vertices.size() > MaximumProfileVertices || sampleCount < 2 || sampleCount > MaximumSamples ||
        PolicyName(policy).isEmpty() || policy == NativeBoundaryPolicy::SelectedElement)
        return Fail(error, QStringLiteral("Native profile requires 2..4096 vertices, 2..1000000 samples and an explicit boundary policy."));
    QVector<double> cumulative; cumulative.reserve(vertices.size()); cumulative.append(0);
    for (qsizetype i = 0; i < vertices.size(); ++i) {
        if (!Finite(vertices[i])) return Fail(error, QStringLiteral("Native profile has a nonfinite vertex."));
        if (i) cumulative.append(cumulative.back() + std::hypot(vertices[i].x() - vertices[i - 1].x(), vertices[i].y() - vertices[i - 1].y()));
    }
    if (!std::isfinite(cumulative.back()) || cumulative.back() <= 0) return Fail(error, QStringLiteral("Native profile arc length is empty or overflows."));
    std::shared_ptr<const NativeAnalysisFrame> selected; if (!frame(fieldIndex, selected, error, control)) return false;
    NativeAnalysisSamples result; result.samples.reserve(sampleCount); result.context = selected->context();
    result.context.insert("operation", "native_uniform_arc_length_profile"); result.context.insert("boundary_policy", PolicyName(policy));
    result.context.insert("distance_units", result.context.value("coordinate_units")); result.context.insert("sample_count", sampleCount);
    QJsonArray polyline; for (const auto& vertex : vertices) polyline.append(QJsonArray{vertex.x(), vertex.y()}); result.context.insert("polyline", polyline);
    qsizetype segment = 1;
    for (int i = 0; i < sampleCount; ++i) {
        Check(control); const double distance = cumulative.back() * (static_cast<double>(i) / (sampleCount - 1));
        while (segment + 1 < cumulative.size() && cumulative[segment] <= distance) ++segment;
        const double length = cumulative[segment] - cumulative[segment - 1];
        const double fraction = length > 0 ? (distance - cumulative[segment - 1]) / length : 0;
        const QPointF point = i == sampleCount - 1 ? vertices.back() : vertices[segment - 1] + fraction * (vertices[segment] - vertices[segment - 1]);
        NativeAnalysisSample sample; if (!selected->evaluate({point, policy, {}, {}}, sample, error, control)) return false;
        sample.distance = distance; result.samples.append(sample);
    }
    Check(control); output = std::move(result); return true;
} catch (const Cancelled&) { return Fail(error, QStringLiteral("Native profile analysis cancelled.")); }
catch (...) { return Fail(error, QStringLiteral("Native profile could not be allocated or evaluated.")); }

bool NativeResultAnalysis::pointTimeSeries(quint32 quantity, const NativePointQuery& query,
    NativeAnalysisSamples& output, QString* error, const LoadControl& control) const
try {
    if (error) error->clear(); Check(control);
    QList<qsizetype> selected;
    for (qsizetype i = 0; i < fields().size(); ++i) if (fields()[i].quantity == quantity) {
        if (!QueryValid(query, fields()[i].epochId, fields()[i].elementCount, error)) return false;
        selected.append(i);
    }
    if (selected.isEmpty() || selected.size() > MaximumSamples) return Fail(error, QStringLiteral("Native time-series quantity is absent or has too many saved frames."));
    NativeAnalysisSamples result; result.samples.reserve(selected.size()); result.context = state_->provenance;
    result.context.insert("operation", "native_point_time_series"); result.context.insert("query", QueryContext(query));
    result.context.insert("quantity", QuantityName(quantity)); result.context.insert("value_units", QuantityUnits(quantity));
    QJsonArray bindings;
    for (const auto index : selected) {
        Check(control); std::shared_ptr<const NativeAnalysisFrame> selectedFrame;
        if (!frame(index, selectedFrame, error, control)) return false;
        NativeAnalysisSample sample; if (!selectedFrame->evaluate(query, sample, error, control)) return false;
        result.samples.append(sample); bindings.append(selectedFrame->context());
        control.report({QStringLiteral("native_time_series"), fields()[index].artifactId, 0, 0,
            static_cast<quint64>(result.samples.size()), static_cast<quint64>(selected.size())});
    }
    result.context.insert("frame_bindings", bindings); Check(control); output = std::move(result); return true;
} catch (const Cancelled&) { return Fail(error, QStringLiteral("Native time-series analysis cancelled.")); }
catch (...) { return Fail(error, QStringLiteral("Native time-series could not be allocated or evaluated.")); }
