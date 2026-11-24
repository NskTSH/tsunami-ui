#include "model/ApplicationStateRepository.h"
#include "model/GaugeSeries.h"
#include "model/GridDataset.h"
#include "model/LocalDomainPreparation.h"
#include "model/NativeResultIndex.h"
#include "model/ParameterSet.h"
#include "model/PreparedDomain.h"
#include "model/PreparedResultGeometry.h"
#include "model/Project.h"
#include "model/RunSession.h"
#include "model/ScenarioDocument.h"
#include "model/TerminalRunManifest.h"
#include "solver/SolverRunJob.h"
#include "ui/AnalysisPanel.h"
#include "ui/AnimationPlayer.h"
#include "ui/GaugePanel.h"
#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/SimulationRunnerWidget.h"
#include "nsktsh_solver_api_v2.h"

#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

#ifndef NSKTSH_TEST_SOLVER_V2
#error NSKTSH_TEST_SOLVER_V2 must identify the separately compiled SDK v2 provider
#endif

namespace {
const QByteArray Terrain("ncols 3\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-10 -20 -30\n-40 -50 -60\n");
const QByteArray NativeTerrain("ncols 3\nnrows 3\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-10 -20 -30\n-40 -50 -60\n-70 -80 -90\n");

bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
QString Hash(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }

bool RetainPortableEvidence(const QString& savedProject, const QString& fileName, QString* error)
{
    const QString requested = qEnvironmentVariable("TSUNAMI_UI_SOLVER_V2_EVIDENCE_DIR");
    if (requested.isEmpty()) return true;
    const auto fail = [error](const QString& reason) { if (error) *error = reason; return false; };
    const auto forbidden = [](const QString& path) {
        if (path.startsWith(QStringLiteral("W:"), Qt::CaseInsensitive)) return true;
        const auto components = QDir::fromNativeSeparators(path).split('/');
        return std::any_of(components.cbegin(), components.cend(), [](const QString& component) {
            return component.compare(QStringLiteral("secrets"), Qt::CaseInsensitive) == 0
                || component.compare(QStringLiteral(".env"), Qt::CaseInsensitive) == 0
                || component.endsWith(QStringLiteral(".pfx"), Qt::CaseInsensitive)
                || component.endsWith(QStringLiteral(".key"), Qt::CaseInsensitive)
                || component.endsWith(QStringLiteral(".pem"), Qt::CaseInsensitive);
        });
    };
    const QString normalized = QDir::cleanPath(QDir::fromNativeSeparators(requested));
    if (!QDir::isAbsolutePath(normalized) || forbidden(normalized))
        return fail(QStringLiteral("Evidence directory must be an absolute writable location outside W: and secret paths."));
    const QFileInfo directory(normalized);
    if (!directory.exists() || !directory.isDir())
        return fail(QStringLiteral("Evidence directory must already exist."));
    for (QString ancestor = directory.absoluteFilePath();;) {
        const QFileInfo entry(ancestor);
        if (entry.isSymLink() || entry.isJunction())
            return fail(QStringLiteral("Evidence directory must not contain linked path components."));
        const QString parent = entry.dir().absolutePath();
        if (parent == ancestor) break;
        ancestor = parent;
    }
    const QString canonical = directory.canonicalFilePath();
    if (canonical.isEmpty() || forbidden(canonical))
        return fail(QStringLiteral("Evidence directory resolves to a forbidden location."));
    const QString destination = QDir(canonical).filePath(fileName);
    const QFileInfo target(destination);
    if (target.exists() || target.isSymLink() || target.isJunction())
        return fail(QStringLiteral("Evidence project destination must be new."));
    if (!QFile::copy(savedProject, destination))
        return fail(QStringLiteral("Could not retain the exact verified portable project."));
    return true;
}

RunProfile Profile(const QString& library = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2))
{
    RunProfile profile;
    profile.solverLibraryPath = library;
    profile.solverId = QStringLiteral("sdk-example-v2");
    profile.solverVersion = QStringLiteral("1.0.0");
    profile.snapshotIntervalSteps = 0;
    profile.gaugeSampleIntervalSteps = 2;
    return profile;
}

QString EtaId(const ResultDataset& results, quint64 step)
{
    for (const auto& id : results.datasetIds()) {
        const auto metadata = results.datasetMetadata(id);
        if (metadata && metadata->datasetType == QStringLiteral("water_surface_elevation") && metadata->timestep == step) return id;
    }
    return {};
}

QString RestoredPackage(const Project& project)
{
    for (const auto& layer : project.layers())
        if (layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame) return layer.sourcePath;
    return {};
}

qsizetype TriangleAt(const NativeGeometryData& mesh, double x, double y)
{
    for (std::size_t triangle = 0; triangle < mesh.triangles.size() / 3; ++triangle) {
        const auto a = static_cast<std::size_t>(mesh.triangles[triangle * 3]);
        const auto b = static_cast<std::size_t>(mesh.triangles[triangle * 3 + 1]);
        const auto c = static_cast<std::size_t>(mesh.triangles[triangle * 3 + 2]);
        const double ax = mesh.xy[a * 2], ay = mesh.xy[a * 2 + 1];
        const double bx = mesh.xy[b * 2], by = mesh.xy[b * 2 + 1];
        const double cx = mesh.xy[c * 2], cy = mesh.xy[c * 2 + 1];
        const double area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        const double v = ((x - ax) * (cy - ay) - (y - ay) * (cx - ax)) / area;
        const double w = ((bx - ax) * (y - ay) - (by - ay) * (x - ax)) / area;
        if (v >= -1e-10 && w >= -1e-10 && 1.0 - v - w >= -1e-10) return static_cast<qsizetype>(triangle);
    }
    return -1;
}

struct RestoreFiles {
    QMap<QString, QByteArray> files;
    void remember(const QString& path) { files.insert(path, Read(path)); }
    ~RestoreFiles() { for (auto it = files.cbegin(); it != files.cend(); ++it) (void)Write(it.key(), it.value()); }
};

bool ReplaceArtifact(const QString& package, const QString& artifactId, const QByteArray& replacement)
{
    const QString manifestPath = QDir(package).filePath(QStringLiteral("run_manifest.json"));
    auto manifest = QJsonDocument::fromJson(Read(manifestPath)).object();
    auto artifacts = manifest.value(QStringLiteral("artifacts")).toArray();
    QString oldHash, newHash = Hash(replacement), indexPath;
    int selected = -1, indexEntry = -1;
    for (qsizetype index = 0; index < artifacts.size(); ++index) {
        const auto artifact = artifacts.at(index).toObject();
        if (artifact.value(QStringLiteral("id")).toString() == artifactId) selected = static_cast<int>(index);
        if (artifact.value(QStringLiteral("id")).toString() == QStringLiteral("result_index")) {
            indexEntry = static_cast<int>(index);
            indexPath = QDir(package).filePath(artifact.value(QStringLiteral("path")).toString());
        }
    }
    if (selected < 0 || indexEntry < 0) return false;
    auto artifact = artifacts.at(selected).toObject();
    oldHash = artifact.value(QStringLiteral("sha256")).toString();
    if (!Write(QDir(package).filePath(artifact.value(QStringLiteral("path")).toString()), replacement)) return false;
    artifact.insert(QStringLiteral("sha256"), newHash);
    artifact.insert(QStringLiteral("size_bytes"), replacement.size());
    artifacts.replace(selected, artifact);
    auto index = Read(indexPath);
    if (!index.contains(oldHash.toLatin1())) return false;
    index.replace(oldHash.toLatin1(), newHash.toLatin1());
    if (!Write(indexPath, index)) return false;
    auto indexArtifact = artifacts.at(indexEntry).toObject();
    indexArtifact.insert(QStringLiteral("sha256"), Hash(index));
    indexArtifact.insert(QStringLiteral("size_bytes"), index.size());
    artifacts.replace(indexEntry, indexArtifact);
    manifest.insert(QStringLiteral("artifacts"), artifacts);
    return Write(manifestPath, QJsonDocument(manifest).toJson(QJsonDocument::Compact));
}

bool ReplaceIndex(const QString& package, const QByteArray& replacement)
{
    const QString manifestPath = QDir(package).filePath(QStringLiteral("run_manifest.json"));
    auto manifest = QJsonDocument::fromJson(Read(manifestPath)).object();
    auto artifacts = manifest.value(QStringLiteral("artifacts")).toArray();
    for (qsizetype index = 0; index < artifacts.size(); ++index) {
        auto artifact = artifacts.at(index).toObject();
        if (artifact.value(QStringLiteral("id")).toString() != QStringLiteral("result_index")) continue;
        if (!Write(QDir(package).filePath(artifact.value(QStringLiteral("path")).toString()), replacement)) return false;
        artifact.insert(QStringLiteral("sha256"), Hash(replacement)); artifact.insert(QStringLiteral("size_bytes"), replacement.size());
        artifacts.replace(index, artifact); manifest.insert(QStringLiteral("artifacts"), artifacts);
        return Write(manifestPath, QJsonDocument(manifest).toJson(QJsonDocument::Compact));
    }
    return false;
}

QJsonObject Canonical(const QString& path, const QByteArray& bytes, const QString& crs, const QString& datum)
{
    auto config = ScenarioDocument::newCoastalConfiguration();
    config.insert(QStringLiteral("solver"), QJsonObject{{"id", "sdk-example-v2"}, {"version", "1.0.0"}, {"options", QJsonObject{}}});
    config.insert(QStringLiteral("inputs"), QJsonArray{QJsonObject{{"role", "bathymetry"}, {"path", path}, {"sha256", Hash(bytes)}}});
    auto bathymetry = config.value(QStringLiteral("bathymetry")).toObject(); bathymetry.insert(QStringLiteral("asset_role"), "bathymetry");
    config.insert(QStringLiteral("bathymetry"), bathymetry);
    config.insert(QStringLiteral("coastal_data"), QJsonObject{{"horizontal_crs", crs}, {"vertical_datum", datum}});
    config.insert(QStringLiteral("time"), QJsonObject{{"steps", 5}, {"step_seconds", 0.25}, {"horizon_seconds", 1.25}});
    config.insert(QStringLiteral("grid"), QJsonObject{{"rows", 2}, {"columns", 3},
        {"x", QJsonObject{{"spacing_model", "constant"}, {"step", 5.0}}},
        {"y", QJsonObject{{"spacing_model", "constant"}, {"step", 5.0}}}});
    auto output = config.value(QStringLiteral("output")).toObject();
    output.insert(QStringLiteral("snapshot_interval_steps"), 0);
    output.insert(QStringLiteral("save_velocities"), false);
    output.insert(QStringLiteral("save_bathymetry"), false);
    output.insert(QStringLiteral("checkpoints_enabled"), false);
    config.insert(QStringLiteral("output"), output);
    return config;
}

bool NativeConfiguration(const QString& root, const QString& input, const QString& configPath,
                         PreparedDomain& domain, QString* error)
{
    LocalDomainPreparationOptions preparation;
    preparation.inputPath = input; preparation.outputDirectory = QDir(root).filePath(QStringLiteral("prepared"));
    preparation.horizontalCrs = QStringLiteral("EPSG:32654"); preparation.verticalDatum = QStringLiteral("MSL");
    preparation.mesh = true;
    preparation.definition = QJsonObject{{"schema_version", 1}, {"levels", QJsonArray{}}, {"adaptation", QJsonObject{{"enabled", false}}}};
    QString domainPath;
    if (!LocalDomainPreparation::prepare(preparation, &domainPath, error)) return false;
    const auto prepared = PreparedDomain::load(domainPath, error);
    if (!prepared || prepared->meshTriangles.isEmpty()) return false;
    domain = *prepared;
    RunupScenarioOptions options;
    options.solverId = QStringLiteral("prepared-adaptive-dg-cpu"); options.steps = 5; options.stepSeconds = 0.25;
    options.maxCfl = 0.25;
    options.applicationOwnedOutput = true; options.dynamicAdaptation = true;
    const auto built = domain.buildRunupConfiguration(options, error);
    if (!built) return false;
    auto config = *built;
    auto solver = config.value(QStringLiteral("solver")).toObject();
    solver.insert(QStringLiteral("id"), "sdk-example-v2"); solver.insert(QStringLiteral("version"), "1.0.0");
    config.insert(QStringLiteral("solver"), solver);
    auto output = config.value(QStringLiteral("output")).toObject();
    if (output.contains(QStringLiteral("run_package_storage"))) return false;
    output.insert(QStringLiteral("snapshot_interval_steps"), 2); output.insert(QStringLiteral("save_velocities"), false);
    output.insert(QStringLiteral("save_bathymetry"), true); output.insert(QStringLiteral("checkpoints_enabled"), false);
    output.insert(QStringLiteral("gauge_sample_interval_steps"), 2);
    output.insert(QStringLiteral("gauges"), QJsonArray{QJsonObject{{"id", "harbor"}, {"x", 103.0}, {"y", 201.0}}});
    config.insert(QStringLiteral("output"), output);
    return Write(configPath, QJsonDocument(config).toJson());
}
} // namespace

class SolverV2WorkflowTests : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void gaugesHaveIndependentCadenceAndSurvivePortableProject();
    void sameIdGaugeReplacementCannotMixWithTheSelectedRaster();
    void nativeEpochsAndDirectObservationsReachTheMapAndPortableProject();
    void actualDllRunsCompareByNumericGridAndRejectChangedInputs();
    void editedProjectionCannotContradictTheRetainedNativeField();
    void longHorizonsDoNotRelaxEarlyRasterTimeValidation();
    void recognizedMetadataCannotDisableValidationWithWrongTypes();
    void requestedBathymetryMustMatchTheOwnedNumericRoot();
    void typedRasterUnitsAreVerifiedWithoutChangingLegacyImports();
};

void SolverV2WorkflowTests::gaugesHaveIndependentCadenceAndSurvivePortableProject()
{
    QTemporaryDir root;
    const QString input = root.filePath(QStringLiteral("terrain.asc"));
    const QString library = root.filePath(QStringLiteral("selected-provider.dll"));
    QVERIFY(Write(input, Terrain));
    QVERIFY(QFile::copy(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2), library));
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY2(project->gridDataset()->loadFile(input, &error), qPrintable(error));
    project->setBathymetryPath(input);
    project->parameterSet()->setTimesteps(5);
    project->parameterSet()->setDeltaT(0.25);
    QVERIFY(project->setGauges({{QStringLiteral("harbor"), 103, 201}, {QStringLiteral("offshore"), 112, 209}}, &error));
    auto profile = Profile(library); profile.gaugeSampleIntervalSteps = 1;
    QVERIFY(project->setRunProfile(profile, &error));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* cadence = window.simRunner_->findChild<QLineEdit*>(QStringLiteral("runProfile_gauge_sample_interval_steps"));
    QVERIFY(cadence && cadence->isEnabled());
    cadence->setText(QStringLiteral("2"));
    QCOMPARE(project->runProfile().gaugeSampleIntervalSteps, quint64{2});
    QSignalSpy finished(window.simRunner_, &SimulationRunnerWidget::simulationFinished);
    window.simRunner_->launch();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 20000);
    QVERIFY2(finished.front().front().toBool(), qPrintable(window.simRunner_->runSession()->log()));
    const QString package = finished.front().at(1).toString(), runId = finished.front().at(2).toString();
    QTRY_VERIFY_WITH_TIMEOUT(window.gridViewer_->activeFrame() && window.gaugePanel_->series().isLoaded(), 15000);
    auto* result = window.gridViewer_->activeResultDataset();
    QVERIFY(result);
    QCOMPARE(result->timesteps(), QList<int>({5}));
    QCOMPARE(window.gaugePanel_->series().completedSteps(), QList<quint64>({0, 2, 4, 5}));
    QCOMPARE(window.gaugePanel_->series().timeSeconds(), QList<double>({0, 0.5, 1.0, 1.25}));
    QCOMPARE(window.gaugePanel_->series().gaugeIds(), QStringList({QStringLiteral("harbor"), QStringLiteral("offshore")}));
    QCOMPARE(window.gaugePanel_->series().manifestSha256(), result->manifestSha256());
    QCOMPARE(window.gaugePanel_->series().etaValues(QStringLiteral("harbor")), QList<double>({505, 507, 509, 510}));
    QCOMPARE(window.gaugePanel_->series().etaValues(QStringLiteral("offshore")), QList<double>({630, 632, 634, 635}));
    const QString csv = root.filePath(QStringLiteral("selected-gauges.csv"));
    QVERIFY2(window.gaugePanel_->exportSelectedCsv(csv, &error), qPrintable(error));
    QVERIFY(Read(csv).startsWith("run_id,completed_step,time_seconds,harbor_eta_m,offshore_eta_m\n"));
    QCOMPARE(Read(csv).split('\n').size(), qsizetype{6});
    const QString saved = root.filePath(QStringLiteral("calculated.tsunamiproj"));
    QVERIFY2(project->saveProject(saved, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    QVERIFY(QFile::remove(input));
    QVERIFY(QFile::remove(library));
    auto reopened = QSharedPointer<Project>::create();
    QVERIFY2(reopened->loadProject(saved, &error), qPrintable(error));
    const QString restored = RestoredPackage(*reopened);
    QVERIFY(restored.startsWith(reopened->embeddedAssetDirectory() + '/'));
    MainWindow cold(reopened, {}, nullptr, retirement_.coordinator());
    cold.openResultPackage(restored, runId, result->manifestSha256());
    QTRY_VERIFY_WITH_TIMEOUT(cold.gaugePanel_->series().isLoaded(), 15000);
    QCOMPARE(cold.gaugePanel_->series().completedSteps(), QList<quint64>({0, 2, 4, 5}));
    QCOMPARE(cold.gaugePanel_->series().etaValues(QStringLiteral("harbor")), QList<double>({505, 507, 509, 510}));
    QCOMPARE(cold.simRunner_->runSession()->state(), RunSession::State::Idle);
    QCOMPARE(package, result->directory());
    QVERIFY2(RetainPortableEvidence(saved, QStringLiteral("gauge-ui-project.tsunamiproj"), &error), qPrintable(error));
}

void SolverV2WorkflowTests::sameIdGaugeReplacementCannotMixWithTheSelectedRaster()
{
    QTemporaryDir root;
    const QString input = root.filePath(QStringLiteral("terrain.asc")); QVERIFY(Write(input, Terrain));
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY2(project->gridDataset()->loadFile(input, &error), qPrintable(error));
    project->setBathymetryPath(input); project->parameterSet()->setTimesteps(5); project->parameterSet()->setDeltaT(0.25);
    QVERIFY(project->setGauges({{QStringLiteral("harbor"), 103, 201}}, &error));
    QVERIFY(project->setRunProfile(Profile(), &error));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* launch = window.simRunner_->findChild<QPushButton*>(QStringLiteral("launchSimulationButton"));
    auto* status = window.simRunner_->findChild<QLabel*>(QStringLiteral("simulationStatus"));
    QVERIFY(launch && status);
    QTRY_VERIFY2_WITH_TIMEOUT(launch->isEnabled(), qPrintable(status->text()), 10000);
    QSignalSpy finished(window.simRunner_, &SimulationRunnerWidget::simulationFinished);
    window.simRunner_->launch();
    QVERIFY2(window.simRunner_->hasActiveRun() || !finished.isEmpty(), qPrintable(status->text()));
    QTRY_VERIFY2_WITH_TIMEOUT(finished.size() == qsizetype{1}, qPrintable(window.simRunner_->runSession()->log()), 20000);
    QVERIFY2(finished.front().front().toBool(), qPrintable(window.simRunner_->runSession()->log()));
    QTRY_VERIFY_WITH_TIMEOUT(window.gridViewer_->activeResultDataset() && window.gaugePanel_->series().isLoaded(), 15000);
    auto* selected = window.gridViewer_->activeResultDataset();
    const QString package = selected->directory(), id = selected->runId(), originalSha = selected->manifestSha256();
    const auto manifest = TerminalRunManifest::load(package, id);
    QVERIFY(manifest.isValid());
    const QString csv = manifest.artifactPath(QStringLiteral("gauge_timeseries"));
    const QString index = manifest.artifactPath(QStringLiteral("result_index"));
    QVERIFY(!csv.isEmpty() && !index.isEmpty());
    RestoreFiles restore;
    restore.remember(csv); restore.remember(index); restore.remember(QDir(package).filePath(QStringLiteral("run_manifest.json")));
    QByteArray changed = Read(csv); changed.replace("505", "905");
    QVERIFY(changed != Read(csv));
    QVERIFY(ReplaceArtifact(package, QStringLiteral("gauge_timeseries"), changed));
    ResultDataset positiveControl;
    QVERIFY2(positiveControl.loadRunPackage(package, id, &error), qPrintable(error));
    QVERIFY(positiveControl.manifestSha256() != originalSha);
    GaugePanel panel;
    QSignalSpy loaded(&panel, &GaugePanel::seriesLoadFinished);
    panel.loadRunPackage(package, id, positiveControl.manifestSha256());
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), qsizetype{1}, 10000);
    QVERIFY(loaded.front().front().toBool());
    QCOMPARE(panel.series().etaValues(QStringLiteral("harbor")).front(), 905.0);
    panel.loadRunPackage(package, id, originalSha);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), qsizetype{2}, 10000);
    QVERIFY(!loaded.back().front().toBool());
    QVERIFY(!panel.series().isLoaded());
    QCOMPARE(selected->manifestSha256(), originalSha);
    // The active map still owns its original snapshot; an unrelated repaint
    // may reuse only the observations pinned to that same snapshot.
    QSignalSpy activeLoaded(window.gaugePanel_, &GaugePanel::seriesLoadFinished);
    window.gaugePanel_->loadRunPackage(package, id, positiveControl.manifestSha256());
    QTRY_COMPARE_WITH_TIMEOUT(activeLoaded.size(), qsizetype{1}, 10000);
    window.applyLayerPresentation();
    QTRY_COMPARE_WITH_TIMEOUT(activeLoaded.size(), qsizetype{2}, 10000);
    QVERIFY(!activeLoaded.back().front().toBool());
    QVERIFY(!window.gaugePanel_->series().isLoaded());
}

void SolverV2WorkflowTests::nativeEpochsAndDirectObservationsReachTheMapAndPortableProject()
{
    QTemporaryDir root;
    const QString input = root.filePath(QStringLiteral("terrain.asc"));
    const QString library = root.filePath(QStringLiteral("native-provider.dll"));
    QVERIFY(Write(input, NativeTerrain)); QVERIFY(QFile::copy(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2), library));
    QString error;
    PreparedDomain domain;
    const QString configPath = root.filePath(QStringLiteral("scenario.json"));
    QVERIFY2(NativeConfiguration(root.path(), input, configPath, domain, &error), qPrintable(error));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->gridDataset()->loadFile(domain.gridPath, &error)); project->setBathymetryPath(domain.gridPath);
    project->parameterSet()->setTimesteps(37);
    QVERIFY(project->setGauges({{QStringLiteral("project-only-decoy"), -10000, -10000}}, &error));
    auto profile = Profile(library); profile.inputMode = RunInputMode::CanonicalConfig; profile.canonicalConfigPath = configPath;
    QVERIFY(project->setRunProfile(profile, &error));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    QSignalSpy finished(window.simRunner_, &SimulationRunnerWidget::simulationFinished);
    window.simRunner_->launch(); QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 25000);
    QVERIFY2(finished.front().front().toBool(), qPrintable(window.simRunner_->runSession()->log()));
    const QString runId = finished.front().at(2).toString();
    QTRY_VERIFY_WITH_TIMEOUT(window.gridViewer_->activeResultDataset() && window.gridViewer_->activeFrame() && window.gaugePanel_->series().isLoaded(), 15000);
    auto* results = window.gridViewer_->activeResultDataset();
    const auto native = results->nativeResults();
    QVERIFY(native); QCOMPARE(native->epochs().size(), qsizetype{2});
    QVERIFY(native->epochs().at(1).triangleCount > native->epochs().front().triangleCount);
    QCOMPARE(results->timesteps(), QList<int>({0, 2, 4, 5}));
    QCOMPARE(window.gaugePanel_->series().gaugeIds(), QStringList({QStringLiteral("harbor")}));
    QCOMPARE(window.gaugePanel_->series().completedSteps(), QList<quint64>({0, 2, 4, 5}));
    const auto samples = window.gaugePanel_->series().etaValues(QStringLiteral("harbor"));
    for (qsizetype sample = 0; sample < samples.size(); ++sample) {
        const quint64 step = window.gaugePanel_->series().completedSteps().at(sample);
        const auto& epoch = native->epochs().at(step < native->epochs().at(1).firstStep ? 0 : 1);
        NativeGeometryData geometry;
        QVERIFY2(native->readGeometry(epoch.epochId, geometry, &error), qPrintable(error));
        const qsizetype element = TriangleAt(geometry, 103, 201); QVERIFY(element >= 0);
        QCOMPARE(samples.at(sample), 100.0 * static_cast<double>(element) + 103.0 + 2.0 * 201.0 + static_cast<double>(step));
    }
    const QString finalId = EtaId(*results, 5); QVERIFY(!finalId.isEmpty());
    const auto final = results->frame(finalId); QVERIFY(final);
    NativeGeometryData finalGeometry;
    QVERIFY(native->readGeometry(native->epochs().back().epochId, finalGeometry, &error));
    for (int row = 0; row < final->rows; ++row) for (int column = 0; column < final->cols; ++column) {
        const double x = domain.xllCorner + (column + 0.5) * domain.cellSize;
        const double y = domain.yllCorner + (final->rows - row - 0.5) * domain.cellSize;
        const qsizetype element = TriangleAt(finalGeometry, x, y); QVERIFY(element >= 0);
        QCOMPARE(final->value(row, column), 100.0 * static_cast<double>(element) + x + 2.0 * y + 5.0);
    }
    QVERIFY(std::abs(samples.back() - final->value(final->rows - 1, 0)) > 0.1);
    auto* meshToggle = window.gridViewer_->findChild<QAction*>(QStringLiteral("computationalMeshToggle"));
    QVERIFY(meshToggle); meshToggle->setChecked(true);
    window.gridViewer_->animationPlayer()->seekToFrame(3);
    QTRY_VERIFY_WITH_TIMEOUT(window.gridViewer_->activeFrame() && window.gridViewer_->activeFrame()->timestep == 5, 10000);
    bool meshVisible = false;
    for (const auto* item : window.gridViewer_->scene()->items())
        meshVisible |= item->data(0).toString() == QStringLiteral("prepared-result-geometry");
    QVERIFY(meshVisible);
    const auto timeline = results->preparedGeometryTimeline(); QVERIFY(timeline);
    QCOMPARE(timeline->epochs().size(), qsizetype{2});
    QCOMPARE(results->preparedGeometryForTimestep(5)->triangleCount(), static_cast<qsizetype>(native->epochs().back().triangleCount));
    const QString saved = root.filePath(QStringLiteral("native-calculated.tsunamiproj"));
    QVERIFY2(project->saveProject(saved, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    QVERIFY(QFile::remove(input)); QVERIFY(QFile::remove(configPath)); QVERIFY(QFile::remove(library));
    const QString resolvedPrepared = QFileInfo(root.filePath(QStringLiteral("prepared"))).canonicalFilePath();
    QVERIFY(resolvedPrepared.startsWith(QFileInfo(root.path()).canonicalFilePath() + '/'));
    QVERIFY(QDir(resolvedPrepared).removeRecursively());
    auto reopened = QSharedPointer<Project>::create(); QVERIFY2(reopened->loadProject(saved, &error), qPrintable(error));
    const QString restored = RestoredPackage(*reopened); QVERIFY(restored.startsWith(reopened->embeddedAssetDirectory() + '/'));
    MainWindow cold(reopened, {}, nullptr, retirement_.coordinator()); cold.openResultPackage(restored, runId, results->manifestSha256());
    QTRY_VERIFY_WITH_TIMEOUT(cold.gridViewer_->activeResultDataset() && cold.gaugePanel_->series().isLoaded(), 15000);
    const auto retainedNative = cold.gridViewer_->activeResultDataset()->nativeResults(); QVERIFY(retainedNative);
    QCOMPARE(retainedNative->epochs().size(), qsizetype{2});
    QCOMPARE(cold.gaugePanel_->series().etaValues(QStringLiteral("harbor")), samples);
    QCOMPARE(cold.simRunner_->runSession()->state(), RunSession::State::Idle);
    QVERIFY2(RetainPortableEvidence(saved, QStringLiteral("native-ui-project.tsunamiproj"), &error), qPrintable(error));
}

void SolverV2WorkflowTests::actualDllRunsCompareByNumericGridAndRejectChangedInputs()
{
    QTemporaryDir root;
    const auto run = [&](const QString& id, QByteArray terrain, quint64 interval = 0, double dt = 0.25,
                         const QString& crs = QString(), const QString& datum = QString()) -> QString {
        const QString input = root.filePath(id + QStringLiteral(".asc"));
        if (!Write(input, terrain)) return {};
        ParameterSet parameters; parameters.setTimesteps(5); parameters.setDeltaT(dt); parameters.setNumThreads(interval ? 2 : 1);
        SolverRunOptions options;
        options.applicationDataDirectory = root.path(); options.runId = id;
        options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2); options.requiredSolverId = QStringLiteral("sdk-example-v2");
        options.requiredSolverVersion = QStringLiteral("1.0.0"); options.parameterSnapshot = parameters.toSnapshot(); options.bathymetryPath = input;
        options.snapshotIntervalOverride = interval;
        auto profile = Profile(); profile.snapshotIntervalSteps = interval; options.requestedProfileJson = profile.toJson();
        if (!crs.isEmpty() || !datum.isEmpty()) {
            options.canonicalConfigPath = root.filePath(id + QStringLiteral(".json"));
            if (!Write(options.canonicalConfigPath, QJsonDocument(Canonical(input, terrain, crs, datum)).toJson())) return {};
            options.snapshotIntervalOverride.reset(); options.bathymetryPath.clear();
        }
        SolverRunJob job(options); job.start();
        if (!job.wait(20000) || !job.succeeded()) { qWarning("Comparison provider run failed: %s", qPrintable(job.errorString())); return {}; }
        return job.packageDirectory();
    };
    const QString aPath = run(QStringLiteral("compare-a"), Terrain);
    const QString bPath = run(QStringLiteral("compare-b"), Terrain, 2);
    QVERIFY(!aPath.isEmpty() && !bPath.isEmpty());
    Project project;
    QString error;
    auto* a = project.resultDatasetForPath(aPath, &error); QVERIFY2(a, qPrintable(error));
    auto* b = project.resultDatasetForPath(bPath, &error); QVERIFY2(b, qPrintable(error));
    const QString layerB = project.addResultLayer(QStringLiteral("b"), bPath, EtaId(*b, 5));
    const QString viewId = project.views().front().id;
    QVERIFY(project.view(viewId));
    AnalysisPanel panel(&project, viewId);
    panel.setActiveResult(a, EtaId(*a, 5), a->frame(EtaId(*a, 5)), nullptr, {});
    QVERIFY(panel.selectComparisonLayers({}, layerB));
    QSignalSpy comparison(&panel, &AnalysisPanel::comparisonFinished);
    panel.compareSelected(); QTRY_COMPARE_WITH_TIMEOUT(comparison.size(), qsizetype{1}, 15000);
    QVERIFY2(comparison.back().front().toBool(), qPrintable(panel.statusText()));
    QVERIFY(panel.differenceFrame());
    for (const double value : panel.differenceFrame()->values) QCOMPARE(value, 0.0);
    struct Change { QString id; QByteArray bytes; double dt; QString crs; QString datum; };
    QByteArray origin = Terrain; origin.replace("xllcorner 100", "xllcorner 101");
    QByteArray spacing = Terrain; spacing.replace("cellsize 5", "cellsize 6");
    QByteArray depth = Terrain; depth.replace("-10 -20", "-11 -20");
    QByteArray mask = Terrain; mask.replace("-10 -20", "-9999 -20");
    const QList<Change> changes{{"changed-origin", origin, .25, {}, {}}, {"changed-spacing", spacing, .25, {}, {}},
        {"changed-depth", depth, .25, {}, {}}, {"changed-mask", mask, .25, {}, {}},
        {"changed-time", Terrain, .5, {}, {}}, {"changed-crs", Terrain, .25, "EPSG:32654", "simulation_input_unspecified"},
        {"changed-datum", Terrain, .25, "local_cartesian_unspecified", "MSL"}};
    qsizetype expected = 1;
    for (const auto& change : changes) {
        const QString changedPath = run(change.id, change.bytes, 0, change.dt, change.crs, change.datum);
        QVERIFY2(!changedPath.isEmpty(), qPrintable(change.id));
        auto* changed = project.resultDatasetForPath(changedPath, &error); QVERIFY2(changed, qPrintable(error));
        const QString layer = project.addResultLayer(change.id, changedPath, EtaId(*changed, 5));
        QVERIFY(panel.selectComparisonLayers({}, layer));
        ++expected;
        panel.compareSelected(); QTRY_COMPARE_WITH_TIMEOUT(comparison.size(), expected, 15000);
        QVERIFY2(!comparison.back().front().toBool(), qPrintable(change.id));
        QVERIFY(!panel.differenceFrame());
    }
}

void SolverV2WorkflowTests::editedProjectionCannotContradictTheRetainedNativeField()
{
    QTemporaryDir root;
    const QString input = root.filePath(QStringLiteral("terrain.asc")), config = root.filePath(QStringLiteral("scenario.json"));
    QVERIFY(Write(input, NativeTerrain));
    PreparedDomain domain;
    QString error;
    QVERIFY2(NativeConfiguration(root.path(), input, config, domain, &error), qPrintable(error));
    SolverRunOptions options;
    options.applicationDataDirectory = root.path(); options.runId = QStringLiteral("projection-mutation");
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2); options.requiredSolverId = QStringLiteral("sdk-example-v2");
    options.requiredSolverVersion = QStringLiteral("1.0.0"); options.canonicalConfigPath = config;
    auto profile = Profile(); profile.inputMode = RunInputMode::CanonicalConfig; profile.canonicalConfigPath = config;
    options.requestedProfileJson = profile.toJson();
    SolverRunJob job(options); job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 25000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    const QString package = job.packageDirectory(), runId = job.runId();
    ResultDataset original;
    QVERIFY2(original.loadRunPackage(package, runId, &error), qPrintable(error));
    const QString id = EtaId(original, 5); const auto metadata = original.datasetMetadata(id); QVERIFY(metadata);
    const auto manifest = TerminalRunManifest::load(package, runId); QVERIFY(manifest.isValid());
    RestoreFiles restore;
    const QString raster = manifest.artifactPath(metadata->artifactId), index = manifest.artifactPath(QStringLiteral("result_index"));
    restore.remember(raster); restore.remember(index); restore.remember(QDir(package).filePath(QStringLiteral("run_manifest.json")));
    QByteArray changed;
    for (quint64 row = 0; row < metadata->rows; ++row) {
        for (quint64 column = 0; column < metadata->columns; ++column) changed += column ? " 9999" : "9999";
        changed += '\n';
    }
    QVERIFY(ReplaceArtifact(package, metadata->artifactId, changed));
    const auto changedManifest = TerminalRunManifest::load(package, runId); QVERIFY2(changedManifest.isValid(), qPrintable(changedManifest.error()));
    // The modified raster and ledger remain hash-valid; only their declared
    // relation to the untouched native polynomial is false.
    ResultDataset rejected;
    QVERIFY(!rejected.loadRunPackage(package, runId, &error));
    QVERIFY2(error.contains(QStringLiteral("native polynomial projection")), qPrintable(error));
    QVERIFY(!rejected.isLoaded());
    QVERIFY(original.isLoaded());
    auto explicitRaster = QJsonDocument::fromJson(Read(QDir(package).filePath(QStringLiteral("run_manifest.json")))).object();
    auto artifacts = explicitRaster.value(QStringLiteral("artifacts")).toArray();
    for (qsizetype artifactPosition = artifacts.size(); artifactPosition-- > 0;) {
        const QString artifactId = artifacts.at(artifactPosition).toObject().value(QStringLiteral("id")).toString();
        if (artifactId == QStringLiteral("native_result_index") || artifactId == QStringLiteral("prepared_result_geometry")) artifacts.removeAt(artifactPosition);
    }
    explicitRaster.insert(QStringLiteral("artifacts"), artifacts);
    auto effective = explicitRaster.value(QStringLiteral("effective_config")).toObject();
    auto output = effective.value(QStringLiteral("solver_output")).toObject();
    output.insert(QStringLiteral("native_request"), QJsonObject{{"quantity_mask", "0"}, {"basis_mask", "0"},
        {"allow_dynamic_mesh", false}, {"require_dynamic_mesh", false}});
    output.remove(QStringLiteral("native_output"));
    output.insert(QStringLiteral("raster_projection"), QStringLiteral("provider_root_raster_v1"));
    effective.insert(QStringLiteral("solver_output"), output); explicitRaster.insert(QStringLiteral("effective_config"), effective);
    QVERIFY(Write(QDir(package).filePath(QStringLiteral("run_manifest.json")), QJsonDocument(explicitRaster).toJson(QJsonDocument::Compact)));
    ResultDataset genericPositiveControl;
    QVERIFY2(genericPositiveControl.loadRunPackage(package, runId, &error), qPrintable(error));
    QVERIFY(!genericPositiveControl.nativeResults());
    QCOMPARE(genericPositiveControl.frame(id)->values.front(), 9999.0);
}

void SolverV2WorkflowTests::longHorizonsDoNotRelaxEarlyRasterTimeValidation()
{
    QTemporaryDir root;
    const QString input = root.filePath(QStringLiteral("terrain.asc")); QVERIFY(Write(input, Terrain));
    ParameterSet parameters; parameters.setTimesteps(5); parameters.setDeltaT(1e12);
    SolverRunOptions options;
    options.applicationDataDirectory = root.path(); options.runId = QStringLiteral("long-horizon-time");
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2); options.requiredSolverId = QStringLiteral("sdk-example-v2");
    options.requiredSolverVersion = QStringLiteral("1.0.0"); options.parameterSnapshot = parameters.toSnapshot(); options.bathymetryPath = input;
    auto profile = Profile(); profile.snapshotIntervalSteps = 2; options.requestedProfileJson = profile.toJson(); options.snapshotIntervalOverride = 2;
    SolverRunJob job(options); job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    const QString package = job.packageDirectory();
    QString error;
    ResultDataset original; QVERIFY2(original.loadRunPackage(package, options.runId, &error), qPrintable(error));
    const QString originalSha = original.manifestSha256();
    const auto manifest = TerminalRunManifest::load(package, options.runId); QVERIFY(manifest.isValid());
    const QString indexPath = manifest.artifactPath(QStringLiteral("result_index"));
    RestoreFiles restore; restore.remember(indexPath); restore.remember(QDir(package).filePath(QStringLiteral("run_manifest.json")));
    const auto valid = Read(indexPath); QVERIFY(valid.contains("dataset.0.time_seconds=0\n"));
    auto near = valid; near.replace("dataset.0.time_seconds=0\n", "dataset.0.time_seconds=1e-12\n");
    QVERIFY(ReplaceIndex(package, near));
    ResultDataset nearPositive;
    QVERIFY2(nearPositive.loadRunPackage(package, options.runId, &error), qPrintable(error));
    auto changed = valid; changed.replace("dataset.0.time_seconds=0\n", "dataset.0.time_seconds=1\n");
    QVERIFY(ReplaceIndex(package, changed));
    const auto ledgerPositive = TerminalRunManifest::load(package, options.runId);
    QVERIFY2(ledgerPositive.isValid(), qPrintable(ledgerPositive.error()));
    QVERIFY(!original.loadRunPackage(package, options.runId, &error));
    QVERIFY2(error.contains(QStringLiteral("cadence")), qPrintable(error));
    QCOMPARE(original.manifestSha256(), originalSha);
}

void SolverV2WorkflowTests::recognizedMetadataCannotDisableValidationWithWrongTypes()
{
    QTemporaryDir root;
    const QString input = root.filePath(QStringLiteral("terrain.asc")); QVERIFY(Write(input, Terrain));
    ParameterSet parameters; parameters.setTimesteps(2); parameters.setDeltaT(.25);
    SolverRunOptions options;
    options.applicationDataDirectory = root.path(); options.runId = QStringLiteral("metadata-types");
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2); options.requiredSolverId = QStringLiteral("sdk-example-v2");
    options.requiredSolverVersion = QStringLiteral("1.0.0"); options.parameterSnapshot = parameters.toSnapshot(); options.bathymetryPath = input;
    options.requestedProfileJson = Profile().toJson(); options.snapshotIntervalOverride = 0;
    SolverRunJob job(options); job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    const QString package = job.packageDirectory(), manifestPath = QDir(package).filePath(QStringLiteral("run_manifest.json"));
    RestoreFiles restore; restore.remember(manifestPath);
    const auto original = QJsonDocument::fromJson(Read(manifestPath)).object();
    const auto baseEffective = original.value(QStringLiteral("effective_config")).toObject();
    const auto baseOutput = baseEffective.value(QStringLiteral("solver_output")).toObject();
    for (const auto* fault : {"bad-gauge-points", "bad-native-mask", "empty-native-basis", "fractional-abi", "different-grid", "different-projection", "empty-gauge-cadence"}) {
        auto modified = original; auto effective = baseEffective; auto output = baseOutput;
        auto gauges = output.value(QStringLiteral("gauge_request")).toObject();
        auto native = output.value(QStringLiteral("native_request")).toObject();
        const QString key = QLatin1String(fault);
        if (key == QStringLiteral("bad-gauge-points")) gauges.insert(QStringLiteral("points"), "not-an-array");
        else if (key == QStringLiteral("bad-native-mask")) native.insert(QStringLiteral("quantity_mask"), 0);
        else if (key == QStringLiteral("empty-native-basis")) native.insert(QStringLiteral("basis_mask"), "1");
        else if (key == QStringLiteral("fractional-abi")) output.insert(QStringLiteral("abi_version"), 1.5);
        else if (key == QStringLiteral("different-grid")) output.insert(QStringLiteral("grid_identity"), QString(64, QLatin1Char('0')));
        else if (key == QStringLiteral("different-projection")) output.insert(QStringLiteral("raster_projection"), "root_cell_center_lagrange_v1");
        else if (key == QStringLiteral("empty-gauge-cadence")) gauges.insert(QStringLiteral("sample_interval_steps"), "1");
        output.insert(QStringLiteral("gauge_request"), gauges); output.insert(QStringLiteral("native_request"), native);
        effective.insert(QStringLiteral("solver_output"), output); modified.insert(QStringLiteral("effective_config"), effective);
        // Keep the ledger a generic import so this control exercises the
        // reader's semantic checks rather than the v2 producer-header gate.
        auto genericBuild = modified.value(QStringLiteral("build")).toObject();
        genericBuild.insert(QStringLiteral("interface"), QStringLiteral("legacy-import-fixture"));
        modified.insert(QStringLiteral("build"), genericBuild);
        QVERIFY(Write(manifestPath, QJsonDocument(modified).toJson(QJsonDocument::Compact)));
        const auto ledgerPositive = TerminalRunManifest::load(package, options.runId);
        QVERIFY2(ledgerPositive.isValid(), qPrintable(ledgerPositive.error()));
        ResultDataset rejected;
        QString error;
        QVERIFY2(!rejected.loadRunPackage(package, options.runId, &error), qPrintable(key));
        QVERIFY2(!error.isEmpty(), qPrintable(key));
        QVERIFY(!rejected.isLoaded());
    }
}

void SolverV2WorkflowTests::requestedBathymetryMustMatchTheOwnedNumericRoot()
{
    QTemporaryDir root;
    const QString input = root.filePath(QStringLiteral("terrain.asc")), configPath = root.filePath(QStringLiteral("scenario.json"));
    QVERIFY(Write(input, Terrain));
    auto config = Canonical(input, Terrain, QStringLiteral("EPSG:32654"), QStringLiteral("MSL"));
    auto output = config.value(QStringLiteral("output")).toObject(); output.insert(QStringLiteral("save_bathymetry"), true);
    config.insert(QStringLiteral("output"), output);
    QVERIFY(Write(configPath, QJsonDocument(config).toJson()));
    SolverRunOptions options;
    options.applicationDataDirectory = root.path(); options.runId = QStringLiteral("bathymetry-correlation");
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2); options.requiredSolverId = QStringLiteral("sdk-example-v2");
    options.requiredSolverVersion = QStringLiteral("1.0.0"); options.canonicalConfigPath = configPath;
    auto profile = Profile(); profile.inputMode = RunInputMode::CanonicalConfig; profile.canonicalConfigPath = configPath;
    options.requestedProfileJson = profile.toJson();
    SolverRunJob job(options); job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    const QString package = job.packageDirectory(), manifestPath = QDir(package).filePath(QStringLiteral("run_manifest.json"));
    ResultDataset original; QString error;
    QVERIFY2(original.loadRunPackage(package, options.runId, &error), qPrintable(error));
    const QString originalSha = original.manifestSha256();
    std::optional<TerminalResultDataset> bathymetry;
    for (const auto& id : original.datasetIds()) {
        const auto metadata = original.datasetMetadata(id);
        if (metadata && metadata->datasetType == QStringLiteral("bathymetry_depth")) bathymetry = metadata;
    }
    QVERIFY(bathymetry);
    const auto manifest = TerminalRunManifest::load(package, options.runId); QVERIFY(manifest.isValid());
    RestoreFiles restore; restore.remember(manifest.artifactPath(bathymetry->artifactId));
    restore.remember(manifest.artifactPath(QStringLiteral("result_index"))); restore.remember(manifestPath);
    QByteArray changed;
    for (quint64 row = 0; row < bathymetry->rows; ++row) {
        for (quint64 column = 0; column < bathymetry->columns; ++column) changed += column ? " 9999" : "9999";
        changed += '\n';
    }
    QVERIFY(ReplaceArtifact(package, bathymetry->artifactId, changed));
    const auto ledgerPositive = TerminalRunManifest::load(package, options.runId);
    QVERIFY2(ledgerPositive.isValid(), qPrintable(ledgerPositive.error()));
    QVERIFY(!original.loadRunPackage(package, options.runId, &error));
    QVERIFY2(error.contains(QStringLiteral("bathymetry"), Qt::CaseInsensitive) || error.contains(QStringLiteral("root"), Qt::CaseInsensitive), qPrintable(error));
    QCOMPARE(original.manifestSha256(), originalSha);
    auto explicitLegacy = QJsonDocument::fromJson(Read(manifestPath)).object();
    auto effective = explicitLegacy.value(QStringLiteral("effective_config")).toObject(); effective.remove(QStringLiteral("solver_output"));
    explicitLegacy.insert(QStringLiteral("effective_config"), effective);
    auto legacyBuild = explicitLegacy.value(QStringLiteral("build")).toObject();
    legacyBuild.insert(QStringLiteral("interface"), QStringLiteral("legacy-import-fixture"));
    explicitLegacy.insert(QStringLiteral("build"), legacyBuild);
    QVERIFY(Write(manifestPath, QJsonDocument(explicitLegacy).toJson(QJsonDocument::Compact)));
    ResultDataset numericPositiveControl;
    QVERIFY2(numericPositiveControl.loadRunPackage(package, options.runId, &error), qPrintable(error));
    QCOMPARE(numericPositiveControl.frame(bathymetry->id)->values.front(), 9999.0);
}

void SolverV2WorkflowTests::typedRasterUnitsAreVerifiedWithoutChangingLegacyImports()
{
    QTemporaryDir root;
    const QString input = root.filePath(QStringLiteral("terrain.asc")), configPath = root.filePath(QStringLiteral("scenario.json"));
    QVERIFY(Write(input, Terrain));
    auto config = Canonical(input, Terrain, QStringLiteral("EPSG:32654"), QStringLiteral("MSL"));
    auto requested = config.value(QStringLiteral("output")).toObject(); requested.insert(QStringLiteral("save_velocities"), true);
    config.insert(QStringLiteral("output"), requested);
    QVERIFY(Write(configPath, QJsonDocument(config).toJson()));
    SolverRunOptions options;
    options.applicationDataDirectory = root.path(); options.runId = QStringLiteral("typed-raster-units");
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2); options.requiredSolverId = QStringLiteral("sdk-example-v2");
    options.requiredSolverVersion = QStringLiteral("1.0.0"); options.canonicalConfigPath = configPath;
    auto profile = Profile(); profile.inputMode = RunInputMode::CanonicalConfig; profile.canonicalConfigPath = configPath;
    options.requestedProfileJson = profile.toJson();
    SolverRunJob job(options); job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    const QString package = job.packageDirectory(), manifestPath = QDir(package).filePath(QStringLiteral("run_manifest.json"));
    const auto manifest = TerminalRunManifest::load(package, options.runId); QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    const QString indexPath = manifest.artifactPath(QStringLiteral("result_index"));
    const QByteArray originalIndex = Read(indexPath), originalManifest = Read(manifestPath);
    RestoreFiles restore; restore.remember(indexPath); restore.remember(manifestPath);
    ResultDataset original; QString error;
    QVERIFY2(original.loadRunPackage(package, options.runId, &error), qPrintable(error));
    const QString originalSha = original.manifestSha256();
    QString eta, velocity;
    for (const auto& id : original.datasetIds()) {
        const auto metadata = original.datasetMetadata(id);
        if (metadata && metadata->datasetType == QStringLiteral("water_surface_elevation")) eta = id;
        if (metadata && metadata->datasetType == QStringLiteral("velocity_u")) velocity = id;
    }
    QVERIFY(!eta.isEmpty() && !velocity.isEmpty());
    for (const auto& replacement : {qMakePair(QByteArray(".units=m\n"), QByteArray(".units=cm\n")),
                                   qMakePair(QByteArray(".units=m/s\n"), QByteArray(".units=cm/s\n"))}) {
        QVERIFY(Write(manifestPath, originalManifest));
        QByteArray changed = originalIndex;
        QVERIFY(changed.contains(replacement.first)); changed.replace(replacement.first, replacement.second);
        QVERIFY(ReplaceIndex(package, changed));
        const auto ledgerPositive = TerminalRunManifest::load(package, options.runId);
        QVERIFY2(ledgerPositive.isValid(), qPrintable(ledgerPositive.error()));
        QVERIFY(!original.loadRunPackage(package, options.runId, &error));
        QVERIFY2(error.contains(QStringLiteral("units")), qPrintable(error));
        QCOMPARE(original.manifestSha256(), originalSha);
        QCOMPARE(original.datasetMetadata(eta)->units, QStringLiteral("m"));
        QCOMPARE(original.datasetMetadata(velocity)->units, QStringLiteral("m/s"));
        auto untyped = QJsonDocument::fromJson(Read(manifestPath)).object();
        auto effective = untyped.value(QStringLiteral("effective_config")).toObject(); effective.remove(QStringLiteral("solver_output"));
        untyped.insert(QStringLiteral("effective_config"), effective);
        // A recognized ABI v2 producer cannot remove its request contract.
        QVERIFY(Write(manifestPath, QJsonDocument(untyped).toJson(QJsonDocument::Compact)));
        const auto missingRequest = TerminalRunManifest::load(package, options.runId);
        QVERIFY(!missingRequest.isValid());
        auto legacyBuild = untyped.value(QStringLiteral("build")).toObject();
        legacyBuild.insert(QStringLiteral("interface"), QStringLiteral("legacy-import-fixture"));
        untyped.insert(QStringLiteral("build"), legacyBuild);
        QVERIFY(Write(manifestPath, QJsonDocument(untyped).toJson(QJsonDocument::Compact)));
        ResultDataset legacyPositive;
        QVERIFY2(legacyPositive.loadRunPackage(package, options.runId, &error), qPrintable(error));
        QCOMPARE(legacyPositive.datasetMetadata(eta)->units,
                 replacement.first == QByteArray(".units=m\n") ? QStringLiteral("cm") : QStringLiteral("m"));
        QCOMPARE(legacyPositive.datasetMetadata(velocity)->units,
                 replacement.first == QByteArray(".units=m/s\n") ? QStringLiteral("cm/s") : QStringLiteral("m/s"));
    }
}

int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiSolverV2Workflow-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    SolverV2WorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "SolverV2WorkflowTests.moc"
