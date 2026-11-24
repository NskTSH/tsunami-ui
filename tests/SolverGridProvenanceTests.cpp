#include "model/SolverGridProvenance.h"
#include "model/TerminalRunManifest.h"

#include <QDir>
#include <QJsonDocument>
#include <QSet>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <array>
#include <bit>
#include <limits>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
QString Hash(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QByteArray Encode(const QJsonObject& object)
{ return QJsonDocument(object).toJson(QJsonDocument::Compact); }
QString Path(const QString& root, const QString& relative)
{ return QDir(root).filePath(relative); }

struct Input {
    std::array<double, 6> depth{-0.0, 2, 3.5, -4, 5, 1e-200};
    std::array<uint8_t, 6> valid{1, 0, 1, 1, 1, 1};
    nsktsh_solver_grid_v1 root{};
    Input()
    {
        root.struct_size = static_cast<uint32_t>(sizeof(root)); root.parent_index = -1; root.id = {"root", 4};
        root.rows = 2; root.columns = 3; root.xll_corner = 100.125; root.yll_corner = -0.0;
        root.spacing_x = 0.5; root.spacing_y = 2.5; root.value_count = depth.size();
        root.depth = depth.data(); root.valid = valid.data();
    }
};

bool Terminal(const QString& root, const QJsonArray& artifacts)
{
    const QJsonObject manifest{{"schema_version", 1}, {"run_id", "provenance-fixture"},
        {"started_at_utc", "2026-10-29T00:00:00Z"}, {"finished_at_utc", "2026-10-29T00:00:01Z"},
        {"build", QJsonObject{}}, {"runtime", QJsonObject{}}, {"effective_config", QJsonObject{}}, {"artifacts", artifacts},
        {"terminal_outcome", QJsonObject{{"status", "completed"}, {"code", "completed"}, {"message", "fixture"}, {"exit_code", 0}, {"details", QJsonArray{}}}}};
    return Write(Path(root, "run_manifest.json"), Encode(manifest));
}

bool Replace(QJsonArray& artifacts, const QString& id, const QByteArray& bytes)
{
    for (qsizetype index = 0; index < artifacts.size(); ++index) {
        auto record = artifacts[index].toObject();
        if (record.value("id").toString() != id) continue;
        record.insert("size_bytes", bytes.size()); record.insert("sha256", Hash(bytes)); artifacts[index] = record; return true;
    }
    return false;
}

bool Rebind(const QString& root, QJsonArray& artifacts, const QString& artifactId, const QByteArray& bytes)
{
    const QString relative = artifactId == "solver_root_depth" ? "provenance/root.depth.f64le" : "provenance/root.valid.u8";
    if (!Write(Path(root, relative), bytes) || !Replace(artifacts, artifactId, bytes)) return false;
    auto descriptor = QJsonDocument::fromJson(Read(Path(root, "provenance/root-grid.json"))).object();
    descriptor.insert(artifactId == "solver_root_depth" ? "depth_sha256" : "valid_sha256", Hash(bytes));
    descriptor.remove("grid_identity"); descriptor.insert("grid_identity", Hash(Encode(descriptor)));
    const QByteArray encoded = Encode(descriptor);
    return Write(Path(root, "provenance/root-grid.json"), encoded) && Replace(artifacts, "solver_grid_provenance", encoded) && Terminal(root, artifacts);
}
}

class SolverGridProvenanceTests final : public QObject
{
    Q_OBJECT
private slots:
    void exactRootRoundTripIsIndependentOfSourceLifetime();
    void identityIncludesNumericsRegistrationAndMasks();
    void corruptOrSemanticallyInvalidPayloadIsRejected_data();
    void corruptOrSemanticallyInvalidPayloadIsRejected();
    void cancellationBudgetAndMissingLedgerPreserveCaller();
    void decodedBathymetryMustMatchTheBoundRootDepth();
};

void SolverGridProvenanceTests::exactRootRoundTripIsIndependentOfSourceLifetime()
{
    QTemporaryDir directory;
    QJsonArray artifacts;
    SolverGridProvenance original;
    QString error;
    {
        Input input;
        QVERIFY2(SolverGridProvenance::write(directory.path(), input.root, "EPSG:32654", "MSL", artifacts, original, &error), qPrintable(error));
        QCOMPARE(Read(Path(directory.path(), "provenance/root.depth.f64le")).left(8), QByteArray::fromHex("0000000000000080"));
        input.depth.fill(999.0); input.valid.fill(0);
    }
    const std::vector<std::uint8_t> expectedMask{1, 0, 1, 1, 1, 1};
    const auto writtenMask = original.validMask();
    QVERIFY(writtenMask);
    QVERIFY(*writtenMask == expectedMask);
    QVERIFY(Terminal(directory.path(), artifacts));
    const auto manifest = TerminalRunManifest::load(directory.path(), "provenance-fixture");
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    SolverGridProvenance admitted;
    QVERIFY2(SolverGridProvenance::load(manifest, admitted, &error), qPrintable(error));
    QVERIFY(admitted.isValid()); QCOMPARE(admitted.gridIdentity(), original.gridIdentity());
    QCOMPARE(admitted.rows(), quint64{2}); QCOMPARE(admitted.columns(), quint64{3});
    QCOMPARE(admitted.spacingX(), 0.5); QCOMPARE(admitted.spacingY(), 2.5);
    QCOMPARE(admitted.xllCorner(), 100.125);
    QCOMPARE(std::bit_cast<quint64>(admitted.yllCorner()), std::bit_cast<quint64>(-0.0));
    QCOMPARE(admitted.horizontalCrs(), QStringLiteral("EPSG:32654")); QCOMPARE(admitted.verticalDatum(), QStringLiteral("MSL"));
    QCOMPARE(admitted.orientation(), QStringLiteral("north_to_south"));
    QCOMPARE(admitted.bytesWritten(), original.bytesWritten());
    const auto verifiedMask = admitted.validMask();
    QVERIFY(verifiedMask);
    QVERIFY(*verifiedMask == expectedMask);
    QVERIFY(verifiedMask != writtenMask);
    original = {};
    admitted = {};
    QVERIFY(QFile::remove(Path(directory.path(), "provenance/root-grid.json")));
    QVERIFY(QFile::remove(Path(directory.path(), "provenance/root.depth.f64le")));
    QVERIFY(QFile::remove(Path(directory.path(), "provenance/root.valid.u8")));
    QVERIFY(*writtenMask == expectedMask);
    QVERIFY(*verifiedMask == expectedMask);
}

void SolverGridProvenanceTests::identityIncludesNumericsRegistrationAndMasks()
{
    QString first;
    QSet<QString> identities;
    for (int variant = 0; variant < 7; ++variant) {
        QTemporaryDir directory;
        Input current;
        QString crs = QStringLiteral("EPSG:32654"), datum = QStringLiteral("MSL");
        if (variant == 1) current.root.id = {"different-source-and-run", 24};
        if (variant == 2) current.root.xll_corner += 1;
        if (variant == 3) current.root.spacing_y += 0.25;
        if (variant == 4) current.depth[2] += 1;
        if (variant == 5) current.valid[1] = 1;
        if (variant == 6) datum = QStringLiteral("ellipsoid");
        QJsonArray artifacts; SolverGridProvenance value; QString error;
        QVERIFY2(SolverGridProvenance::write(directory.path(), current.root, crs, datum, artifacts, value, &error), qPrintable(error));
        if (variant == 0) first = value.gridIdentity();
        if (variant <= 1) QCOMPARE(value.gridIdentity(), first);
        else { QVERIFY(value.gridIdentity() != first); QVERIFY(!identities.contains(value.gridIdentity())); }
        identities.insert(value.gridIdentity());
    }
    QCOMPARE(identities.size(), qsizetype{6});
}

void SolverGridProvenanceTests::corruptOrSemanticallyInvalidPayloadIsRejected_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"changed-depth", "truncated", "nonfinite-rebound", "mask-rebound", "registration-rebound", "identity-rebound"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}

void SolverGridProvenanceTests::corruptOrSemanticallyInvalidPayloadIsRejected()
{
    QFETCH(QString, fault);
    QTemporaryDir directory; Input input; QJsonArray artifacts; SolverGridProvenance value; QString error;
    QVERIFY(SolverGridProvenance::write(directory.path(), input.root, "EPSG:32654", "MSL", artifacts, value, &error));
    QVERIFY(Terminal(directory.path(), artifacts));
    const QString originalIdentity = value.gridIdentity();
    const auto originalMask = value.validMask();
    if (fault == "changed-depth" || fault == "truncated" || fault == "nonfinite-rebound") {
        auto bytes = Read(Path(directory.path(), "provenance/root.depth.f64le"));
        if (fault == "truncated") bytes.chop(1);
        else if (fault == "changed-depth") bytes[0] = 1;
        else qToLittleEndian<quint64>(std::bit_cast<quint64>(std::numeric_limits<double>::quiet_NaN()), bytes.data());
        if (fault == "nonfinite-rebound") QVERIFY(Rebind(directory.path(), artifacts, "solver_root_depth", bytes));
        else QVERIFY(Write(Path(directory.path(), "provenance/root.depth.f64le"), bytes));
    } else if (fault == "mask-rebound") {
        auto bytes = Read(Path(directory.path(), "provenance/root.valid.u8")); bytes[0] = 2;
        QVERIFY(Rebind(directory.path(), artifacts, "solver_root_valid", bytes));
    } else {
        auto descriptor = QJsonDocument::fromJson(Read(Path(directory.path(), "provenance/root-grid.json"))).object();
        descriptor.insert(fault == "registration-rebound" ? "spacing_y_f64le" : "grid_identity", QStringLiteral("0000000000000000"));
        const auto bytes = Encode(descriptor);
        QVERIFY(Write(Path(directory.path(), "provenance/root-grid.json"), bytes));
        QVERIFY(Replace(artifacts, "solver_grid_provenance", bytes)); QVERIFY(Terminal(directory.path(), artifacts));
    }
    const auto manifest = TerminalRunManifest::load(directory.path(), "provenance-fixture", ManifestVerification::ContractOnly);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QVERIFY(!SolverGridProvenance::load(manifest, value, &error));
    QVERIFY(!error.isEmpty()); QCOMPARE(value.gridIdentity(), originalIdentity);
    QCOMPARE(value.validMask(), originalMask);
    QCOMPARE(originalMask->at(0), std::uint8_t{1});
}

void SolverGridProvenanceTests::cancellationBudgetAndMissingLedgerPreserveCaller()
{
    QTemporaryDir directory; Input input; QJsonArray artifacts; SolverGridProvenance value; QString error;
    QVERIFY(SolverGridProvenance::write(directory.path(), input.root, "local", "MSL", artifacts, value, &error));
    QVERIFY(Terminal(directory.path(), artifacts)); const auto saved = value.gridIdentity();
    const auto manifest = TerminalRunManifest::load(directory.path(), "provenance-fixture");
    const auto originalMask = value.validMask();
    const LoadControl cancelled{[] { return true; }, {}};
    QVERIFY(!SolverGridProvenance::load(manifest, value, &error, cancelled)); QCOMPARE(value.gridIdentity(), saved);
    QCOMPARE(value.validMask(), originalMask);
    bool stop = false;
    const LoadControl during{[&] { return stop; }, [&](const LoadProgress&) { stop = true; }};
    QVERIFY(!SolverGridProvenance::load(manifest, value, &error, during)); QVERIFY(stop); QCOMPARE(value.gridIdentity(), saved);
    QCOMPARE(value.validMask(), originalMask);
    bool maskCancelled = false;
    const LoadControl duringMask{[&] { return maskCancelled; }, [&](const LoadProgress& progress) {
        if (progress.item == Path(directory.path(), "provenance/root.valid.u8")) maskCancelled = true;
    }};
    QVERIFY(!SolverGridProvenance::load(manifest, value, &error, duringMask));
    QVERIFY(maskCancelled); QCOMPARE(value.validMask(), originalMask);
    QCOMPARE(value.gridIdentity(), saved);
    QTemporaryDir budget;
    QJsonArray unchanged{QJsonObject{{"keep", true}}};
    QVERIFY(!SolverGridProvenance::write(budget.path(), input.root, "local", "MSL", unchanged, value, &error, {}, 1));
    QCOMPARE(unchanged.size(), qsizetype{1}); QCOMPARE(value.gridIdentity(), saved);
    QCOMPARE(value.validMask(), originalMask);
    for (qsizetype index = artifacts.size(); index > 0; --index)
        if (artifacts[index - 1].toObject().value("id").toString() == "solver_root_valid") artifacts.removeAt(index - 1);
    QVERIFY(Terminal(directory.path(), artifacts));
    const auto incomplete = TerminalRunManifest::load(directory.path(), "provenance-fixture");
    QVERIFY(incomplete.isValid()); QVERIFY(!SolverGridProvenance::load(incomplete, value, &error)); QCOMPARE(value.gridIdentity(), saved);
}

void SolverGridProvenanceTests::decodedBathymetryMustMatchTheBoundRootDepth()
{
    QTemporaryDir directory; Input input; QJsonArray artifacts; SolverGridProvenance value; QString error;
    QVERIFY(SolverGridProvenance::write(directory.path(), input.root, "local", "MSL", artifacts, value, &error));
    QVERIFY(Terminal(directory.path(), artifacts));
    const auto manifest = TerminalRunManifest::load(directory.path(), "provenance-fixture");
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    std::vector<double> exact(input.depth.begin(), input.depth.end());
    QVERIFY2(value.verifyDepth(manifest, exact, &error), qPrintable(error));
    exact[0] = 0.0; // A text raster may normalize negative zero.
    QVERIFY2(value.verifyDepth(manifest, exact, &error), qPrintable(error));
    auto wrong = exact; wrong[2] += 1;
    QVERIFY(!value.verifyDepth(manifest, wrong, &error)); QVERIFY(error.contains("differs"));
    wrong = exact; wrong.pop_back();
    QVERIFY(!value.verifyDepth(manifest, wrong, &error)); QVERIFY(error.contains("shape"));
    const LoadControl before{[] { return true; }, {}};
    QVERIFY(!value.verifyDepth(manifest, exact, &error, before)); QVERIFY(error.contains("cancelled"));
    bool stop = false;
    const LoadControl during{[&] { return stop; }, [&](const LoadProgress&) { stop = true; }};
    QVERIFY(!value.verifyDepth(manifest, exact, &error, during)); QVERIFY(stop); QVERIFY(error.contains("cancelled"));
    QVERIFY(value.verifyDepth(manifest, exact, &error));
    // Keep every numerical value equal, but alter the source's negative-zero
    // bit. Source SHA must still be checked after the numeric comparison.
    const QString path = Path(directory.path(), "provenance/root.depth.f64le");
    auto bytes = Read(path); QCOMPARE(bytes.left(8), QByteArray::fromHex("0000000000000080")); bytes[7] = 0;
    QVERIFY(Write(path, bytes));
    QVERIFY(!value.verifyDepth(manifest, exact, &error)); QVERIFY(error.contains("checksum"));
}

QTEST_GUILESS_MAIN(SolverGridProvenanceTests)
#include "SolverGridProvenanceTests.moc"
