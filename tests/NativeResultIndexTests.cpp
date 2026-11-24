#include "NativeResultFixture.h"
#include "model/PreparedResultGeometry.h"
#include <QTemporaryDir>
#include <QtTest>

using namespace NativeFixture;

class NativeResultIndexTests : public QObject
{
    Q_OBJECT
private slots:
    void staticAndDynamicFieldsRetainActualGeometry();
    void selfConsistentIndexMutationsAreRejected_data();
    void selfConsistentIndexMutationsAreRejected();
    void effectiveRequestCannotBeWeakened_data();
    void effectiveRequestCannotBeWeakened();
    void independentlyValidGeometryTimelineCannotReplaceNativeEpochs();
    void lazyReadsRecheckIntegrityAndPreserveCaller();
    void cancelledAdmissionPreservesPreviousIndex();
};

void NativeResultIndexTests::staticAndDynamicFieldsRetainActualGeometry()
{
    QTemporaryDir root; QString error;
    for (const bool dynamic : {false, true}) {
        const QString path = Path(root.path(), dynamic ? "dynamic" : "static");
        QVERIFY2(Package(path, dynamic, 3, &error), qPrintable(error));
        const auto manifest = TerminalRunManifest::load(path, "native-fixture"); QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
        std::shared_ptr<const NativeResultIndex> index; QVERIFY2(NativeResultIndex::load(manifest, index, &error), qPrintable(error));
        QVERIFY(index); QCOMPARE(index->epochs().size(), dynamic ? qsizetype{2} : qsizetype{1});
        QCOMPARE(index->fields().size(), qsizetype{3}); QCOMPARE(index->spacingX(), 2.0); QCOMPARE(index->spacingY(), 1.0);
        QCOMPARE(index->steps(), quint64{2}); QCOMPARE(index->stepSeconds(), 0.25); QCOMPARE(index->snapshotIntervalSteps(), quint64{1});
        QCOMPARE(index->fields()[0].basis, quint32{3}); QCOMPARE(index->fields()[0].dofsPerElement, quint64{6});
        QCOMPARE(index->fields()[2].epochId, dynamic ? quint64{1} : quint64{0});
        NativeGeometryData geometry; QVERIFY(index->readGeometry(dynamic ? 1 : 0, geometry, &error));
        QCOMPARE(geometry.triangles.size() / 3, dynamic ? std::size_t{4} : std::size_t{2});
        std::vector<double> field; QVERIFY(index->readField(0, field, &error));
        QCOMPARE(field, Geometry().polynomial(3, 0));
        std::vector<double> projection; QVERIFY(index->projectField(0, projection, &error));
        const std::vector<double> expected{104.75, 15.75, 1.75, 10.75};
        for (std::size_t i = 0; i < expected.size(); ++i) QVERIFY(std::abs(expected[i] - projection[i]) < 1e-12);
        std::shared_ptr<const PreparedResultGeometryTimeline> timeline;
        QVERIFY2(PreparedResultGeometryTimeline::load(manifest, timeline, &error), qPrintable(error));
        QVERIFY(timeline); QCOMPARE(timeline->epochs().size(), index->epochs().size());
        QCOMPARE(timeline->finalGeometry()->spacingX(), 2.0); QCOMPARE(timeline->finalGeometry()->spacingY(), 1.0);
        QCOMPARE(timeline->finalGeometry()->scenePoint(2, 1), QPointF(1, 1));
    }
}
void NativeResultIndexTests::selfConsistentIndexMutationsAreRejected_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"version", "quantity", "basis", "shape", "dofs", "step", "time", "missing-final", "duplicate", "epoch", "wrong-epoch-time", "mesh-count", "smaller-mesh-bound", "missing-artifact", "unknown-key", "integer-overflow", "nan-payload", "truncated-payload", "extra-payload", "wrong-dtype"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}
void NativeResultIndexTests::selfConsistentIndexMutationsAreRejected()
{
    QFETCH(QString, fault); QTemporaryDir root; QString error;
    QVERIFY2(Package(root.path(), true, 2, &error), qPrintable(error));
    auto manifest = TerminalRunManifest::load(root.path(), "native-fixture");
    std::shared_ptr<const NativeResultIndex> previous; QVERIFY2(NativeResultIndex::load(manifest, previous, &error), qPrintable(error));
    auto object = Object(Path(root.path(), "native/native_result_index.json"));
    auto fields = object.value("fields").toArray(); auto field = fields[1].toObject();
    auto epochs = object.value("epochs").toArray(); auto epoch = epochs[1].toObject();
    if (fault == "version") object.insert("schema_version", 99);
    else if (fault == "quantity") field.insert("quantity", 2);
    else if (fault == "basis") field.insert("basis", 4);
    else if (fault == "shape") field.insert("element_count", "3");
    else if (fault == "dofs") field.insert("dofs_per_element", "6");
    else if (fault == "step") field.insert("step", "2");
    else if (fault == "time") field.insert("time_seconds", 0.251);
    else if (fault == "epoch") field.insert("epoch_id", "0");
    else if (fault == "wrong-epoch-time") epoch.insert("time_seconds", 0.26);
    else if (fault == "mesh-count") epoch.insert("node_count", "6");
    else if (fault == "smaller-mesh-bound") epoch.insert("node_count", "4");
    else if (fault == "missing-artifact") field.insert("artifact_id", "not_present");
    else if (fault == "unknown-key") object.insert("unregistered_port", true);
    else if (fault == "integer-overflow") field.insert("value_count", "18446744073709551616");
    if (fault.endsWith("payload") || fault == "wrong-dtype") {
        auto outer = Object(Path(root.path(), "run_manifest.json")); auto artifacts = outer.value("artifacts").toArray();
        QString relative;
        for (qsizetype i = 0; i < artifacts.size(); ++i) {
            auto artifact = artifacts[i].toObject();
            if (artifact.value("id") != field.value("artifact_id")) continue;
            relative = artifact.value("path").toString();
            if (fault == "wrong-dtype") { artifact.insert("dtype", "dg-p1-cell-state-v1"); artifacts[i] = artifact; }
        }
        QVERIFY(!relative.isEmpty());
        if (fault == "wrong-dtype") {
            outer.insert("artifacts", artifacts);
            QVERIFY(Write(Path(root.path(), "run_manifest.json"), QJsonDocument(outer).toJson(QJsonDocument::Compact)));
        } else {
            QByteArray payload = Read(Path(root.path(), relative)); QVERIFY(payload.size() >= 8);
            if (fault == "nan-payload") qToLittleEndian<quint64>(UINT64_C(0x7ff8000000000000), payload.data());
            else if (fault == "truncated-payload") payload.chop(8);
            else payload.append(QByteArray(8, '\0'));
            QVERIFY(ReplaceArtifact(root.path(), field.value("artifact_id").toString(), payload));
            field.insert("sha256", Hash(payload));
        }
    }
    fields[1] = field; epochs[1] = epoch;
    if (fault == "missing-final") fields.removeLast();
    if (fault == "duplicate") fields.insert(2, field);
    object.insert("fields", fields); object.insert("epochs", epochs);
    QVERIFY(ReplaceArtifact(root.path(), "native_result_index", QJsonDocument(object).toJson(QJsonDocument::Compact)));
    manifest = TerminalRunManifest::load(root.path(), "native-fixture"); QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    auto output = previous;
    QVERIFY(!NativeResultIndex::load(manifest, output, &error)); QVERIFY(!error.isEmpty()); QCOMPARE(output, previous);
}
void NativeResultIndexTests::effectiveRequestCannotBeWeakened_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"quantity", "basis", "steps", "cadence", "dt", "dynamic", "malformed"}) QTest::newRow(fault) << QString::fromLatin1(fault);
}
void NativeResultIndexTests::effectiveRequestCannotBeWeakened()
{
    QFETCH(QString, fault); QTemporaryDir root; QString error; QVERIFY(Package(root.path(), false, 2, &error));
    auto manifestObject = Object(Path(root.path(), "run_manifest.json")); auto effective = manifestObject.value("effective_config").toObject();
    auto request = effective.value("solver_output").toObject(); auto native = request.value("native_request").toObject();
    if (fault == "quantity") native.insert("quantity_mask", "3");
    else if (fault == "basis") native.insert("basis_mask", "3");
    else if (fault == "steps") request.insert("steps", "3");
    else if (fault == "cadence") request.insert("snapshot_interval_steps", "2");
    else if (fault == "dt") request.insert("step_seconds_f64le", "000000000000e03f");
    else if (fault == "dynamic") native.insert("allow_dynamic_mesh", false);
    else request.insert("format", "invalid");
    request.insert("native_request", native); effective.insert("solver_output", request); manifestObject.insert("effective_config", effective);
    QVERIFY(Write(Path(root.path(), "run_manifest.json"), QJsonDocument(manifestObject).toJson(QJsonDocument::Compact)));
    const auto manifest = TerminalRunManifest::load(root.path(), "native-fixture"); QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    std::shared_ptr<const NativeResultIndex> output; QVERIFY(!NativeResultIndex::load(manifest, output, &error));
    QVERIFY(error.contains("effective solver request"));
}
void NativeResultIndexTests::independentlyValidGeometryTimelineCannotReplaceNativeEpochs()
{
    QTemporaryDir root; QString error; QVERIFY(Package(root.path(), true, 2, &error));
    auto descriptor = Object(Path(root.path(), "native/prepared_result_geometry.json")); auto epochs = descriptor.value("epochs").toArray();
    auto first = epochs[0].toObject(); const auto last = epochs[1].toObject();
    auto terminal = Object(Path(root.path(), "run_manifest.json")); auto artifacts = terminal.value("artifacts").toArray();
    QJsonObject alternate;
    for (const auto& value : artifacts) if (value.toObject().value("id") == last.value("mesh_artifact_id")) alternate = value.toObject();
    QVERIFY(!alternate.isEmpty()); const QByteArray alternateBytes = Read(Path(root.path(), alternate.value("path").toString()));
    alternate.insert("id", "alternate_mesh"); alternate.insert("path", "native/alternate.msh");
    QVERIFY(Write(Path(root.path(), "native/alternate.msh"), alternateBytes)); artifacts.append(alternate); terminal.insert("artifacts", artifacts);
    QVERIFY(Write(Path(root.path(), "run_manifest.json"), QJsonDocument(terminal).toJson(QJsonDocument::Compact)));
    first.insert("mesh_artifact_id", "alternate_mesh"); first.insert("mesh_sha256", last.value("mesh_sha256")); epochs[0] = first;
    descriptor.insert("epochs", epochs);
    QVERIFY(ReplaceArtifact(root.path(), "prepared_result_geometry", QJsonDocument(descriptor).toJson(QJsonDocument::Compact)));
    const auto manifest = TerminalRunManifest::load(root.path(), "native-fixture"); QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    std::shared_ptr<const PreparedResultGeometryTimeline> positive;
    // Both epochs may share topology (e.g. return after coarsening); the full
    // descriptor is individually admissible, but contradicts the native index.
    QVERIFY2(PreparedResultGeometryTimeline::load(manifest, positive, &error), qPrintable(error));
    std::shared_ptr<const NativeResultIndex> output; QVERIFY(!NativeResultIndex::load(manifest, output, &error));
    QVERIFY(error.contains("epoch bindings"));
}
void NativeResultIndexTests::lazyReadsRecheckIntegrityAndPreserveCaller()
{
    QTemporaryDir root; QString error; QVERIFY(Package(root.path(), false, 2, &error));
    const auto manifest = TerminalRunManifest::load(root.path(), "native-fixture");
    std::shared_ptr<const NativeResultIndex> index; QVERIFY(NativeResultIndex::load(manifest, index, &error));
    const auto field = std::find_if(manifest.artifacts().cbegin(), manifest.artifacts().cend(), [&](const auto& a) { return a.id == index->fields()[0].artifactId; });
    QVERIFY(field != manifest.artifacts().cend()); const QString fieldPath = manifest.artifactPath(field->id);
    QByteArray corrupted = Read(fieldPath); corrupted[0] = static_cast<char>(corrupted.at(0) ^ 1); QVERIFY(Write(fieldPath, corrupted));
    std::vector<double> previous{123}; QVERIFY(!index->readField(0, previous, &error)); QCOMPARE(previous, std::vector<double>{123});
    const QString meshPath = manifest.artifactPath(index->epochs()[0].meshArtifactId); QVERIFY(Write(meshPath, Read(meshPath) + ' '));
    NativeGeometryData geometry; geometry.xy = {123}; QVERIFY(!index->readGeometry(0, geometry, &error)); QCOMPARE(geometry.xy, std::vector<double>{123});
}
void NativeResultIndexTests::cancelledAdmissionPreservesPreviousIndex()
{
    QTemporaryDir root; QString error; QVERIFY(Package(root.path(), true, 2, &error));
    const auto manifest = TerminalRunManifest::load(root.path(), "native-fixture");
    std::shared_ptr<const NativeResultIndex> previous; QVERIFY(NativeResultIndex::load(manifest, previous, &error));
    bool cancelled = false; const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        if (progress.phase == "native_field_read") cancelled = true;
    }};
    auto output = previous; QVERIFY(!NativeResultIndex::load(manifest, output, &error, control));
    QVERIFY(cancelled); QCOMPARE(output, previous);
    std::vector<double> values{123}; QVERIFY(!previous->readField(0, values, &error, control)); QCOMPARE(values, std::vector<double>{123});
}

QTEST_GUILESS_MAIN(NativeResultIndexTests)
#include "NativeResultIndexTests.moc"
