#include "ui/ScenarioEditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

namespace {

bool writeConfiguration(const QString& path, const QJsonObject& configuration)
{
    QFile file(path);
    const auto bytes = QJsonDocument(configuration).toJson();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readBytes(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

} // namespace

class ScenarioEditorTests : public QObject
{
    Q_OBJECT
private slots:
    void invalidNumberCannotOverwriteScenario();
    void saveAsEmitsActualCanonicalPath();
    void boundaryAndNestedEditsPreserveOtherSemantics();
    void provenanceEditPreservesAbsentOptionalFields();
    void rasterFormatUpdatesBothContracts();
};

void ScenarioEditorTests::invalidNumberCannotOverwriteScenario()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("scenario.json"));
    QVERIFY(writeConfiguration(path, ScenarioDocument::newCoastalConfiguration()));
    const QByteArray original = readBytes(path);
    ScenarioEditor editor;
    QSignalSpy changed(&editor, &ScenarioEditor::configChanged);
    QString error;
    QVERIFY2(editor.openConfig(path, &error), qPrintable(error));
    QCOMPARE(changed.count(), 1);
    auto* rows = editor.findChild<QLineEdit*>(QStringLiteral("grid.rows"));
    QVERIFY(rows);
    rows->setText(QStringLiteral("invalid number"));
    QVERIFY(QMetaObject::invokeMethod(rows, "editingFinished", Qt::DirectConnection));
    QVERIFY(!editor.hasValidEdits());
    QVERIFY(editor.isDirty());
    QCOMPARE(editor.document().value("grid.rows").toInt(), 6);
    QVERIFY(!editor.saveConfig(path, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(readBytes(path), original);
    QCOMPARE(changed.count(), 1);
    rows->setText(QStringLiteral("10"));
    QVERIFY(QMetaObject::invokeMethod(rows, "editingFinished", Qt::DirectConnection));
    QVERIFY(editor.hasValidEdits());
    QVERIFY2(editor.saveConfig(path, &error), qPrintable(error));
    QCOMPARE(changed.count(), 2);
    QVERIFY(!editor.isDirty());
    ScenarioDocument saved;
    QVERIFY(saved.load(path));
    QCOMPARE(saved.value("grid.rows").toInt(), 10);
    QVERIFY(editor.prepareForClose());
}

void ScenarioEditorTests::saveAsEmitsActualCanonicalPath()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString source = directory.filePath(QStringLiteral("original.json"));
    const QString destination = directory.filePath(QStringLiteral("edited.json"));
    QVERIFY(writeConfiguration(source, ScenarioDocument::newCoastalConfiguration()));
    const QByteArray original = readBytes(source);
    ScenarioEditor editor;
    QVERIFY(editor.openConfig(source));
    QSignalSpy changed(&editor, &ScenarioEditor::configChanged);
    auto* step = editor.findChild<QLineEdit*>(QStringLiteral("time.step_seconds"));
    QVERIFY(step);
    step->setText(QStringLiteral("0.025"));
    QVERIFY(QMetaObject::invokeMethod(step, "editingFinished", Qt::DirectConnection));
    QCOMPARE(editor.document().value("time.step_seconds").toDouble(), 0.025);
    QVERIFY(editor.saveConfig(destination));
    QCOMPARE(editor.configPath(), destination);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.front().front().toString(), destination);
    QCOMPARE(readBytes(source), original);
    ScenarioDocument saved;
    QVERIFY(saved.load(destination));
    QCOMPARE(saved.value("time.step_seconds").toDouble(), 0.025);
}

void ScenarioEditorTests::boundaryAndNestedEditsPreserveOtherSemantics()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto configuration = ScenarioDocument::newCoastalConfiguration();
    configuration.insert("metadata", QJsonObject{{"campaign", "retained"}, {"notes", "operator evidence"}});
    const QJsonObject solver = configuration.value("solver").toObject();
    const QJsonValue sources = configuration.value("sources");
    const QString path = directory.filePath(QStringLiteral("scenario.json"));
    QVERIFY(writeConfiguration(path, configuration));
    ScenarioEditor editor;
    QVERIFY(editor.openConfig(path));
    auto* boundary = editor.findChild<QComboBox*>(QStringLiteral("domain.boundary_model"));
    auto* intermediate = editor.findChild<QComboBox*>(QStringLiteral("domain.intermediate_boundary_model"));
    auto* patch = editor.findChild<QCheckBox*>(QStringLiteral("coastal_patch.enabled"));
    QVERIFY(boundary);
    QVERIFY(intermediate);
    QVERIFY(patch);
    boundary->setCurrentText(QStringLiteral("absorbing"));
    intermediate->setCurrentText(QStringLiteral("absorbing"));
    patch->setChecked(true);
    QCOMPARE(editor.document().value("domain.boundary_model").toString(), QStringLiteral("absorbing"));
    QCOMPARE(editor.document().value("domain.intermediate_boundary_model").toString(), QStringLiteral("absorbing"));
    QCOMPARE(editor.document().value("coastal_patch.model").toString(), QStringLiteral("vertical_coastal_patch_v1"));
    QCOMPARE(editor.document().value("resources.subgrids").toInt(), 2);
    QCOMPARE(editor.document().value("solver").toObject(), solver);
    QCOMPARE(editor.document().value("sources"), sources);
    QCOMPARE(editor.document().value("metadata"), configuration.value("metadata"));
    QVERIFY(editor.saveConfig(path));
    ScenarioDocument saved;
    QVERIFY(saved.load(path));
    QCOMPARE(saved.value("coastal_patch.refinement_ratio").toInt(), 2);
    QCOMPARE(saved.value("metadata"), configuration.value("metadata"));
}

void ScenarioEditorTests::provenanceEditPreservesAbsentOptionalFields()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    QVERIFY(document.setSectionEnabled("coastal_data.roughness", true));
    const QJsonObject source{{"id", "roughness-map"}, {"role", "roughness"}, {"version", "v1"},
        {"license", "old-license"}, {"uri", "urn:roughness:1"}, {"horizontal_crs", "EPSG:32654"},
        {"axis_order", "easting,northing"}};
    QVERIFY(document.setValue("coastal_data.roughness.provenance.sources", QJsonArray{source}));
    const QString path = directory.filePath(QStringLiteral("scenario.json"));
    QVERIFY(document.save(path));
    ScenarioEditor editor;
    QVERIFY(editor.openConfig(path));
    auto* table = editor.findChild<QTableWidget*>(QStringLiteral("roughnessProvenance"));
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 1);
    QVERIFY(table->item(0, 3));
    table->item(0, 3)->setText(QStringLiteral("new-license"));
    const auto edited = editor.document().value("coastal_data.roughness.provenance.sources.0").toObject();
    QCOMPARE(edited.value("license").toString(), QStringLiteral("new-license"));
    QCOMPARE(edited.value("uri"), source.value("uri"));
    QVERIFY(!edited.contains("vertical_datum"));
    QVERIFY(!edited.contains("vertical_units"));
    QVERIFY(!edited.contains("vertical_value_convention"));
    QVERIFY(editor.saveConfig(path));
}

void ScenarioEditorTests::rasterFormatUpdatesBothContracts()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("scenario.json"));
    QVERIFY(writeConfiguration(path, ScenarioDocument::newCoastalConfiguration()));
    ScenarioEditor editor;
    QVERIFY(editor.openConfig(path));
    auto* format = editor.findChild<QComboBox*>(QStringLiteral("coastal_data.topobathymetry.format"));
    QVERIFY(format);
    format->setCurrentText(QStringLiteral("geotiff"));
    QCOMPARE(editor.document().value("coastal_data.topobathymetry.format").toString(), QStringLiteral("geotiff"));
    QCOMPARE(editor.document().value("bathymetry.format").toString(), QStringLiteral("geotiff"));
    QVERIFY(editor.saveConfig(path));
}

QTEST_MAIN(ScenarioEditorTests)
#include "ScenarioEditorTests.moc"
