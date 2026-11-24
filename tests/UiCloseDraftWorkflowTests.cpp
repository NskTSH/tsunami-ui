#include "model/GridDataset.h"
#include "model/Project.h"
#include "model/ProjectStorage.h"
#include "ui/AnalysisPanel.h"
#include "ui/DataSourceInspector.h"
#include "ui/DomainBuilderWidget.h"
#include "ui/DomainMapController.h"
#include "ui/DomainMapTools.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QFile>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QByteArray Terrain()
{
    return QByteArray("ncols 8\nnrows 8\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n") +
        QByteArray("-2 -2 -2 -2 -2 -2 -2 -2\n").repeated(8);
}
}

class UiCloseDraftWorkflowTests final : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void discardUncommittedDraftThenSaveOnClose_data();
    void discardUncommittedDraftThenSaveOnClose();
};

void UiCloseDraftWorkflowTests::discardUncommittedDraftThenSaveOnClose_data()
{
    QTest::addColumn<bool>("pendingRoi");
    QTest::addColumn<bool>("pendingRecipe");
    QTest::newRow("invalid-roi") << true << false;
    QTest::newRow("invalid-analysis-recipe") << false << true;
    QTest::newRow("both-invalid-drafts") << true << true;
}

void UiCloseDraftWorkflowTests::discardUncommittedDraftThenSaveOnClose()
{
    QFETCH(bool, pendingRoi);
    QFETCH(bool, pendingRecipe);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto source = root.filePath("terrain.asc");
    const auto projectPath = root.filePath("close-save.tsunamiproj");
    QVERIFY(Write(source, Terrain()));
    auto project = QSharedPointer<Project>::create();
    QString error;
    DomainBuilderWidget defaults;
    auto draft = project->modelDraft();
    draft.domainPreparation = defaults.draftState();
    draft.domainPreparation.insert("source_path", source);
    draft.domainPreparation.insert("output_directory", root.filePath("prepared"));
    draft.domainPreparation.insert("horizontal_crs", "LOCAL_METRES");
    draft.domainPreparation.insert("vertical_datum", "MSL");
    project->setBathymetryPath(source);
    QVERIFY2(project->gridDataset()->loadASC(source, &error), qPrintable(error));
    QVERIFY2(project->setModelDraft(draft, &error), qPrintable(error));
    const auto viewId = project->views().front().id;
    WorkspaceAnalysisRecipe committedRecipe;
    committedRecipe.sampleCount = 37;
    committedRecipe.profilePolyline = {{0, 0}, {3, 3}};
    QVERIFY2(project->setAnalysisRecipe(viewId, committedRecipe, &error), qPrintable(error));
    QVERIFY2(project->saveProject(projectPath, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));

    UiRetirementObservedWindow window(project, viewId, nullptr, retirement_.coordinator());
    auto* inspector = window.findChild<DataSourceInspector*>();
    auto* controller = window.findChild<DomainMapController*>();
    auto* viewer = window.findChild<GridViewerWidget*>();
    auto* analysis = window.findChild<AnalysisPanel*>();
    QVERIFY(inspector && controller && viewer && analysis);
    QTRY_VERIFY_WITH_TIMEOUT(inspector->verifiedDisplayedSource() && !inspector->isBusy(), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    const auto committedDomain = project->modelDraft().domainPreparation;
    if (pendingRoi) {
        auto* tools = viewer->domainMapTools();
        QVERIFY2(tools->setMode(DomainMapTools::Mode::Draw, &error), qPrintable(error));
        QVERIFY2(tools->beginInteraction({2, 2}, &error), qPrintable(error));
        QVERIFY2(tools->updateInteraction({2, 2}, &error), qPrintable(error));
        QVERIFY(controller->hasPendingEdits());
        QVERIFY(!controller->commitPendingEdits(&error)); // A zero-area ROI cannot be published.
    }
    if (pendingRecipe) {
        auto* vertices = analysis->findChild<QPlainTextEdit*>("analysisPolyline");
        QVERIFY(vertices);
        vertices->setPlainText("unfinished coordinate");
        QVERIFY(analysis->hasPendingRecipe());
        QVERIFY(!analysis->commitPendingRecipe(&error));
    }
    const QString savedName = "Committed project edits survive discarded local drafts";
    project->setName(savedName);
    QVERIFY(project->isDirty());
    QCOMPARE(project->modelDraft().domainPreparation, committedDomain);
    QVERIFY(project->view(viewId)->analysisRecipe == committedRecipe);

    int pendingQuestions = 0;
    int saveQuestions = 0;
    QStringList unexpectedDialogs;
    bool timedOut = false;
    QElapsedTimer elapsed;
    elapsed.start();
    QTimer replies;
    replies.setInterval(10);
    connect(&replies, &QTimer::timeout, &window, [&] {
        auto* modal = QApplication::activeModalWidget();
        if (elapsed.elapsed() > 20000) {
            timedOut = true;
            if (auto* dialog = qobject_cast<QDialog*>(modal)) dialog->reject();
            replies.stop();
            return;
        }
        auto* message = qobject_cast<QMessageBox*>(modal);
        if (!message) return; // The application owns its normal asynchronous save progress dialog.
        if (message->windowTitle() == "Unapplied model edits") {
            ++pendingQuestions;
            if (auto* discard = message->button(QMessageBox::Discard)) discard->click();
            else { unexpectedDialogs.append(message->text()); message->reject(); }
        } else if (message->windowTitle() == "Unsaved Project") {
            ++saveQuestions;
            if (auto* save = message->button(QMessageBox::Save)) save->click();
            else { unexpectedDialogs.append(message->text()); message->reject(); }
        } else {
            unexpectedDialogs.append(message->windowTitle() + ": " + message->text());
            message->reject();
        }
    });
    replies.start();
    window.close(); // First attempt may wait for the real native/TLS tail.
    QTRY_COMPARE_WITH_TIMEOUT(window.acceptedCloseCount(), 1, 15000);
    replies.stop();
    QVERIFY(!timedOut);
    QVERIFY2(unexpectedDialogs.isEmpty(), qPrintable(unexpectedDialogs.join('\n')));
    QCOMPARE(pendingQuestions, 1);
    QCOMPARE(saveQuestions, 1);
    QVERIFY(!controller->hasPendingEdits());
    QVERIFY(!analysis->hasPendingRecipe());
    QVERIFY(!project->isDirty());

    Project reopened;
    QVERIFY2(reopened.loadProject(projectPath, &error), qPrintable(error));
    QCOMPARE(reopened.name(), savedName);
    QCOMPARE(reopened.modelDraft().domainPreparation, committedDomain);
    QVERIFY(reopened.view(viewId));
    QVERIFY(reopened.view(viewId)->analysisRecipe == committedRecipe);
    QCOMPARE(reopened.view(viewId)->profilePolyline, committedRecipe.profilePolyline);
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
    QCoreApplication::setApplicationName(QStringLiteral("UiCloseDraftWorkflow-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    UiCloseDraftWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "UiCloseDraftWorkflowTests.moc"
