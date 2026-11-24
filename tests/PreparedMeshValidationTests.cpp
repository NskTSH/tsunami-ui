#include "model/PreparedMeshValidation.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

namespace {
const QByteArray CanonicalMesh =
    "$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$PhysicalNames\n5\n"
    "1 1 \"bottom\"\n1 2 \"right\"\n1 3 \"top\"\n1 4 \"left\"\n2 5 \"domain\"\n"
    "$EndPhysicalNames\n$Nodes\n6\n1 10 20 0\n2 11 20 0\n3 12 20 0\n"
    "4 10 21 0\n5 11 21 0\n6 12 21 0\n$EndNodes\n$Elements\n10\n"
    "1 1 2 1 1 1 2\n2 1 2 1 1 2 3\n3 1 2 2 2 3 6\n"
    "4 1 2 3 3 5 6\n5 1 2 3 3 4 5\n6 1 2 4 4 1 4\n"
    "7 2 2 5 5 1 2 4\n8 2 2 5 5 2 5 4\n"
    "9 2 2 5 5 2 3 5\n10 2 2 5 5 3 6 5\n$EndElements\n";

QString sha256(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QJsonObject metadata(const QByteArray& bytes)
{
    return {{"path", "mesh.msh"}, {"sha256", sha256(bytes)}, {"node_count", 6},
        {"triangle_count", 4}, {"boundary_edge_count", 6}, {"min_area", 0.5}};
}

bool write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
} // namespace

class PreparedMeshValidationTests final : public QObject
{
    Q_OBJECT
private slots:
    void acceptsCompleteLatticeAndUnicodePath();
    void rejectsMalformedMeshEvenWithMatchingHash_data();
    void rejectsMalformedMeshEvenWithMatchingHash();
    void verifiesMetadataAndDigest();
    void cancellationDuringParsing();
};

void PreparedMeshValidationTests::acceptsCompleteLatticeAndUnicodePath()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QString::fromUtf8("меш-日本.msh"));
    QVERIFY(write(path, CanonicalMesh));
    QString error;
    QVERIFY2(validatePreparedMesh(path, metadata(CanonicalMesh), 1, 2, 10, 20, 1, &error), qPrintable(error));
    QByteArray crlf = CanonicalMesh;
    crlf.replace("\n", "\r\n");
    QVERIFY(write(path, crlf));
    QVERIFY2(validatePreparedMesh(path, metadata(crlf), 1, 2, 10, 20, 1, &error), qPrintable(error));
}

void PreparedMeshValidationTests::rejectsMalformedMeshEvenWithMatchingHash_data()
{
    QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("header-only") << QByteArray("$MeshFormat\n2.2 0 8\n$EndMeshFormat\n");
    const auto changed = [](const QByteArray& from, const QByteArray& to) {
        QByteArray bytes = CanonicalMesh;
        bytes.replace(from, to);
        return bytes;
    };
    QTest::newRow("node-displaced") << changed("2 11 20 0\n", "2 11.1 20 0\n");
    QTest::newRow("node-z-not-zero") << changed("2 11 20 0\n", "2 11 20 0.1\n");
    QTest::newRow("node-duplicate-id") << changed("2 11 20 0\n", "1 11 20 0\n");
    QTest::newRow("node-nonfinite") << changed("2 11 20 0\n", "2 nan 20 0\n");
    QTest::newRow("cw-triangle") << changed("7 2 2 5 5 1 2 4\n", "7 2 2 5 5 1 4 2\n");
    QTest::newRow("duplicate-triangle") << changed("8 2 2 5 5 2 5 4\n", "8 2 2 5 5 1 2 4\n");
    QTest::newRow("missing-triangle") << changed("8 2 2 5 5 2 5 4\n", "");
    QTest::newRow("out-of-range-node") << changed("7 2 2 5 5 1 2 4\n", "7 2 2 5 5 1 2 7\n");
    QTest::newRow("incorrect-boundary-tag") << changed("1 1 2 1 1 1 2\n", "1 1 2 3 3 1 2\n");
    QTest::newRow("duplicate-boundary") << changed("2 1 2 1 1 2 3\n", "2 1 2 1 1 1 2\n");
    QTest::newRow("diagonal-boundary") << changed("1 1 2 1 1 1 2\n", "1 1 2 1 1 1 5\n");
    QTest::newRow("overlong-token") << changed("1 10 20 0\n", "1 " + QByteArray(257, '1') + " 20 0\n");
    QTest::newRow("wrong-format") << changed("2.2 0 8", "4.1 0 8");
    QTest::newRow("trailing-payload") << (CanonicalMesh + "unexpected\n");
}

void PreparedMeshValidationTests::rejectsMalformedMeshEvenWithMatchingHash()
{
    QFETCH(QByteArray, bytes);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("mesh.msh"));
    QVERIFY(write(path, bytes));
    QString error;
    QVERIFY(!validatePreparedMesh(path, metadata(bytes), 1, 2, 10, 20, 1, &error));
    QVERIFY(!error.isEmpty());
}

void PreparedMeshValidationTests::verifiesMetadataAndDigest()
{
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("mesh.msh"));
    QVERIFY(write(path, CanonicalMesh));
    QString error;
    auto description = metadata(CanonicalMesh);
    description.insert("sha256", QString(64, QLatin1Char('0')));
    QVERIFY(!validatePreparedMesh(path, description, 1, 2, 10, 20, 1, &error));
    QVERIFY(error.contains("SHA-256"));
    description = metadata(CanonicalMesh);
    description.insert("node_count", 7);
    QVERIFY(!validatePreparedMesh(path, description, 1, 2, 10, 20, 1));
    description = metadata(CanonicalMesh);
    description.insert("min_area", 0.25);
    QVERIFY(!validatePreparedMesh(path, description, 1, 2, 10, 20, 1));
    QVERIFY(!validatePreparedMesh(path, metadata(CanonicalMesh), 1, 2, 10.1, 20, 1));
    QVERIFY(!validatePreparedMesh(path, metadata(CanonicalMesh), 1000001, 2, 10, 20, 1));
}

void PreparedMeshValidationTests::cancellationDuringParsing()
{
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("mesh.msh"));
    QVERIFY(write(path, CanonicalMesh));
    bool cancelled = false;
    LoadControl control;
    control.cancelled = [&] { return cancelled; };
    control.progress = [&](const LoadProgress& progress) {
        if (progress.phase == QLatin1String("Validating prepared mesh nodes")) cancelled = true;
    };
    QString error;
    QVERIFY(!validatePreparedMesh(path, metadata(CanonicalMesh), 1, 2, 10, 20, 1, &error, control));
    QVERIFY(error.contains("cancelled"));
}

QTEST_APPLESS_MAIN(PreparedMeshValidationTests)
#include "PreparedMeshValidationTests.moc"
