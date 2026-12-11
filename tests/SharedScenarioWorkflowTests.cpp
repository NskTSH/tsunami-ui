#include "ui/ScenarioAuthoringCoordinator.h"
#include "ui/ScenarioEditor.h"
#include "ui/MainWindow.h"
#include "ui/DomainBuilderWidget.h"
#include "ui/BuildingEditor.h"
#include "ui/BuildingMapController.h"
#include "ui/BuildingMapTools.h"
#include "ui/GridViewerWidget.h"
#include "ui/GridScene.h"
#include "model/GridDataset.h"
#include "model/Project.h"
#include "model/ProjectScenarioAdmission.h"
#include "model/ScenarioConfigurationView.h"
#include "model/ParameterSet.h"
#include "model/EngineeringAuthoring.h"

#include <QAction>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QApplication>
#include <QFile>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGraphicsView>
#include <QDockWidget>
#include <QPushButton>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>
#include <atomic>
#include <future>
#include <thread>
#include <type_traits>
#include <utility>

namespace {
// MSVC std::async uses a PPL task; these HDF fixtures require actual native
// thread/TLS exit, not merely task completion, before QApplication teardown.
template<class F> auto NativeFixtureJob(F&& run)
{
    using Value=std::invoke_result_t<std::decay_t<F>>;
    std::packaged_task<Value()> task(std::forward<F>(run));
    auto future=task.get_future();std::thread native(std::move(task));
    native.join();return future.get();
}

bool Write(const QString& path,const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size(); }
bool Seed(Project& project,QString* error)
{
    WorkspaceScenarioDraft draft; draft.scenarioId="shared-scenario";
    draft.configuration=ScenarioDocument::newCoastalConfiguration();
    ProjectStorageDocument storage;
    auto profile=storage.document.runProfile(); profile.inputMode=RunInputMode::CanonicalConfig;
    return storage.document.setRunProfile(profile,error) && storage.document.setScenarioDraft(draft,error) &&
        project.adoptProjectDraft(std::move(storage),error,true);
}
// A second map (view) in the project as opened, without history: adding a map
// window is itself an undoable edit, which these tests do not exercise.
QString SecondView(Project& project)
{
    ProjectStorageDocument storage; storage.document=project.document();
    const QString view=storage.document.addView(); QString error;
    return !view.isEmpty() && project.adoptProjectDraft(std::move(storage),&error,true) ? view : QString();
}
struct Runtime {
    QSharedPointer<Project> project=QSharedPointer<Project>::create();
    ApplicationRetirementCoordinator retirement{*qApp};
    RetirementProjectToken projectToken;
    RetirementViewToken viewToken;
    ScenarioAuthoringCoordinator* coordinator=nullptr;
    bool start(QString* error) {
        coordinator=ScenarioAuthoringCoordinator::forProject(project.data());
        return retirement.ensureProject(project.staticCast<QObject>(),projectToken,error) &&
            retirement.attachView(projectToken,viewToken,error) &&
            coordinator->attachRetirement(&retirement,projectToken,error);
    }
    ~Runtime() {
        if(viewToken.isValid())retirement.abandonView(viewToken);
        QElapsedTimer timeout;timeout.start();
        while(retirement.hasPendingRetirement() && timeout.elapsed()<5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents,10);QThread::msleep(1);
        }
    }
};
QLineEdit* Field(ScenarioEditor& editor,const char* name) { return editor.findChild<QLineEdit*>(QLatin1String(name)); }
struct Gate {
    std::atomic_bool entered{false},released{false};
    bool wait(const LoadControl& control) {
        entered.store(true);
        while(!released.load() && !control.isCancelled()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return !control.isCancelled();
    }
};
struct Release { std::shared_ptr<Gate> gate; ~Release(){gate->released.store(true);} };
struct NativeTail {
    std::shared_ptr<Gate> gate;
    ~NativeTail(){gate->entered.store(true);while(!gate->released.load())std::this_thread::sleep_for(std::chrono::milliseconds(2));}
};
}

class SharedScenarioWorkflowTests final : public QObject
{
    Q_OBJECT
private slots:
    void twoHiddenWindowsMergeDisjointFieldsAndUndoOnce();
    void conflictRetainsBothTextsAndHasNoSideEffects();
    void invalidUnfocusedFieldBlocksEveryBoundary();
    void staleWorkerCannotPublishOrEraseNewText();
    void resetAndUndoInvalidateCapturedWorker();
    void coldRefreshObtainsProofWithoutUndoOrDirtyChange();
    void sourceReplacementIsOneWorkerTransactionAndOneLocator();
    void failedSourceReplacementPreservesAcceptedStateAndPendingPath();
    void saveOpenSchemaSixKeepsDraftAndPendingViewsIndependent();
    void modelParticipantAndScenarioUseOneCompoundUndo();
    void explicitImportDoesNotDiscardOtherViewPendingText();
    void missingRetirementOwnerCannotStartSourceWorker();
    void retirementWaitsForActualWorkerAndWatcherCleanup();
    void extractedPureOperationsMatchLegacyDocument();
    void invalidScenarioKeepsValidPendingDomainAndBuildingUnpublished();
    void disjointDomainBuildingAndScenarioAreOneUndo();
    void opaqueRoughnessDoesNotUseTerrainNormalization();
    void publicationSignalCannotEraseNewerRawText();
    void nativeTlsTailBlocksPublicationAndFinalRetirement();
    void staleEngineeringGeometryChangesRemainDistinctUntilExplicitDetach();
    void perInvocationCompletionCannotConsumeNextSettlement();
    void firstScenarioRejectsCompetingDomainSourceAndKeepsPending();
    void failedDrawThenEscapeNeverPublishesCancelledGeometry();
    void failedDrawThenMorePointsUsesLatestGeometry();
    void failedDeleteThenToolbarCancelDoesNotRemoveBuilding();
};

void SharedScenarioWorkflowTests::twoHiddenWindowsMergeDisjointFieldsAndUndoOnce()
{
    Runtime runtime; QString error; QVERIFY2(runtime.start(&error),qPrintable(error)); QVERIFY(Seed(*runtime.project,&error));
    MainWindow first(runtime.project,{},nullptr,&runtime.retirement);
    MainWindow second(runtime.project,SecondView(*runtime.project),nullptr,&runtime.retirement);
    QVERIFY(!first.isVisible()); QVERIFY(!second.isVisible());
    const auto original=runtime.project->document().scenarioDraft()->configuration;
    QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QSignalSpy parameters(runtime.project->parameterSet(),&ParameterSet::parameterChanged);
    auto* rows=Field(*first.scenarioEditor_,"grid.rows"); auto* step=Field(*second.scenarioEditor_,"time.step_seconds");
    QVERIFY(rows && step); rows->setText("7"); step->setText("0.025");
    QVERIFY2(first.settleAuthoring(true,&error),qPrintable(error));
    QCOMPARE(history.count(),1); QCOMPARE(parameters.count(),0);
    QCOMPARE(runtime.project->document().scenarioDraft()->configuration.value("grid").toObject().value("rows").toInt(),7);
    QCOMPARE(ScenarioConfigurationView::value(runtime.project->document().scenarioDraft()->configuration,"time.step_seconds").toDouble(),0.025);
    QVERIFY(!first.scenarioEditor_->isDirty()); QVERIFY(!second.scenarioEditor_->isDirty());
    auto* undo=first.findChild<QAction*>("workspaceUndoAction"); QVERIFY(undo); undo->trigger();
    QCOMPARE(runtime.project->document().scenarioDraft()->configuration,original);
    QVERIFY(!runtime.project->canUndo());
    QCOMPARE(first.scenarioEditor_->document().value("grid.rows"),original.value("grid").toObject().value("rows"));
}
void SharedScenarioWorkflowTests::conflictRetainsBothTextsAndHasNoSideEffects()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error));
    ScenarioEditor a,b; a.bindSharedProject(runtime.coordinator); b.bindSharedProject(runtime.coordinator);
    Field(a,"grid.rows")->setText("7"); Field(b,"grid.rows")->setText("8");
    const auto bytes=runtime.project->document().encode(); const auto revision=runtime.project->authoringRevision();
    QSignalSpy changes(runtime.project.data(),&Project::projectChanged),history(runtime.project.data(),&Project::historyChanged),workers(runtime.coordinator,&ScenarioAuthoringCoordinator::busyChanged);
    QCOMPARE(runtime.coordinator->settle(&error),ScenarioAuthoringCoordinator::StartResult::Rejected);
    QVERIFY(error.contains("/configuration/grid/rows"));
    QCOMPARE(runtime.project->document().encode(),bytes); QCOMPARE(runtime.project->authoringRevision(),revision);
    QCOMPARE(changes.count(),0); QCOMPARE(history.count(),0); QCOMPARE(workers.count(),0);
    QCOMPARE(Field(a,"grid.rows")->text(),QString("7")); QCOMPARE(Field(b,"grid.rows")->text(),QString("8"));
    QVERIFY(a.isDirty() && b.isDirty());
}
void SharedScenarioWorkflowTests::invalidUnfocusedFieldBlocksEveryBoundary()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error));
    MainWindow first(runtime.project,{},nullptr,&runtime.retirement),second(runtime.project,SecondView(*runtime.project),nullptr,&runtime.retirement);
    auto* invalid=Field(*second.scenarioEditor_,"time.step_seconds"); QVERIFY(invalid); invalid->setText("1e-");
    QVERIFY(!invalid->hasFocus()); const auto bytes=runtime.project->document().encode();
    QVERIFY(!first.settleAuthoring(true,&error)); QVERIFY(error.contains("finite"));
    WorkspaceDocument save; bool cancelled=false; QVERIFY(!runtime.project->captureProjectSave(save,&error,&cancelled)); QVERIFY(cancelled);
    auto* undo=first.findChild<QAction*>("workspaceUndoAction"); QVERIFY(undo); undo->trigger();
    ProjectMountLeaseSet lifetime; QVERIFY(!first.prepareCanonicalLaunch(lifetime));
    QCOMPARE(runtime.project->document().encode(),bytes); QCOMPARE(invalid->text(),QString("1e-")); QVERIFY(second.scenarioEditor_->isDirty());
}
void SharedScenarioWorkflowTests::staleWorkerCannotPublishOrEraseNewText()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error));
    ScenarioEditor editor; editor.bindSharedProject(runtime.coordinator); Field(editor,"grid.rows")->setText("7");
    const auto original=runtime.project->document().encode(); auto gate=std::make_shared<Gate>(); Release release{gate};
    QSignalSpy finished(runtime.coordinator,&ScenarioAuthoringCoordinator::settled);
    QCOMPARE(runtime.coordinator->settle(&error,[gate](const WorkspaceDocument&,ScenarioAuthoringWorkerValues&,QString*,const LoadControl& control){return gate->wait(control);}),ScenarioAuthoringCoordinator::StartResult::Pending);
    QTRY_VERIFY_WITH_TIMEOUT(gate->entered.load(),5000);
    Field(editor,"grid.rows")->setText("8"); // No editingFinished: generation must already change.
    gate->released.store(true); QTRY_COMPARE_WITH_TIMEOUT(finished.count(),1,5000);
    QVERIFY(!finished[0][0].toBool()); QVERIFY(finished[0][1].toString().contains("views changed"));
    QCOMPARE(runtime.project->document().encode(),original); QCOMPARE(Field(editor,"grid.rows")->text(),QString("8"));
    QVERIFY(editor.isDirty()); QVERIFY(!runtime.coordinator->isBusy());
}
void SharedScenarioWorkflowTests::resetAndUndoInvalidateCapturedWorker()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error));
    ScenarioEditor editor; editor.bindSharedProject(runtime.coordinator);
    QVERIFY(runtime.coordinator->settleAndWait(nullptr,&error));
    Field(editor,"grid.rows")->setText("7"); QVERIFY(runtime.coordinator->settleAndWait(nullptr,&error));
    auto gate=std::make_shared<Gate>(); Release release{gate}; QSignalSpy finished(runtime.coordinator,&ScenarioAuthoringCoordinator::settled);
    QCOMPARE(runtime.coordinator->settle(&error,[gate](const WorkspaceDocument&,ScenarioAuthoringWorkerValues&,QString*,const LoadControl& control){return gate->wait(control);}),ScenarioAuthoringCoordinator::StartResult::Pending);
    QTRY_VERIFY_WITH_TIMEOUT(gate->entered.load(),5000); const auto before=runtime.project->authoringRevision(); QVERIFY(runtime.project->undo());
    QVERIFY(runtime.project->authoringRevision()>before); const auto undone=runtime.project->document().encode();
    gate->released.store(true); QTRY_COMPARE_WITH_TIMEOUT(finished.count(),1,5000); QVERIFY(!finished[0][0].toBool());
    QCOMPARE(runtime.project->document().encode(),undone);
    runtime.project->createNew(); QVERIFY(!runtime.project->document().scenarioDraft());
    QVERIFY(!editor.document().isLoaded());
}
void SharedScenarioWorkflowTests::coldRefreshObtainsProofWithoutUndoOrDirtyChange()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error));
    ScenarioEditor editor; editor.bindSharedProject(runtime.coordinator);
    const auto revision=runtime.project->authoringRevision(); const bool dirty=runtime.project->isDirty();
    QSignalSpy history(runtime.project.data(),&Project::historyChanged),busy(runtime.coordinator,&ScenarioAuthoringCoordinator::busyChanged);
    QVERIFY2(runtime.coordinator->settleAndWait(nullptr,&error),qPrintable(error));
    QCOMPARE(busy.count(),2); QCOMPARE(history.count(),0); QCOMPARE(runtime.project->authoringRevision(),revision); QCOMPARE(runtime.project->isDirty(),dirty);
    Field(editor,"grid.rows")->setText("7");
    QCOMPARE(runtime.coordinator->settle(&error),ScenarioAuthoringCoordinator::StartResult::Completed);
    QCOMPARE(busy.count(),2); QCOMPARE(history.count(),1); // Real B proof, not a public verified flag.
}
void SharedScenarioWorkflowTests::sourceReplacementIsOneWorkerTransactionAndOneLocator()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error)); QTemporaryDir files; QVERIFY(files.isValid());
    const auto source=files.filePath("terrain.asc");
    QVERIFY(Write(source,"ncols 3\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -4 -8\n-16 -32 -64\n"));
    ScenarioEditor a,b; a.bindSharedProject(runtime.coordinator); b.bindSharedProject(runtime.coordinator);
    QVERIFY(a.stageSource("topobathymetry",source,{},&error)); Field(b,"grid.rows")->setText("7");
    QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY2(runtime.coordinator->settleAndWait(nullptr,&error),qPrintable(error)); QCOMPARE(history.count(),1);
    const auto& draft=*runtime.project->document().scenarioDraft(); QCOMPARE(draft.rasterInputs.size(),1);
    const auto* layer=runtime.project->document().layer(draft.rasterInputs[0].layerId); QVERIFY(layer && layer->rasterSource);
    QCOMPARE(layer->sourcePath,source); QCOMPARE(layer->rasterSource->quantity,WorkspaceInputQuantity::BedElevation);
    QCOMPARE(ScenarioConfigurationView::value(draft.configuration,"coastal_data.topobathymetry.asset.path").toString(),QString{});
    QCOMPARE(draft.configuration.value("inputs").toArray()[0].toObject().value("path").toString(),QString{});
    QCOMPARE(a.document().value("coastal_data.topobathymetry.asset.path").toString(),source);
    QVERIFY(runtime.project->runProfile().canonicalConfigPath.isEmpty());
    QVERIFY(runtime.project->undo()); QVERIFY(runtime.project->document().scenarioDraft()->rasterInputs.isEmpty());
}
void SharedScenarioWorkflowTests::failedSourceReplacementPreservesAcceptedStateAndPendingPath()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error)); QTemporaryDir files;
    ScenarioEditor editor; editor.bindSharedProject(runtime.coordinator);
    const auto missing=files.filePath("missing.asc"); QVERIFY(editor.stageSource("topobathymetry",missing,{},&error));
    const auto bytes=runtime.project->document().encode(); QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY(!runtime.coordinator->settleAndWait(nullptr,&error)); QVERIFY(!error.isEmpty());
    QCOMPARE(runtime.project->document().encode(),bytes); QCOMPARE(history.count(),0);
    QCOMPARE(Field(editor,"coastal_data.topobathymetry.asset.path")->text(),missing); QVERIFY(editor.isDirty());
}
void SharedScenarioWorkflowTests::saveOpenSchemaSixKeepsDraftAndPendingViewsIndependent()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error));
    ScenarioEditor editor; editor.bindSharedProject(runtime.coordinator); Field(editor,"grid.rows")->setText("7");
    QVERIFY(runtime.coordinator->settleAndWait(nullptr,&error)); WorkspaceDocument captured; QVERIFY(runtime.project->captureProjectSave(captured,&error));
    QTemporaryDir files; QVERIFY(files.isValid()); const auto destination=files.filePath("shared.tsunamiproj");
    struct Saved { ProjectStoragePlan plan; ProjectFileRevision revision; QString error; bool ok=false; };
    const auto saved=NativeFixtureJob([captured,destination] {
        Saved value; value.ok=ProjectStorage::prepare(captured,{},destination,ProjectStorageMode::Hdf5EmbeddedInputs,value.plan,&value.error) &&
            ProjectStorage::write(value.plan,destination,&value.error,{}, {},&value.revision); return value;
    });
    QVERIFY2(saved.ok,qPrintable(saved.error));
    QVERIFY(runtime.project->publishProjectSave(captured,destination,ProjectStorageMode::Hdf5EmbeddedInputs,&error,saved.revision,&saved.plan.publishedDocument));
    Field(editor,"grid.rows")->setText("8");
    struct Opened { ProjectStorageDocument storage; QString error; bool ok=false; };
    auto opened=NativeFixtureJob([destination,cache=files.filePath("cache")] {
        Opened value; value.ok=ProjectStorage::read(destination,value.storage,&value.error,{},cache); return value;
    }); QVERIFY2(opened.ok,qPrintable(opened.error));
    QCOMPARE(QJsonDocument::fromJson(opened.storage.document.encode()).object().value("schema_version").toInt(),WorkspaceDocument::CurrentSchemaVersion);
    Project cold; QVERIFY(cold.adoptProjectStorage(destination,std::move(opened.storage),&error,true));
    QCOMPARE(ScenarioConfigurationView::value(cold.document().scenarioDraft()->configuration,"grid.rows").toInt(),7);
    QCOMPARE(Field(editor,"grid.rows")->text(),QString("8")); QVERIFY(editor.isDirty());
}
void SharedScenarioWorkflowTests::modelParticipantAndScenarioUseOneCompoundUndo()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error));
    ScenarioEditor editor; editor.bindSharedProject(runtime.coordinator); Field(editor,"grid.rows")->setText("7");
    QObject lifetime; auto base=runtime.project->modelDraft(); const auto initial=base; auto proposed=base; proposed.rfProfile.notes="Combined engineering authoring";
    quint64 generation=1; int accepts=0;
    QVERIFY(runtime.coordinator->registerModelView(&lifetime,[&](ScenarioModelEdit& edit,QString*){edit={base,proposed,generation};return true;},
        [&]{return generation;},[&](const ModelDraft& accepted){base=proposed=accepted;++accepts;},&error));
    QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY2(runtime.coordinator->settleAndWait(nullptr,&error),qPrintable(error)); QCOMPARE(history.count(),1); QCOMPARE(accepts,1);
    QCOMPARE(runtime.project->modelDraft().rfProfile.notes,QString("Combined engineering authoring"));
    QVERIFY(runtime.project->undo()); QVERIFY(runtime.project->modelDraft()==initial);
    QCOMPARE(ScenarioConfigurationView::value(runtime.project->document().scenarioDraft()->configuration,"grid.rows").toInt(),6);
}
void SharedScenarioWorkflowTests::explicitImportDoesNotDiscardOtherViewPendingText()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error)); QTemporaryDir files;
    const auto path=files.filePath("import.json"); QVERIFY(Write(path,QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson()));
    ScenarioEditor a,b; a.bindSharedProject(runtime.coordinator); b.bindSharedProject(runtime.coordinator); Field(b,"grid.rows")->setText("7");
    const auto bytes=runtime.project->document().encode(); QVERIFY(!a.openConfig(path,&error));
    QVERIFY(error.contains("pending")); QCOMPARE(runtime.project->document().encode(),bytes); QCOMPARE(Field(b,"grid.rows")->text(),QString("7"));
    b.discardSharedPending(); QVERIFY2(a.openConfig(path,&error),qPrintable(error)); QVERIFY(a.configPath().isEmpty());
    QVERIFY(runtime.project->runProfile().canonicalConfigPath.isEmpty());
}
void SharedScenarioWorkflowTests::missingRetirementOwnerCannotStartSourceWorker()
{
    auto project=QSharedPointer<Project>::create(); QString error; QVERIFY(Seed(*project,&error));
    auto* coordinator=ScenarioAuthoringCoordinator::forProject(project.data()); ScenarioEditor editor; editor.bindSharedProject(coordinator);
    const auto bytes=project->document().encode();
    QCOMPARE(coordinator->settle(&error),ScenarioAuthoringCoordinator::StartResult::Rejected);
    QVERIFY(error.contains("retirement owner")); QVERIFY(!coordinator->isBusy()); QCOMPARE(project->document().encode(),bytes);
}
void SharedScenarioWorkflowTests::retirementWaitsForActualWorkerAndWatcherCleanup()
{
    Runtime runtime; QString error; QVERIFY(runtime.start(&error)); QVERIFY(Seed(*runtime.project,&error));
    ScenarioEditor editor; editor.bindSharedProject(runtime.coordinator); auto gate=std::make_shared<Gate>(); Release release{gate};
    QSignalSpy finished(runtime.coordinator,&ScenarioAuthoringCoordinator::settled);
    QCOMPARE(runtime.coordinator->settle(&error,[gate](const WorkspaceDocument&,ScenarioAuthoringWorkerValues&,QString*,const LoadControl& control){return gate->wait(control);}),ScenarioAuthoringCoordinator::StartResult::Pending);
    QTRY_VERIFY_WITH_TIMEOUT(gate->entered.load(),5000);
    QCOMPARE(runtime.retirement.beginViewClose(runtime.viewToken,1,&error),ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(),1,5000); QVERIFY(!finished[0][0].toBool());
    QTRY_VERIFY_WITH_TIMEOUT(runtime.retirement.isStopped(),5000);
    QCOMPARE(runtime.retirement.beginViewClose(runtime.viewToken,1,&error),ApplicationRetirementCoordinator::CloseDisposition::Ready);
    QVERIFY(runtime.retirement.completeViewClose(runtime.viewToken,1,&error));
    Field(editor,"grid.rows")->setText("7");
    QCOMPARE(runtime.coordinator->settle(&error),ScenarioAuthoringCoordinator::StartResult::Rejected); // No value/worker readmission.
}
void SharedScenarioWorkflowTests::extractedPureOperationsMatchLegacyDocument()
{
    auto configuration=ScenarioDocument::newCoastalConfiguration(); ScenarioDocument legacy; QVERIFY(legacy.setConfiguration(configuration)); QString error;
    for (const auto& section : {QStringLiteral("coastal_patch"),QStringLiteral("coastal_data.roughness"),QStringLiteral("urban_porous_drag"),QStringLiteral("coastal_data.structures")}) {
        QVERIFY2(ScenarioConfigurationView::setSectionEnabled(configuration,section,true,&error),qPrintable(error));
        QVERIFY(legacy.setSectionEnabled(section,true,&error)); QCOMPARE(configuration,legacy.configuration());
    }
    QVERIFY(ScenarioConfigurationView::setValue(configuration,"grid.rows",7,&error)); QVERIFY(legacy.setValue("grid.rows",7,&error));
    QCOMPARE(ScenarioConfigurationView::geometry(configuration).summary,legacy.geometry().summary);
    QCOMPARE(configuration,legacy.configuration());
    const auto before=configuration; QJsonValue deep=1; for(int i=0;i<1500;++i)deep=QJsonObject{{"x",deep}};
    QVERIFY(!ScenarioConfigurationView::setValue(configuration,"unknown",deep,&error)); QCOMPARE(configuration,before);
    QVERIFY(!ScenarioConfigurationView::setValue(configuration,"metadata..x",1,&error));QCOMPARE(configuration,before);
    QVERIFY(!legacy.setValue("metadata..x",1,&error));QCOMPARE(legacy.configuration(),before);
}

namespace {
bool SeedForms(Project& project,QString* error)
{
    DomainBuilderWidget defaults;
    auto model=project.modelDraft();model.domainPreparation=defaults.draftState();
    BuildingModel building;building.id="building-main";building.name="Initial";
    building.horizontalCrs="Declared Cartesian metres";building.verticalDatum="Declared datum";
    building.footprint={{0,0},{10,0},{10,10},{0,10}};model.buildings={building};
    ProjectStorageDocument storage;storage.document=project.document();
    return storage.document.setModelDraft(model,error) && project.adoptProjectDraft(std::move(storage),error,true);
}
}
void SharedScenarioWorkflowTests::invalidScenarioKeepsValidPendingDomainAndBuildingUnpublished()
{
    Runtime runtime;QString error;QVERIFY(runtime.start(&error));QVERIFY(Seed(*runtime.project,&error));QVERIFY(SeedForms(*runtime.project,&error));
    MainWindow first(runtime.project,{},nullptr,&runtime.retirement),second(runtime.project,SecondView(*runtime.project),nullptr,&runtime.retirement);
    auto* name=first.buildingEditor_->findChild<QLineEdit*>("building_name");QVERIFY(name);name->setText("Pending building");
    auto state=second.domainBuilder_->draftState();auto runup=state.value("runup").toObject();runup.insert("source_license","Pending domain metadata");state.insert("runup",runup);
    QVERIFY(second.domainBuilder_->setDraftState(state,&error));
    Field(*second.scenarioEditor_,"time.step_seconds")->setText("unfinished-");
    const auto bytes=runtime.project->document().encode();const auto revision=runtime.project->authoringRevision();const auto leases=runtime.project->sourceLifetime();
    QSignalSpy history(runtime.project.data(),&Project::historyChanged),changes(runtime.project.data(),&Project::projectChanged),busy(runtime.coordinator,&ScenarioAuthoringCoordinator::busyChanged);
    QVERIFY(!first.settleAuthoring(true,&error));
    QCOMPARE(runtime.project->document().encode(),bytes);QCOMPARE(runtime.project->authoringRevision(),revision);QVERIFY(runtime.project->sourceLifetime()==leases);
    QCOMPARE(history.count(),0);QCOMPARE(changes.count(),0);QCOMPARE(busy.count(),0);
    QCOMPARE(name->text(),QString("Pending building"));QVERIFY(first.buildingEditor_->hasPendingEdits());QVERIFY(second.domainBuilder_->hasPendingDraft());
    QCOMPARE(Field(*second.scenarioEditor_,"time.step_seconds")->text(),QString("unfinished-"));
}
void SharedScenarioWorkflowTests::disjointDomainBuildingAndScenarioAreOneUndo()
{
    Runtime runtime;QString error;QVERIFY(runtime.start(&error));QVERIFY(Seed(*runtime.project,&error));QVERIFY(SeedForms(*runtime.project,&error));
    MainWindow first(runtime.project,{},nullptr,&runtime.retirement),second(runtime.project,SecondView(*runtime.project),nullptr,&runtime.retirement);
    const auto original=runtime.project->document().modelDraft();const auto scenario=*runtime.project->document().scenarioDraft();
    auto* name=first.buildingEditor_->findChild<QLineEdit*>("building_name");QVERIFY(name);name->setText("Combined building");
    auto state=second.domainBuilder_->draftState();auto runup=state.value("runup").toObject();runup.insert("source_license","Combined license");state.insert("runup",runup);
    QVERIFY(second.domainBuilder_->setDraftState(state,&error));Field(*second.scenarioEditor_,"grid.rows")->setText("7");
    QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY2(first.settleAuthoring(true,&error),qPrintable(error));QCOMPARE(history.count(),1);
    QCOMPARE(runtime.project->modelDraft().buildings[0].name,QString("Combined building"));
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("runup").toObject().value("source_license").toString(),QString("Combined license"));
    QVERIFY(!first.buildingEditor_->hasPendingEdits());QVERIFY(!second.domainBuilder_->hasPendingDraft());
    QVERIFY(runtime.project->undo());QVERIFY(runtime.project->modelDraft()==original);QVERIFY(*runtime.project->document().scenarioDraft()==scenario);
    QVERIFY(!runtime.project->canUndo());
}
void SharedScenarioWorkflowTests::opaqueRoughnessDoesNotUseTerrainNormalization()
{
    Runtime runtime;QString error;QVERIFY(runtime.start(&error));QVERIFY(Seed(*runtime.project,&error));QTemporaryDir files;
    const auto path=files.filePath("roughness.asc");const QByteArray bytes("opaque scalar port bytes; numerical scalar admission belongs to provider preparation\n");QVERIFY(Write(path,bytes));
    ScenarioEditor editor;editor.bindSharedProject(runtime.coordinator);
    auto* enabled=editor.findChild<QCheckBox*>("coastal_data.roughness.enabled");QVERIFY(enabled);enabled->setChecked(true);
    QVERIFY(editor.stageSource("roughness",path,{},&error));QVERIFY2(runtime.coordinator->settleAndWait(nullptr,&error),qPrintable(error));
    const auto assets=runtime.project->document().scenarioAssets();QCOMPARE(assets.size(),1);
    QCOMPARE(assets[0].binding.quantity,WorkspaceInputQuantity::ManningCoefficient);QVERIFY(!assets[0].binding.terrain);
    QCOMPARE(assets[0].binding.encodedBytes,static_cast<quint64>(bytes.size()));
    RasterImportOptions wrong;wrong.verticalConvention="positive_down";QVERIFY(!editor.stageSource("roughness",path,wrong,&error));
}
void SharedScenarioWorkflowTests::publicationSignalCannotEraseNewerRawText()
{
    Runtime runtime;QString error;QVERIFY(runtime.start(&error));QVERIFY(Seed(*runtime.project,&error));
    ScenarioEditor editor;editor.bindSharedProject(runtime.coordinator);QVERIFY(runtime.coordinator->settleAndWait(nullptr,&error));
    Field(editor,"grid.rows")->setText("7");
    const auto connection=connect(runtime.project.data(),&Project::scenarioAuthoringCommitted,&editor,[&]{Field(editor,"grid.rows")->setText("8");});
    QVERIFY(runtime.coordinator->settleAndWait(nullptr,&error));disconnect(connection);
    QCOMPARE(ScenarioConfigurationView::value(runtime.project->document().scenarioDraft()->configuration,"grid.rows").toInt(),7);
    QCOMPARE(Field(editor,"grid.rows")->text(),QString("8"));QVERIFY(editor.isDirty());
}
void SharedScenarioWorkflowTests::nativeTlsTailBlocksPublicationAndFinalRetirement()
{
    Runtime runtime;QString error;QVERIFY(runtime.start(&error));QVERIFY(Seed(*runtime.project,&error));
    ScenarioEditor editor;editor.bindSharedProject(runtime.coordinator);Field(editor,"grid.rows")->setText("7");
    auto tail=std::make_shared<Gate>();Release release{tail};const auto original=runtime.project->document().encode();
    QSignalSpy settled(runtime.coordinator,&ScenarioAuthoringCoordinator::settled);
    QCOMPARE(runtime.coordinator->settle(&error,[tail](const WorkspaceDocument&,ScenarioAuthoringWorkerValues&,QString*,const LoadControl&){
        static thread_local std::unique_ptr<NativeTail> native;
        native=std::make_unique<NativeTail>();native->gate=tail;return true;
    }),ScenarioAuthoringCoordinator::StartResult::Pending);
    QTRY_VERIFY_WITH_TIMEOUT(tail->entered.load(),5000); // run() has returned; TLS is still alive.
    QCOMPARE(settled.count(),0);QVERIFY(runtime.coordinator->isBusy());QCOMPARE(runtime.project->document().encode(),original);
    QCOMPARE(runtime.retirement.beginViewClose(runtime.viewToken,5,&error),ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    QVERIFY(!runtime.retirement.isStopped());
    tail->released.store(true);QTRY_COMPARE_WITH_TIMEOUT(settled.count(),1,5000);
    QVERIFY(!settled[0][0].toBool());QCOMPARE(runtime.project->document().encode(),original);
    QTRY_VERIFY_WITH_TIMEOUT(runtime.retirement.isStopped(),5000);
    QVERIFY(runtime.retirement.completeViewClose(runtime.viewToken,5,&error));
}
void SharedScenarioWorkflowTests::staleEngineeringGeometryChangesRemainDistinctUntilExplicitDetach()
{
    Runtime runtime;QString error;QVERIFY(runtime.start(&error));QVERIFY(Seed(*runtime.project,&error));QTemporaryDir files;QVERIFY(files.isValid());
    const QByteArray assetBytes("synthetic structural bytes; not provider-admitted"),snapshotBytes("synthetic recorded bytes; not result-admitted");
    const auto assetPath=files.filePath("structure.json"),snapshotPath=files.filePath("loads.bin");QVERIFY(Write(assetPath,assetBytes));QVERIFY(Write(snapshotPath,snapshotBytes));
    const auto sha=[](const QByteArray& b){return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex());};
    auto accepted=runtime.project->modelDraft();BuildingModel building;building.id="house";building.horizontalCrs="EPSG:32654";building.verticalDatum="MSL";
    building.footprint={{0,0},{4,0},{4,3},{0,3}};accepted.buildings={building};
    RfDesignCase rf;rf.id="wave";rf.name="Synthetic metadata";accepted.rfProfile.cases={rf};
    StructuralModelAssetRef model;model.assetId="asset";model.modelId="model";model.modelRevision="r1";model.asset={assetPath,sha(assetBytes),static_cast<quint64>(assetBytes.size())};
    EngineeringRecordedLoadSource recorded;recorded.runId="synthetic-run";recorded.datasetId="building-loads";recorded.objectId=building.id;
    recorded.runManifestSha256=QString(64,'a');recorded.geometrySha256=QString(64,'b');recorded.rootBindingSha256=QString(64,'c');
    recorded.geometryArtifactSha256=QString(64,'d');recorded.loadsArtifactSha256=QString(64,'e');
    recorded.authoringGeometrySha256=QString::fromLatin1(engineeringGeometrySha256(building));recorded.horizontalCrs=building.horizontalCrs;recorded.verticalDatum=building.verticalDatum;
    recorded.timeGridSha256=QString::fromLatin1(engineeringTimeGridSha256({0,1,2},{0,0.25,1}));recorded.referenceXyzM={2,1.5,0};
    recorded.sampleCount=3;recorded.firstCompletedStep=0;recorded.lastCompletedStep=2;recorded.firstTimeS=0;recorded.lastTimeS=1;
    EngineeringCaseBinding wave;wave.id="binding";wave.rfCaseId=rf.id;wave.kind="recorded_object_loads";wave.actionId="synthetic-action";wave.basis="Authoring metadata fixture only";
    wave.recorded=recorded;wave.loadSnapshot=EngineeringAssetLocator{snapshotPath,sha(snapshotBytes),static_cast<quint64>(snapshotBytes.size())};
    EngineeringObjectPlan plan;plan.objectId=building.id;plan.modelAssetId=model.assetId;plan.caseBindings={wave};
    EngineeringDraft engineering;engineering.models={model};engineering.plans={plan};accepted.engineering=engineering;
    QVERIFY2(accepted.validate(&error),qPrintable(error));
    ProjectStorageDocument storage;storage.document=runtime.project->document();QVERIFY(storage.document.setModelDraft(accepted,&error));QVERIFY(runtime.project->adoptProjectDraft(std::move(storage),&error,true));
    auto proposed=accepted;proposed.buildings[0].height+=1;auto second=accepted;second.buildings[0].height+=2;
    QVERIFY(proposed.toJson().isEmpty());QVERIFY(second.toJson().isEmpty());QVERIFY(proposed.toAuthoringJson()!=second.toAuthoringJson());
    QObject lifetime;quint64 generation=1;int accepts=0;
    QVERIFY(runtime.coordinator->registerModelView(&lifetime,[&](ScenarioModelEdit& edit,QString*){edit={accepted,proposed,generation};return true;},
        [&]{return generation;},[&](const ModelDraft& current){accepted=proposed=current;++generation;++accepts;},&error));
    const auto before=runtime.project->document().encode();
    QCOMPARE(runtime.coordinator->settle(&error),ScenarioAuthoringCoordinator::StartResult::Rejected);QCOMPARE(accepts,0);
    QCOMPARE(runtime.project->document().encode(),before);
    proposed=second;++generation;runtime.project->setName("Unrelated metadata refresh");QCOMPARE(accepts,0); // {}=={} is never a clean-view test.
    QCOMPARE(runtime.coordinator->settle(&error),ScenarioAuthoringCoordinator::StartResult::Rejected);QCOMPARE(accepts,0);
    const auto original=runtime.project->modelDraft();QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY2(runtime.coordinator->settleAndWait(nullptr,&error,[](const WorkspaceDocument&,ScenarioAuthoringWorkerValues& values,QString* problem,const LoadControl&){
        ModelDraft repaired;if(!ModelDraft::fromAuthoringJson(values.model,repaired,problem))return false;
        if(repaired.buildings.size()!=1 || repaired.buildings[0].height!=12)return false;
        repaired.engineering.reset();values.model=repaired.toJson();return !values.model.isEmpty();
    }),qPrintable(error));
    QCOMPARE(accepts,1);QCOMPARE(history.count(),1);QCOMPARE(runtime.project->modelDraft().buildings[0].height,12.0);QVERIFY(!runtime.project->modelDraft().engineering);
    QVERIFY(runtime.project->undo());QVERIFY(runtime.project->modelDraft()==original);QVERIFY(runtime.project->modelDraft().engineering);
}
void SharedScenarioWorkflowTests::perInvocationCompletionCannotConsumeNextSettlement()
{
    Runtime runtime;QString error;QVERIFY(runtime.start(&error));QVERIFY(Seed(*runtime.project,&error));
    ScenarioEditor editor;editor.bindSharedProject(runtime.coordinator);QVERIFY(runtime.coordinator->settleAndWait(nullptr,&error));
    QObject observer;int oldQueuedTerminals=0,syncCallbacks=0,pendingCallbacks=0;
    connect(runtime.coordinator,&ScenarioAuthoringCoordinator::settled,&observer,[&](bool,const QString&){++oldQueuedTerminals;},Qt::QueuedConnection);
    Field(editor,"grid.rows")->setText("7");
    QCOMPARE(runtime.coordinator->settle(&error,{},[&](bool,const QString&){++syncCallbacks;}),ScenarioAuthoringCoordinator::StartResult::Completed);
    QCOMPARE(syncCallbacks,0);QCOMPARE(oldQueuedTerminals,0);
    auto gate=std::make_shared<Gate>();Release release{gate};
    QCOMPARE(runtime.coordinator->settle(&error,[gate](const WorkspaceDocument&,ScenarioAuthoringWorkerValues&,QString*,const LoadControl& control){return gate->wait(control);},
        [&](bool ok,const QString&){QVERIFY(ok);++pendingCallbacks;}),ScenarioAuthoringCoordinator::StartResult::Pending);
    QTRY_VERIFY_WITH_TIMEOUT(gate->entered.load(),5000);QVERIFY(oldQueuedTerminals>=1);
    QCOMPARE(pendingCallbacks,0);QVERIFY(runtime.coordinator->isBusy());
    QCOMPARE(runtime.coordinator->settle(&error,{},[&](bool,const QString&){++syncCallbacks;}),ScenarioAuthoringCoordinator::StartResult::Rejected);
    QCOMPARE(syncCallbacks,0);gate->released.store(true);
    QTRY_COMPARE_WITH_TIMEOUT(pendingCallbacks,1,5000);QVERIFY(!runtime.coordinator->isBusy());
    QCoreApplication::processEvents();QCOMPARE(pendingCallbacks,1);QCOMPARE(syncCallbacks,0);
}
void SharedScenarioWorkflowTests::firstScenarioRejectsCompetingDomainSourceAndKeepsPending()
{
    QTemporaryDir files;QVERIFY(files.isValid());Runtime runtime;QString error;QVERIFY(runtime.start(&error));
    const QByteArray bytes("ncols 3\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-1 -2 -3\n-4 -5 -6\n");
    const auto a=files.filePath("a.asc"),b=files.filePath("b.asc");QVERIFY(Write(a,bytes));QVERIFY(Write(b,bytes));
    MainWindow window(runtime.project,{},nullptr,&runtime.retirement);QVERIFY(!runtime.project->document().scenarioDraft());
    QVERIFY(!runtime.coordinator->hasScenarioIntent());
    auto* create=window.scenarioEditor_->findChild<QPushButton*>("scenarioNewButton");QVERIFY(create);create->click();
    QVERIFY(runtime.coordinator->hasScenarioIntent());
    QVERIFY(window.scenarioEditor_->stageSource("topobathymetry",a,{},&error));
    auto domain=window.domainBuilder_->draftState();domain.insert("source_path",b);domain.insert("output_directory",files.filePath("prepared"));
    domain.insert("horizontal_crs","LOCAL_METRES");domain.insert("vertical_datum","MSL");QVERIFY(window.domainBuilder_->setDraftState(domain,&error));
    const auto original=runtime.project->document().encode();const auto revision=runtime.project->authoringRevision();const auto leases=runtime.project->sourceLifetime();
    QSignalSpy history(runtime.project.data(),&Project::historyChanged),busy(runtime.coordinator,&ScenarioAuthoringCoordinator::busyChanged);
    QCOMPARE(runtime.coordinator->settle(&error),ScenarioAuthoringCoordinator::StartResult::Rejected);QVERIFY(error.contains("/sources/topobathymetry/path"));
    QCOMPARE(runtime.project->document().encode(),original);QCOMPARE(runtime.project->authoringRevision(),revision);QVERIFY(runtime.project->sourceLifetime()==leases);
    QCOMPARE(history.count(),0);QCOMPARE(busy.count(),0);QCOMPARE(window.domainBuilder_->draftState().value("source_path").toString(),b);
    QCOMPARE(window.scenarioEditor_->document().value("coastal_data.topobathymetry.asset.path").toString(),a);
    domain.insert("source_path",a);QVERIFY(window.domainBuilder_->setDraftState(domain,&error));
    auto* crs=Field(*window.scenarioEditor_,"coastal_data.horizontal_crs");QVERIFY(crs);crs->setText("OTHER_METRES");
    QCOMPARE(runtime.coordinator->settle(&error),ScenarioAuthoringCoordinator::StartResult::Rejected);QVERIFY(error.contains("coordinate"));
    QCOMPARE(runtime.project->document().encode(),original);crs->setText("LOCAL_METRES");
    QVERIFY2(window.settleAuthoring(true,&error),qPrintable(error));QCOMPARE(history.count(),1);
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("source_path").toString(),a);
    QCOMPARE(runtime.project->document().scenarioDraft()->rasterInputs.size(),1);
    const auto* layer=runtime.project->document().layer(runtime.project->document().scenarioDraft()->rasterInputs[0].layerId);QVERIFY(layer);QCOMPARE(layer->sourcePath,a);
    QVERIFY(runtime.project->undo());QVERIFY(!runtime.project->document().scenarioDraft());QVERIFY(runtime.project->modelDraft().domainPreparation.isEmpty());
}
namespace {
bool SeedMap(Runtime& runtime,QTemporaryDir& directory,QString* error)
{
    QByteArray bytes("ncols 16\nnrows 16\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n");
    for(int row=0;row<16;++row)bytes+=QByteArray("-10 ").repeated(15)+"-10\n";
    const auto source=directory.filePath("terrain.asc");if(!Write(source,bytes))return false;
    DomainBuilderWidget defaults;auto model=runtime.project->modelDraft();model.domainPreparation=defaults.draftState();
    model.domainPreparation.insert("source_path",source);model.domainPreparation.insert("output_directory",directory.filePath("prepared"));
    model.domainPreparation.insert("horizontal_crs","LOCAL_METRES");model.domainPreparation.insert("vertical_datum","MSL");
    runtime.project->setBathymetryPath(source);
    if(!runtime.project->gridDataset()->loadASC(source,error) || !runtime.project->setModelDraft(model,error))return false;
    auto config=ScenarioDocument::newCoastalConfiguration();
    if(!ScenarioConfigurationView::setValue(config,"coastal_data.horizontal_crs","LOCAL_METRES",error) ||
       !ScenarioConfigurationView::setValue(config,"coastal_data.vertical_datum","MSL",error) ||
       !ScenarioConfigurationView::bindRasterInput(config,"topobathymetry",source,QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()),error))return false;
    const auto path=directory.filePath("scenario.json");
    return Write(path,QJsonDocument(config).toJson()) && runtime.coordinator->importCanonical(path,nullptr,error);
}
QGraphicsView* Canvas(MainWindow& window)
{
    window.setAttribute(Qt::WA_DontShowOnScreen,true);window.resize(1000,750);
    for(auto* dock:window.findChildren<QDockWidget*>())dock->hide();
    window.show();QCoreApplication::processEvents();
    auto* view=window.findChild<GridViewerWidget*>()->findChild<QGraphicsView*>();
    view->fitInView(QRectF(0,0,16,16),Qt::KeepAspectRatio);return view;
}
void ClickPoint(QGraphicsView* view,const QPointF& scene)
{ QTest::mouseClick(view->viewport(),Qt::LeftButton,Qt::NoModifier,view->mapFromScene(scene)); }
}
void SharedScenarioWorkflowTests::failedDrawThenEscapeNeverPublishesCancelledGeometry()
{
    QTemporaryDir files;QVERIFY(files.isValid());Runtime runtime;QString error;QVERIFY(runtime.start(&error));QVERIFY2(SeedMap(runtime,files,&error),qPrintable(error));
    MainWindow window(runtime.project,{},nullptr,&runtime.retirement);auto* view=Canvas(window);
    QTRY_VERIFY_WITH_TIMEOUT(window.buildingMapController_->editingAvailable(),15000);
    const auto original=runtime.project->modelDraft();const auto step=QString::number(window.scenarioEditor_->document().value("time.step_seconds").toDouble(),'g',17);
    window.findChild<QAction*>("buildingMapDraw")->trigger();
    for(const auto& point:QVector<QPointF>{{3,13},{5,13},{5,11},{3,11}})ClickPoint(view,point);
    Field(*window.scenarioEditor_,"time.step_seconds")->setText("invalid");QTest::keyClick(view->viewport(),Qt::Key_Return);
    QVERIFY(window.buildingMapController_->hasPendingEdits());QVERIFY(runtime.project->modelDraft().buildings.isEmpty());
    QTest::keyClick(view->viewport(),Qt::Key_Escape);QVERIFY(!window.buildingMapController_->hasPendingEdits());
    Field(*window.scenarioEditor_,"time.step_seconds")->setText(step);QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY2(window.settleAuthoring(true,&error),qPrintable(error));QVERIFY(runtime.project->modelDraft()==original);QCOMPARE(history.count(),0);
}
void SharedScenarioWorkflowTests::failedDrawThenMorePointsUsesLatestGeometry()
{
    QTemporaryDir files;QVERIFY(files.isValid());Runtime runtime;QString error;QVERIFY(runtime.start(&error));QVERIFY2(SeedMap(runtime,files,&error),qPrintable(error));
    MainWindow window(runtime.project,{},nullptr,&runtime.retirement);auto* view=Canvas(window);
    QTRY_VERIFY_WITH_TIMEOUT(window.buildingMapController_->editingAvailable(),15000);
    const auto step=QString::number(window.scenarioEditor_->document().value("time.step_seconds").toDouble(),'g',17);
    window.findChild<QAction*>("buildingMapDraw")->trigger();
    for(const auto& point:QVector<QPointF>{{3,13},{5,13},{5,11}})ClickPoint(view,point);
    Field(*window.scenarioEditor_,"time.step_seconds")->setText("invalid");QTest::keyClick(view->viewport(),Qt::Key_Return);
    QVERIFY(window.buildingMapController_->hasPendingEdits());ClickPoint(view,{3,11});
    QCOMPARE(window.gridViewer_->buildingMapTools()->pendingFootprint().size(),4);
    const auto latest=window.gridViewer_->buildingMapTools()->pendingFootprint();Field(*window.scenarioEditor_,"time.step_seconds")->setText(step);
    QVERIFY2(window.settleAuthoring(true,&error),qPrintable(error));QCOMPARE(runtime.project->modelDraft().buildings.size(),1);
    QCOMPARE(runtime.project->modelDraft().buildings[0].footprint,latest);QVERIFY(!window.buildingMapController_->hasPendingEdits());
}
void SharedScenarioWorkflowTests::failedDeleteThenToolbarCancelDoesNotRemoveBuilding()
{
    QTemporaryDir files;QVERIFY(files.isValid());Runtime runtime;QString error;QVERIFY(runtime.start(&error));QVERIFY2(SeedMap(runtime,files,&error),qPrintable(error));
    MainWindow window(runtime.project,{},nullptr,&runtime.retirement);auto* view=Canvas(window);
    QTRY_VERIFY_WITH_TIMEOUT(window.buildingMapController_->editingAvailable(),15000);
    window.findChild<QAction*>("buildingMapDraw")->trigger();for(const auto& point:QVector<QPointF>{{3,13},{5,13},{5,11},{3,11}})ClickPoint(view,point);
    QTest::keyClick(view->viewport(),Qt::Key_Return);QCOMPARE(runtime.project->modelDraft().buildings.size(),1);
    QTRY_VERIFY_WITH_TIMEOUT(window.buildingMapController_->editingAvailable() && !window.buildingMapController_->isPreviewBusy(),15000);
    window.findChild<QAction*>("buildingMapSelect")->trigger();ClickPoint(view,{4,12});
    const auto original=runtime.project->modelDraft();const auto step=QString::number(window.scenarioEditor_->document().value("time.step_seconds").toDouble(),'g',17);
    Field(*window.scenarioEditor_,"time.step_seconds")->setText("invalid");QTest::keyClick(view->viewport(),Qt::Key_Delete);
    QVERIFY(window.buildingMapController_->hasPendingEdits());QVERIFY(!window.gridViewer_->buildingMapTools()->hasPendingInteraction());
    window.findChild<QAction*>("buildingMapCancel")->trigger();QVERIFY(!window.buildingMapController_->hasPendingEdits());
    Field(*window.scenarioEditor_,"time.step_seconds")->setText(step);QVERIFY2(window.settleAuthoring(true,&error),qPrintable(error));
    QVERIFY(runtime.project->modelDraft()==original);
}

int main(int argc,char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc,argv); application.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings; if(!settings.isValid())return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
    QSettings::setPath(QSettings::IniFormat,QSettings::SystemScope,settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName("SharedScenarioWorkflow-"+QUuid::createUuid().toString(QUuid::WithoutBraces));
    SharedScenarioWorkflowTests tests; return QTest::qExec(&tests,argc,argv);
}
#include "SharedScenarioWorkflowTests.moc"
