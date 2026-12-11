// Authored offscreen candidate. No execution/compilation receipt is claimed.
#include "ui/EngineeringPanel.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/ResultDataset.h"
#include "solver/PreparedBuildingGeometry.h"
#include "solver/SolverResultPackage.h"
#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QEventLoop>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <future>

namespace {
BuildingModel building()
{
    BuildingModel value; value.id = "house"; value.name = "House"; value.horizontalCrs = "EPSG:32654"; value.verticalDatum = "MSL";
    value.baseElevation = -10; value.height = 30; value.footprint = {{2.1, 2.1}, {2.9, 2.1}, {2.9, 2.9}, {2.1, 2.9}}; return value;
}
bool spinUntil(const std::function<bool()>& done, int maximum = 10000)
{ QElapsedTimer timer; timer.start(); while (!done() && timer.elapsed() < maximum) { QCoreApplication::processEvents(QEventLoop::AllEvents, 10); QTest::qWait(1); } return done(); }
struct Context {
    QTemporaryDir directory;
    QSharedPointer<Project> project = QSharedPointer<Project>::create();
    ApplicationRetirementCoordinator retirement{*QCoreApplication::instance()};
    RetirementProjectToken projectToken; RetirementViewToken viewToken;
    ScenarioAuthoringCoordinator* settlement = nullptr;
    QSharedPointer<EngineeringWorkflowController> controller;
    QString error; bool ready = false;
    Context()
    {
        if (!directory.isValid()) return;
        ModelDraft model; model.buildings = {building()}; model.rfProfile.references.clear(); RfDesignCase wave; wave.id = "wave"; wave.name = "Recorded wave"; model.rfProfile.cases = {wave};
        ProjectStorageDocument storage; if (!storage.document.setModelDraft(model, &error) || !project->adoptProjectStorage({}, std::move(storage), &error, true)) return;
        if (!retirement.ensureProject(qSharedPointerCast<QObject>(project), projectToken, &error) || !retirement.attachView(projectToken, viewToken, &error)) return;
        settlement = ScenarioAuthoringCoordinator::forProject(project.data());
        controller = EngineeringWorkflowController::create(settlement, retirement, projectToken, &error); if (!controller) return;
        controller->setCacheBaseForTests(directory.filePath("cache")); ready = true;
    }
    ~Context()
    {
        if (controller) controller->requestStop(); if (settlement) settlement->cancel();
        if (!spinUntil([&] { return (!controller || controller->isStopped()) && (!settlement || !settlement->isBusy()); })) qFatal("Engineering test cleanup could not prove actual worker exit.");
        retirement.abandonView(viewToken);
        retirement.requestApplicationRetirement();
        if (!spinUntil([&] { return retirement.isStopped(); })) qFatal("Engineering test retirement was not proved stopped.");
        controller.reset(); project.reset(); ProjectMountStore::waitForCleanup(10000);
    }
};
QLineEdit* edit(EngineeringPanel& panel, const char* name) { return panel.findChild<QLineEdit*>(QString::fromLatin1(name)); }
QPushButton* action(EngineeringPanel& panel, const char* name) { return panel.findChild<QPushButton*>(QString::fromLatin1(name)); }
QTableWidget* table(EngineeringPanel& panel, const char* name) { return panel.findChild<QTableWidget*>(QString::fromLatin1(name)); }
void cell(QTableWidget* target, int row, int column, const QString& text)
{ if (!target->item(row, column)) target->setItem(row, column, new QTableWidgetItem(text)); else target->item(row, column)->setText(text); }
void structuralForm(EngineeringPanel& panel, bool unknownMass = false)
{
    edit(panel, "engineering_asset_id")->setText("house-asset"); edit(panel, "engineering_model_id")->setText("house-model"); edit(panel, "engineering_model_revision")->setText("revision-1");
    edit(panel, "engineering_mass_kg")->setText(unknownMass ? QString() : QStringLiteral("100")); edit(panel, "engineering_friction_coefficient")->setText("0"); edit(panel, "engineering_tie_down_capacity_n")->setText("0");
    action(panel, "engineeringCopySupport")->click(); cell(table(panel, "engineeringPropertyBasis"), 0, 2, "ARTIFICIAL explicit property declaration, no norm conclusion.");
}
bool createModel(Context& context, EngineeringPanel& panel, bool unknownMass = false)
{
    structuralForm(panel, unknownMass); action(panel, "engineeringApplyModel")->click();
    return spinUntil([&] { return !context.controller->isBusy(); }) && context.project->modelDraft().engineering && !panel.hasPendingEdits();
}
bool recordedPackage(const QString& path, QString& error)
{
    return std::async(std::launch::async, [&] {
        const auto b = building(); ModelDraft model; model.buildings = {b};
        std::array<double, 25> depth{}, raster{}; std::array<uint8_t, 25> valid{}; depth.fill(10); raster.fill(.5); valid.fill(1);
        nsktsh_solver_grid_v1 root{}; root.struct_size = sizeof(root); root.parent_index = -1; root.id = {"root", 4}; root.rows = root.columns = 5; root.spacing_x = root.spacing_y = 1; root.depth = depth.data(); root.valid = valid.data(); root.value_count = 25;
        const auto geometry = PreparedBuildingGeometry::prepareRoot(model, root, b.horizontalCrs, b.verticalDatum, true, &error); if (!geometry) return false;
        nsktsh_solver_input_v3 input{}; input.abi_version = NSKTSH_SOLVER_ABI_V3; input.struct_size = sizeof(input); input.structures = geometry->abi();
        auto& v2 = input.base; v2.abi_version = NSKTSH_SOLVER_ABI_V2; v2.struct_size = sizeof(v2); auto& base = v2.base; base.abi_version = NSKTSH_SOLVER_ABI_V1; base.struct_size = sizeof(base); base.grids = &root; base.grid_count = 1; base.steps = 1; base.step_seconds = .25; base.settings_json = {"{}", 2};
        v2.gauges.struct_size = sizeof(v2.gauges); v2.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA; v2.native_output.struct_size = sizeof(v2.native_output); v2.raster_quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA); v2.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
        SolverResultPackage package(path, "recorded-ui-fixture", "artificial-no-provider", "1", b.horizontalCrs, b.verticalDatum, input, 0, 1024 * 1024, 1024 * 1024, {});
        if (!package.begin(&error)) return false; std::array<double, 6> loads{10, -20, 0, 40, -50, 60};
        for (quint64 step : {quint64(0), quint64(1)}) { nsktsh_solver_object_load_sample_v3 sample{sizeof(nsktsh_solver_object_load_sample_v3), 0, step, static_cast<double>(step) * .25, 1, loads.data()}; if (!package.appendBuildingLoad(sample, &error)) return false; }
        nsktsh_solver_frame_v1 frame{}; frame.struct_size = sizeof(frame); frame.quantity = {"water_surface_elevation", 23}; frame.units = {"m", 1}; frame.timestep = 1; frame.time_seconds = .25; frame.rows = frame.columns = 5; frame.values = raster.data(); frame.value_count = 25;
        return package.appendFrame(frame, &error) && package.finish({}, &error);
    }).get();
}
bool bindRecorded(Context& context, EngineeringPanel& panel)
{
    const auto path = context.directory.filePath("recorded"); if (!recordedPackage(path, context.error)) return false;
    if (!context.controller->openRecorded(path, "recorded-ui-fixture", {}, {}, &context.error) || !spinUntil([&] { return !context.controller->isBusy(); }) || !context.controller->recorded()) return false;
    edit(panel, "engineering_case_id")->setText("recorded-wave"); edit(panel, "engineering_action_id")->setText("hydraulic-wave");
    panel.findChild<QComboBox*>("engineeringRfCase")->setCurrentIndex(panel.findChild<QComboBox*>("engineeringRfCase")->findData("wave"));
    panel.findChild<QPlainTextEdit*>("engineeringCaseBasis")->setPlainText("ARTIFICIAL recorded fixture selection; no physical validation.");
    action(panel, "engineeringBindRecorded")->click();
    return spinUntil([&] { return !context.controller->isBusy(); }) && !panel.hasPendingEdits() && context.project->modelDraft().engineering->plans[0].caseBindings.size() == 1;
}
void readyPlan(EngineeringPanel& panel, int checks = 1)
{
    action(panel, "engineeringAddTerm")->click(); auto* terms = table(panel, "engineeringCombinations");
    for (int column = 0; column < 5; ++column) cell(terms, 0, column, QStringList{"combination", "Explicit wave", "recorded-wave", "1", "ARTIFICIAL explicit coefficient"}[column]);
    for (int row = 0; row < checks; ++row) {
        action(panel, "engineeringAddCheck")->click(); auto* target = table(panel, "engineeringChecks");
        const QStringList values{QStringLiteral("check-%1").arg(row), "combination", "artificial.ui-contract", "1", "artificial_contract_test", row == 4 ? "not_applicable" : "applicable", {}, {}, row == 2 ? "mass_kg" : QString(), "ARTIFICIAL external contract only; explicit exclusion if selected."};
        for (int column = 0; column < values.size(); ++column) cell(target, row, column, values[column]);
    }
}
bool settle(Context& context, EngineeringPanel& panel)
{ const auto result = panel.applyPending(&context.error); return result != ScenarioAuthoringCoordinator::StartResult::Rejected && spinUntil([&] { return !context.settlement->isBusy(); }) && !panel.hasPendingEdits(); }
}

class EngineeringPanelTests final : public QObject
{
    Q_OBJECT
private slots:
    void structuralFormKeepsUnknownAndZeroWithOneUndo();
    void foreignProjectCannotOwnControllerRetirement();
    void invalidRawTextAndSourceFormsBlockSettlement();
    void actualRecordedSourcePlanAndFiveStatuses();
    void globalPendingModelParticipantCommitsOnce();
    void cancellationAndNewerProjectKeepPendingForm();
    void exactAssetMutationRefusesExport();
    void coldExternalAndHdf5DraftReopen();
    void retirementWaitsForActualWorkerAfterWidgetDestruction();
    void detachPlanMergesPendingGeometryWithOneUndoAndCancel();
    void oldCompletedObservationCannotFinishNewSourceWork();
    void pendingFormRetainsBackingUntilExplicitDiscard();
    void unrelatedEditPreservesHumanTextAndMergesAnotherBasis();
    void modalReadAndRetirementRejectWithoutLatentDetach();
    void declaredStaticVectorNeedsEveryComponentAndReferenceWithOneUndo();
};
void EngineeringPanelTests::structuralFormKeepsUnknownAndZeroWithOneUndo()
{
    Context context; QVERIFY2(context.ready, qPrintable(context.error)); EngineeringPanel panel; QVERIFY(panel.setController(context.controller));
    QSignalSpy history(context.project.data(), &Project::historyChanged), parameters(context.project->parameterSet(), &ParameterSet::parameterChanged);
    QVERIFY2(createModel(context, panel, true), qPrintable(context.controller->diagnostic())); QCOMPARE(history.count(), 1); QCOMPARE(parameters.count(), 0);
    const auto& body = *context.controller->loadedModel(); QVERIFY(!body.properties.massKg); QVERIFY(body.properties.frictionCoefficient); QCOMPARE(*body.properties.frictionCoefficient, 0.0); QVERIFY(body.properties.tieDownCapacityN); QCOMPARE(*body.properties.tieDownCapacityN, 0.0);
    const auto path = context.project->modelDraft().engineering->models[0].asset.path; QVERIFY(QFileInfo::exists(path));
    QVERIFY(context.project->undo()); QVERIFY(!context.project->modelDraft().engineering); QVERIFY(QFileInfo::exists(path)); QVERIFY(!context.project->canUndo());
    QVERIFY(context.project->redo()); QVERIFY(context.project->modelDraft().engineering); QCOMPARE(parameters.count(), 0);
}
void EngineeringPanelTests::foreignProjectCannotOwnControllerRetirement()
{
    Context context; QVERIFY(context.ready); auto other = QSharedPointer<Project>::create(); RetirementProjectToken otherToken;
    QVERIFY(context.retirement.ensureProject(qSharedPointerCast<QObject>(other), otherToken, &context.error));
    QVERIFY(!EngineeringWorkflowController::create(context.settlement, context.retirement, otherToken, &context.error));
    QVERIFY(context.error.contains("another Project")); QVERIFY(context.retirement.participantOwner(otherToken, "engineering-workflow").isNull());
}
void EngineeringPanelTests::invalidRawTextAndSourceFormsBlockSettlement()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); structuralForm(panel);
    const auto before = context.project->document().encode(); edit(panel, "engineering_mass_kg")->setText("not-a-number");
    action(panel, "engineeringApplyModel")->click(); QVERIFY(panel.hasPendingEdits()); QVERIFY(!context.controller->isBusy()); QCOMPARE(edit(panel, "engineering_mass_kg")->text(), QStringLiteral("not-a-number")); QCOMPARE(context.project->document().encode(), before);
    QString error; QCOMPARE(panel.applyPending(&error), ScenarioAuthoringCoordinator::StartResult::Rejected); QVERIFY(!error.isEmpty());
    edit(panel, "engineering_mass_kg")->setText("100"); QVERIFY(!context.controller->exportRequest("house", context.directory.filePath("must-not-exist"), &error)); QVERIFY(!QFileInfo::exists(context.directory.filePath("must-not-exist"))); QVERIFY(panel.hasPendingEdits());
    panel.discardPendingEdits(); QVERIFY(createModel(context, panel)); QVERIFY(bindRecorded(context, panel)); readyPlan(panel);
    cell(table(panel, "engineeringCombinations"), 0, 3, ""); const auto accepted = context.project->document().encode();
    QCOMPARE(panel.applyPending(&error), ScenarioAuthoringCoordinator::StartResult::Rejected); QVERIFY(error.contains("coefficient", Qt::CaseInsensitive)); QCOMPARE(context.project->document().encode(), accepted); QVERIFY(panel.hasPendingEdits());
}
void EngineeringPanelTests::actualRecordedSourcePlanAndFiveStatuses()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); QVERIFY(createModel(context, panel, true)); QVERIFY(bindRecorded(context, panel)); readyPlan(panel, 5); QVERIFY2(settle(context, panel), qPrintable(context.error));
    const auto requestPath = context.directory.filePath("request"); QVERIFY(context.controller->exportRequest("house", requestPath, &context.error)); QVERIFY(spinUntil([&] { return !context.controller->isBusy(); })); QVERIFY2(context.controller->request(), qPrintable(context.controller->diagnostic()));
    const auto request = *context.controller->request(); EngineeringPackageBytes exact;
    QVERIFY(std::async(std::launch::async, [&] { return EngineeringDirectoryPackage::read(requestPath, exact, &context.error); }).get());
    EngineeringResult result; result.resultId = "external-result"; result.requestId = request.requestId; result.requestManifestSha256 = exact.manifestSha256(); result.providerId = "artificial-external"; result.providerName = "ARTIFICIAL declared provider"; result.providerVersion = "1"; result.coverageStatus = "complete";
    const std::array<EngineeringCheckStatus, 5> statuses{EngineeringCheckStatus::Pass, EngineeringCheckStatus::Fail, EngineeringCheckStatus::NeedsInput, EngineeringCheckStatus::NotExecuted, EngineeringCheckStatus::NotApplicable};
    for (int index = 0; index < 5; ++index) {
        const auto& check = request.design.plans[0].requestedChecks[index]; EngineeringResultRow row; row.objectId = "house"; row.combinationId = "combination"; row.checkId = check.checkId; row.methodId = check.methodId; row.methodVersion = check.methodVersion; row.inputBindingSha256 = QString::fromLatin1(request.rowInputBindingSha256(row.combinationId, row.checkId)); row.status = statuses[static_cast<std::size_t>(index)]; row.reason = "ARTIFICIAL external report; not numerical validation.";
        if (index < 2) row.demand = EngineeringQuantity{0, "N"}; if (index == 2) row.missingInputIds = {"mass_kg"}; result.rows.append(row);
    }
    EngineeringPackageBytes response; response.manifest = QJsonDocument(result.toJson()).toJson(QJsonDocument::Compact); const auto responsePath = context.directory.filePath("response");
    QVERIFY(std::async(std::launch::async, [&] { return EngineeringDirectoryPackage::writeNew(responsePath, response, &context.error); }).get());
    const auto before = context.project->document().encode(); QVERIFY(context.controller->importResponse(responsePath, &context.error)); QVERIFY(spinUntil([&] { return !context.controller->isBusy(); })); QVERIFY2(context.controller->response(), qPrintable(context.controller->diagnostic()));
    const auto& summary = context.controller->completeness(); QVERIFY(summary.hasFailures); QVERIFY(!summary.isComplete); QCOMPARE(summary.passed.count(true), 1); QCOMPARE(summary.failed.count(true), 1); QCOMPARE(summary.needsInput.count(true), 1); QCOMPARE(summary.notExecuted.count(true), 1); QCOMPARE(summary.notApplicable.count(true), 1);
    auto* rows = table(panel, "engineeringResults"); QCOMPARE(rows->rowCount(), 5); for (int index = 0; index < 5; ++index) QCOMPARE(rows->item(index, 3)->text(), engineeringStatusName(statuses[static_cast<std::size_t>(index)])); QCOMPARE(context.project->document().encode(), before);
    QVERIFY(!panel.findChild<QLabel*>("engineeringCompleteness")->text().contains("RF compliant"));
}
void EngineeringPanelTests::globalPendingModelParticipantCommitsOnce()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); QVERIFY(createModel(context, panel)); QVERIFY(bindRecorded(context, panel)); readyPlan(panel); QVERIFY(settle(context, panel));
    QObject otherView; ScenarioModelEdit pending{context.project->modelDraft(), context.project->modelDraft(), 1}; pending.proposed.buildings[0].name = "Other view pending description";
    QVERIFY(context.settlement->registerModelView(&otherView, [&](ScenarioModelEdit& value, QString*) { value = pending; return true; }, [&] { return pending.generation; }, [&](const ModelDraft& value) { pending.base = pending.proposed = value; ++pending.generation; }));
    cell(table(panel, "engineeringChecks"), 0, 9, "Engineering pending justification"); QSignalSpy history(context.project.data(), &Project::historyChanged);
    QVERIFY2(settle(context, panel), qPrintable(context.error)); QCOMPARE(history.count(), 1); QCOMPARE(context.project->modelDraft().buildings[0].name, QStringLiteral("Other view pending description")); QCOMPARE(context.project->modelDraft().engineering->plans[0].requestedChecks[0].justification, QStringLiteral("Engineering pending justification"));
    QVERIFY(context.project->undo()); QVERIFY(context.project->modelDraft().buildings[0].name != "Other view pending description"); context.settlement->unregisterModelView(&otherView);
}
void EngineeringPanelTests::cancellationAndNewerProjectKeepPendingForm()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); structuralForm(panel); const auto before = context.project->document().encode();
    action(panel, "engineeringApplyModel")->click(); QVERIFY(context.controller->isBusy()); context.controller->cancelCurrent(); QVERIFY(context.controller->isBusy()); QVERIFY(spinUntil([&] { return !context.controller->isBusy(); })); QCOMPARE(context.project->document().encode(), before); QVERIFY(panel.hasPendingEdits()); QVERIFY(!context.project->modelDraft().engineering);
    action(panel, "engineeringApplyModel")->click(); QVERIFY(context.controller->isBusy()); context.project->setName("Newer owner edit"); QVERIFY(spinUntil([&] { return !context.controller->isBusy(); })); QCOMPARE(context.project->name(), QStringLiteral("Newer owner edit")); QVERIFY(!context.project->modelDraft().engineering); QVERIFY(panel.hasPendingEdits()); QCOMPARE(edit(panel, "engineering_model_revision")->text(), QStringLiteral("revision-1"));
}
void EngineeringPanelTests::exactAssetMutationRefusesExport()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); QVERIFY(createModel(context, panel)); QVERIFY(bindRecorded(context, panel)); readyPlan(panel); QVERIFY(settle(context, panel));
    const auto path = context.project->modelDraft().engineering->models[0].asset.path;
    QVERIFY(std::async(std::launch::async, [&] { QFile file(path); return file.open(QIODevice::Append) && file.write(" ") == 1; }).get());
    const auto before = context.project->document().encode(); const auto destination = context.directory.filePath("rejected"); QSignalSpy finished(context.controller.data(), &EngineeringWorkflowController::operationFinished), history(context.project.data(), &Project::historyChanged);
    QVERIFY(context.controller->exportRequest("house", destination, &context.error)); const auto serial = context.controller->operationSerial(); QVERIFY(spinUntil([&] { return !context.controller->isBusy(); }));
    QCOMPARE(finished.count(), 1); QCOMPARE(finished[0][0].toULongLong(), serial); QCOMPARE(finished[0][1].toString(), QStringLiteral("request-export")); QVERIFY(!finished[0][2].toBool()); QVERIFY(!finished[0][3].toString().isEmpty()); QVERIFY(!context.controller->diagnostic().isEmpty());
    QVERIFY(!context.controller->request()); QVERIFY(!QFileInfo::exists(destination)); QCOMPARE(context.project->document().encode(), before); QCOMPARE(history.count(), 0);
}
void EngineeringPanelTests::coldExternalAndHdf5DraftReopen()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); QVERIFY(createModel(context, panel, true));
    const auto snapshot = context.project->document();
    for (const auto mode : {ProjectStorageMode::ExternalLinks, ProjectStorageMode::Hdf5EmbeddedInputs, ProjectStorageMode::Hdf5EmbeddedAll}) {
        const auto destination = context.directory.filePath(QStringLiteral("cold-%1.tsunamiproj").arg(ProjectStorage::modeId(mode))); ProjectStorageDocument cold;
        QVERIFY2(std::async(std::launch::async, [&] { ProjectStoragePlan plan; return ProjectStorage::prepare(snapshot, {}, destination, mode, plan, &context.error) && ProjectStorage::write(plan, destination, &context.error) && ProjectStorage::read(destination, cold, &context.error, {}, context.directory.filePath("cold-cache")); }).get(), qPrintable(context.error));
        QVERIFY(cold.document.modelDraft().engineering); const auto& reference = cold.document.modelDraft().engineering->models[0]; QByteArray body; StructuralModelAsset model;
        QVERIFY(std::async(std::launch::async, [&] { return EngineeringAssetIo::readExact(reference.asset, StructuralModelAsset::MaximumBytes, body, &context.error) && StructuralModelAsset::fromJsonBytes(body, model, &context.error); }).get()); QVERIFY(!model.properties.massKg); QCOMPARE(*model.properties.frictionCoefficient, 0.0); QCOMPARE(reference.asset.expectedSha256, snapshot.modelDraft().engineering->models[0].asset.expectedSha256);
    }
}
void EngineeringPanelTests::retirementWaitsForActualWorkerAfterWidgetDestruction()
{
    Context context; QVERIFY(context.ready); auto panel = std::make_unique<EngineeringPanel>(); QVERIFY(panel->setController(context.controller));
    const auto path = context.directory.filePath("recorded"); QVERIFY2(recordedPackage(path, context.error), qPrintable(context.error));
    QVERIFY(context.controller->openRecorded(path, "recorded-ui-fixture", {}, {}, &context.error)); QVERIFY(!context.controller->isStopped()); panel.reset();
    const quint64 decision = 11; QCOMPARE(context.retirement.beginViewClose(context.viewToken, decision, &context.error), ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    QVERIFY(!context.controller->isStopped()); QVERIFY(context.controller->isRetiring());
    QVERIFY(spinUntil([&] { return context.controller->isStopped() && !context.retirement.hasPendingRetirement(); }));
    QVERIFY(context.retirement.completeViewClose(context.viewToken, decision, &context.error)); QVERIFY(!context.controller->openRecorded(path, {}, {}, {}, &context.error));
}
void EngineeringPanelTests::detachPlanMergesPendingGeometryWithOneUndoAndCancel()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); QVERIFY(createModel(context, panel)); QVERIFY(bindRecorded(context, panel)); readyPlan(panel); QVERIFY(settle(context, panel));
    const auto before = context.project->document().encode(); const auto generation = panel.editGeneration();
    const auto oldPlan = context.project->modelDraft().engineering->plans[0].toJson(); const auto asset = context.project->modelDraft().engineering->models[0];
    const auto snapshotPath = context.project->modelDraft().engineering->plans[0].caseBindings[0].loadSnapshot->path;
    bool previewed = false; QString error;
    QCOMPARE(panel.detachSelectedPlan([&](const QString& preview) { previewed = preview.contains("house") && preview.contains("recorded-ui-fixture") && preview.contains("house-asset"); return false; }, &error), ScenarioAuthoringCoordinator::StartResult::Rejected);
    QVERIFY(previewed); QCOMPARE(context.project->document().encode(), before); QCOMPARE(panel.editGeneration(), generation); QVERIFY(!panel.hasPendingEdits());
    QCOMPARE(panel.detachSelectedPlan([&](const QString&) { context.project->setName("Changed while preview was open"); return true; }, &error), ScenarioAuthoringCoordinator::StartResult::Rejected);
    QVERIFY(error.contains("changed", Qt::CaseInsensitive)); QCOMPARE(context.project->modelDraft().engineering->plans[0].toJson(), oldPlan); QVERIFY(context.project->undo());
    QObject buildingView; ScenarioModelEdit geometry{context.project->modelDraft(), context.project->modelDraft(), 1}; geometry.proposed.buildings[0].height += 1;
    QVERIFY(geometry.proposed.toJson().isEmpty()); // Strict accepted writer rejects the stale recorded association.
    QVERIFY(!geometry.proposed.toAuthoringJson().isEmpty()); // Pending data survives until explicit detach.
    QVERIFY(context.settlement->registerModelView(&buildingView, [&](ScenarioModelEdit& value, QString*) { value = geometry; return true; }, [&] { return geometry.generation; }, [&](const ModelDraft& value) { geometry.base = geometry.proposed = value; ++geometry.generation; }));
    QSignalSpy history(context.project.data(), &Project::historyChanged);
    const auto result = panel.detachSelectedPlan([](const QString&) { return true; }, &error); QVERIFY2(result != ScenarioAuthoringCoordinator::StartResult::Rejected, qPrintable(error));
    QVERIFY(spinUntil([&] { return !context.settlement->isBusy(); })); QCOMPARE(history.count(), 1); QVERIFY(!panel.hasPendingEdits());
    QCOMPARE(context.project->modelDraft().buildings[0].height, building().height + 1); QVERIFY(context.project->modelDraft().engineering->plans.isEmpty()); QCOMPARE(context.project->modelDraft().engineering->models.size(), 1); QCOMPARE(context.project->modelDraft().engineering->models[0].asset.expectedSha256, asset.asset.expectedSha256);
    QVERIFY(QFileInfo::exists(asset.asset.path)); QVERIFY(QFileInfo::exists(snapshotPath)); QVERIFY(QFileInfo::exists(context.directory.filePath("recorded/run_manifest.json")));
    QVERIFY(context.project->undo()); QCOMPARE(context.project->modelDraft().buildings[0].height, building().height); QCOMPARE(context.project->modelDraft().engineering->plans[0].toJson(), oldPlan); QVERIFY(QFileInfo::exists(snapshotPath));
    context.settlement->unregisterModelView(&buildingView);
}
void EngineeringPanelTests::oldCompletedObservationCannotFinishNewSourceWork()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller));
    // No event drain between a synchronous global observation and the NEXT
    // source operation. F5's permanent queued terminal consumed this new Work.
    QCOMPARE(context.settlement->settle(&context.error), ScenarioAuthoringCoordinator::StartResult::Completed);
    QSignalSpy finished(context.controller.data(), &EngineeringWorkflowController::operationFinished);
    structuralForm(panel); action(panel, "engineeringApplyModel")->click(); QVERIFY(context.controller->isBusy());
    QCoreApplication::sendPostedEvents(context.controller.data(), QEvent::MetaCall);
    QVERIFY(context.controller->isBusy()); QCOMPARE(finished.count(), 0); QVERIFY(!context.project->modelDraft().engineering);
    QVERIFY(spinUntil([&] { return !context.controller->isBusy(); })); QCOMPARE(finished.count(), 1); QVERIFY(context.project->modelDraft().engineering); QVERIFY(!panel.hasPendingEdits());
}
void EngineeringPanelTests::pendingFormRetainsBackingUntilExplicitDiscard()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); QVERIFY(createModel(context, panel));
    const auto input = context.project->modelDraft().engineering->models[0].asset.path;
    action(panel, "engineeringAddCheck")->click(); QVERIFY(panel.hasPendingEdits()); // Deliberately incomplete local text.
    context.project->createNew(); QVERIFY(panel.hasPendingEdits()); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(input));
    panel.discardPendingEdits(); QVERIFY(!panel.hasPendingEdits()); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(!QFileInfo::exists(input));
}
void EngineeringPanelTests::unrelatedEditPreservesHumanTextAndMergesAnotherBasis()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); structuralForm(panel);
    const QString revision = " revision-1 ", note = " \nARTIFICIAL explicit property note.\n ";
    edit(panel, "engineering_model_revision")->setText(revision); cell(table(panel, "engineeringPropertyBasis"), 0, 2, note);
    action(panel, "engineeringApplyModel")->click(); QVERIFY(spinUntil([&] { return !context.controller->isBusy(); })); QVERIFY2(context.controller->loadedModel(), qPrintable(context.controller->diagnostic()));
    QCOMPARE(context.controller->loadedModel()->modelRevision, revision); QCOMPARE(context.controller->loadedModel()->propertyBasis[0].note, note); QVERIFY(!panel.hasPendingEdits());
    QVERIFY(bindRecorded(context, panel)); readyPlan(panel);
    const QString originalBasis = " \nARTIFICIAL recorded basis.\n ", name = "  Explicit wave  ", purpose = " \nARTIFICIAL explicit coefficient.\n ", justification = " \nARTIFICIAL declared check.\n ", method = " version-1 ";
    cell(table(panel, "engineeringCases"), 0, 3, originalBasis); cell(table(panel, "engineeringCombinations"), 0, 1, name); cell(table(panel, "engineeringCombinations"), 0, 4, purpose);
    cell(table(panel, "engineeringChecks"), 0, 3, method); cell(table(panel, "engineeringChecks"), 0, 9, justification); QVERIFY2(settle(context, panel), qPrintable(context.error));
    const auto before = context.project->modelDraft(); const auto oldPlan = before.engineering->plans[0].toJson();
    QCOMPARE(before.engineering->plans[0].caseBindings[0].basis, originalBasis); QCOMPARE(before.engineering->plans[0].combinations[0].name, name); QCOMPARE(before.engineering->plans[0].combinations[0].terms[0].purpose, purpose); QCOMPARE(before.engineering->plans[0].requestedChecks[0].justification, justification); QCOMPARE(before.engineering->plans[0].requestedChecks[0].methodVersion, method);
    QObject otherView; ScenarioModelEdit pending{before, before, 1}; const QString changedBasis = " \nARTIFICIAL other-view basis revision.\n "; pending.proposed.engineering->plans[0].caseBindings[0].basis = changedBasis;
    QVERIFY(context.settlement->registerModelView(&otherView, [&](ScenarioModelEdit& value, QString*) { value = pending; return true; }, [&] { return pending.generation; }, [&](const ModelDraft& value) { pending.base = pending.proposed = value; ++pending.generation; }));
    cell(table(panel, "engineeringChecks"), 0, 3, " version-2 "); QSignalSpy history(context.project.data(), &Project::historyChanged);
    QVERIFY2(settle(context, panel), qPrintable(context.error)); QCOMPARE(history.count(), 1);
    const auto& accepted = context.project->modelDraft().engineering->plans[0]; QCOMPARE(accepted.caseBindings[0].basis, changedBasis); QCOMPARE(accepted.combinations[0].name, name); QCOMPARE(accepted.combinations[0].terms[0].purpose, purpose); QCOMPARE(accepted.requestedChecks[0].justification, justification); QCOMPARE(accepted.requestedChecks[0].methodVersion, QStringLiteral(" version-2 "));
    QVERIFY(context.project->undo()); QCOMPARE(context.project->modelDraft().engineering->plans[0].toJson(), oldPlan); context.settlement->unregisterModelView(&otherView);
}
void EngineeringPanelTests::modalReadAndRetirementRejectWithoutLatentDetach()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); QVERIFY(createModel(context, panel)); QVERIFY(bindRecorded(context, panel)); readyPlan(panel); QVERIFY(settle(context, panel));
    cell(table(panel, "engineeringChecks"), 0, 9, "ARTIFICIAL unrelated pending justification"); QVERIFY(panel.hasPendingEdits());
    ModelDraft pendingBefore; QVERIFY(panel.pendingModelDraft(pendingBefore, &context.error)); const auto pendingJson = pendingBefore.toAuthoringJson();
    const auto before = context.project->document().encode(); const auto generation = panel.editGeneration(); const auto revision = edit(panel, "engineering_model_revision")->text(); const auto source = edit(panel, "engineering_case_id")->text(); QSignalSpy history(context.project.data(), &Project::historyChanged);
    bool started = false;
    QCOMPARE(panel.detachSelectedPlan([&](const QString&) { started = context.controller->openRecorded(context.directory.filePath("recorded"), "recorded-ui-fixture", {}, {}, &context.error); return true; }, &context.error), ScenarioAuthoringCoordinator::StartResult::Rejected);
    QVERIFY(started); QVERIFY(!context.error.isEmpty()); QVERIFY(context.controller->isBusy()); QCOMPARE(panel.editGeneration(), generation); QVERIFY(panel.hasPendingEdits()); QCOMPARE(context.project->document().encode(), before); QCOMPARE(history.count(), 0);
    QCOMPARE(edit(panel, "engineering_model_revision")->text(), revision); QCOMPARE(edit(panel, "engineering_case_id")->text(), source); ModelDraft stillPending; QVERIFY(panel.pendingModelDraft(stillPending, &context.error)); QCOMPARE(stillPending.toAuthoringJson(), pendingJson);
    QVERIFY(spinUntil([&] { return !context.controller->isBusy(); })); QVERIFY2(settle(context, panel), qPrintable(context.error)); QCOMPARE(history.count(), 1); QCOMPARE(context.project->modelDraft().engineering->plans.size(), 1); QCOMPARE(context.project->modelDraft().engineering->plans[0].requestedChecks[0].justification, QStringLiteral("ARTIFICIAL unrelated pending justification"));
    // A read can also finish inside the nested modal loop. The serial witness
    // must reject even when the controller is idle again at confirmation.
    const auto idleBefore = context.project->document().encode(); const auto idleGeneration = panel.editGeneration(); const auto idleHistory = history.count(); bool finished = false;
    QCOMPARE(panel.detachSelectedPlan([&](const QString&) { started = context.controller->openRecorded(context.directory.filePath("recorded"), "recorded-ui-fixture", {}, {}, &context.error); finished = started && spinUntil([&] { return !context.controller->isBusy(); }); return true; }, &context.error), ScenarioAuthoringCoordinator::StartResult::Rejected);
    QVERIFY(finished); QVERIFY(!context.error.isEmpty()); QCOMPARE(panel.editGeneration(), idleGeneration); QVERIFY(!panel.hasPendingEdits()); QCOMPARE(context.project->document().encode(), idleBefore); QCOMPARE(history.count(), idleHistory);
    auto close = ApplicationRetirementCoordinator::CloseDisposition::Refused;
    QCOMPARE(panel.detachSelectedPlan([&](const QString&) { close = context.retirement.beginViewClose(context.viewToken, 71, &context.error); return true; }, &context.error), ScenarioAuthoringCoordinator::StartResult::Rejected);
    QVERIFY(close != ApplicationRetirementCoordinator::CloseDisposition::Refused); QVERIFY(context.controller->isRetiring()); QVERIFY(!context.error.isEmpty()); QCOMPARE(panel.editGeneration(), idleGeneration); QVERIFY(!panel.hasPendingEdits()); QCOMPARE(context.project->document().encode(), idleBefore); QCOMPARE(history.count(), idleHistory);
    ModelDraft afterRetirement; QVERIFY(panel.pendingModelDraft(afterRetirement, &context.error)); QCOMPARE(afterRetirement.toAuthoringJson(), context.project->modelDraft().toAuthoringJson());
}
void EngineeringPanelTests::declaredStaticVectorNeedsEveryComponentAndReferenceWithOneUndo()
{
    Context context; QVERIFY(context.ready); EngineeringPanel panel; QVERIFY(panel.setController(context.controller)); QVERIFY(createModel(context, panel));
    const auto before = context.project->document().encode(); QSignalSpy history(context.project.data(), &Project::historyChanged);
    action(panel, "engineeringAddStatic")->click(); auto* cases = table(panel, "engineeringCases"); QCOMPARE(cases->rowCount(), 1);
    for (int column = 6; column < 15; ++column) QVERIFY(cases->item(0, column)->text().isEmpty()); // No inferred zero, weight or reference.
    cell(cases, 0, 0, "declared-vector"); cell(cases, 0, 1, "wave"); cell(cases, 0, 2, "declared-action"); cell(cases, 0, 3, "ARTIFICIAL declared vector; no physical evaluation.");
    const std::array<double, 6> components{0, -20, 30, 40, 0, -60}; const std::array<double, 3> reference{2.5, 2.5, -10};
    for (int i = 0; i < 6; ++i) if (i != 4) cell(cases, 0, i + 6, QString::number(components[static_cast<std::size_t>(i)], 'g', 17));
    for (int i = 0; i < 3; ++i) if (i != 2) cell(cases, 0, i + 12, QString::number(reference[static_cast<std::size_t>(i)], 'g', 17));
    QCOMPARE(panel.applyPending(&context.error), ScenarioAuthoringCoordinator::StartResult::Rejected); QVERIFY(!context.error.isEmpty()); QCOMPARE(context.project->document().encode(), before); QCOMPARE(history.count(), 0); QVERIFY(panel.hasPendingEdits()); QVERIFY(cases->item(0, 10)->text().isEmpty());
    cell(cases, 0, 10, "0"); QCOMPARE(panel.applyPending(&context.error), ScenarioAuthoringCoordinator::StartResult::Rejected); QVERIFY(!context.error.isEmpty()); QCOMPARE(context.project->document().encode(), before); QCOMPARE(history.count(), 0); QVERIFY(cases->item(0, 14)->text().isEmpty());
    cell(cases, 0, 14, "-10"); QVERIFY2(settle(context, panel), qPrintable(context.error)); QCOMPARE(history.count(), 1);
    const auto& binding = context.project->modelDraft().engineering->plans[0].caseBindings[0]; QCOMPARE(binding.kind, QStringLiteral("declared_static_resultant")); QVERIFY(binding.staticResultant); QVERIFY(!binding.recorded); QVERIFY(!binding.loadSnapshot); QCOMPARE(binding.staticResultant->horizontalCrs, building().horizontalCrs); QCOMPARE(binding.staticResultant->verticalDatum, building().verticalDatum);
    for (std::size_t i = 0; i < components.size(); ++i) QCOMPARE(binding.staticResultant->values[i], components[i]);
    for (std::size_t i = 0; i < reference.size(); ++i) QCOMPARE(binding.staticResultant->referenceXyzM[i], reference[i]);
    const auto accepted = binding.toJson(); QVERIFY(context.project->undo()); QVERIFY(context.project->modelDraft().engineering->plans[0].caseBindings.isEmpty()); QVERIFY(context.project->redo()); QCOMPARE(context.project->modelDraft().engineering->plans[0].caseBindings[0].toJson(), accepted);
}
int main(int argc, char** argv)
{
    QApplication app(argc, argv); app.setQuitOnLastWindowClosed(false);
    QCoreApplication::setOrganizationName("NskTshEngineeringUiTests"); QCoreApplication::setApplicationName("EngineeringUi-" + QUuid::createUuid().toString(QUuid::Id128));
    QSettings::setDefaultFormat(QSettings::IniFormat); QStandardPaths::setTestModeEnabled(true);
    EngineeringPanelTests tests; const int result = QTest::qExec(&tests, argc, argv); ProjectMountStore::waitForCleanup(10000); return result;
}
#include "EngineeringPanelTests.moc"
