#include "NativeResultFixture.h"
#include <QTemporaryDir>
#include <QtTest>
#include <limits>

using namespace NativeFixture;

class SolverNativeOutputTests : public QObject
{
    Q_OBJECT
private slots:
    void exactNodalBasisProjectsNonSquareRoot_data();
    void exactNodalBasisProjectsNonSquareRoot();
    void malformedGeometryIsLatched_data();
    void malformedGeometryIsLatched();
    void malformedFieldsAreLatched_data();
    void malformedFieldsAreLatched();
    void everyQuantityMustCompleteItsCadence();
    void sharedBudgetRejectsBeforeWritingPastLimit();
    void callbackBuffersAreConsumedBeforeReturn();
    void cancellationPreservesProjectionCaller();
    void longHorizonDoesNotRelaxEarlySampleTime();
    void finishPreservesExistingRasterAndGaugeLedgerEntries();
    void preEntryCancellationHasAnExplicitCancellationDiagnostic();
};

void SolverNativeOutputTests::exactNodalBasisProjectsNonSquareRoot_data()
{
    QTest::addColumn<quint32>("basis"); QTest::addColumn<QList<double>>("expected");
    QTest::newRow("P0-shared-edge-lowest-index") << quint32{1} << QList<double>{108, 8, 8, 8};
    QTest::newRow("P1-discontinuous-state") << quint32{2} << QList<double>{105, 7, 3, 5};
    QTest::newRow("P2-edge-order-01-12-20") << quint32{3} << QList<double>{105.75, 16.75, 2.75, 11.75};
}
void SolverNativeOutputTests::exactNodalBasisProjectsNonSquareRoot()
{
    QFETCH(quint32, basis); QFETCH(QList<double>, expected);
    QTemporaryDir root; Input input; input.value.base.steps = 1; input.value.base.snapshot_interval_steps = 0;
    Geometry geometry; const auto values = geometry.polynomial(basis, 1); QString error;
    SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
    QVERIFY2(output.begin(root.path(), &error), qPrintable(error));
    QVERIFY2(output.appendGeometry(geometry.value, &error), qPrintable(error));
    QList<NativeRasterProjection> projections;
    QVERIFY2(output.appendField(Field(geometry, input, values, basis, 1), projections, &error), qPrintable(error));
    QCOMPARE(projections.size(), qsizetype{1}); QCOMPARE(projections[0].rows, quint64{2}); QCOMPARE(projections[0].columns, quint64{2});
    QCOMPARE(projections[0].step, quint64{1}); QCOMPARE(projections[0].values.size(), std::size_t{4});
    for (std::size_t i = 0; i < 4; ++i) QVERIFY(std::abs(projections[0].values[i] - expected[static_cast<qsizetype>(i)]) < 1e-12);
    QJsonArray artifacts; QJsonObject metadata;
    QVERIFY2(output.finish(artifacts, metadata, &error), qPrintable(error));
    QCOMPARE(metadata.value("projection_edge_rule").toString(), QStringLiteral("lowest_element_index"));
    QVERIFY(Manifest(root.path(), artifacts, Policy(input)));
    const auto manifest = TerminalRunManifest::load(root.path(), "native-fixture"); QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    std::shared_ptr<const NativeResultIndex> index;
    QVERIFY2(NativeResultIndex::load(manifest, index, &error), qPrintable(error));
    QVERIFY(index); QCOMPARE(index->fields().size(), qsizetype{1}); QCOMPARE(index->fields()[0].basis, basis);
    std::vector<double> projected;
    QVERIFY2(index->projectField(0, projected, &error), qPrintable(error));
    QCOMPARE(projected, projections[0].values);
}
void SolverNativeOutputTests::malformedGeometryIsLatched_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"unknown-first-epoch", "nonfinite", "clockwise", "wrong-tag", "missing-edge", "bad-node-index", "oversized", "wrong-time", "wrong-struct"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}
void SolverNativeOutputTests::malformedGeometryIsLatched()
{
    QFETCH(QString, fault); QTemporaryDir root; Input input; Geometry geometry; QString error;
    if (fault == "unknown-first-epoch") geometry.value.epoch_id = 1;
    else if (fault == "nonfinite") geometry.xy[0] = std::numeric_limits<double>::infinity();
    else if (fault == "clockwise") std::swap(geometry.triangles[1], geometry.triangles[2]);
    else if (fault == "wrong-tag") geometry.tags[0] = 2;
    else if (fault == "missing-edge") --geometry.value.boundary_edge_count;
    else if (fault == "bad-node-index") geometry.triangles[0] = 100;
    else if (fault == "oversized") geometry.value.node_count = std::numeric_limits<uint64_t>::max();
    else if (fault == "wrong-time") geometry.value.time_seconds = 1;
    else --geometry.value.struct_size;
    SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
    QVERIFY(output.begin(root.path(), &error));
    QVERIFY(!output.appendGeometry(geometry.value, &error)); QVERIFY(!error.isEmpty());
    Geometry positive;
    QVERIFY(!output.appendGeometry(positive.value, &error));
    QJsonArray artifacts; QJsonObject metadata; QVERIFY(!output.finish(artifacts, metadata, &error));
}
void SolverNativeOutputTests::malformedFieldsAreLatched_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"epoch", "basis", "quantity", "count", "nonfinite", "time", "skip-initial", "duplicate", "dofs", "wrong-struct"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}
void SolverNativeOutputTests::malformedFieldsAreLatched()
{
    QFETCH(QString, fault); QTemporaryDir root; Input input; Geometry geometry; QString error;
    auto values = geometry.polynomial(2, 0); auto field = Field(geometry, input, values, 2, 0);
    SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
    QVERIFY(output.begin(root.path(), &error)); QVERIFY(output.appendGeometry(geometry.value, &error));
    QList<NativeRasterProjection> projections;
    if (fault == "epoch") field.epoch_id = 42;
    else if (fault == "basis") field.basis = 4;
    else if (fault == "quantity") field.quantity = NSKTSH_SOLVER_QUANTITY_DEPTH;
    else if (fault == "count") --field.value_count;
    else if (fault == "nonfinite") values[0] = std::numeric_limits<double>::quiet_NaN();
    else if (fault == "time") field.time_seconds = 0.01;
    else if (fault == "skip-initial") { field.completed_step = 1; field.time_seconds = 0.25; }
    else if (fault == "duplicate") QVERIFY(output.appendField(field, projections, &error));
    else if (fault == "dofs") field.dofs_per_element = 6;
    else --field.struct_size;
    QVERIFY(!output.appendField(field, projections, &error)); QVERIFY(!error.isEmpty());
    QJsonArray artifacts; QJsonObject metadata; QVERIFY(!output.finish(artifacts, metadata, &error));
}
void SolverNativeOutputTests::everyQuantityMustCompleteItsCadence()
{
    QTemporaryDir root; Input input; Geometry geometry; QString error;
    input.value.native_output.quantity_mask |= NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_BED);
    SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
    QVERIFY(output.begin(root.path(), &error)); QVERIFY(output.appendGeometry(geometry.value, &error));
    for (quint64 step = 0; step <= input.value.base.steps; ++step) {
        const auto values = geometry.polynomial(2, step); QList<NativeRasterProjection> projections;
        QVERIFY(output.appendField(Field(geometry, input, values, 2, step), projections, &error));
    }
    QJsonArray artifacts; QJsonObject metadata; QVERIFY(!output.finish(artifacts, metadata, &error));
    QVERIFY(error.contains("missing"));
}
void SolverNativeOutputTests::sharedBudgetRejectsBeforeWritingPastLimit()
{
    QTemporaryDir root; Input input; Geometry geometry; QString error;
    SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
    QVERIFY(output.begin(root.path(), &error)); QVERIFY(output.appendGeometry(geometry.value, &error));
    const quint64 before = output.bytesWritten(); QVERIFY(output.setRemainingBudget(7, &error));
    const auto values = geometry.polynomial(2, 0); QList<NativeRasterProjection> projections;
    QVERIFY(!output.appendField(Field(geometry, input, values, 2, 0), projections, &error));
    QCOMPARE(output.bytesWritten(), before); QVERIFY(error.contains("staging byte budget"));
    QCOMPARE(QFileInfo(Path(root.path(), "native/field-000000.bin")).size(), qint64{0});
}
void SolverNativeOutputTests::callbackBuffersAreConsumedBeforeReturn()
{
    QTemporaryDir root; Input input; input.value.base.steps = 1; input.value.base.snapshot_interval_steps = 0;
    Geometry geometry; auto values = geometry.polynomial(2, 1); const auto original = values; QString error;
    SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
    QVERIFY(output.begin(root.path(), &error)); QVERIFY(output.appendGeometry(geometry.value, &error));
    std::fill(geometry.xy.begin(), geometry.xy.end(), 999); std::fill(geometry.depth.begin(), geometry.depth.end(), 999);
    QList<NativeRasterProjection> projections;
    QVERIFY(output.appendField(Field(geometry, input, values, 2, 1), projections, &error));
    std::fill(values.begin(), values.end(), 999);
    QJsonArray artifacts; QJsonObject metadata; QVERIFY(output.finish(artifacts, metadata, &error));
    QVERIFY(Manifest(root.path(), artifacts, Policy(input)));
    const auto manifest = TerminalRunManifest::load(root.path(), "native-fixture");
    std::shared_ptr<const NativeResultIndex> index; QVERIFY2(NativeResultIndex::load(manifest, index, &error), qPrintable(error));
    std::vector<double> loaded; QVERIFY(index->readField(0, loaded, &error)); QCOMPARE(loaded, original);
    NativeGeometryData restored; QVERIFY(index->readGeometry(0, restored, &error));
    QCOMPARE(restored.xy, (std::vector<double>{0, 0, 4, 0, 4, 2, 0, 2}));
    QCOMPARE(restored.nodeDepth, (std::vector<double>{2, 4, 8, 16}));
}
void SolverNativeOutputTests::cancellationPreservesProjectionCaller()
{
    QTemporaryDir root; Input input; Geometry geometry; QString error;
    SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
    QVERIFY(output.begin(root.path(), &error)); QVERIFY(output.appendGeometry(geometry.value, &error));
    bool cancelled = false;
    const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) { if (progress.phase == "native_result_write") cancelled = true; }};
    const auto values = geometry.polynomial(2, 0); QList<NativeRasterProjection> projections;
    NativeRasterProjection previous; previous.values = {123}; projections.append(previous);
    QVERIFY(!output.appendField(Field(geometry, input, values, 2, 0), projections, &error, control));
    QVERIFY(cancelled); QCOMPARE(projections.size(), qsizetype{1}); QCOMPARE(projections[0].values, std::vector<double>{123});
    QJsonArray artifacts; QJsonObject metadata; QVERIFY(!output.finish(artifacts, metadata, &error));
}
void SolverNativeOutputTests::longHorizonDoesNotRelaxEarlySampleTime()
{
    QTemporaryDir root; Input input; Geometry geometry; QString error;
    input.value.base.steps = 2'000'000'000; input.value.base.step_seconds = 0.001; input.value.base.snapshot_interval_steps = 2'000'000;
    for (const bool fault : {false, true}) {
        const QString path = Path(root.path(), fault ? "wrong" : "control"); QVERIFY(QDir().mkdir(path));
        SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
        QVERIFY(output.begin(path, &error)); QVERIFY(output.appendGeometry(geometry.value, &error));
        const auto initial = geometry.polynomial(2, 0); QList<NativeRasterProjection> projected;
        QVERIFY(output.appendField(Field(geometry, input, initial, 2, 0), projected, &error));
        const auto values = geometry.polynomial(2, 2'000'000); auto field = Field(geometry, input, values, 2, 2'000'000);
        if (fault) field.time_seconds -= 0.001;
        QCOMPARE(output.appendField(field, projected, &error), !fault);
        if (fault) QVERIFY(error.contains("time"));
    }
}

void SolverNativeOutputTests::finishPreservesExistingRasterAndGaugeLedgerEntries()
{
    QTemporaryDir root; Input input; Geometry geometry; QString error;
    input.value.base.steps = 1; input.value.base.snapshot_interval_steps = 0;
    SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
    QVERIFY(output.begin(root.path(), &error)); QVERIFY(output.appendGeometry(geometry.value, &error));
    const auto values = geometry.polynomial(2, 1); QList<NativeRasterProjection> projected;
    QVERIFY(output.appendField(Field(geometry, input, values, 2, 1), projected, &error));
    const QJsonObject raster{{"id", "caller_raster"}, {"path", "results/eta.txt"}};
    const QJsonObject gauges{{"id", "caller_gauges"}, {"path", "results/gauges.csv"}};
    QJsonArray artifacts{raster, gauges}; QJsonObject metadata;
    QVERIFY2(output.finish(artifacts, metadata, &error), qPrintable(error));
    QCOMPARE(artifacts[0].toObject(), raster); QCOMPARE(artifacts[1].toObject(), gauges);
    QCOMPARE(artifacts.size(), qsizetype{7});
    QVERIFY(!output.finish(artifacts, metadata, &error));
    QCOMPARE(artifacts.size(), qsizetype{7});
}

void SolverNativeOutputTests::preEntryCancellationHasAnExplicitCancellationDiagnostic()
{
    QTemporaryDir root; Input input; Geometry geometry; QString error;
    const LoadControl cancelled{[] { return true; }, {}};
    {
        SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
        QVERIFY(!output.begin(root.path(), &error, cancelled)); QVERIFY(error.contains("cancelled"));
    }
    for (const bool beforeGeometry : {false, true}) {
        const QString path = Path(root.path(), beforeGeometry ? "geometry" : "field"); QVERIFY(QDir().mkdir(path));
        SolverNativeOutput output(input.value, "cartesian", "MSL", 64ULL << 20, 64ULL << 20);
        QVERIFY(output.begin(path, &error));
        if (beforeGeometry) QVERIFY(!output.appendGeometry(geometry.value, &error, cancelled));
        else {
            QVERIFY(output.appendGeometry(geometry.value, &error));
            const auto values = geometry.polynomial(2, 0); QList<NativeRasterProjection> projections;
            QVERIFY(!output.appendField(Field(geometry, input, values, 2, 0), projections, &error, cancelled));
        }
        QVERIFY(error.contains("cancelled"));
    }
}

QTEST_GUILESS_MAIN(SolverNativeOutputTests)
#include "SolverNativeOutputTests.moc"
