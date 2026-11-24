#include "NativeResultFixture.h"
#include "model/NativeResultAnalysis.h"
#include "model/ProjectStorage.h"
#include "model/SolverGridProvenance.h"
#include <QTemporaryDir>
#include <QtTest>

using namespace NativeFixture;

namespace {
bool LoadAnalysis(const QString& path, std::shared_ptr<const NativeResultAnalysis>& analysis, QString* error)
{ return NativeResultAnalysis::loadRunPackage(path, QStringLiteral("native-fixture"), analysis, error); }
double Polynomial(quint32 basis, const QPointF& point)
{ return basis == 1 ? 7.0 : basis == 2 ? point.x() + 2 * point.y() : point.x() * point.x() + point.x() * point.y() + point.y() * point.y(); }
bool AddTerrainSupport(const QString& path, QString* error)
{
    auto object = Object(Path(path, "run_manifest.json")); auto artifacts = object.value("artifacts").toArray();
    Input input; input.valid[0] = 0; SolverGridProvenance provenance;
    if (!SolverGridProvenance::write(path, input.grid, "cartesian", "MSL", artifacts, provenance, error)) return false;
    object.insert("artifacts", artifacts);
    return Write(Path(path, "run_manifest.json"), QJsonDocument(object).toJson(QJsonDocument::Compact));
}
bool ManyTriangles(const QString& path, QString* error)
{
    if (!QDir().mkpath(path)) return false;
    Input input; SolverNativeOutput output(input.value, "LOCAL_METRES", "MSL", 64ULL * 1024 * 1024, 64ULL * 1024 * 1024);
    Geometry geometry; geometry.xy.clear(); geometry.depth.clear(); geometry.triangles.clear(); geometry.edges.clear(); geometry.tags.clear();
    for (quint64 y = 0; y <= 4; ++y) for (quint64 x = 0; x <= 8; ++x) {
        geometry.xy.push_back(static_cast<double>(x) * 0.5); geometry.xy.push_back(static_cast<double>(y) * 0.5); geometry.depth.push_back(2);
    }
    for (quint64 y = 0; y < 4; ++y) for (quint64 x = 0; x < 8; ++x) {
        const quint64 a = y * 9 + x; geometry.triangles.insert(geometry.triangles.end(), {a, a + 1, a + 10, a, a + 10, a + 9});
    }
    const auto edge = [&](quint64 a, quint64 b, quint32 tag) { geometry.edges.insert(geometry.edges.end(), {a, b}); geometry.tags.push_back(tag); };
    for (quint64 x = 0; x < 8; ++x) { edge(x, x + 1, 1); edge(36 + x + 1, 36 + x, 3); }
    for (quint64 y = 0; y < 4; ++y) { edge(y * 9 + 8, (y + 1) * 9 + 8, 2); edge((y + 1) * 9, y * 9, 4); }
    geometry.reset(); if (!output.begin(path, error) || !output.appendGeometry(geometry.value, error)) return false;
    for (quint64 step = 0; step <= 2; ++step) {
        const auto values = geometry.polynomial(3, step); QList<NativeRasterProjection> projections;
        if (!output.appendField(Field(geometry, input, values, 3, step), projections, error)) return false;
    }
    QJsonArray artifacts; QJsonObject metadata;
    return output.finish(artifacts, metadata, error) && Manifest(path, artifacts, Policy(input));
}
}

class NativeResultAnalysisTests : public QObject
{
    Q_OBJECT
private slots:
    void pointAndElementReadExactSavedDofs_data();
    void pointAndElementReadExactSavedDofs();
    void discontinuousBoundaryPolicyIsExplicit_data();
    void discontinuousBoundaryPolicyIsExplicit();
    void profileSamplesActualNativePolynomialWithProvenance();
    void savedTimesFollowActualMeshEpochs();
    void elementSelectionCannotCrossEpochs();
    void terrainMaskIsConservativeAndNotWetDry();
    void searchTreeFindsOriginalElementNumbers();
    void invalidRequestsPreserveCaller_data();
    void invalidRequestsPreserveCaller();
    void lazyReadMutationAndCancellationPreserveCaller();
    void manifestIdentityCannotBeReplaced();
    void portableProjectReopensWithoutSourceOrSolver_data();
    void portableProjectReopensWithoutSourceOrSolver();
};

void NativeResultAnalysisTests::pointAndElementReadExactSavedDofs_data()
{ QTest::addColumn<quint32>("basis"); for (quint32 basis = 1; basis <= 3; ++basis) QTest::newRow(qPrintable(QString::number(basis))) << basis; }
void NativeResultAnalysisTests::pointAndElementReadExactSavedDofs()
{
    QFETCH(quint32, basis); QTemporaryDir root; QString error;
    QVERIFY2(Package(root.path(), false, basis, &error), qPrintable(error));
    std::shared_ptr<const NativeResultAnalysis> analysis; QVERIFY2(LoadAnalysis(root.path(), analysis, &error), qPrintable(error));
    std::shared_ptr<const NativeAnalysisFrame> frame; QVERIFY2(analysis->frame(0, frame, &error), qPrintable(error));
    NativeAnalysisSample sample; const QPointF point(1, 0.2);
    QVERIFY2(frame->evaluate({point, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, sample, &error), qPrintable(error));
    QVERIFY(sample.isValid()); QCOMPARE(sample.elementIndex, quint64{0});
    QVERIFY(std::abs(sample.value - Polynomial(basis, point)) < 1e-12); QCOMPARE(sample.boundaryMatches, quint64{1});
    QCOMPARE(frame->context().value("uses_raster_projection"), QJsonValue(false));
    QCOMPARE(frame->context().value("source_manifest_sha256").toString(), Hash(Read(Path(root.path(), "run_manifest.json"))));
    QCOMPARE(frame->context().value("field_sha256").toString(), analysis->fields()[0].sha256);
    QVERIFY(frame->workingBytes() > 0 && frame->workingBytes() <= NativeResultAnalysis::MaximumWorkingBytes);
    NativeAnalysisElement element; QVERIFY(frame->element(1, element, &error));
    QCOMPARE(element.vertices, (std::array<QPointF, 3>{QPointF(0, 0), QPointF(4, 2), QPointF(0, 2)}));
    QCOMPARE(element.nodeDepth, (std::array<double, 3>{2, 8, 16})); QCOMPARE(element.area, 4.0);
    const auto dofs = basis == 1 ? 1 : basis == 2 ? 3 : 6;
    QCOMPARE(element.nodalValues.size(), qsizetype(dofs));
    const auto values = Geometry().polynomial(basis, 0);
    for (int i = 0; i < dofs; ++i) QCOMPARE(element.nodalValues[i], values[static_cast<std::size_t>(dofs + i)]);
    QVERIFY(element.context.value("operation").toString().contains("raw_recorded"));
}

void NativeResultAnalysisTests::discontinuousBoundaryPolicyIsExplicit_data()
{ pointAndElementReadExactSavedDofs_data(); }
void NativeResultAnalysisTests::discontinuousBoundaryPolicyIsExplicit()
{
    QFETCH(quint32, basis); QTemporaryDir root; QString error; QVERIFY(Package(root.path(), false, basis, &error));
    std::shared_ptr<const NativeResultAnalysis> analysis; QVERIFY(LoadAnalysis(root.path(), analysis, &error));
    std::shared_ptr<const NativeAnalysisFrame> frame; QVERIFY(analysis->frame(0, frame, &error));
    NativeAnalysisSample sample; const QPointF edge(2, 1);
    QVERIFY(frame->evaluate({edge, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, sample, &error));
    QCOMPARE(sample.status, NativeSampleStatus::AmbiguousBoundary); QCOMPARE(sample.boundaryMatches, quint64{2});
    QVERIFY(std::isnan(sample.value)); QVERIFY(sample.toJson().value("value").isNull());
    QVERIFY(frame->evaluate({edge, NativeBoundaryPolicy::LowestElementIndex, {}, {}}, sample, &error));
    QCOMPARE(sample.elementIndex, quint64{0}); QVERIFY(std::abs(sample.value - Polynomial(basis, edge)) < 1e-12);
    QCOMPARE(sample.toJson().value("boundary_policy").toString(), QStringLiteral("lowest_element_index"));
    QVERIFY(frame->evaluate({edge, NativeBoundaryPolicy::SelectedElement, quint64{1}, quint64{0}}, sample, &error));
    QCOMPARE(sample.elementIndex, quint64{1}); QVERIFY(std::abs(sample.value - Polynomial(basis, edge) - 100) < 1e-12);
    QVERIFY(frame->evaluate({{1, 0}, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, sample, &error));
    QVERIFY(sample.isValid()); QCOMPARE(sample.boundaryMatches, quint64{1});
    QVERIFY(frame->evaluate({{1, 0.2}, NativeBoundaryPolicy::SelectedElement, quint64{1}, quint64{0}}, sample, &error));
    QCOMPARE(sample.status, NativeSampleStatus::SelectedElementMiss); QVERIFY(sample.toJson().value("value").isNull());
}

void NativeResultAnalysisTests::profileSamplesActualNativePolynomialWithProvenance()
{
    QTemporaryDir root; QString error; QVERIFY(Package(root.path(), false, 3, &error));
    std::shared_ptr<const NativeResultAnalysis> analysis; QVERIFY(LoadAnalysis(root.path(), analysis, &error));
    NativeAnalysisSamples result;
    const QVector<QPointF> polyline{{0.5, 0.1}, {1.5, 0.1}, {2.5, 0.1}};
    QVERIFY2(analysis->samplePolyline(2, polyline, 9, NativeBoundaryPolicy::RejectAmbiguous, result, &error), qPrintable(error));
    QCOMPARE(result.samples.size(), qsizetype{9});
    for (qsizetype i = 0; i < result.samples.size(); ++i) {
        const auto& sample = result.samples[i]; QVERIFY(sample.isValid());
        QCOMPARE(sample.point, QPointF(0.5 + 0.25 * static_cast<double>(i), 0.1));
        QCOMPARE(sample.distance, 0.25 * static_cast<double>(i));
        QVERIFY(std::abs(sample.value - Polynomial(3, sample.point) - 2) < 1e-12);
    }
    QCOMPARE(result.context.value("analysis_method").toString(), QStringLiteral("native_triangle_nodal_dofs"));
    QCOMPARE(result.context.value("boundary_policy").toString(), QStringLiteral("reject_ambiguous"));
    QCOMPARE(result.context.value("distance_units").toString(), QStringLiteral("declared_coordinate_unit"));
    QCOMPARE(result.context.value("field_sha256").toString(), analysis->fields()[2].sha256);
    NativeAnalysisSamples crossing;
    QVERIFY(analysis->samplePolyline(0, {{1, 0.1}, {1, 1.9}}, 3, NativeBoundaryPolicy::RejectAmbiguous, crossing, &error));
    QVERIFY(crossing.samples.front().isValid()); QVERIFY(crossing.samples.back().isValid());
    NativeAnalysisSamples outside;
    QVERIFY(analysis->samplePolyline(0, {{-1, 0.1}, {1, 0.1}}, 3, NativeBoundaryPolicy::LowestElementIndex, outside, &error));
    QCOMPARE(outside.samples.front().status, NativeSampleStatus::OutsideMesh); QVERIFY(std::isnan(outside.samples.front().value));
}

void NativeResultAnalysisTests::savedTimesFollowActualMeshEpochs()
{
    QTemporaryDir root; QString error; QVERIFY(Package(root.path(), true, 2, &error));
    std::shared_ptr<const NativeResultAnalysis> analysis; QVERIFY(LoadAnalysis(root.path(), analysis, &error));
    NativeAnalysisSamples series;
    QVERIFY2(analysis->pointTimeSeries(1, {{3.5, 0.4}, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, series, &error), qPrintable(error));
    QCOMPARE(series.samples.size(), qsizetype{3});
    for (qsizetype i = 0; i < series.samples.size(); ++i) {
        const auto& sample = series.samples[i]; QVERIFY(sample.isValid()); QCOMPARE(sample.timeSeconds, 0.25 * static_cast<double>(i));
        QCOMPARE(sample.step, static_cast<quint64>(i)); QCOMPARE(sample.epochId, i ? quint64{1} : quint64{0});
        QCOMPARE(sample.elementIndex, i ? quint64{1} : quint64{0});
        QVERIFY(std::abs(sample.value - (i ? 104.3 + static_cast<double>(i) : 4.3)) < 1e-11);
    }
    const auto bindings = series.context.value("frame_bindings").toArray(); QCOMPARE(bindings.size(), qsizetype{3});
    QVERIFY(bindings[0].toObject().value("mesh_sha256") != bindings[1].toObject().value("mesh_sha256"));
    QCOMPARE(bindings[1].toObject().value("mesh_sha256"), bindings[2].toObject().value("mesh_sha256"));
    QCOMPARE(series.context.value("time_policy").toString(), QStringLiteral("exact_saved_physical_time_no_interpolation"));
}
void NativeResultAnalysisTests::elementSelectionCannotCrossEpochs()
{
    QTemporaryDir root; QString error; QVERIFY(Package(root.path(), true, 2, &error));
    std::shared_ptr<const NativeResultAnalysis> analysis; QVERIFY(LoadAnalysis(root.path(), analysis, &error));
    NativeAnalysisSamples previous; previous.context = {{"keep", true}};
    QVERIFY(!analysis->pointTimeSeries(1, {{1, 0.1}, NativeBoundaryPolicy::SelectedElement, quint64{0}, quint64{0}}, previous, &error));
    QVERIFY(error.contains("exact mesh epoch")); QCOMPARE(previous.context, (QJsonObject{{"keep", true}}));
    std::shared_ptr<const NativeAnalysisFrame> frame; QVERIFY(analysis->frame(1, frame, &error));
    NativeAnalysisSample sample; sample.value = 123;
    QVERIFY(!frame->evaluate({{1, 0.1}, NativeBoundaryPolicy::SelectedElement, quint64{0}, quint64{0}}, sample, &error));
    QCOMPARE(sample.value, 123.0);
}
void NativeResultAnalysisTests::terrainMaskIsConservativeAndNotWetDry()
{
    QTemporaryDir root; QString error; QVERIFY(Package(root.path(), false, 2, &error)); QVERIFY2(AddTerrainSupport(root.path(), &error), qPrintable(error));
    std::shared_ptr<const NativeResultAnalysis> analysis; QVERIFY2(LoadAnalysis(root.path(), analysis, &error), qPrintable(error));
    std::shared_ptr<const NativeAnalysisFrame> frame; QVERIFY(analysis->frame(0, frame, &error)); NativeAnalysisSample sample;
    QVERIFY(frame->evaluate({{0.5, 0.2}, NativeBoundaryPolicy::LowestElementIndex, {}, {}}, sample, &error)); QVERIFY(sample.isValid());
    for (const QPointF& point : {QPointF(0.5, 1.5), QPointF(2, 1.5), QPointF(0.5, 1)}) {
        QVERIFY(frame->evaluate({point, NativeBoundaryPolicy::LowestElementIndex, {}, {}}, sample, &error));
        QCOMPARE(sample.status, NativeSampleStatus::Masked); QVERIFY(std::isnan(sample.value)); QVERIFY(sample.toJson().value("value").isNull());
    }
    QVERIFY(frame->evaluate({{2.1, 1.5}, NativeBoundaryPolicy::LowestElementIndex, {}, {}}, sample, &error)); QVERIFY(sample.isValid());
    QCOMPARE(frame->context().value("support_policy").toString(), QStringLiteral("all_root_cells_touching_point_must_be_valid"));
    QCOMPARE(frame->context().value("native_wet_dry_mask").toString(), QStringLiteral("not_recorded_by_this_native_format"));
    QCOMPARE(frame->context().value("terrain_valid_mask_sha256").toString().size(), qsizetype{64});
}

void NativeResultAnalysisTests::searchTreeFindsOriginalElementNumbers()
{
    QTemporaryDir root; QString error; QVERIFY2(ManyTriangles(root.path(), &error), qPrintable(error));
    std::shared_ptr<const NativeResultAnalysis> analysis; QVERIFY2(LoadAnalysis(root.path(), analysis, &error), qPrintable(error));
    std::shared_ptr<const NativeAnalysisFrame> frame; QVERIFY(analysis->frame(1, frame, &error));
    for (int y = 0; y < 4; ++y) for (int x = 0; x < 8; ++x) for (bool upper : {false, true}) {
        const QPointF point(0.5 * x + (upper ? 0.13 : 0.37), 0.5 * y + (upper ? 0.37 : 0.13));
        NativeAnalysisSample sample; QVERIFY(frame->evaluate({point, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, sample, &error));
        QVERIFY(sample.isValid()); const auto expectedElement = static_cast<quint64>(2 * (y * 8 + x) + (upper ? 1 : 0));
        QCOMPARE(sample.elementIndex, expectedElement);
        QVERIFY(std::abs(sample.value - Polynomial(3, point) - 1 - 100 * static_cast<double>(expectedElement)) < 1e-9);
    }
    NativeAnalysisSamples profile;
    QVERIFY(analysis->samplePolyline(0, {{0.1, 0.17}, {3.9, 1.81}}, 5001, NativeBoundaryPolicy::LowestElementIndex, profile, &error));
    QCOMPARE(profile.context.value("distance_units").toString(), QStringLiteral("m"));
    for (const auto& sample : profile.samples) QVERIFY(sample.isValid());
}

void NativeResultAnalysisTests::invalidRequestsPreserveCaller_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"unknown-field", "budget", "nonfinite-point", "bad-policy", "missing-element-epoch", "unknown-element", "profile-count", "empty-profile", "profile-nan", "unknown-quantity"}) QTest::newRow(fault) << QString::fromLatin1(fault);
}
void NativeResultAnalysisTests::invalidRequestsPreserveCaller()
{
    QFETCH(QString, fault); QTemporaryDir root; QString error; QVERIFY(Package(root.path(), false, 2, &error));
    std::shared_ptr<const NativeResultAnalysis> analysis; QVERIFY(LoadAnalysis(root.path(), analysis, &error));
    std::shared_ptr<const NativeAnalysisFrame> frame; QVERIFY(analysis->frame(0, frame, &error)); const auto previousFrame = frame;
    NativeAnalysisSample sample; sample.value = 123; NativeAnalysisSamples result; result.context = {{"keep", true}};
    bool accepted = true;
    if (fault == "unknown-field") accepted = analysis->frame(99, frame, &error);
    else if (fault == "budget") accepted = analysis->frame(0, frame, &error, {}, 1);
    else if (fault == "nonfinite-point") accepted = frame->evaluate({{std::numeric_limits<double>::quiet_NaN(), 0}, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, sample, &error);
    else if (fault == "bad-policy") accepted = frame->evaluate({{1, 0.1}, static_cast<NativeBoundaryPolicy>(99), {}, {}}, sample, &error);
    else if (fault == "missing-element-epoch") accepted = frame->evaluate({{1, 0.1}, NativeBoundaryPolicy::SelectedElement, quint64{0}, {}}, sample, &error);
    else if (fault == "unknown-element") accepted = frame->evaluate({{1, 0.1}, NativeBoundaryPolicy::SelectedElement, quint64{99}, quint64{0}}, sample, &error);
    else if (fault == "profile-count") accepted = analysis->samplePolyline(0, {{0, 0}, {1, 1}}, 1, NativeBoundaryPolicy::LowestElementIndex, result, &error);
    else if (fault == "empty-profile") accepted = analysis->samplePolyline(0, {{1, 1}, {1, 1}}, 2, NativeBoundaryPolicy::LowestElementIndex, result, &error);
    else if (fault == "profile-nan") accepted = analysis->samplePolyline(0, {{0, 0}, {1, std::numeric_limits<double>::quiet_NaN()}}, 2, NativeBoundaryPolicy::LowestElementIndex, result, &error);
    else if (fault == "unknown-quantity") accepted = analysis->pointTimeSeries(7, {{1, 0.1}, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, result, &error);
    QVERIFY(!accepted); QVERIFY(!error.isEmpty()); QCOMPARE(sample.value, 123.0); QCOMPARE(frame, previousFrame); QCOMPARE(result.context, (QJsonObject{{"keep", true}}));
}

void NativeResultAnalysisTests::lazyReadMutationAndCancellationPreserveCaller()
{
    QTemporaryDir root; QString error; QVERIFY(Package(root.path(), false, 2, &error));
    std::shared_ptr<const NativeResultAnalysis> analysis; QVERIFY(LoadAnalysis(root.path(), analysis, &error));
    std::shared_ptr<const NativeAnalysisFrame> frame; QVERIFY(analysis->frame(0, frame, &error)); const auto previous = frame;
    const auto terminal = TerminalRunManifest::load(root.path(), "native-fixture");
    const QString artifact = terminal.artifactPath(analysis->fields()[1].artifactId); auto bytes = Read(artifact); QVERIFY(!bytes.isEmpty());
    bytes[0] = static_cast<char>(bytes[0] ^ 1); QVERIFY(Write(artifact, bytes));
    QVERIFY(!analysis->frame(1, frame, &error)); QCOMPARE(frame, previous); QVERIFY(error.contains("checksum"));
    NativeAnalysisSample sample; QVERIFY(frame->evaluate({{1, 0.1}, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, sample, &error)); QVERIFY(sample.isValid());
    bool cancelled = false; const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) { if (progress.phase == "native_field_read") cancelled = true; }};
    QVERIFY(!analysis->frame(0, frame, &error, control)); QVERIFY(cancelled); QCOMPARE(frame, previous);
    sample.value = 123; QVERIFY(!frame->evaluate({{1, 0.1}, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, sample, &error, control)); QCOMPARE(sample.value, 123.0);
}
void NativeResultAnalysisTests::manifestIdentityCannotBeReplaced()
{
    QTemporaryDir root; QString error; QVERIFY(Package(root.path(), false, 1, &error));
    std::shared_ptr<const NativeResultAnalysis> analysis; QVERIFY(LoadAnalysis(root.path(), analysis, &error)); const auto previous = analysis;
    QVERIFY(!NativeResultAnalysis::loadRunPackage(root.path(), "native-fixture", analysis, &error, {}, QString(64, 'a')));
    QCOMPARE(analysis, previous); QVERIFY(error.contains("manifest identity"));
    QVERIFY(!NativeResultAnalysis::loadRunPackage(root.path(), "different-run", analysis, &error)); QCOMPARE(analysis, previous);
}

void NativeResultAnalysisTests::portableProjectReopensWithoutSourceOrSolver_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("zip") << static_cast<int>(ProjectStorageMode::EmbeddedAll);
    QTest::newRow("hdf5") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedAll);
}
void NativeResultAnalysisTests::portableProjectReopensWithoutSourceOrSolver()
{
    QFETCH(int, mode); QTemporaryDir root; QTemporaryDir source(root.filePath("source-XXXXXX")); QString error;
    QVERIFY(source.isValid()); QVERIFY(Package(source.path(), true, 3, &error));
    std::shared_ptr<const NativeResultAnalysis> original; QVERIFY(LoadAnalysis(source.path(), original, &error));
    NativeAnalysisSamples before; QVERIFY(original->pointTimeSeries(1, {{3.5, 0.4}, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, before, &error));
    WorkspaceDocument document; document.execution().resultDirectory = source.path();
    QVERIFY(document.upsertLayer({"native-result", {}, WorkspaceLayerKind::ResultField, "Native result", source.path(), {}}, &error));
    const QString project = root.filePath("native-portable.tsunamiproj"); ProjectStoragePlan plan;
    QVERIFY2(ProjectStorage::prepare(document, {}, project, static_cast<ProjectStorageMode>(mode), plan, &error), qPrintable(error));
    QVERIFY2(ProjectStorage::write(plan, project, &error), qPrintable(error));
    original.reset(); plan = {}; QVERIFY(source.remove()); QVERIFY(!QFileInfo::exists(document.execution().resultDirectory));
    ProjectStorageDocument reopened; QVERIFY2(ProjectStorage::read(project, reopened, &error, {}, root.filePath("mounts")), qPrintable(error));
    const QString package = reopened.document.execution().resultDirectory; QVERIFY(QFileInfo::exists(Path(package, "run_manifest.json")));
    std::shared_ptr<const NativeResultAnalysis> portable; QVERIFY2(LoadAnalysis(package, portable, &error), qPrintable(error));
    NativeAnalysisSamples after; QVERIFY2(portable->pointTimeSeries(1, {{3.5, 0.4}, NativeBoundaryPolicy::RejectAmbiguous, {}, {}}, after, &error), qPrintable(error));
    QCOMPARE(after.context, before.context); QCOMPARE(after.samples.size(), before.samples.size());
    for (qsizetype i = 0; i < after.samples.size(); ++i) QCOMPARE(after.samples[i].toJson(), before.samples[i].toJson());
}

QTEST_GUILESS_MAIN(NativeResultAnalysisTests)
#include "NativeResultAnalysisTests.moc"
