#include "io/Hdf5Raster.h"
#include "model/ParameterSnapshot.h"
#include "model/ProjectStorage.h"
#include "model/RasterSource.h"
#include "model/SolverGridProvenance.h"
#include "model/SolverInputSnapshot.h"
#include "model/SolverRunStore.h"
#include "solver/PreparedSolverInput.h"
#include "solver/SolverRunJob.h"
#include "ui/DomainBuilderWidget.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <array>
#include <atomic>
#include <bit>

#ifndef NSKTSH_TEST_SOLVER_VALID
#error NSKTSH_TEST_SOLVER_VALID must name the compiled example DLL
#endif

namespace {
const QByteArray Terrain("ncols 2\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -9999\n3 -4\n");

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

RasterImportOptions RegisteredElevations()
{
    RasterImportOptions options;
    options.verticalConvention = QStringLiteral("positive_up");
    options.registrationEnabled = true;
    options.xllCorner = 100; options.yllCorner = 200; options.cellSize = 5;
    options.noDataEnabled = true; options.noDataValue = -9999;
    return options;
}

ModelDraft Draft(const QString& source, const RasterImportOptions& options)
{
    // Obtain the complete versioned authoring state, including the runup and
    // hierarchy defaults, rather than fabricating a partial domain document.
    DomainBuilderWidget builder;
    ModelDraft draft;
    draft.domainPreparation = builder.draftState();
    draft.domainPreparation.insert("source_path", source);
    draft.domainPreparation.insert("output_directory", QString());
    draft.domainPreparation.insert("raster_import", options.toJson());
    draft.rfProfile.projectStage = QStringLiteral("Raster import history fixture");
    return draft;
}

SolverRunOptions JobOptions(const QTemporaryDir& root, const QString& id, const QString& source)
{
    SolverRunOptions options;
    options.applicationDataDirectory = root.path();
    options.parameterSnapshot = DefaultParameterSnapshot();
    options.parameterSnapshot.insert("timesteps", 2);
    options.parameterSnapshot.insert("delta_t", 0.25);
    options.bathymetryPath = source;
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID);
    options.requiredSolverId = QStringLiteral("sdk-example");
    options.requiredSolverVersion = QStringLiteral("1.0.0");
    options.runId = id;
    options.packageDirectory = root.filePath("runs/" + id);
    options.rasterImport = RegisteredElevations();
    options.modelDraft = Draft(source, options.rasterImport);
    return options;
}

bool SameGrid(const nsktsh_solver_grid_v1& first, const nsktsh_solver_grid_v1& second)
{
    if (first.rows != second.rows || first.columns != second.columns || first.value_count != second.value_count ||
        first.xll_corner != second.xll_corner || first.yll_corner != second.yll_corner ||
        first.spacing_x != second.spacing_x || first.spacing_y != second.spacing_y) return false;
    for (uint64_t index = 0; index < first.value_count; ++index)
        if (std::bit_cast<quint64>(first.depth[index]) != std::bit_cast<quint64>(second.depth[index]) ||
            first.valid[index] != second.valid[index]) return false;
    return true;
}

QJsonObject Coordinates(const PreparedSolverInput& input)
{
    return {{"georeferenced", input.isGeoreferenced()}, {"horizontal_crs", input.horizontalCrs()},
        {"vertical_datum", input.verticalDatum()}, {"horizontal_units", "m"}, {"vertical_units", "m"}};
}
}

class RasterSolverInputTests final : public QObject
{
    Q_OBJECT
private slots:
    void normalizedSourcesProduceIdenticalAbiAndNumericIdentity_data();
    void normalizedSourcesProduceIdenticalAbiAndNumericIdentity();
    void unregisteredMaskAndLegacySentinelRemainDistinct();
    void explicitRegistrationOverridesParameterSpacing();
    void authoritativeHdf5ConventionRejectsConflicts();
    void sourceAndNumericBudgetsAreIndependent();
    void cancellationPreservesExistingOwnedInput();
    void numericalSnapshotSurvivesSourceRemoval();
    void nondefaultInterpretationSurvivesOwnedHistoryAndRepeat();
    void missingOrContradictoryHistoryInterpretationFails_data();
    void missingOrContradictoryHistoryInterpretationFails();
};

void RasterSolverInputTests::normalizedSourcesProduceIdenticalAbiAndNumericIdentity_data()
{
    QTest::addColumn<QString>("format");
    for (const auto* format : {"asc-corner", "asc-center", "z-depth", "z-elevation", "hdf5-depth", "hdf5-elevation"})
        QTest::newRow(format) << QString::fromLatin1(format);
}

void RasterSolverInputTests::normalizedSourcesProduceIdenticalAbiAndNumericIdentity()
{
    QFETCH(QString, format);
    QTemporaryDir root;
    const QString baselinePath = root.filePath("baseline.asc");
    QVERIFY(Write(baselinePath, Terrain));
    QString error;
    const auto baseline = PreparedSolverInput::prepare(DefaultParameterSnapshot(), baselinePath, {}, &error);
    QVERIFY2(baseline, qPrintable(error));
    QString path;
    RasterImportOptions options;
    if (format.startsWith("asc")) {
        path = root.filePath(QString::fromUtf8("рельеф.asc"));
        QByteArray bytes = Terrain;
        if (format == "asc-center") {
            bytes.replace("xllcorner 100", "xllcenter 102.5");
            bytes.replace("yllcorner 200", "yllcenter 202.5");
        } else {
            bytes.replace("-2 -9999", "-2.000   -9999.0");
        }
        QVERIFY(Write(path, bytes));
    } else if (format.startsWith("z")) {
        path = root.filePath(QString::fromUtf8("рельеф.z"));
        options = RegisteredElevations();
        if (format == "z-depth") {
            options.verticalConvention = QStringLiteral("auto");
            options.noDataValue = 9999;
            QVERIFY(Write(path, "2 9999\n-3 4\n"));
        } else QVERIFY(Write(path, "-2 -9999\n3 -4\n"));
    } else {
        path = root.filePath(QString::fromUtf8("рельеф.h5"));
        const bool depth = format == "hdf5-depth";
        Hdf5RasterMetadata metadata;
        metadata.rows = 2; metadata.columns = 2;
        metadata.georeferenced = true; metadata.xllCorner = 100; metadata.yllCorner = 200; metadata.cellSize = 5;
        metadata.quantity = depth ? QStringLiteral("bathymetry_depth") : QStringLiteral("terrain_elevation");
        metadata.nodataValue = depth ? 9999 : -9999;
        const std::array<double, 4> values = depth ? std::array<double, 4>{2, 9999, -3, 4} : std::array<double, 4>{-2, -9999, 3, -4};
        QVERIFY2(Hdf5Raster::write(path, metadata, [&](int row, int column, int count, double* output) {
            for (int index = 0; index < count; ++index) output[index] = values[static_cast<std::size_t>(row * 2 + column + index)];
            return true;
        }, &error), qPrintable(error));
    }
    NormalizedRaster normalized;
    QVERIFY2(RasterSource::read(path, normalized, &error, options), qPrintable(error));
    QFile bytes(path);
    QVERIFY(bytes.open(QIODevice::ReadOnly));
    QCOMPARE(normalized.sourceSha256, QString::fromLatin1(QCryptographicHash::hash(bytes.readAll(), QCryptographicHash::Sha256).toHex()));
    bytes.close();
    const auto actual = PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error, {},
        PreparedSolverInput::DefaultMaximumBytes, options);
    QVERIFY2(actual, qPrintable(error));
    QVERIFY(actual->isGeoreferenced());
    QVERIFY(SameGrid(actual->abi().grids[0], baseline->abi().grids[0]));
    QCOMPARE(actual->abi().grids[0].depth[1], 0.0);
    QCOMPARE(actual->abi().grids[0].valid[1], uint8_t{0});
    QJsonArray baselineArtifacts, actualArtifacts;
    SolverGridProvenance baselineProvenance, actualProvenance;
    QVERIFY(QDir().mkpath(root.filePath("baseline-proof")));
    QVERIFY(QDir().mkpath(root.filePath("actual-proof")));
    QVERIFY2(SolverGridProvenance::write(root.filePath("baseline-proof"), baseline->abi().grids[0],
        baseline->horizontalCrs(), baseline->verticalDatum(), baselineArtifacts, baselineProvenance, &error), qPrintable(error));
    QVERIFY2(SolverGridProvenance::write(root.filePath("actual-proof"), actual->abi().grids[0],
        actual->horizontalCrs(), actual->verticalDatum(), actualArtifacts, actualProvenance, &error), qPrintable(error));
    QCOMPARE(actualProvenance.gridIdentity(), baselineProvenance.gridIdentity());
    QVERIFY(QFile::remove(path));
    QVERIFY(SameGrid(actual->abi().grids[0], baseline->abi().grids[0]));
}

void RasterSolverInputTests::unregisteredMaskAndLegacySentinelRemainDistinct()
{
    QTemporaryDir root;
    const QString path = root.filePath("unregistered.z");
    QVERIFY(Write(path, "2 -9999\n3 4\n"));
    auto parameters = DefaultParameterSnapshot();
    parameters.insert("delta_x_step", 3); parameters.insert("delta_y_step", 7);
    QString error;
    const auto legacy = PreparedSolverInput::prepare(parameters, path, {}, &error);
    QVERIFY2(legacy, qPrintable(error));
    QVERIFY(!legacy->isGeoreferenced());
    QCOMPARE(legacy->abi().grids[0].depth[1], -9999.0);
    QCOMPARE(legacy->abi().grids[0].valid[1], uint8_t{1});
    RasterImportOptions options;
    options.noDataEnabled = true;
    const auto masked = PreparedSolverInput::prepare(parameters, path, {}, &error, {},
        PreparedSolverInput::DefaultMaximumBytes, options);
    QVERIFY2(masked, qPrintable(error));
    QVERIFY(!masked->isGeoreferenced());
    const auto& grid = masked->abi().grids[0];
    QCOMPARE(grid.spacing_x, 3.0); QCOMPARE(grid.spacing_y, 7.0);
    QCOMPARE(grid.xll_corner, 0.0); QCOMPARE(grid.yll_corner, 0.0);
    QCOMPARE(grid.depth[1], 0.0); QCOMPARE(grid.valid[1], uint8_t{0});
    QCOMPARE(legacy->abi().grids[0].depth[1], -9999.0);
}

void RasterSolverInputTests::explicitRegistrationOverridesParameterSpacing()
{
    QTemporaryDir root;
    const QString path = root.filePath("elevations.z");
    QVERIFY(Write(path, "-2 -9999\n3 -4\n"));
    auto parameters = DefaultParameterSnapshot();
    parameters.insert("delta_x_step", 3); parameters.insert("delta_y_step", 7);
    const auto options = RegisteredElevations();
    QString error;
    const auto actual = PreparedSolverInput::prepare(parameters, path, {}, &error, {},
        PreparedSolverInput::DefaultMaximumBytes, options);
    QVERIFY2(actual, qPrintable(error));
    QVERIFY(actual->isGeoreferenced());
    const auto& grid = actual->abi().grids[0];
    QCOMPARE(grid.spacing_x, 5.0); QCOMPARE(grid.spacing_y, 5.0);
    QCOMPARE(grid.xll_corner, 100.0); QCOMPARE(grid.yll_corner, 200.0);
    QCOMPARE(grid.depth[0], 2.0); QCOMPARE(grid.depth[2], -3.0);
}

void RasterSolverInputTests::authoritativeHdf5ConventionRejectsConflicts()
{
    QTemporaryDir root;
    const QString path = root.filePath("depth.h5");
    Hdf5RasterMetadata metadata;
    metadata.rows = 1; metadata.columns = 2;
    QString error;
    QVERIFY(Hdf5Raster::write(path, metadata, [](int, int, int count, double* output) {
        for (int index = 0; index < count; ++index) output[index] = 2 + index;
        return true;
    }, &error));
    RasterImportOptions conflict;
    conflict.verticalConvention = QStringLiteral("positive_up");
    QVERIFY(!PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error, {},
        PreparedSolverInput::DefaultMaximumBytes, conflict));
    QVERIFY2(error.contains("conflict", Qt::CaseInsensitive), qPrintable(error));
    const auto automatic = PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error);
    QVERIFY2(automatic, qPrintable(error));
    QCOMPARE(automatic->abi().grids[0].depth[0], 2.0);
    QVERIFY(!automatic->isGeoreferenced());
}

void RasterSolverInputTests::sourceAndNumericBudgetsAreIndependent()
{
    QTemporaryDir root;
    const QString path = root.filePath("terrain.asc");
    QVERIFY(Write(path, Terrain));
    QString error;
    // Four doubles fit in 32 bytes; four mask bytes do not fit in this cap.
    QVERIFY(!PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error, {}, 35));
    QVERIFY2(error.contains("budget"), qPrintable(error));
    const auto allowed = PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error, {}, 8192);
    QVERIFY2(allowed, qPrintable(error));
    const QString oversized = root.filePath("oversized.z");
    QFile file(oversized);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.resize(256LL * 1024 * 1024 + 1));
    file.close();
    QVERIFY(!PreparedSolverInput::prepare(DefaultParameterSnapshot(), oversized, {}, &error));
    QVERIFY2(error.contains("file byte budget"), qPrintable(error));
    QCOMPARE(allowed->abi().grids[0].depth[0], 2.0);
}

void RasterSolverInputTests::cancellationPreservesExistingOwnedInput()
{
    QTemporaryDir root;
    const QString path = root.filePath("terrain.asc");
    QVERIFY(Write(path, Terrain));
    QString error;
    const auto existing = PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error);
    QVERIFY2(existing, qPrintable(error));
    bool cancelled = false;
    const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress&) { cancelled = true; }};
    QVERIFY(!PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error, control));
    QVERIFY(cancelled);
    QCOMPARE(existing->abi().grids[0].depth[0], 2.0);
    QCOMPARE(existing->abi().grids[0].valid[1], uint8_t{0});
}

void RasterSolverInputTests::numericalSnapshotSurvivesSourceRemoval()
{
    QTemporaryDir root;
    const QString path = root.filePath("elevations.z");
    QVERIFY(Write(path, "-2 -9999\n3 -4\n"));
    const auto options = RegisteredElevations();
    QString error;
    const auto input = PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error, {},
        PreparedSolverInput::DefaultMaximumBytes, options);
    QVERIFY2(input, qPrintable(error));
    const QString snapshot = root.filePath("numeric");
    QVERIFY2(SolverInputSnapshot::write(snapshot, input->abi(), Coordinates(*input), &error), qPrintable(error));
    QVERIFY(QFile::remove(path));
    const auto restored = SolverInputSnapshot::load(snapshot, &error);
    QVERIFY2(restored, qPrintable(error));
    QVERIFY(SameGrid(input->abi().grids[0], restored->abi().grids[0]));
    QVERIFY(restored->coordinates().value("georeferenced").toBool());
}

void RasterSolverInputTests::nondefaultInterpretationSurvivesOwnedHistoryAndRepeat()
{
    QTemporaryDir root;
    const QString path = root.filePath(QString::fromUtf8("исходный-рельеф.z"));
    QVERIFY(Write(path, "-2 -9999\n3 -4\n"));
    const auto options = JobOptions(root, QStringLiteral("import-original"), path);
    QString error;
    QVERIFY2(options.modelDraft->validate(&error), qPrintable(error));
    SolverRunJob original(options);
    std::atomic_bool sourceRemoved{false};
    connect(&original, &SolverRunJob::runLog, &original, [&](const QString& message) {
        if (message.startsWith(QStringLiteral("Preparing numerical input"))) sourceRemoved.store(QFile::remove(path));
    }, Qt::DirectConnection);
    original.start(); QTRY_VERIFY_WITH_TIMEOUT(original.isFinished(), 15000); original.wait();
    QVERIFY2(original.succeeded(), qPrintable(original.errorString()));
    QVERIFY(sourceRemoved.load());
    const QString originalJob = root.filePath("solver-jobs/" + options.runId);
    const auto prepared = SolverInputSnapshot::load(QDir(originalJob).filePath("prepared-input"), &error);
    QVERIFY2(prepared, qPrintable(error));
    QCOMPARE(prepared->abi().grids[0].depth[0], 2.0);
    QCOMPARE(prepared->abi().grids[0].valid[1], uint8_t{0});
    ProjectStorageDocument restored;
    QVERIFY2(SolverRunStore::restoreInputs(originalJob, restored, &error), qPrintable(error));
    const auto draft = restored.document.modelDraft();
    QVERIFY(ProjectStorage::sameFilePath(draft.domainPreparation.value("source_path").toString(),
        restored.document.execution().bathymetryFile));
    QCOMPARE(draft.rfProfile.projectStage, options.modelDraft->rfProfile.projectStage);
    RasterImportOptions persisted;
    QVERIFY(RasterImportOptions::fromJson(draft.domainPreparation.value("raster_import").toObject(), persisted, &error));
    QVERIFY(persisted == options.rasterImport);
    auto repeatOptions = options;
    repeatOptions.runId = QStringLiteral("import-repeat");
    repeatOptions.packageDirectory = root.filePath("runs/" + repeatOptions.runId);
    repeatOptions.parameterSnapshot = restored.document.parameterSnapshot();
    repeatOptions.requestedProfileJson = restored.document.runProfile().toJson();
    repeatOptions.bathymetryPath = restored.document.execution().bathymetryFile;
    repeatOptions.modelDraft = draft;
    repeatOptions.rasterImport = persisted;
    repeatOptions.repeatedFrom = SolverRunStore::readSummary(originalJob).selectionKey();
    SolverRunJob repeat(repeatOptions);
    repeat.start(); QTRY_VERIFY_WITH_TIMEOUT(repeat.isFinished(), 15000); repeat.wait();
    QVERIFY2(repeat.succeeded(), qPrintable(repeat.errorString()));
    const QString repeatJob = root.filePath("solver-jobs/" + repeatOptions.runId);
    const auto repeatedInput = SolverInputSnapshot::load(QDir(repeatJob).filePath("prepared-input"), &error);
    QVERIFY2(repeatedInput, qPrintable(error));
    QVERIFY(SameGrid(prepared->abi().grids[0], repeatedInput->abi().grids[0]));
    const auto record = SolverRunStore::readSummary(repeatJob);
    QVERIFY(record.valid);
    QCOMPARE(record.request.value("repeated_from").toString(), repeatOptions.repeatedFrom);
}

void RasterSolverInputTests::missingOrContradictoryHistoryInterpretationFails_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"missing-draft", "missing-domain", "different-source", "different-options", "omitted-options", "building-catalog"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}

void RasterSolverInputTests::missingOrContradictoryHistoryInterpretationFails()
{
    QFETCH(QString, fault);
    QTemporaryDir root;
    const QString path = root.filePath("terrain.z");
    QVERIFY(Write(path, "-2 -9999\n3 -4\n"));
    auto options = JobOptions(root, QStringLiteral("invalid-import"), path);
    if (fault == "missing-draft") options.modelDraft.reset();
    else if (fault == "missing-domain") options.modelDraft->domainPreparation = {};
    else if (fault == "different-source") {
        const QString other = root.filePath("different.z");
        QVERIFY(Write(other, "-2 -9999\n3 -4\n"));
        options.modelDraft->domainPreparation.insert("source_path", other);
    } else if (fault == "different-options") {
        auto different = options.rasterImport;
        different.verticalConvention = QStringLiteral("positive_down");
        options.modelDraft->domainPreparation.insert("raster_import", different.toJson());
    } else if (fault == "omitted-options") options.rasterImport = {};
    else {
        BuildingModel building;
        building.id = QStringLiteral("unprepared-building"); building.name = QStringLiteral("Building");
        building.horizontalCrs = QStringLiteral("LOCAL_METRES"); building.verticalDatum = QStringLiteral("MSL");
        building.footprint = {{0, 0}, {5, 0}, {5, 5}, {0, 5}};
        options.modelDraft->buildings = {building};
    }
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 15000); job.wait();
    QVERIFY(!job.succeeded());
    QVERIFY2(job.errorString().contains(fault == "building-catalog" ? "building" : "model draft", Qt::CaseInsensitive),
        qPrintable(job.errorString()));
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/invalid-import/prepared-input/manifest.json")));
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
}

int main(int argc, char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("RasterSolverInput-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    RasterSolverInputTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "RasterSolverInputTests.moc"
