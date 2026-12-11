#include "model/GridDataset.h"
#include "io/AsyncGridLoader.h"
#include "model/LocalDomainPreparation.h"
#include "model/PreparedDomain.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/ResultDataset.h"
#include "ui/BuildingEditor.h"
#include "ui/BuildingMapController.h"
#include "ui/BuildingMapTools.h"
#include "ui/DomainBuilderWidget.h"
#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/SimulationRunnerWidget.h"
#include "ui/WorkspaceMapTools.h"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsView>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QLabel>
#include <QLineF>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <memory>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QByteArray Terrain(int rows = 16, int columns = 16, const QByteArray& value = "-10")
{
    QByteArray result = "ncols " + QByteArray::number(columns) + "\nnrows " + QByteArray::number(rows)
        + "\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n";
    const QByteArray line = (value + ' ').repeated(columns - 1) + value + '\n';
    for (int row = 0; row < rows; ++row) result += line;
    return result;
}
struct Fixture {
    QTemporaryDir directory;
    QSharedPointer<Project> project = QSharedPointer<Project>::create();
    QString source;
    bool create(QString* error, int rows = 16, int columns = 16)
    {
        if (!directory.isValid()) return false;
        source = directory.filePath("terrain.asc");
        if (!Write(source, Terrain(rows, columns))) return false;
        DomainBuilderWidget defaults;
        ModelDraft draft;
        draft.domainPreparation = defaults.draftState();
        draft.domainPreparation.insert("source_path", source);
        draft.domainPreparation.insert("output_directory", directory.filePath("prepared"));
        draft.domainPreparation.insert("horizontal_crs", "LOCAL_METRES");
        draft.domainPreparation.insert("vertical_datum", "MSL");
        project->setBathymetryPath(source);
        return project->gridDataset()->loadASC(source, error) && project->setModelDraft(draft, error);
    }
};
QGraphicsView* View(MainWindow& window)
{
    return window.findChild<GridViewerWidget*>()->findChild<QGraphicsView*>();
}
void ShowCanvas(MainWindow& window)
{
    window.resize(1000, 750);
    for (auto* dock : window.findChildren<QDockWidget*>()) dock->hide();
    window.show();
    QCoreApplication::processEvents();
    auto* view = View(window);
    view->fitInView(window.findChild<GridViewerWidget*>()->scene()->sceneRect(), Qt::KeepAspectRatio);
}
bool BeginPolygon(BuildingMapTools* tools, const QVector<QPointF>& scene, QString* error = nullptr)
{
    if (!tools->setMode(BuildingMapTools::Mode::Draw, error)) return false;
    for (const auto& point : scene) if (!tools->addPolygonPoint(point, error)) return false;
    return true;
}
bool Draw(BuildingMapTools* tools, const QVector<QPointF>& scene, QString* error = nullptr)
{ return BeginPolygon(tools, scene, error) && tools->finishPolygon(error); }
const QVector<QPointF> Rectangle{{3, 13}, {5, 13}, {5, 11}, {3, 11}};
const QVector<QPointF> Crossing{{3, 13}, {5, 11}, {3, 11}, {5, 13}};
}

class BuildingMapWorkflowTests final : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void drawingPublishesOneSharedUndoableBuilding();
    void mapSelectionShowsAndRaisesBuildingProperties();
    void vertexMoveAndDeleteRetainStableIdentity();
    void pendingGeometryIsIncludedInProjectSave_data();
    void pendingGeometryIsIncludedInProjectSave();
    void pendingPeerFormAndCommittedPeerEditsRejectStaleDrag();
    void peerDomainCrsChangeRetainsDrawingUntilOriginalContextReturns();
    void invalidDrawingBlocksSaveUndoRunTerrainAndGaugeTransitions();
    void sourceAndDisplayedNumbersMustMatch_data();
    void sourceAndDisplayedNumbersMustMatch();
    void preparedRootRequiresExactBindingAndDeclaredCrs();
    void presentationGatesEditingAndRetainsPendingContour();
    void canceledLargePreviewCannotAdmitStaleContext();
    void terrainAbovePreviewCellBudgetIsRejected();
};

void BuildingMapWorkflowTests::mapSelectionShowsAndRaisesBuildingProperties()
{
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    ShowCanvas(window);
    auto* controller = window.buildingMapController_;
    auto* tools = window.gridViewer_->buildingMapTools();
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    QVERIFY2(Draw(tools, Rectangle, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    QVERIFY2(Draw(tools, {{8, 9}, {10, 9}, {10, 7}, {8, 7}}, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    const auto buildings = fixture.project->modelDraft().buildings;
    QCOMPARE(buildings.size(), 2);

    // The building editor is the Buildings page of the Properties panel.
    auto* dock = window.findChild<QDockWidget*>("propertiesDock");
    auto* editor = window.buildingEditor_;
    auto* tabs = window.findChild<QTabWidget*>("buildingEditorTabs");
    auto* catalog = window.findChild<QListWidget*>("buildingCatalog");
    QVERIFY(dock && tabs && catalog);
    window.findChild<QAction*>("buildingMapSelect")->trigger();
    QCOMPARE(tools->mode(), BuildingMapTools::Mode::Select);
    window.showProperties(MainWindow::PropertiesPage::Empty);
    tabs->setCurrentIndex(1);
    catalog->setCurrentRow(0);
    QCOMPARE(window.buildingEditor_->selectedBuildingId(), buildings.at(0).id);
    QCOMPARE(tools->selectedId(), buildings.at(0).id);
    QVERIFY(!editor->isVisible());
    QCOMPARE(tabs->currentIndex(), 1);

    auto* view = View(window);
    QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(12, 12)));
    QVERIFY(!editor->isVisible());
    auto* height = window.findChild<QLineEdit*>("building_height");
    QVERIFY(height);
    height->setText(QStringLiteral("invalid height"));
    QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(9, 8)));
    QVERIFY(!editor->isVisible());
    QCOMPARE(catalog->currentRow(), 0);
    QCOMPARE(height->text(), QStringLiteral("invalid height"));
    window.buildingEditor_->discardPendingEdits();
    QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(9, 8)));
    QTRY_VERIFY(dock->isVisible() && editor->isVisible() && !editor->visibleRegion().isEmpty());
    QCOMPARE(window.propertiesPage(), MainWindow::PropertiesPage::Buildings);
    QCOMPARE(tabs->currentIndex(), 0);
    QCOMPARE(catalog->currentRow(), 1);
    QCOMPARE(window.buildingEditor_->selectedBuildingId(), buildings.at(1).id);

    // Another object in the Properties panel; selecting the building brings it back.
    window.showProperties(MainWindow::PropertiesPage::Domain);
    QTRY_VERIFY(!editor->isVisible());
    tabs->setCurrentIndex(1);
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    QVERIFY(tools->selectAt(QPointF(9, 8)));
    QCOMPARE(tools->selectedId(), buildings.at(1).id);
    QCOMPARE(tabs->currentIndex(), 0);
    QTRY_COMPARE(window.propertiesPage(), MainWindow::PropertiesPage::Buildings);
    QVERIFY(dock->isVisible() && editor->isVisible());
    QVERIFY(window.rect().contains(dock->geometry().center()));
    QCOMPARE(catalog->currentRow(), 1);
}

void BuildingMapWorkflowTests::drawingPublishesOneSharedUndoableBuilding()
{
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    ShowCanvas(window);
    QTRY_VERIFY2_WITH_TIMEOUT(window.buildingMapController_->editingAvailable(),
        qPrintable(window.buildingMapController_->statusText()), 15000);
    QSignalSpy edits(fixture.project.data(), &Project::modelDraftChanged);
    auto* tools = window.gridViewer_->buildingMapTools();
    window.findChild<QAction*>("buildingMapDraw")->trigger();
    QCOMPARE(tools->mode(), BuildingMapTools::Mode::Draw);
    auto* view = View(window);
    QVector<QPointF> expected;
    for (const auto& point : Rectangle) {
        const auto pixel = view->mapFromScene(point);
        const auto clicked = view->mapToScene(pixel);
        expected.append(QPointF(clicked.x(), 16 - clicked.y()));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, pixel);
    }
    QTest::keyClick(view->viewport(), Qt::Key_Return);
    QCOMPARE(fixture.project->modelDraft().buildings.size(), 1);
    QCOMPARE(edits.count(), 1);
    const auto building = fixture.project->modelDraft().buildings.first();
    QCOMPARE(building.footprint, expected);
    QVERIFY(QLineF(building.footprint.first(), QPointF(3, 3)).length() < 0.1);
    QCOMPARE(building.baseElevation, -10.0);
    QCOMPARE(tools->selectedId(), building.id);
    QCOMPARE(window.buildingEditor_->selectedBuildingId(), building.id);
    QVERIFY(!window.buildingMapController_->hasPendingEdits());
    QVERIFY(fixture.project->undo());
    QVERIFY(fixture.project->modelDraft().buildings.isEmpty());
    QVERIFY(fixture.project->redo());
    QCOMPARE(fixture.project->modelDraft().buildings.first().toJson(), building.toJson());
}

void BuildingMapWorkflowTests::vertexMoveAndDeleteRetainStableIdentity()
{
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    ShowCanvas(window);
    auto* controller = window.buildingMapController_;
    auto* tools = window.gridViewer_->buildingMapTools();
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    QVERIFY2(Draw(tools, Rectangle, &error), qPrintable(error));
    const auto id = fixture.project->modelDraft().buildings.first().id;
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable() && !controller->isPreviewBusy(), 15000);
    QVERIFY(tools->setMode(BuildingMapTools::Mode::MoveVertex, &error));
    QVERIFY(tools->beginDrag(QPointF(3, 13), &error));
    QVERIFY(tools->updateDrag(QPointF(2.5, 13), &error));
    QSignalSpy edits(fixture.project.data(), &Project::modelDraftChanged);
    QVERIFY2(tools->finishDrag(&error), qPrintable(error));
    QCOMPARE(edits.count(), 1);
    QCOMPARE(fixture.project->modelDraft().buildings.first().id, id);
    QCOMPARE(fixture.project->modelDraft().buildings.first().footprint.first(), QPointF(2.5, 3));
    QVERIFY(!controller->hasPendingEdits());
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    window.findChild<QAction*>("buildingMapSelect")->trigger();
    QVERIFY(tools->selectAt(QPointF(4, 12)));
    QCOMPARE(window.buildingEditor_->selectedBuildingId(), id);
    QTest::keyClick(View(window)->viewport(), Qt::Key_Delete);
    QVERIFY(fixture.project->modelDraft().buildings.isEmpty());
    window.findChild<QAction*>("workspaceUndoAction")->trigger();
    QCOMPARE(fixture.project->modelDraft().buildings.size(), 1);
    QCOMPARE(fixture.project->modelDraft().buildings.first().id, id);
    QCOMPARE(fixture.project->modelDraft().buildings.first().footprint.first(), QPointF(2.5, 3));
    window.findChild<QAction*>("workspaceRedoAction")->trigger();
    QVERIFY(fixture.project->modelDraft().buildings.isEmpty());
}

void BuildingMapWorkflowTests::pendingGeometryIsIncludedInProjectSave_data()
{
    QTest::addColumn<bool>("embedded");
    QTest::newRow("external") << false;
    QTest::newRow("hdf5-inputs") << true;
}
void BuildingMapWorkflowTests::pendingGeometryIsIncludedInProjectSave()
{
    QFETCH(bool, embedded);
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    ShowCanvas(window);
    QTRY_VERIFY2_WITH_TIMEOUT(window.buildingMapController_->editingAvailable(), qPrintable(window.buildingMapController_->statusText()), 15000);
    QVERIFY2(BeginPolygon(window.gridViewer_->buildingMapTools(), Rectangle, &error), qPrintable(error));
    QVERIFY(window.buildingMapController_->hasPendingEdits());
    QVERIFY(fixture.project->modelDraft().buildings.isEmpty());
    const auto path = fixture.directory.filePath("map-authored.tsunamiproj");
    QVERIFY2(fixture.project->saveProject(path, embedded ? ProjectStorageMode::Hdf5EmbeddedInputs : ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    QVERIFY(!window.buildingMapController_->hasPendingEdits());
    QCOMPARE(fixture.project->modelDraft().buildings.size(), 1);
    const auto original = fixture.project->modelDraft().buildings.first().toJson();
    if (embedded) QVERIFY(QFile::remove(fixture.source));
    auto restored = QSharedPointer<Project>::create();
    QVERIFY2(restored->loadProject(path, &error), qPrintable(error));
    QCOMPARE(restored->modelDraft().buildings.first().toJson(), original);
    QVERIFY(restored->gridDataset()->isLoaded());
    QCOMPARE(restored->gridDataset()->value(0, 0), 10.0);
    MainWindow reopened(restored, {}, nullptr, retirement_.coordinator());
    ShowCanvas(reopened);
    QTRY_VERIFY2_WITH_TIMEOUT(reopened.buildingMapController_->editingAvailable(), qPrintable(reopened.buildingMapController_->statusText()), 15000);
    QCOMPARE(reopened.buildingEditor_->selectedBuildingId(), restored->modelDraft().buildings.first().id);
}

void BuildingMapWorkflowTests::pendingPeerFormAndCommittedPeerEditsRejectStaleDrag()
{
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow first(fixture.project, {}, nullptr, retirement_.coordinator()), second(fixture.project, {}, nullptr, retirement_.coordinator());
    ShowCanvas(first); ShowCanvas(second);
    auto* controller = first.buildingMapController_;
    auto* tools = first.gridViewer_->buildingMapTools();
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(second.buildingMapController_->editingAvailable(), 15000);
    QVERIFY(Draw(tools, Rectangle, &error));
    const auto original = fixture.project->modelDraft().buildings.first();
    QVERIFY(second.buildingEditor_->selectBuilding(original.id, &error));
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    QVERIFY(tools->setMode(BuildingMapTools::Mode::MoveVertex, &error));
    QVERIFY(tools->beginDrag(QPointF(3, 13), &error));
    QVERIFY(tools->updateDrag(QPointF(2.5, 13), &error));
    second.buildingEditor_->findChild<QLineEdit*>("building_name")->setText("Peer pending name");
    QVERIFY(second.buildingEditor_->hasPendingEdits());
    QSignalSpy history(fixture.project.data(), &Project::historyChanged);
    QVERIFY(tools->finishDrag(&error));
    QVERIFY(controller->hasPendingEdits());
    QVERIFY(second.buildingEditor_->hasPendingEdits());
    QCOMPARE(second.buildingEditor_->findChild<QLineEdit*>("building_name")->text(), QStringLiteral("Peer pending name"));
    QCOMPARE(fixture.project->modelDraft().buildings.first().name, original.name);
    QCOMPARE(fixture.project->modelDraft().buildings.first().footprint, original.footprint);
    QCOMPARE(history.count(), 0);
    QVERIFY(!controller->commitPendingEdits(&error));
    QVERIFY2(error.contains("/buildings"), qPrintable(error));
    QVERIFY(!fixture.project->saveProject(fixture.directory.filePath("conflicted.tsunamiproj"), &error));
    controller->discardPendingEdits();
    QVERIFY2(second.buildingEditor_->commitPendingEdits(&error), qPrintable(error));
    QCOMPARE(fixture.project->modelDraft().buildings.first().name, QStringLiteral("Peer pending name"));
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    QVERIFY(tools->setMode(BuildingMapTools::Mode::MoveVertex, &error));
    QVERIFY(tools->beginDrag(QPointF(3, 13), &error));
    auto remote = fixture.project->modelDraft(); remote.buildings[0].height = 20;
    QVERIFY(fixture.project->setModelDraft(remote, &error));
    QVERIFY(tools->updateDrag(QPointF(2, 13), &error));
    QVERIFY(tools->finishDrag(&error));
    QVERIFY(controller->hasPendingEdits());
    QCOMPARE(fixture.project->modelDraft().buildings.first().height, 20.0);
    QCOMPARE(fixture.project->modelDraft().buildings.first().footprint, original.footprint);
    controller->discardPendingEdits();
}

void BuildingMapWorkflowTests::peerDomainCrsChangeRetainsDrawingUntilOriginalContextReturns()
{
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow first(fixture.project, {}, nullptr, retirement_.coordinator()), second(fixture.project, {}, nullptr, retirement_.coordinator());
    ShowCanvas(first); ShowCanvas(second);
    auto* controller = first.buildingMapController_;
    auto* tools = first.gridViewer_->buildingMapTools();
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    QVERIFY(BeginPolygon(tools, Rectangle, &error));
    const auto pending = tools->pendingFootprint();
    auto* peerCrs = second.domainBuilder_->findChild<QLineEdit*>("domainHorizontalCrs");
    QVERIFY(peerCrs);
    const auto originalDomain = fixture.project->modelDraft().domainPreparation;
    peerCrs->setText("EPSG:32654");
    QVERIFY(second.domainBuilder_->hasPendingDraft());
    QSignalSpy history(fixture.project.data(), &Project::historyChanged);
    QVERIFY(!controller->commitPendingEdits(&error));
    QVERIFY2(error.contains("different terrain context"), qPrintable(error));
    QCOMPARE(fixture.project->modelDraft().domainPreparation, originalDomain);
    QVERIFY(second.domainBuilder_->hasPendingDraft());
    QCOMPARE(peerCrs->text(), QStringLiteral("EPSG:32654"));
    QVERIFY(controller->hasPendingEdits());
    QCOMPARE(tools->pendingFootprint(), pending);
    QVERIFY(fixture.project->modelDraft().buildings.isEmpty());
    QCOMPARE(history.count(), 0);

    second.domainBuilder_->discardPendingDraft();
    auto remoteDomain = originalDomain;
    remoteDomain.insert("horizontal_crs", "EPSG:32654");
    QVERIFY2(fixture.project->setDomainPreparationDraft(remoteDomain, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(!controller->isPreviewBusy(), 15000);
    QVERIFY(!controller->editingAvailable());
    QVERIFY2(controller->statusText().contains("another terrain context"), qPrintable(controller->statusText()));
    QVERIFY(!controller->commitPendingEdits(&error));
    QCOMPARE(tools->pendingFootprint(), pending);
    QVERIFY2(fixture.project->setDomainPreparationDraft(originalDomain, &error), qPrintable(error));
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    QCOMPARE(tools->pendingFootprint(), pending);
    QVERIFY2(controller->commitPendingEdits(&error), qPrintable(error));
    QCOMPARE(fixture.project->modelDraft().buildings.size(), 1);
    QCOMPARE(fixture.project->modelDraft().buildings.first().horizontalCrs, QStringLiteral("LOCAL_METRES"));
}

void BuildingMapWorkflowTests::invalidDrawingBlocksSaveUndoRunTerrainAndGaugeTransitions()
{
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    // The existing gauge tool independently requires legacy spacing to match
    // the terrain. Exercise the new activation veto, rather than that gate.
    fixture.project->parameterSet()->setDeltaXStep(1);
    fixture.project->parameterSet()->setDeltaYStep(1);
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    ShowCanvas(window);
    auto* controller = window.buildingMapController_;
    auto* tools = window.gridViewer_->buildingMapTools();
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    QVERIFY2(BeginPolygon(tools, Crossing, &error), qPrintable(error));
    const auto pending = tools->pendingFootprint();
    const auto before = fixture.project->modelDraft().toJson();
    QVERIFY(!controller->commitPendingEdits(&error));
    QVERIFY(!error.isEmpty());
    const auto path = fixture.directory.filePath("invalid-map.tsunamiproj");
    QVERIFY(!fixture.project->saveProject(path, &error));
    QVERIFY(!QFileInfo::exists(path));
    window.findChild<QAction*>("workspaceUndoAction")->trigger();
    QCOMPARE(fixture.project->modelDraft().toJson(), before);
    QSignalSpy finished(window.simRunner_, &SimulationRunnerWidget::simulationFinished);
    window.simRunner_->launch();
    QVERIFY(!window.simRunner_->hasActiveRun()); QCOMPARE(finished.count(), 0);
    const auto replacement = fixture.directory.filePath("replacement.asc");
    QVERIFY(Write(replacement, Terrain(16, 16, "-20")));
    const auto rows = fixture.project->gridDataset()->sharedData();
    window.loadBathymetry(replacement);
    QVERIFY(!window.gridLoader_);
    QCOMPARE(fixture.project->bathymetryPath(), fixture.source);
    QVERIFY(fixture.project->gridDataset()->sharedData() == rows);
    QVERIFY(window.statusBar()->currentMessage().contains("Terrain replacement blocked"));
    QPointF gaugeWorld;
    QVERIFY(window.gridViewer_->mapTools()->gaugeCoordinateAt({6.5, 6.5}, &gaugeWorld, &error));
    int activationAttempts = 0;
    connect(window.gridViewer_->mapTools(), &WorkspaceMapTools::interactionStarted, this,
            [&activationAttempts](bool*) { ++activationAttempts; });
    window.gridViewer_->mapTools()->startGaugePlacement();
    QCOMPARE(activationAttempts, 1);
    QCOMPARE(tools->mode(), BuildingMapTools::Mode::Draw);
    QCOMPARE(tools->pendingFootprint(), pending);
    QVERIFY(controller->hasPendingEdits());
    QCOMPARE(fixture.project->modelDraft().toJson(), before);
    QVERIFY(fixture.project->gauges().isEmpty());
    controller->discardPendingEdits();
    QVERIFY(!controller->hasPendingEdits());
    QSignalSpy gauges(window.gridViewer_->mapTools(), &WorkspaceMapTools::gaugePlaced);
    window.gridViewer_->mapTools()->startGaugePlacement();
    QTest::mouseClick(View(window)->viewport(), Qt::LeftButton, Qt::NoModifier, View(window)->mapFromScene(QPointF(6.5, 6.5)));
    QCOMPARE(gauges.count(), 1);
    QCOMPARE(fixture.project->gauges().size(), 1);
}

void BuildingMapWorkflowTests::sourceAndDisplayedNumbersMustMatch_data()
{
    QTest::addColumn<bool>("replaceFile");
    QTest::newRow("file-replaced-after-preview") << true;
    QTest::newRow("displayed-numbers-mismatch") << false;
}
void BuildingMapWorkflowTests::sourceAndDisplayedNumbersMustMatch()
{
    QFETCH(bool, replaceFile);
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    if (replaceFile) QVERIFY(Write(fixture.source, Terrain(16, 16, "-20")));
    else {
        auto rows = fixture.project->gridDataset()->takeParsedData();
        rows.data[0][0] = 99;
        fixture.project->gridDataset()->applyParsedData(std::move(rows));
    }
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    ShowCanvas(window);
    QTRY_VERIFY_WITH_TIMEOUT(!window.buildingMapController_->isPreviewBusy(), 15000);
    QVERIFY(!window.buildingMapController_->editingAvailable());
    QVERIFY2(window.buildingMapController_->statusText().contains("differs"), qPrintable(window.buildingMapController_->statusText()));
    QVERIFY(!window.gridViewer_->buildingMapTools()->setMode(BuildingMapTools::Mode::Draw, &error));
    fixture.project->beginSharedDataChange();
    QVERIFY2(fixture.project->gridDataset()->loadASC(fixture.source, &error), qPrintable(error));
    fixture.project->finishSharedDataChange();
    QTRY_VERIFY2_WITH_TIMEOUT(window.buildingMapController_->editingAvailable(), qPrintable(window.buildingMapController_->statusText()), 15000);
    QVERIFY(Draw(window.gridViewer_->buildingMapTools(), Rectangle, &error));
    QCOMPARE(fixture.project->modelDraft().buildings.first().baseElevation, replaceFile ? -20.0 : -10.0);
}

void BuildingMapWorkflowTests::preparedRootRequiresExactBindingAndDeclaredCrs()
{
    Fixture fixture;
    QString error, manifest;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    LocalDomainPreparationOptions preparation;
    preparation.inputPath = fixture.source; preparation.outputDirectory = fixture.directory.filePath("prepared");
    preparation.horizontalCrs = "LOCAL_METRES"; preparation.verticalDatum = "MSL";
    QVERIFY2(LocalDomainPreparation::prepare(preparation, &manifest, &error), qPrintable(error));
    const auto domain = PreparedDomain::load(manifest, &error);
    QVERIFY2(domain.has_value(), qPrintable(error));
    auto draft = fixture.project->modelDraft();
    draft.domainPreparation.insert("prepared_manifest_path", manifest);
    QVERIFY(fixture.project->setModelDraft(draft, &error));
    fixture.project->setBathymetryPath(domain->gridPath);
    QVERIFY(fixture.project->gridDataset()->loadASC(domain->gridPath, &error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    ShowCanvas(window);
    auto* controller = window.buildingMapController_;
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    auto wrongCrs = fixture.project->modelDraft();
    wrongCrs.domainPreparation.insert("horizontal_crs", "EPSG:32654");
    QVERIFY(fixture.project->setModelDraft(wrongCrs, &error));
    QTRY_VERIFY_WITH_TIMEOUT(!controller->isPreviewBusy(), 15000);
    QVERIFY(!controller->editingAvailable());
    QVERIFY(controller->statusText().contains("matching CRS/datum"));
    QVERIFY(fixture.project->setModelDraft(draft, &error));
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    const auto unrelated = fixture.directory.filePath("equal-values-other-root.asc");
    QVERIFY(Write(unrelated, Terrain()));
    fixture.project->beginSharedDataChange();
    fixture.project->setBathymetryPath(unrelated);
    QVERIFY(fixture.project->gridDataset()->loadASC(unrelated, &error));
    fixture.project->finishSharedDataChange();
    QTRY_VERIFY_WITH_TIMEOUT(!controller->isPreviewBusy(), 15000);
    QVERIFY(!controller->editingAvailable());
    QVERIFY(controller->statusText().contains("not the verified prepared root"));
    fixture.project->beginSharedDataChange();
    fixture.project->setBathymetryPath(domain->gridPath);
    QVERIFY(fixture.project->gridDataset()->loadASC(domain->gridPath, &error));
    fixture.project->finishSharedDataChange();
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    QVERIFY(Draw(window.gridViewer_->buildingMapTools(), Rectangle, &error));
}

void BuildingMapWorkflowTests::presentationGatesEditingAndRetainsPendingContour()
{
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    ShowCanvas(window);
    auto* controller = window.buildingMapController_;
    auto* viewer = window.gridViewer_;
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    WorkspaceLayerState terrain;
    for (const auto& layer : fixture.project->layers()) if (layer.kind == WorkspaceLayerKind::Bathymetry) terrain.layerId = layer.id;
    QVERIFY(!terrain.layerId.isEmpty());
    QVERIFY(BeginPolygon(viewer->buildingMapTools(), Rectangle, &error));
    const auto pending = viewer->buildingMapTools()->pendingFootprint();
    terrain.visible = false;
    QVERIFY(fixture.project->setLayerState(window.viewId(), terrain, &error));
    QTRY_VERIFY(!controller->editingAvailable());
    QVERIFY(controller->hasPendingEdits());
    QCOMPARE(viewer->buildingMapTools()->pendingFootprint(), pending);
    QVERIFY(!controller->commitPendingEdits(&error));
    terrain.visible = true; terrain.opacity = 0;
    QVERIFY(fixture.project->setLayerState(window.viewId(), terrain, &error));
    QVERIFY(!controller->editingAvailable());
    terrain.opacity = 1;
    QVERIFY(fixture.project->setLayerState(window.viewId(), terrain, &error));
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    QVERIFY(controller->hasPendingEdits());
    controller->discardPendingEdits();
    viewer->setOverlayData(std::vector<double>(256, 0.5), 16, 16, 0.5, 0.5);
    QVERIFY(!viewer->terrainEditingPresentation()); QVERIFY(!controller->editingAvailable());
    viewer->clearOverlay();
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    ResultDataset result;
    const auto path = fixture.directory.filePath("result.z");
    QVERIFY(Write(path, "1 2\n3 4\n"));
    QVERIFY(result.loadSingleFile(path));
    viewer->presentWorkspaceResultLoading("selected-result", &result, result.defaultDatasetId());
    QVERIFY(!viewer->terrainEditingPresentation()); QVERIFY(!controller->editingAvailable());
    viewer->clearWorkspaceResult();
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
}

void BuildingMapWorkflowTests::canceledLargePreviewCannotAdmitStaleContext()
{
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error, 1000, 1000), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    auto* controller = window.buildingMapController_;
    QSignalSpy completions(controller, &BuildingMapController::previewFinished);
    QTRY_VERIFY_WITH_TIMEOUT(!controller->findChildren<QFutureWatcherBase*>().isEmpty(), 15000);
    controller->cancelBackgroundWork();
    auto stale = fixture.project->modelDraft();
    stale.domainPreparation.insert("horizontal_crs", "EPSG:4326");
    QVERIFY(fixture.project->setModelDraft(stale, &error));
    QTRY_VERIFY_WITH_TIMEOUT(!controller->isPreviewBusy(), 15000);
    QVERIFY(!controller->editingAvailable());
    QCOMPARE(completions.count(), 0);
    QVERIFY(controller->statusText().contains("metric CRS"));
    stale.domainPreparation.insert("horizontal_crs", "LOCAL_METRES");
    QVERIFY(fixture.project->setModelDraft(stale, &error));
    QTRY_VERIFY2_WITH_TIMEOUT(controller->editingAvailable(), qPrintable(controller->statusText()), 15000);
    QTRY_COMPARE_WITH_TIMEOUT(completions.count(), 1, 15000);
    QVERIFY(completions.first().first().toBool());
}

void BuildingMapWorkflowTests::terrainAbovePreviewCellBudgetIsRejected()
{
    Fixture fixture;
    QString error;
    QVERIFY2(fixture.create(&error, 1001, 1000), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    QVERIFY(!window.buildingMapController_->editingAvailable());
    QVERIFY(window.buildingMapController_->statusText().contains("1,000,000"));
    QVERIFY(!window.gridViewer_->buildingMapTools()->setMode(BuildingMapTools::Mode::Draw, &error));
    QVERIFY(fixture.project->modelDraft().buildings.isEmpty());
}

int main(int argc, char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc, argv); application.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("BuildingMapWorkflow-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    BuildingMapWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "BuildingMapWorkflowTests.moc"
