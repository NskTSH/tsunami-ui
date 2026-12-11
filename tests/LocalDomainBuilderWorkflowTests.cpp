#include "ui/DomainBuilderWidget.h"
#include "model/PreparedDomain.h"
#include "model/LocalDomainPreparation.h"
#include "UiRetirementTestOwner.h"

#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

namespace {
QByteArray grid(int size = 8)
{
    return "ncols " + QByteArray::number(size) + "\nnrows " + QByteArray::number(size) +
        "\nxllcorner 0\nyllcorner 0\ncellsize 10\nNODATA_value -9999\n" + (QByteArray("-10 ").repeated(size) + '\n').repeated(size);
}
bool write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
void configure(DomainBuilderWidget& widget, const QString& input, const QString& output)
{
    widget.setToolPath(QStringLiteral("not-installed-tsunami-cpu.exe"));
    widget.setInputPath(input);
    widget.findChild<QLineEdit*>("domainOutputDirectory")->setText(output);
    widget.findChild<QLineEdit*>("domainHorizontalCrs")->setText("LOCAL_METRES");
    widget.findChild<QLineEdit*>("domainVerticalDatum")->setText("MSL");
}
}

class LocalDomainBuilderWorkflowTests : public QObject
{
    Q_OBJECT
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
    void actualPrepareButtonWorksWithoutSolverTool();
    void actualCancelButtonDoesNotPublishOrReplaceLiveDomain();
    void destroyingBusyPreparationRetiresTheWorker();
    void pureValidationDoesNotMaterializeOrRemoveDefinitionFiles();
    void pathPolicyPrecedesCompatibilityMaterialization();
};

void LocalDomainBuilderWorkflowTests::actualPrepareButtonWorksWithoutSolverTool()
{
    QTemporaryDir root;
    const auto input = root.filePath("input.asc"), output = root.filePath("prepared");
    QVERIFY(write(input, grid()));
    QString error;
    const auto project = QSharedPointer<Project>::create();
    QVERIFY2(retirement_.installProject(project, &error), qPrintable(error));
    DomainBuilderWidget widget;
    widget.setProject(project.data());
    configure(widget, input, output);
    widget.findChild<QCheckBox*>("domainExportMesh")->setChecked(true);
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QSignalSpy opened(&widget, &DomainBuilderWidget::gridOpenRequested);
    auto* prepare = widget.findChild<QPushButton*>("domainPrepareButton");
    QVERIFY(prepare && prepare->isEnabled());
    prepare->click();
    QVERIFY2(widget.isBusy(), qPrintable(widget.findChild<QLabel*>("domainBuilderStatus")->text()));
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    QVERIFY(!widget.isBusy());
    QVERIFY2(widget.findChild<QLabel*>("domainBuilderStatus")->text().contains("verified"),
        qPrintable(widget.findChild<QLabel*>("domainBuilderStatus")->text()));
    auto domain = PreparedDomain::load(QDir(output).filePath("prepared-domain.json"), &error);
    QVERIFY2(domain.has_value(), qPrintable(error));
    QVERIFY(!domain->meshTriangles.isEmpty());
    auto* show = widget.findChild<QPushButton*>("domainShowGridButton");
    QVERIFY(show && show->isEnabled());
    show->click();
    QCOMPARE(opened.count(), 1);
    QCOMPARE(opened.front().front().toString(), domain->gridPath);
    // The same prepared numerical data produces an application-owned DLL
    // scenario without inheriting the CLI's physical reservation directive.
    const auto libraryPath = root.filePath("library-scenario.json");
    widget.setApplicationOwnedOutput(true);
    QVERIFY2(widget.saveRunupScenario(libraryPath, &error), qPrintable(error));
    QFile libraryFile(libraryPath);
    QVERIFY(libraryFile.open(QIODevice::ReadOnly));
    const auto libraryConfig = QJsonDocument::fromJson(libraryFile.readAll()).object();
    QVERIFY(!libraryConfig.value("output").toObject().contains("run_package_storage"));
    const auto cliPath = root.filePath("cli-scenario.json");
    widget.setApplicationOwnedOutput(false);
    QVERIFY2(widget.saveRunupScenario(cliPath, &error), qPrintable(error));
    QFile cliFile(cliPath);
    QVERIFY(cliFile.open(QIODevice::ReadOnly));
    const auto cliConfig = QJsonDocument::fromJson(cliFile.readAll()).object();
    QCOMPARE(cliConfig.value("output").toObject().value("run_package_storage").toObject()
        .value("reservation_mode").toString(), QStringLiteral("physical_preallocation_v1"));
    QCOMPARE(libraryConfig.value("grid"), cliConfig.value("grid"));
    QCOMPARE(libraryConfig.value("solver"), cliConfig.value("solver"));
}

void LocalDomainBuilderWorkflowTests::actualCancelButtonDoesNotPublishOrReplaceLiveDomain()
{
    QTemporaryDir root;
    const auto input = root.filePath("large.asc"), output = root.filePath("cancelled");
    QVERIFY(write(input, grid(256)));
    QString error;
    const auto project = QSharedPointer<Project>::create();
    QVERIFY2(retirement_.installProject(project, &error), qPrintable(error));
    DomainBuilderWidget widget;
    widget.setProject(project.data());
    configure(widget, input, output);
    widget.findChild<QCheckBox*>("domainExportMesh")->setChecked(true);
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    auto* cancel = widget.findChild<QPushButton*>("domainCancelButton");
    QVERIFY(cancel);
    widget.findChild<QPushButton*>("domainPrepareButton")->click();
    QVERIFY(widget.isBusy());
    QVERIFY(cancel->isEnabled());
    cancel->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    QVERIFY(!widget.isBusy());
    QVERIFY(!QFileInfo::exists(output));
    QVERIFY(widget.findChild<QLabel*>("domainBuilderStatus")->text().contains("cancelled"));
}

void LocalDomainBuilderWorkflowTests::destroyingBusyPreparationRetiresTheWorker()
{
    QTemporaryDir root;
    const auto input = root.filePath("large.asc"), output = root.filePath("unfinished");
    QVERIFY(write(input, grid(512)));
    QString error;
    const auto project = QSharedPointer<Project>::create();
    QVERIFY2(retirement_.installProject(project, &error), qPrintable(error));
    auto widget = std::make_unique<DomainBuilderWidget>();
    widget->setProject(project.data());
    configure(*widget, input, output);
    widget->findChild<QCheckBox*>("domainExportMesh")->setChecked(true);
    widget->findChild<QPushButton*>("domainPrepareButton")->click();
    QVERIFY(widget->isBusy());
    const auto group = project->ioRetirementGroup();
    QCOMPARE(group->retainedJobs(), 1);
    QTRY_COMPARE(group->activeReaders(QtThreadRetirementGroup::Kind::Preparation), 1);
    QVERIFY(widget->isBusy());
    widget.reset();
    QVERIFY(retirement_.releaseProject(project.data()));
    QVERIFY2(retirement_.drainRetired(&error), qPrintable(error));
    QVERIFY(group->isStopped());
    QVERIFY(!QFileInfo::exists(output));
}

void LocalDomainBuilderWorkflowTests::pureValidationDoesNotMaterializeOrRemoveDefinitionFiles()
{
    QTemporaryDir root;
    const auto input = root.filePath("input.asc"), output = root.filePath("prepared");
    QVERIFY(write(input, grid()));
    DomainBuilderWidget widget;
    configure(widget, input, output);
    QString error;
    QVERIFY(widget.setPreparationDefinition(QJsonObject{{"schema_version", 1}, {"levels", QJsonArray{}},
        {"adaptation", QJsonObject{{"enabled", false}}}}, &error));
    const auto before = QDir(root.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    const auto pure = widget.preparationArguments(&error, false);
    QVERIFY2(!pure.isEmpty(), qPrintable(error));
    QVERIFY(!pure.contains("--definition"));
    QCOMPARE(QDir(root.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), before);
    const auto legacy = widget.preparationArguments(&error);
    QVERIFY2(legacy.contains("--definition"), qPrintable(error));
    const QString privateFile = legacy.value(legacy.indexOf("--definition") + 1);
    QVERIFY(QFileInfo::exists(privateFile));
    QVERIFY(!widget.preparationArguments(&error, false).isEmpty());
    QVERIFY(QFileInfo::exists(privateFile)); // Pure inspection cannot delete prior owned artifacts either.
}

void LocalDomainBuilderWorkflowTests::pathPolicyPrecedesCompatibilityMaterialization()
{
    QTemporaryDir root;
    const auto input = root.filePath("input.asc");
    QVERIFY(write(input, grid()));
    DomainBuilderWidget widget;
    configure(widget, input, root.filePath("blocked.key"));
    QString error;
    QVERIFY(widget.setPreparationDefinition(QJsonObject{{"schema_version", 1}, {"levels", QJsonArray{}},
        {"adaptation", QJsonObject{{"enabled", false}}}}, &error));
    const auto before = QDir(root.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    QVERIFY(widget.preparationArguments(&error).isEmpty());
    QVERIFY2(error.contains("not permitted"), qPrintable(error));
    QCOMPARE(QDir(root.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), before);
    QVERIFY(!LocalDomainPreparation::validatePaths(input, QStringLiteral("W:/blocked-output"), &error));
}

QTEST_MAIN(LocalDomainBuilderWorkflowTests)
#include "LocalDomainBuilderWorkflowTests.moc"
