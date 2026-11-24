#include "model/ScenarioDocument.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

namespace {
QJsonValue Nested(int containers)
{
    QJsonValue value("leaf");
    for (int index = 0; index < containers; ++index) value = QJsonObject{{"n", value}};
    return value;
}
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
}

class ScenarioShapeContractTests : public QObject
{
    Q_OBJECT
private slots:
    void directTypedDeepEditRejectsBeforeSourceRetention();
    void rawNearParserLimitLoadRejectsTransactionally();
    void directBoundarySaveLoadRetainsUnknownEscapedMetadata();
};

void ScenarioShapeContractTests::directTypedDeepEditRejectsBeforeSourceRetention()
{
    ScenarioDocument document; auto canonical = ScenarioDocument::newCoastalConfiguration(); QString error;
    QVERIFY2(document.setConfiguration(canonical, &error), qPrintable(error));
    const auto before = document.configuration(); const bool dirty = document.isDirty();
    canonical.insert("provider_unknown", Nested(1500));
    // No serialization of the rejected typed input in this test or call path.
    QVERIFY(!document.setConfiguration(canonical, &error)); QVERIFY(error.contains("depth"));
    QCOMPARE(document.configuration(), before); QCOMPARE(document.isDirty(), dirty); QVERIFY(document.filePath().isEmpty());
    QVERIFY(!ScenarioDocument::validateStructure(canonical).isEmpty());
}

void ScenarioShapeContractTests::rawNearParserLimitLoadRejectsTransactionally()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    const auto before = document.configuration(); auto canonical = before; canonical.insert("provider_unknown", "RAW_MARKER_D1C8");
    QByteArray bytes = QJsonDocument(canonical).toJson(QJsonDocument::Compact); QByteArray nested;
    for (int index = 0; index < 1022; ++index) nested += "{\"n\":";
    nested += "0"; nested += QByteArray(1022, '}'); bytes.replace("\"RAW_MARKER_D1C8\"", nested);
    QJsonParseError parsed; QVERIFY(!QJsonDocument::fromJson(bytes, &parsed).isNull()); QCOMPARE(parsed.error, QJsonParseError::NoError);
    const auto path = directory.filePath(QStringLiteral("deep-сценарий.json")); QVERIFY(Write(path, bytes)); QString error;
    QVERIFY(!document.load(path, &error)); QVERIFY(error.contains("depth"));
    QCOMPARE(document.configuration(), before); QVERIFY(document.filePath().isEmpty()); QVERIFY(document.isDirty());
}

void ScenarioShapeContractTests::directBoundarySaveLoadRetainsUnknownEscapedMetadata()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); auto canonical = ScenarioDocument::newCoastalConfiguration();
    canonical.insert("provider_unknown", Nested(59));
    const QString escaped = QStringLiteral("line\n\t") + QChar(0) + QStringLiteral("tail"); canonical.insert("escaped", escaped);
    ScenarioDocument document; QString error; QVERIFY2(document.setConfiguration(canonical, &error), qPrintable(error));
    const auto path = directory.filePath(QStringLiteral("boundary-сценарий.json")); QVERIFY2(document.save(path, &error), qPrintable(error));
    QVERIFY(!document.isDirty()); ScenarioDocument restored; QVERIFY2(restored.load(path, &error), qPrintable(error));
    QCOMPARE(restored.configuration(), canonical); QCOMPARE(restored.configuration().value("escaped").toString(), escaped);
    canonical.insert("provider_unknown", Nested(60));
    QVERIFY(!restored.setConfiguration(canonical, &error)); QVERIFY(error.contains("depth"));
    ScenarioDocument disk; QVERIFY(disk.load(path)); QCOMPARE(disk.configuration(), document.configuration());
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("NskTshScenarioShapeTests"));
    QCoreApplication::setApplicationName(QStringLiteral("ScenarioShape-") + QUuid::createUuid().toString(QUuid::Id128));
    QStandardPaths::setTestModeEnabled(true); QSettings::setDefaultFormat(QSettings::IniFormat);
    ScenarioShapeContractTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "ScenarioShapeContractTests.moc"
