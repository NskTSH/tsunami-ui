#include "model/ParameterSet.h"
#include "model/ParameterSnapshot.h"
#include "DefaultParametersParser.h"
#include "EllipsoidalSource.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QDir>
#include <QProcess>
#include <QProcessEnvironment>
#include <QtTest>
#include <limits>
#include <locale>
#include <sstream>

namespace {

bool WriteBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray ReadBytes(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

QJsonObject EditedSnapshot()
{
    auto snapshot = DefaultParameterSnapshot();
    snapshot.insert("delta_t", 0.12345678901234566);
    snapshot.insert("timesteps", 2301);
    snapshot.insert("num_threads", 3);
    snapshot.insert("num_subgrids", 7);
    snapshot.insert("boundary_exchange_type", -1);
    snapshot.insert("hat_boundary_exchange_type", 6);
    snapshot.insert("delta_x_type", 1);
    snapshot.insert("delta_x_step", 1234.5678901234567);
    snapshot.insert("delta_y_type", 1);
    snapshot.insert("delta_y_step", 2345.6789012345678);
    snapshot.insert("generation_type", "0");
    snapshot.insert("input_bathymetry_generation_type", 0);
    snapshot.insert("input_bathymetry_type", 0);
    snapshot.insert("minimum_depth_to_calculate", 0.012345678901234567);
    snapshot.insert("coord_system", "Spherical");
    snapshot.insert("sources", QJsonArray{
        QJsonObject{{"name", "Named_wave"}, {"type", 0}, {"center_x", -123.12345678901234},
                    {"center_y", 43.987654321098766}, {"radius1", 0.12345678901234566},
                    {"radius2", 7654321.123456789}, {"angle", -89.12345678901234}},
        QJsonObject{{"name", QString::fromUtf8("\xD0\x92\xD0\xBE\xD0\xBB\xD0\xBD\xD0\xB0")},
                    {"type", 0}, {"center_x", 2.0}, {"center_y", -3.0},
                    {"radius1", 4.0}, {"radius2", 5.0}, {"angle", 90.0}},
    });
    return snapshot;
}

const QByteArray ValidFile =
    "1.2.0\n0.5 1000 8 8 0 0\n0 1000 0 1000 1 1\n1 1 7\nCartesian\nNamed 0 1 2 3 4 5\n";

} // namespace

class ParameterSetTests : public QObject
{
    Q_OBJECT

private slots:
    void unicodeTemporaryDirectoryImport();
    void coreStreamMatchesFilename_data();
    void coreStreamMatchesFilename();
    void coreStreamReadFailure();
    void defaultsMatchSchema();
    void snapshotRoundTripAllFields();
    void invalidSnapshotIsTransactional_data();
    void invalidSnapshotIsTransactional();
    void malformedImportIsTransactional_data();
    void malformedImportIsTransactional();
    void oversizedImportIsTransactional();
    void parRoundTripPreservesPrecisionAndSourceNames();
    void legacyVersionsRemainReadable_data();
    void legacyVersionsRemainReadable();
    void sphericalImportPreservesZeroSpacing();
    void variableAxisImportPreservesZeroSpacing();
    void unsupportedSourcesAreRejected_data();
    void unsupportedSourcesAreRejected();
    void sourceValidationRejectsInvalidInput_data();
    void sourceValidationRejectsInvalidInput();
    void failedExportPreservesExistingFile();
    void runExportOverridesInputWithoutChangingEditor();
};

void ParameterSetTests::unicodeTemporaryDirectoryImport()
{
    if (qEnvironmentVariableIsSet("TSUNAMI_UI_UNICODE_TEMP_CHILD")) {
        QCOMPARE(QDir::cleanPath(QDir::tempPath()),
            QDir::cleanPath(qEnvironmentVariable("TEMP")));
        ParameterSet parameters;
        QString error;
        QVERIFY2(parameters.loadFromFile(qEnvironmentVariable("TSUNAMI_UI_UNICODE_TEMP_INPUT"), &error),
            qPrintable(error));
        QCOMPARE(parameters.timesteps(), 1000);
        return;
    }
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString temp = root.filePath(QString::fromUtf8("temp-\xE6\xBC\xA2-\xF0\x9F\x8C\x8A"));
    QVERIFY(QDir().mkpath(temp));
    const QString input = QDir(temp).filePath(QString::fromUtf8("\xD0\xBF\xD0\xB0\xD1\x80\xD0\xB0\xD0\xBC\xD0\xB5\xD1\x82\xD1\x80\xD1\x8B.par"));
    QVERIFY(WriteBytes(input, ValidFile));
    const QString report = root.filePath("child-report.txt");
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("TEMP", temp);
    environment.insert("TMP", temp);
    environment.insert("TSUNAMI_UI_UNICODE_TEMP_CHILD", "1");
    environment.insert("TSUNAMI_UI_UNICODE_TEMP_INPUT", input);
    QProcess child;
    child.setProcessEnvironment(environment);
    child.start(QCoreApplication::applicationFilePath(),
        {"unicodeTemporaryDirectoryImport", "-o", report + ",txt"});
    QVERIFY(child.waitForStarted(10000));
    QVERIFY(child.waitForFinished(30000));
    QFile evidence(report);
    QVERIFY(evidence.open(QIODevice::ReadOnly));
    const QByteArray result = evidence.readAll();
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QVERIFY2(child.exitCode() == 0, result.constData());
}

void ParameterSetTests::coreStreamMatchesFilename_data()
{
    QTest::addColumn<QByteArray>("contents");
    QTest::newRow("legacy-unversioned") << QByteArray(
        "0.25 123 3 4 5\n0 10 0 20 1 0\nOld_wave 0 1 2 3 4 5\n");
    QTest::newRow("v110") << QByteArray(
        "1.1.0\n0.25 123 3 7 4 5\n0 10 0 20 0 1\n1 1 0.5\nWave 0 1 2 3 4 5\n");
    QTest::newRow("v120-spherical-two-sources") << QByteArray(
        "# Same grammar through both entry points\n1.2.0\n0.25 123 3 7 4 5\n"
        "0 10 0 20 0 2\n1 1 0.5\nSpherical\nWave 0 1 2 3 4 5\n"
        "\xD0\x92\xD0\xBE\xD0\xBB\xD0\xBD\xD0\xB0 0 -2 3 4 5 -6\n");
}

void ParameterSetTests::coreStreamMatchesFilename()
{
    QFETCH(QByteArray, contents);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("core.par");
    QVERIFY(WriteBytes(path, contents));
    DefaultParametersParser fromFilename;
    // Preserve the existing virtual filename entry point for old consumers.
    IBaseParametersParser& legacyReader = fromFilename;
    legacyReader.Read(QFile::encodeName(path).toStdString());
    std::istringstream input(contents.toStdString());
    input.imbue(std::locale::classic());
    DefaultParametersParser fromStream;
    fromStream.Read(input);
    QCOMPARE(fromStream.GetFormatVersion(), fromFilename.GetFormatVersion());
    QCOMPARE(fromStream.GetDeltaT(), fromFilename.GetDeltaT());
    QCOMPARE(fromStream.GetTimesteps(), fromFilename.GetTimesteps());
    QCOMPARE(fromStream.GetNumThreads(), fromFilename.GetNumThreads());
    QCOMPARE(fromStream.GetNumSubgrids(), fromFilename.GetNumSubgrids());
    QCOMPARE(fromStream.GetBoundaryExchangeType(), fromFilename.GetBoundaryExchangeType());
    QCOMPARE(fromStream.GetHatBoundaryExchangeType(), fromFilename.GetHatBoundaryExchangeType());
    QCOMPARE(fromStream.GetDeltaXType(), fromFilename.GetDeltaXType());
    QCOMPARE(fromStream.GetDeltaXStep(), fromFilename.GetDeltaXStep());
    QCOMPARE(fromStream.GetDeltaYType(), fromFilename.GetDeltaYType());
    QCOMPARE(fromStream.GetDeltaYStep(), fromFilename.GetDeltaYStep());
    QCOMPARE(fromStream.GetGenerationType(), fromFilename.GetGenerationType());
    QCOMPARE(fromStream.GetInputBathymetryGenerationType(), fromFilename.GetInputBathymetryGenerationType());
    QCOMPARE(fromStream.GetInputBathymetryType(), fromFilename.GetInputBathymetryType());
    QCOMPARE(fromStream.GetMinDepthToCalc(), fromFilename.GetMinDepthToCalc());
    QCOMPARE(fromStream.GetCoordSystem(), fromFilename.GetCoordSystem());
    QCOMPARE(fromStream.GetSources().size(), fromFilename.GetSources().size());
    for (std::size_t index = 0; index < fromStream.GetSources().size(); ++index) {
        const auto* expected = dynamic_cast<const EllipsoidalSource*>(fromFilename.GetSources()[index].get());
        const auto* actual = dynamic_cast<const EllipsoidalSource*>(fromStream.GetSources()[index].get());
        QVERIFY(expected && actual);
        QCOMPARE(actual->GetCenterX(), expected->GetCenterX());
        QCOMPARE(actual->GetCenterY(), expected->GetCenterY());
        QCOMPARE(actual->GetRadius1(), expected->GetRadius1());
        QCOMPARE(actual->GetRadius2(), expected->GetRadius2());
        QCOMPARE(actual->GetAngle(), expected->GetAngle());
    }
}

void ParameterSetTests::coreStreamReadFailure()
{
    std::istringstream empty;
    DefaultParametersParser parser;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, parser.Read(empty));
    std::istringstream failed(ValidFile.toStdString());
    failed.setstate(std::ios::badbit);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, parser.Read(failed));
}

void ParameterSetTests::defaultsMatchSchema()
{
    ParameterSet parameters;
    QString error;
    QCOMPARE(parameters.toSnapshot(), DefaultParameterSnapshot());
    QVERIFY2(ValidateParameterSnapshot(parameters.toSnapshot(), &error), qPrintable(error));
}

void ParameterSetTests::snapshotRoundTripAllFields()
{
    ParameterSet parameters;
    QSignalSpy changes(&parameters, &ParameterSet::parameterChanged);
    QString error;
    const auto expected = EditedSnapshot();
    QVERIFY2(parameters.applySnapshot(expected, &error), qPrintable(error));
    QCOMPARE(changes.size(), 1);
    const auto persisted = QJsonDocument::fromJson(QJsonDocument(parameters.toSnapshot()).toJson()).object();
    ParameterSet reopened;
    QVERIFY2(reopened.applySnapshot(persisted, &error), qPrintable(error));
    QCOMPARE(reopened.toSnapshot(), expected);
}

void ParameterSetTests::invalidSnapshotIsTransactional_data()
{
    QTest::addColumn<QJsonObject>("snapshot");
    auto invalid = EditedSnapshot();
    invalid.remove("delta_t");
    QTest::newRow("missing") << invalid;
    invalid = EditedSnapshot(); invalid.insert("unexpected", true);
    QTest::newRow("unknown") << invalid;
    invalid = EditedSnapshot(); invalid.insert("schema_version", 2);
    QTest::newRow("version") << invalid;
    invalid = EditedSnapshot(); invalid.insert("timesteps", 1.5);
    QTest::newRow("fractional-integer") << invalid;
    invalid = EditedSnapshot(); invalid.insert("delta_t", "0.5");
    QTest::newRow("string-number") << invalid;
    invalid = EditedSnapshot(); invalid.insert("delta_t", std::numeric_limits<double>::infinity());
    QTest::newRow("nonfinite") << invalid;
    // A uniform Cartesian axis needs its step (a variable axis may carry 0).
    invalid = EditedSnapshot(); invalid.insert("delta_x_step", 0.0);
    invalid.insert("delta_x_type", 0);
    invalid.insert("coord_system", "Cartesian");
    QTest::newRow("zero-spacing") << invalid;
    invalid = EditedSnapshot(); invalid.insert("minimum_depth_to_calculate", -1.0);
    QTest::newRow("negative-depth") << invalid;
    invalid = EditedSnapshot(); invalid.insert("coord_system", "unknown");
    QTest::newRow("coordinate") << invalid;
    invalid = EditedSnapshot(); invalid.insert("sources", QJsonObject{});
    QTest::newRow("wrong-array") << invalid;
    invalid = EditedSnapshot(); invalid.insert("generation_type", "1\n2");
    QTest::newRow("multiline-generation") << invalid;
}

void ParameterSetTests::invalidSnapshotIsTransactional()
{
    QFETCH(QJsonObject, snapshot);
    ParameterSet parameters;
    QVERIFY(parameters.applySnapshot(EditedSnapshot()));
    QSignalSpy changes(&parameters, &ParameterSet::parameterChanged);
    QString error;
    QVERIFY(!parameters.applySnapshot(snapshot, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(parameters.toSnapshot(), EditedSnapshot());
    QCOMPARE(changes.size(), 0);
}

void ParameterSetTests::malformedImportIsTransactional_data()
{
    QTest::addColumn<QByteArray>("contents");
    QTest::newRow("empty") << QByteArray();
    QTest::newRow("truncated-header") << QByteArray("1.2.0\n0.5 1000\n");
    QTest::newRow("bad-grid-after-valid-header") << QByteArray(ValidFile).replace("0 1000 0 1000", "wrong 1000 0 1000");
    QTest::newRow("trailing-numeric-garbage") << QByteArray(ValidFile).replace("0.5 1000", "0.5bad 1000");
    QTest::newRow("truncated-source") << QByteArray(ValidFile).replace("Named 0 1 2 3 4 5", "Named 0 1 2");
    QTest::newRow("source-nan") << QByteArray(ValidFile).replace("Named 0 1 2 3 4 5", "Named 0 nan 2 3 4 5");
    QTest::newRow("source-negative-radius") << QByteArray(ValidFile).replace("Named 0 1 2 3 4 5", "Named 0 1 2 -3 4 5");
    QTest::newRow("unexpected-source-tail") << QByteArray(ValidFile).append("Ignored 0 1 2 3 4 5\n");
    QTest::newRow("unknown-version") << QByteArray(ValidFile).replace("1.2.0", "9.0.0");
    QTest::newRow("negative-source-count") << QByteArray(ValidFile).replace("0 1000 0 1000 1 1", "0 1000 0 1000 1 -1");
    QTest::newRow("nonascii-whitespace") << QByteArray(ValidFile).replace("Named 0 1 2", "Named 0 1\xC2\xA0" "2");
    QTest::newRow("implicit-subgrid-fallback") << QByteArray(ValidFile).replace("0.5 1000 8 8", "0.5 1000 8 0");
    QTest::newRow("bad-coordinate-after-header") << QByteArray(ValidFile).replace("Cartesian", "Unknown");
}

void ParameterSetTests::malformedImportIsTransactional()
{
    QFETCH(QByteArray, contents);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("corrupt.par");
    QVERIFY(WriteBytes(path, contents));
    ParameterSet parameters;
    QVERIFY(parameters.applySnapshot(EditedSnapshot()));
    QSignalSpy changes(&parameters, &ParameterSet::parameterChanged);
    QString error;
    QVERIFY(!parameters.loadFromFile(path, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(parameters.toSnapshot(), EditedSnapshot());
    QCOMPARE(changes.size(), 0);
}

void ParameterSetTests::oversizedImportIsTransactional()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("oversized.par");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.resize(16 * 1024 * 1024 + 1));
    file.close();
    ParameterSet parameters;
    const auto before = parameters.toSnapshot();
    QString error;
    QVERIFY(!parameters.loadFromFile(path, &error));
    QVERIFY(error.contains("16 MiB"));
    QCOMPARE(parameters.toSnapshot(), before);
}

void ParameterSetTests::parRoundTripPreservesPrecisionAndSourceNames()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QString::fromUtf8("\xD0\xBF\xD0\xB0\xD1\x80.par"));
    ParameterSet parameters;
    QVERIFY(parameters.applySnapshot(EditedSnapshot()));
    QString error;
    QVERIFY2(parameters.saveToFile(path, &error), qPrintable(error));
    QVERIFY(ReadBytes(path).startsWith("1.2.0\n"));
    ParameterSet reopened;
    QVERIFY2(reopened.loadFromFile(path, &error), qPrintable(error));
    QCOMPARE(reopened.toSnapshot(), parameters.toSnapshot());

    // Direct core consumption proves that UI export is a usable .par file.
    const auto corePath = directory.filePath("core.par");
    QVERIFY(parameters.saveToFile(corePath, &error));
    DefaultParametersParser core;
    core.Read(QFile::encodeName(corePath).toStdString());
    QCOMPARE(core.GetFormatVersion(), std::string("1.2.0"));
    QCOMPARE(core.GetDeltaT(), parameters.deltaT());
    QCOMPARE(core.GetDeltaXStep(), parameters.deltaXStep());
    QCOMPARE(core.GetCoordSystem(), CoordSystem::Spherical);
    QCOMPARE(core.GetSources().size(), size_t(2));
    const auto* source = dynamic_cast<const EllipsoidalSource*>(core.GetSources().front().get());
    QVERIFY(source);
    QCOMPARE(source->GetRadius1(), parameters.sources().front().radius1);
}

void ParameterSetTests::legacyVersionsRemainReadable_data()
{
    QTest::addColumn<QByteArray>("contents");
    QTest::addColumn<int>("bathymetryType");
    QTest::newRow("unversioned-v100") << QByteArray("0.5 1000 8 0 0\n0 1000 0 1000 1 0\nNamed 0 1 2 3 4 5\n") << 0;
    const auto old100 = QByteArray("1.0.0\n0.5 1000 8 0 0\n0 1000 0 1000 1 0\n1 1 7\nNamed 0 1 2 3 4 5\n");
    QTest::newRow("versioned-v100") << old100 << 1;
    QTest::newRow("numeric-100") << QByteArray(old100).replace("1.0.0", "100") << 1;
    const auto modern = QByteArray(ValidFile).replace("0 1000 0 1000 1 1", "0 1000 0 1000 0 1");
    QTest::newRow("v110") << QByteArray(modern).replace("1.2.0", "1.1.0").replace("Cartesian\n", "") << 1;
    QTest::newRow("numeric-110") << QByteArray(modern).replace("1.2.0", "110").replace("Cartesian\n", "") << 1;
    QTest::newRow("old-ui-120") << QByteArray(modern).replace("1.2.0", "120") << 1;
    QTest::newRow("comment-whitespace") << QByteArray(modern).replace("Named 0", "\v# Comment\nNamed 0") << 1;
    QTest::newRow("utf8-bom") << QByteArray("\xEF\xBB\xBF") + modern << 1;
}

void ParameterSetTests::legacyVersionsRemainReadable()
{
    QFETCH(QByteArray, contents);
    QFETCH(int, bathymetryType);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("legacy.par");
    QVERIFY(WriteBytes(path, contents));
    ParameterSet parameters;
    QString error;
    QVERIFY2(parameters.loadFromFile(path, &error), qPrintable(error));
    QCOMPARE(parameters.sources().size(), size_t(1));
    QCOMPARE(parameters.sources().front().name, QString("Named"));
    QCOMPARE(parameters.numSubgrids(), 8);
    QCOMPARE(parameters.inputBathymetryType(), bathymetryType);
    QCOMPARE(parameters.generationType(), QString("0"));
}

void ParameterSetTests::sphericalImportPreservesZeroSpacing()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("spherical.par");
    const auto contents = QByteArray(ValidFile).replace("Cartesian", "Spherical")
        .replace("0 1000 0 1000", "0 0 0 0");
    QVERIFY(WriteBytes(path, contents));
    ParameterSet parameters;
    QString error;
    QVERIFY2(parameters.loadFromFile(path, &error), qPrintable(error));
    QCOMPARE(parameters.deltaXStep(), 0.0);
    QCOMPARE(parameters.deltaYStep(), 0.0);
    QVERIFY2(parameters.saveToFile(path, &error), qPrintable(error));
    ParameterSet reopened;
    QVERIFY2(reopened.loadFromFile(path, &error), qPrintable(error));
    QCOMPARE(reopened.toSnapshot(), parameters.toSnapshot());
}

// The Japan Sea files: variable x axis (type 1) with no constant step.
void ParameterSetTests::variableAxisImportPreservesZeroSpacing()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("japan_sea.par");
    QVERIFY(WriteBytes(path, "110\n0.5 18000 16 0 0\n1 0.0 0 462.5 1 1\n1 1 8.0\ns7 0 132.00 36.00 0.148 0.449 -80\n"));
    ParameterSet parameters;
    QString error;
    QVERIFY2(parameters.loadFromFile(path, &error), qPrintable(error));
    QCOMPARE(parameters.deltaXType(), 1);
    QCOMPARE(parameters.deltaXStep(), 0.0);
    QCOMPARE(parameters.deltaYStep(), 462.5);
    QCOMPARE(parameters.coordSystem(), CoordSystem::Cartesian);
}

void ParameterSetTests::unsupportedSourcesAreRejected_data()
{
    QTest::addColumn<int>("type");
    QTest::newRow("point") << 1;
    QTest::newRow("cylindrical") << 2;
    QTest::newRow("rectangular") << 3;
}

void ParameterSetTests::unsupportedSourcesAreRejected()
{
    QFETCH(int, type);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("unsupported.par");
    QVERIFY(WriteBytes(path, QByteArray(ValidFile).replace("Named 0", "Named " + QByteArray::number(type))));
    ParameterSet parameters;
    QString error;
    QVERIFY(!parameters.loadFromFile(path, &error));
    QVERIFY(error.contains("ellipsoidal"));
    parameters.addSource({"Unsupported", type, 1, 2, 3, 4, 5});
    const QByteArray before = ReadBytes(path);
    QVERIFY(!parameters.saveToFile(path, &error));
    QVERIFY(error.contains("ellipsoidal"));
    QCOMPARE(ReadBytes(path), before);
}

void ParameterSetTests::sourceValidationRejectsInvalidInput_data()
{
    QTest::addColumn<QString>("field");
    QTest::addColumn<QJsonValue>("value");
    QTest::newRow("empty-name") << QString("name") << QJsonValue("");
    QTest::newRow("whitespace-name") << QString("name") << QJsonValue("Two names");
    QTest::newRow("comment-name") << QString("name") << QJsonValue("#ignored");
    QTest::newRow("zero-radius") << QString("radius1") << QJsonValue(0.0);
    QTest::newRow("negative-radius") << QString("radius2") << QJsonValue(-1.0);
    QTest::newRow("string-coordinate") << QString("center_x") << QJsonValue("1");
    QTest::newRow("nan-angle") << QString("angle") << QJsonValue(std::numeric_limits<double>::quiet_NaN());
}

void ParameterSetTests::sourceValidationRejectsInvalidInput()
{
    QFETCH(QString, field);
    QFETCH(QJsonValue, value);
    auto snapshot = EditedSnapshot();
    auto source = snapshot.value("sources").toArray().first().toObject();
    source.insert(field, value);
    snapshot.insert("sources", QJsonArray{source});
    QString error;
    QVERIFY(!ValidateParameterSnapshot(snapshot, &error));
    QVERIFY(!error.isEmpty());
}

void ParameterSetTests::failedExportPreservesExistingFile()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("preserved.par");
    QVERIFY(WriteBytes(path, ValidFile));
    ParameterSet parameters;
    parameters.setDeltaT(std::numeric_limits<double>::quiet_NaN());
    QString error;
    QVERIFY(!parameters.saveToFile(path, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(ReadBytes(path), ValidFile);
    parameters.setDeltaT(0.5);
    QVERIFY(!parameters.saveToFile(directory.filePath("missing/parameters.par"), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!parameters.saveToFile(directory.path(), &error));
    QVERIFY(!error.isEmpty());
}

void ParameterSetTests::runExportOverridesInputWithoutChangingEditor()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ParameterSet parameters;
    QVERIFY(parameters.applySnapshot(EditedSnapshot()));
    const auto before = parameters.toSnapshot();
    QSignalSpy changes(&parameters, &ParameterSet::parameterChanged);
    QString error;
    const auto path = directory.filePath("run.par");
    QVERIFY2(parameters.saveRunFile(path, 1, &error), qPrintable(error));
    QCOMPARE(parameters.toSnapshot(), before);
    QCOMPARE(changes.size(), 0);
    ParameterSet run;
    QVERIFY2(run.loadFromFile(path, &error), qPrintable(error));
    auto expected = before;
    expected.insert("input_bathymetry_generation_type", 1);
    expected.insert("input_bathymetry_type", 1);
    QCOMPARE(run.toSnapshot(), expected);
}

QTEST_GUILESS_MAIN(ParameterSetTests)
#include "ParameterSetTests.moc"
