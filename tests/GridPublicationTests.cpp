#include "model/ApplicationRetirementCoordinator.h"
#include "model/Project.h"
#include "model/ProjectRasterRuntime.h"
#include "model/QtThreadRetirementGroup.h"
#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "ui/MainWindow.h"
#include "ui/DomainBuilderWidget.h"
#include "io/AsyncGridLoader.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <memory>

namespace {
bool Write(const QString& path, const QByteArray& value)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(value) == value.size(); }
QByteArray Terrain(int value)
{ return "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n" + QByteArray::number(value) + " -2\n-3 -4\n"; }

struct RuntimeFixture
{
    ApplicationRetirementCoordinator owner{*QCoreApplication::instance()};
    QSharedPointer<Project> project = QSharedPointer<Project>::create();
    std::unique_ptr<MainWindow> window;
    RuntimeFixture() { window = std::make_unique<MainWindow>(project, project->views().front().id, nullptr, &owner); }
    ~RuntimeFixture()
    {
        window.reset(); // actual window destructor abandons exactly its own token
        owner.requestApplicationRetirement();
        QElapsedTimer deadline; deadline.start();
        while (!owner.isStopped() && deadline.elapsed() < 5000) QTest::qWait(1);
        if (!owner.isStopped()) qFatal("Grid-publication fixture refused unproved native teardown.");
    }
};
}

class GridPublicationTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void directReceiversCannotContinueOldGridPublication_data();
    void directReceiversCannotContinueOldGridPublication();
    void historyReceiversCannotCommitStalePaths_data();
    void historyReceiversCannotCommitStalePaths();
    void recursiveNewerParameterEditInvalidatesOwnTransition();
    void ordinaryOwnTransitionsFinishWithCurrentWitness();
    void ordinaryMainWindowRestoreCompletes();
    void ordinaryLoadCannotWriteDenseDataAfterOwnerRevisionChanges();
private:
    QTemporaryDir settings_;
};

void GridPublicationTests::initTestCase()
{
    QVERIFY(settings_.isValid());
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings_.path());
    QCoreApplication::setOrganizationName("RasterPublicationTests");
    QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::Id128));
}

void GridPublicationTests::directReceiversCannotContinueOldGridPublication_data()
{
    QTest::addColumn<QString>("boundary"); QTest::addColumn<QString>("mutation");
    for (const QString& boundary : {QStringLiteral("model"), QStringLiteral("grid"), QStringLiteral("parameters")})
        for (const QString& mutation : {QStringLiteral("reset"), QStringLiteral("adopt"), QStringLiteral("new-load")})
            QTest::newRow(qPrintable(boundary + '-' + mutation)) << boundary << mutation;
    QTest::newRow("parameters-recursive-newer-edit") << QString("parameters") << QString("parameter-edit");
}
void GridPublicationTests::directReceiversCannotContinueOldGridPublication()
{
#ifndef Q_OS_WIN
    QSKIP("Native registered source retirement is Windows-only in this slice.");
#else
    QFETCH(QString, boundary); QFETCH(QString, mutation);
    QTemporaryDir root; QVERIFY(root.isValid());
    const QString oldSource = root.filePath("old.asc"), replacement = root.filePath("replacement.asc"),
        newerSource = root.filePath("newer.asc");
    QVERIFY(Write(oldSource, Terrain(-10))); QVERIFY(Write(replacement, Terrain(-70)));
    QVERIFY(Write(newerSource, Terrain(-99)));
    RuntimeFixture f; auto* window = f.window.get(); QString error;
    auto initial = f.project->modelDraft();
    DomainBuilderWidget defaults;
    initial.domainPreparation = defaults.draftState();
    initial.domainPreparation.insert("source_path", oldSource);
    initial.domainPreparation.insert("horizontal_crs", "LOCAL_METRES");
    initial.domainPreparation.insert("vertical_datum", "MSL");
    QVERIFY(f.project->setModelDraft(initial, &error));
    f.project->setBathymetryPath(oldSource);
    auto pending = f.project->parameterSet()->toSnapshot(); pending.insert("timesteps", 123);
    window->pendingRunParameters_ = pending; window->pendingRunParameterPath_ = root.filePath("old.par");
    bool fired = false, mutationOkay = true;
    const auto mutate = [&] {
        if (fired) return;
        fired = true;
        if (mutation == "reset") f.project->createNew("newer-reset");
        else if (mutation == "adopt") {
            ProjectStorageDocument admitted; admitted.document = f.project->document();
            admitted.document.setName("newer-adopt");
            auto snapshot = f.project->parameterSet()->toSnapshot(); snapshot.insert("timesteps", 765);
            mutationOkay = admitted.document.setParameterSnapshot(snapshot, &error) &&
                f.project->adoptProjectDraft(std::move(admitted), &error, true);
        } else if (mutation == "parameter-edit") {
            auto newer = f.project->parameterSet()->toSnapshot(); newer.insert("timesteps", 456);
            mutationOkay = f.project->parameterSet()->applySnapshot(newer, &error);
        } else window->loadBathymetry(newerSource);
    };
    if (boundary == "model") connect(f.project.data(), &Project::modelDraftChanged, window, mutate, Qt::DirectConnection);
    else if (boundary == "grid") connect(f.project->gridDataset(), &GridDataset::dataLoaded, window, mutate, Qt::DirectConnection);
    else connect(f.project->parameterSet(), &ParameterSet::parameterChanged, window, mutate, Qt::DirectConnection);
    // Repair uses an actual private staging GridDataset. Restore leaves the
    // pending snapshot intact so model/grid/parameter boundaries are reached.
    window->loadBathymetry(replacement, true, {}, true);
    QTRY_VERIFY_WITH_TIMEOUT(fired, 5000); QVERIFY2(mutationOkay, qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(f.project->ioRetirementGroup()->retainedJobs() == 0, 5000);
    if (mutation == "new-load") {
        QCOMPARE(f.project->bathymetryPath(), newerSource);
        QVERIFY(f.project->gridDataset()->isLoaded()); QCOMPARE(f.project->gridDataset()->value(0, 0), 99.0);
        QVERIFY(f.project->parFilePath().isEmpty());
    } else if (mutation == "parameter-edit") {
        QCOMPARE(f.project->parameterSet()->toSnapshot().value("timesteps").toInt(), 456);
        QVERIFY(f.project->parFilePath().isEmpty()); QCOMPARE(f.project->bathymetryPath(), oldSource);
        QVERIFY(f.project->gridDataset()->isLoaded()); QCOMPARE(f.project->gridDataset()->value(0, 0), 70.0);
    } else {
        QCOMPARE(f.project->name(), mutation == "reset" ? QString("newer-reset") : QString("newer-adopt"));
        QVERIFY(!f.project->gridDataset()->isLoaded());
        if (mutation == "adopt") QCOMPARE(f.project->parameterSet()->toSnapshot().value("timesteps").toInt(), 765);
        else QVERIFY(f.project->bathymetryPath().isEmpty());
        QVERIFY(f.project->parFilePath().isEmpty());
    }
#endif
}

void GridPublicationTests::historyReceiversCannotCommitStalePaths_data()
{
    QTest::addColumn<bool>("parameterPath"); QTest::addColumn<QString>("mutation");
    for (bool parameter : {false, true})
        for (const QString& mutation : {QStringLiteral("reset"), QStringLiteral("adopt"), QStringLiteral("new-load")})
            QTest::newRow(qPrintable(QString(parameter ? "parameter-" : "terrain-") + mutation)) << parameter << mutation;
}
void GridPublicationTests::historyReceiversCannotCommitStalePaths()
{
#ifndef Q_OS_WIN
    QSKIP("Native registered source retirement is Windows-only in this slice.");
#else
    QFETCH(bool, parameterPath); QFETCH(QString, mutation);
    RuntimeFixture f; QString error;
    auto edited = f.project->modelDraft(); edited.rfProfile.notes = "history entry";
    QVERIFY(f.project->setModelDraft(edited, &error)); QVERIFY(f.project->canUndo());
    const auto generation = f.project->beginGridLoad();
    const auto token = f.project->captureGridPublication(generation); QVERIFY(token.isValid());
    bool fired = false, okay = true;
    connect(f.project.data(), &Project::historyChanged, f.window.get(), [&] {
        if (fired) return; fired = true;
        if (mutation == "reset") f.project->createNew("history-reset");
        else if (mutation == "adopt") {
            ProjectStorageDocument admitted; admitted.document = f.project->document();
            admitted.document.setName("history-adopt");
            okay = f.project->adoptProjectDraft(std::move(admitted), &error, true);
        } else (void)f.project->beginGridLoad();
    }, Qt::DirectConnection);
    const auto result = parameterPath ? f.project->commitGridParameterPath("offline-old.par", token, &error)
        : f.project->commitGridSourcePath("offline-old.asc", token, &error);
    QVERIFY(fired); QVERIFY(okay); QVERIFY(!result.isValid());
    QVERIFY(f.project->parFilePath().isEmpty()); QVERIFY(f.project->bathymetryPath().isEmpty());
#endif
}

void GridPublicationTests::recursiveNewerParameterEditInvalidatesOwnTransition()
{
#ifndef Q_OS_WIN
    QSKIP("Native registered source retirement is Windows-only in this slice.");
#else
    RuntimeFixture f; const auto token = f.project->captureGridPublication(f.project->beginGridLoad());
    QVERIFY(token.isValid()); bool fired = false;
    auto requested = f.project->parameterSet()->toSnapshot(); requested.insert("timesteps", 123);
    auto newer = requested; newer.insert("timesteps", 456);
    connect(f.project->parameterSet(), &ParameterSet::parameterChanged, f.window.get(), [&] {
        if (fired) return; fired = true; QVERIFY(f.project->parameterSet()->applySnapshot(newer));
    }, Qt::DirectConnection);
    const auto result = f.project->commitGridParameters(requested, token);
    QVERIFY(fired); QVERIFY(!result.isValid());
    QCOMPARE(f.project->parameterSet()->toSnapshot(), newer);
    QVERIFY(!f.project->commitGridParameterPath("old.par", token).isValid());
    QVERIFY(f.project->parFilePath().isEmpty());
#endif
}

void GridPublicationTests::ordinaryOwnTransitionsFinishWithCurrentWitness()
{
#ifndef Q_OS_WIN
    QSKIP("Native registered source retirement is Windows-only in this slice.");
#else
    RuntimeFixture f; QString error;
    auto token = f.project->captureGridPublication(f.project->beginGridLoad()); QVERIFY(token.isValid());
    auto requested = f.project->parameterSet()->toSnapshot(); requested.insert("timesteps", 123);
    token = f.project->commitGridParameters(requested, token, &error); QVERIFY2(token.isValid(), qPrintable(error));
    token = f.project->commitGridParameterPath("ordinary-offline.par", token, &error); QVERIFY2(token.isValid(), qPrintable(error));
    const auto before = token;
    token = f.project->commitGridSourcePath("ordinary-offline.asc", token, &error); QVERIFY2(token.isValid(), qPrintable(error));
    QVERIFY(f.project->isCurrentGridPublication(token)); QVERIFY(!f.project->isCurrentGridPublication(before));
    QCOMPARE(f.project->parFilePath(), QString("ordinary-offline.par"));
    QCOMPARE(f.project->bathymetryPath(), QString("ordinary-offline.asc"));
    QCOMPARE(f.project->parameterSet()->toSnapshot(), requested);
#endif
}

void GridPublicationTests::ordinaryMainWindowRestoreCompletes()
{
#ifndef Q_OS_WIN
    QSKIP("Native registered source retirement is Windows-only in this slice.");
#else
    QTemporaryDir root; QVERIFY(root.isValid());
    const QString source = root.filePath("ordinary.asc"); QVERIFY(Write(source, Terrain(-11)));
    RuntimeFixture f;
    auto requested = f.project->parameterSet()->toSnapshot(); requested.insert("timesteps", 123);
    f.window->pendingRunParameters_ = requested;
    f.window->pendingRunParameterPath_ = root.filePath("expected.par");
    f.window->loadBathymetry(source, true);
    QTRY_VERIFY_WITH_TIMEOUT(f.project->ioRetirementGroup()->retainedJobs() == 0, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(f.project->bathymetryPath(), source, 5000);
    QCOMPARE(f.project->parFilePath(), root.filePath("expected.par"));
    QCOMPARE(f.project->parameterSet()->toSnapshot(), requested);
    QVERIFY(f.project->gridDataset()->isLoaded()); QCOMPARE(f.project->gridDataset()->value(0, 0), 11.0);
#endif
}

void GridPublicationTests::ordinaryLoadCannotWriteDenseDataAfterOwnerRevisionChanges()
{
#ifndef Q_OS_WIN
    QSKIP("Native registered source retirement is Windows-only in this slice.");
#else
    QTemporaryDir root; QVERIFY(root.isValid());
    const auto original = root.filePath("original.asc"), replacement = root.filePath("replacement.asc");
    QVERIFY(Write(original, Terrain(-11))); QVERIFY(Write(replacement, Terrain(-99)));
    RuntimeFixture f; QString error;
    f.project->setBathymetryPath(original);
    QVERIFY2(f.project->gridDataset()->loadASC(original, &error), qPrintable(error));
    f.window->loadBathymetry(replacement);
    const auto issuedGeneration = f.window->gridLoaderGeneration_;
    QVERIFY(f.window->gridLoader_); QVERIFY(f.project->isCurrentGridLoad(issuedGeneration));
    // No event drain occurs before this value-only edit: even an already-ended
    // worker's finished-delivery must check the original publication token.
    f.project->setName("newer owner revision without a new grid generation");
    QVERIFY(f.project->isCurrentGridLoad(issuedGeneration));
    QTRY_VERIFY_WITH_TIMEOUT(!f.window->gridLoader_, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(f.project->ioRetirementGroup()->retainedJobs() == 0, 5000);
    QCOMPARE(f.project->bathymetryPath(), original);
    QVERIFY(f.project->gridDataset()->isLoaded()); QCOMPARE(f.project->gridDataset()->value(0, 0), 11.0);
    QCOMPARE(f.project->name(), QString("newer owner revision without a new grid generation"));
#endif
}

QTEST_MAIN(GridPublicationTests)
#include "GridPublicationTests.moc"
