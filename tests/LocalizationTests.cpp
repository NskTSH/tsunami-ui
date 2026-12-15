#include "UiRetirementTestOwner.h"
#include "geo/TileProvider.h"
#include "model/ApplicationStateRepository.h"
#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/ProjectMountLease.h"
#include "model/ProjectNode.h"
#include "ui/BuildingEditor.h"
#include "ui/ColorSchemeEditor.h"
#include "ui/DataSourceInspector.h"
#include "ui/Localization.h"
#include "ui/ObjectTreeWidget.h"
#include "ui/ParameterEditorWidget.h"
#include "ui/ProjectStorageDialog.h"
#include "ui/PropertyGrid.h"

#ifdef TSUNAMI_TEST_RUSSIAN_CATALOG
#include "LocalizedProjectArchives_p.h"
#endif

#include <QAction>
#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QRegion>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QStyleOptionButton>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextLayout>
#include <QTranslator>
#include <QTreeWidgetItemIterator>
#include <QUuid>
#include <QtMath>
#include <QtTest>
#include <algorithm>

namespace {

QString BathymetryLabel()
{
    return QCoreApplication::translate("ParameterEditorWidget", "Bathymetry");
}

#ifdef TSUNAMI_TEST_RUSSIAN_CATALOG
void CheckPropertyLabels(QTreeWidget* grid, const QStringList& required = {})
{
    QVERIFY(grid);
    QVERIFY(grid->isVisible());
    QCoreApplication::processEvents();
    QCOMPARE(grid->horizontalScrollBar()->maximum(), 0);
    QVERIFY(!grid->horizontalScrollBar()->isVisible());
    QStringList checked;
    for (QTreeWidgetItemIterator it(grid); *it; ++it) {
        const auto* item = *it;
        const QRect rect = grid->visualRect(grid->indexFromItem(item));
        const QString label = item->text(0);
        if (rect.isEmpty() || label.isEmpty()) continue;

        const int margin = grid->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, grid) + 1;
        const int available = rect.width() - 2 * margin;
        const QFont font = item->font(0).resolve(grid->font());
        const QString details = QStringLiteral("%1 / %2 (%3 px available)")
            .arg(grid->objectName(), label).arg(available);
        QVERIFY2(available > 0, qPrintable(details));
        if (QFontMetrics(font).horizontalAdvance(label) > available) {
            QTextLayout layout(label, font);
            QTextOption option;
            option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
            layout.setTextOption(option);
            layout.beginLayout();
            qreal height = 0;
            for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
                line.setLineWidth(available);
                height += line.height();
            }
            layout.endLayout();
            QVERIFY2(rect.height() >= qCeil(height), qPrintable(details));
        }
        checked.append(label);
    }
    QVERIFY(!checked.isEmpty());
    for (const QString& label : required)
        QVERIFY2(checked.contains(label), qPrintable(label));
}

void CheckHorizontalFit(QWidget* page)
{
    if (const auto* scroll = qobject_cast<QScrollArea*>(page)) {
        QCoreApplication::processEvents();
        const int range = scroll->horizontalScrollBar()->maximum();
        QVERIFY2(range == 0, qPrintable(QStringLiteral("%1: %2 px horizontal range").arg(page->objectName()).arg(range)));
    }
}

void CheckCheckboxLabel(QWidget& page, const char* objectName)
{
    const auto* checkbox = page.findChild<QCheckBox*>(QString::fromLatin1(objectName));
    QVERIFY(checkbox && checkbox->isVisible());
    QStyleOptionButton option;
    option.initFrom(checkbox);
    option.text = checkbox->text();
    const QRect text = checkbox->style()->subElementRect(QStyle::SE_CheckBoxContents, &option, checkbox);
    QVERIFY2(checkbox->fontMetrics().horizontalAdvance(option.text) <= text.width(), qPrintable(option.text));
}

void CheckLayerName(QTreeWidget& grid, const QString& expected)
{
    const auto rows = grid.findItems(QStringLiteral("Название"), Qt::MatchExactly | Qt::MatchRecursive);
    QCOMPARE(rows.size(), 1);
    const auto* name = qobject_cast<QLabel*>(grid.itemWidget(rows.first(), 1));
    QVERIFY(name);
    QCOMPARE(name->text(), expected);
}

void CheckBuildingType(BuildingEditor& editor, const Project& project)
{
    auto* type = editor.findChild<QLineEdit*>(QStringLiteral("building_type"));
    QVERIFY(type);
    QCOMPARE(type->text(), QStringLiteral("Здание"));
    QCOMPARE(project.modelDraft().buildings.first().type, QStringLiteral("building"));

    auto* purpose = editor.findChild<QLineEdit*>(QStringLiteral("building_purpose"));
    QVERIFY(purpose);
    purpose->setText(QStringLiteral("Пункт наблюдения"));
    QString error;
    QVERIFY2(editor.commitPendingEdits(&error), qPrintable(error));
    QCOMPARE(project.modelDraft().buildings.first().type, QStringLiteral("building"));
    QCOMPARE(type->text(), QStringLiteral("Здание"));

    type->setText(QStringLiteral("warehouse"));
    QVERIFY2(editor.commitPendingEdits(&error), qPrintable(error));
    QCOMPARE(project.modelDraft().buildings.first().type, QStringLiteral("warehouse"));
    QCOMPARE(type->text(), QStringLiteral("warehouse"));
}
#endif

} // namespace

class LocalizationTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void persistsLanguage();
    void installsAndRemovesCatalogs();
    void translatesNewMessages();
    void showsGeneratedNames();
    void fitsPropertyNamesAtDockWidth();
    void translatesArchiveOpenFailures();
    void translatesMountPublicationFailure();
    void propertiesCommandsFit_data();
    void propertiesCommandsFit();
    void captureRussianWindows();
};

void LocalizationTests::initTestCase()
{
    // CTest can run the standard and high-DPI cases in parallel.
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiLocalizationTests-")
        + QUuid::createUuid().toString(QUuid::Id128));
}

void LocalizationTests::persistsLanguage()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("state.ini"));

    ApplicationStateRepository state(path);
    QCOMPARE(state.language(), QString());
    for (const QString& language : AvailableLanguages()) {
        QVERIFY(state.setLanguage(language));
        QCOMPARE(ApplicationStateRepository(path).language(), language);
    }
    QVERIFY(!state.setLanguage(QStringLiteral("fr")));
    QCOMPARE(state.language(), QStringLiteral("en"));

    QSettings stored(path, QSettings::IniFormat);
    QCOMPARE(stored.value(QStringLiteral("ui/language")).toString(), QStringLiteral("en"));
    QVERIFY(state.setLanguage({}));
    QCOMPARE(ApplicationStateRepository(path).language(), QString());
    stored.setValue(QStringLiteral("ui/language"), QStringLiteral("unknown"));
    stored.sync();
    QCOMPARE(ApplicationStateRepository(path).language(), QString());
}

void LocalizationTests::installsAndRemovesCatalogs()
{
    const QByteArray previousOverride = qgetenv("TSUNAMI_UI_LANGUAGE");
    const bool previousTestMode = QStandardPaths::isTestModeEnabled();
    const bool previousDialogMode = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restore = qScopeGuard([&] {
        QStandardPaths::setTestModeEnabled(true);
        InstallTranslators(*qApp, {});
        QStandardPaths::setTestModeEnabled(previousTestMode);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previousDialogMode);
        if (previousOverride.isNull())
            qunsetenv("TSUNAMI_UI_LANGUAGE");
        else
            qputenv("TSUNAMI_UI_LANGUAGE", previousOverride);
    });

    const QString ru = QStringLiteral("ru");
    const QString en = QStringLiteral("en");
    const QString englishBathymetry = QStringLiteral("Bathymetry");
    qunsetenv("TSUNAMI_UI_LANGUAGE");
    QStandardPaths::setTestModeEnabled(false);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false);
    InstallTranslators(*qApp, ru);
    InstallTranslators(*qApp, ru);
#ifdef TSUNAMI_TEST_RUSSIAN_CATALOG
    QVERIFY(QFile::exists(QStringLiteral(":/i18n/tsunamiui_ru.qm")));
    QCOMPARE(BathymetryLabel(), QStringLiteral("\u0411\u0430\u0442\u0438\u043c\u0435\u0442\u0440\u0438\u044f"));
#else
    QCOMPARE(BathymetryLabel(), englishBathymetry);
#endif
#ifdef TSUNAMI_TEST_QTBASE_CATALOG
    QVERIFY(QFile::exists(QStringLiteral(":/i18n/qtbase_ru.qm")));
    QCOMPARE(QCoreApplication::translate("QPlatformTheme", "Cancel"),
             QStringLiteral("\u041e\u0442\u043c\u0435\u043d\u0430"));
    QVERIFY(QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs));
#endif

    InstallTranslators(*qApp, en);
    QCOMPARE(BathymetryLabel(), englishBathymetry);
    QCOMPARE(QCoreApplication::translate("QPlatformTheme", "Cancel"), QStringLiteral("Cancel"));
    QVERIFY(!QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs));

    qputenv("TSUNAMI_UI_LANGUAGE", "en");
    InstallTranslators(*qApp, ru);
    QCOMPARE(BathymetryLabel(), englishBathymetry);
    QCOMPARE(QCoreApplication::translate("QPlatformTheme", "Cancel"), QStringLiteral("Cancel"));

    QStandardPaths::setTestModeEnabled(true);
    qputenv("TSUNAMI_UI_LANGUAGE", "ru");
    InstallTranslators(*qApp, ru);
    QCOMPARE(BathymetryLabel(), englishBathymetry);
    QCOMPARE(QCoreApplication::translate("QPlatformTheme", "Cancel"), QStringLiteral("Cancel"));
}

void LocalizationTests::translatesNewMessages()
{
#ifdef TSUNAMI_TEST_RUSSIAN_CATALOG
    QTranslator russian;
    QVERIFY(russian.load(QStringLiteral(":/i18n/tsunamiui_ru.qm")));
    QVERIFY(qApp->installTranslator(&russian));
    QCOMPARE(QCoreApplication::translate("MapToolBox", "Map tools"),
             QStringLiteral("\u0418\u043d\u0441\u0442\u0440\u0443\u043c\u0435\u043d\u0442\u044b \u043a\u0430\u0440\u0442\u044b"));
    QCOMPARE(QCoreApplication::translate("HybridOverlay", "The element value dataset ID is invalid."),
             QStringLiteral("\u041d\u0435\u0434\u043e\u043f\u0443\u0441\u0442\u0438\u043c\u044b\u0439 \u0438\u0434\u0435\u043d\u0442\u0438\u0444\u0438\u043a\u0430\u0442\u043e\u0440 \u043d\u0430\u0431\u043e\u0440\u0430 \u0437\u043d\u0430\u0447\u0435\u043d\u0438\u0439 \u043f\u043e \u044d\u043b\u0435\u043c\u0435\u043d\u0442\u0430\u043c."));
    RfDesignProfile rf;
    rf.objectKind = QStringLiteral("legacy-object");
    QString error;
    QVERIFY(!rf.validate(&error));
    QCOMPARE(error, QStringLiteral("Неподдерживаемый вид объекта РФ-профиля: legacy-object."));
#else
    QCOMPARE(QCoreApplication::translate("MapToolBox", "Map tools"), QStringLiteral("Map tools"));
#endif
}

void LocalizationTests::showsGeneratedNames()
{
#ifdef TSUNAMI_TEST_RUSSIAN_CATALOG
    QTranslator russian;
    QVERIFY(russian.load(QStringLiteral(":/i18n/tsunamiui_ru.qm")));
    QVERIFY(qApp->installTranslator(&russian));

    WorkspaceLayerData terrain{QStringLiteral("bathymetry"), {}, WorkspaceLayerKind::Bathymetry,
        QStringLiteral("Bathymetry"), QStringLiteral("source/bay.asc"), {}, {}};
    QCOMPARE(ProjectNode::DisplayName(terrain), QStringLiteral("bay.asc"));
    QCOMPARE(terrain.name, QStringLiteral("Bathymetry"));
    terrain.name = QStringLiteral("<Берег> Survey");
    QCOMPARE(ProjectNode::DisplayName(terrain), terrain.name);
    terrain.id = QStringLiteral("custom-terrain");
    terrain.name = QStringLiteral("Bathymetry");
    QCOMPARE(ProjectNode::DisplayName(terrain), terrain.name);

    WorkspaceLayerData parameters{QStringLiteral("parameters"), {}, WorkspaceLayerKind::Parameters,
        QStringLiteral("Parameters"), QStringLiteral("source/setup.par"), {}, {}};
    QCOMPARE(ProjectNode::DisplayName(parameters), QStringLiteral("setup.par"));
    parameters.sourcePath.clear();
    QCOMPARE(ProjectNode::DisplayName(parameters), QStringLiteral("Параметры"));
    QCOMPARE(parameters.name, QStringLiteral("Parameters"));

    WorkspaceLayerData shoreline{WorkspaceDocument::ShorelineLayerId, {}, WorkspaceLayerKind::MapOverlay,
        QStringLiteral("Shoreline"), {}, MapOverlayRole::Shoreline, {}};
    QCOMPARE(ProjectNode::DisplayName(shoreline), QStringLiteral("Береговая линия"));
    shoreline.id = QStringLiteral("custom-shoreline");
    QCOMPARE(ProjectNode::DisplayName(shoreline), shoreline.name);

    WorkspaceLayerData field{QStringLiteral("result-eta"), QStringLiteral("result-group-run1"),
        WorkspaceLayerKind::TimeFrame, QStringLiteral("Water surface elevation [m] (t = 2.5 s)"), {}, {}, {}};
    QCOMPARE(ProjectNode::DisplayName(field), QStringLiteral("Уровень поверхности воды [m] (t = 2.5 s)"));
    field.parentId.clear();
    QCOMPARE(ProjectNode::DisplayName(field), field.name);

    Project project;
    QStringList roots;
    for (const ProjectNode& node : ProjectNode::Collect(project, project.views().front().id))
        if (node.parentId.isEmpty()) roots.append(node.name);
    QCOMPARE(roots, (QStringList{QStringLiteral("Рельеф (батиметрия)"), QStringLiteral("Параметры расчёта"),
        QStringLiteral("Результаты расчётов"), QStringLiteral("Расчётные сетки"), QStringLiteral("Мареографы"),
        QStringLiteral("Метки"), QStringLiteral("Здания"), QStringLiteral("Модели")}));

    WorkspaceDocument document;
    const QString generatedId = document.addView({});
    const QString customId = document.addView({}, QStringLiteral("View 2"));
    QVERIFY(!generatedId.isEmpty() && !customId.isEmpty());
    const auto* generated = document.view(generatedId);
    const auto* custom = document.view(customId);
    QCOMPARE(generated->name, QStringLiteral("View 2"));
    QCOMPARE(custom->name, generated->name);
    QCOMPARE(ProjectNode::DisplayName(*generated, true), QStringLiteral("Карта 2"));
    QCOMPARE(ProjectNode::DisplayName(*custom, false), QStringLiteral("View 2"));
    QCOMPARE(ProjectNode::DisplayProjectName(QStringLiteral("Untitled"), true), QStringLiteral("Без названия"));
    QCOMPARE(ProjectNode::DisplayProjectName(QStringLiteral("Untitled"), false), QStringLiteral("Untitled"));
#endif
}

void LocalizationTests::fitsPropertyNamesAtDockWidth()
{
#ifdef TSUNAMI_TEST_RUSSIAN_CATALOG
    PropertyGrid grid;
    grid.resize(380, 240);
    auto* category = grid.addCategory(QStringLiteral("Подготовка"));
    const QString shortName = QStringLiteral("Размер");
    auto* row = grid.addRow(category, shortName, new QLineEdit);
    grid.show();
    CheckPropertyLabels(&grid, {shortName});
    const int shortWidth = grid.columnWidth(0);

    const QString longName = QStringLiteral("Горизонтальная система координат и единицы измерения исходного файла");
    row->setText(0, longName);
    QTRY_VERIFY(grid.columnWidth(0) > shortWidth);
    CheckPropertyLabels(&grid, {longName});
    QVERIFY(grid.visualRect(grid.indexFromItem(row)).height() > grid.fontMetrics().height());
    QCOMPARE(grid.width(), 380);

    row->setText(0, shortName);
    QTRY_COMPARE(grid.columnWidth(0), shortWidth);
    CheckPropertyLabels(&grid, {shortName});
#endif
}

void LocalizationTests::translatesArchiveOpenFailures()
{
#ifdef TSUNAMI_TEST_RUSSIAN_CATALOG
    const bool previousTestMode = QStandardPaths::isTestModeEnabled();
    QStandardPaths::setTestModeEnabled(true);
    const auto restore = qScopeGuard([previousTestMode] { QStandardPaths::setTestModeEnabled(previousTestMode); });
    QTranslator russian;
    QVERIFY(russian.load(QStringLiteral(":/i18n/tsunamiui_ru.qm")));
    VerifyLocalizedProjectArchives(russian);
#endif
}

void LocalizationTests::translatesMountPublicationFailure()
{
#ifdef TSUNAMI_TEST_RUSSIAN_CATALOG
    const bool previousTestMode = QStandardPaths::isTestModeEnabled();
    QStandardPaths::setTestModeEnabled(true);
    const auto restore = qScopeGuard([previousTestMode] { QStandardPaths::setTestModeEnabled(previousTestMode); });
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto drain = qScopeGuard([] { ProjectMountStore::waitForCleanup(5000); });
    ProjectMountLease lease;
    QString error;
    QVERIFY2(ProjectMountStore::beginPrivate(directory.path(), QString(64, 'a'), 1, 1, "zip64", lease, &error),
             qPrintable(error));
    QVERIFY(LocalizedProjectArchives::WriteFixture(
        QDir(lease->rootDirectory()).filePath(QStringLiteral("payload.bin")), QByteArrayLiteral("abc")));
    QVERIFY(!ProjectMountStore::publishVerified(lease, &error));
    QCOMPARE(error, QStringLiteral("Private mount payload exceeded its reserved byte count."));

    QTranslator russian;
    QVERIFY(russian.load(QStringLiteral(":/i18n/tsunamiui_ru.qm")));
    QVERIFY(qApp->installTranslator(&russian));
    QVERIFY(!ProjectMountStore::publishVerified(lease, &error));
    QCOMPARE(error, QStringLiteral("Данные частного монтирования превысили зарезервированный объём."));
#endif
}

void LocalizationTests::propertiesCommandsFit_data()
{
    QTest::addColumn<QString>("language");
    QTest::newRow("en") << QStringLiteral("en");
#ifdef TSUNAMI_TEST_RUSSIAN_CATALOG
    QTest::newRow("ru") << QStringLiteral("ru");
#endif
}

void LocalizationTests::propertiesCommandsFit()
{
    QFETCH(QString, language);
    QTemporaryDir fixture;
    QVERIFY(fixture.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, fixture.path());
    const bool previousTestMode = QStandardPaths::isTestModeEnabled();
    QStandardPaths::setTestModeEnabled(false);
    InstallTranslators(*qApp, language);
    QStandardPaths::setTestModeEnabled(true);
    const auto restore = qScopeGuard([previousTestMode] {
        InstallTranslators(*qApp, {});
        QStandardPaths::setTestModeEnabled(previousTestMode);
    });
    QCOMPARE(BathymetryLabel() == QStringLiteral("Bathymetry"), language == QStringLiteral("en"));

    UiRetirementTestOwner retirement;
    auto project = QSharedPointer<Project>::create();
    const QString parameters = fixture.filePath(QStringLiteral("sample.par"));
    QVERIFY(ParameterSet{}.saveToFile(parameters));
    project->setParFilePath(parameters);
    const QString terrain = fixture.filePath(QStringLiteral("sample.asc"));
    QFile file(terrain);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray grid("ncols 3\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-1 -2 -3\n-4 -5 -6\n");
    QCOMPARE(file.write(grid), grid.size());
    file.close();
    project->setBathymetryPath(terrain);
    QString error;
    QVERIFY2(project->gridDataset()->loadASC(terrain, &error), qPrintable(error));

    MainWindow window(project, {}, nullptr, retirement.coordinator());
    auto* tiles = window.findChild<TileProvider*>();
    QVERIFY(tiles);
    tiles->setDownloadsEnabled(false);
    tiles->setCacheDir(fixture.filePath(QStringLiteral("tiles")));
    window.resize(1400, 900);
    window.show();
    QCoreApplication::processEvents();
    const qreal scale = qEnvironmentVariable("QT_SCALE_FACTOR").toDouble();
    QCOMPARE(window.devicePixelRatioF(), scale);

    auto* dock = window.findChild<QDockWidget*>(QStringLiteral("propertiesDock"));
    auto* stack = window.findChild<QStackedWidget*>(QStringLiteral("propertiesStack"));
    auto* tree = window.findChild<ObjectTreeWidget*>();
    QVERIFY(dock && stack && tree);
    QCOMPARE(dock->width(), 380);
    const QString output = qEnvironmentVariable("TSUNAMI_UI_PROPERTIES_CAPTURE_DIRECTORY");
    QDir captures(output);
    if (!output.isEmpty()) {
        QTRY_VERIFY(QDir().mkpath(captures.absolutePath()) || captures.exists());
        const QString run = QStringLiteral("%1-%2").arg(language).arg(qRound(scale * 100));
        QVERIFY(captures.mkpath(run));
        QVERIFY(captures.cd(run));
    }

    const auto capturePage = [&](const char* name) {
        QCoreApplication::processEvents();
        const auto* scroll = qobject_cast<QScrollArea*>(stack->currentWidget());
        const int range = scroll ? scroll->horizontalScrollBar()->maximum() : 0;
        const auto viewportWidth = scroll ? scroll->viewport()->width() : stack->currentWidget()->width();
        qInfo().nospace() << name << ": dock=" << dock->width() << ", viewport=" << viewportWidth
                          << ", horizontal range=" << range;
        QVERIFY(output.isEmpty() || dock->grab().save(captures.filePath(QString::fromLatin1(name) + ".png")));
        QCOMPARE(dock->width(), 380);
        QCOMPARE(range, 0);
    };
    const auto activateCurrentItem = [tree] {
        auto* item = tree->currentItem();
        tree->setCurrentItem(nullptr);
        tree->setCurrentItem(item);
    };
    QCOMPARE(stack->currentWidget()->objectName(), QStringLiteral("propertiesEmpty"));
    capturePage("empty");
    tree->selectLayer(QStringLiteral("bathymetry"));
    activateCurrentItem();
    QCOMPARE(stack->currentWidget()->objectName(), QStringLiteral("layerProperties"));
    capturePage("layer");
    tree->selectLayer(QStringLiteral("parameters"));
    activateCurrentItem();
    auto* editor = window.findChild<ParameterEditorWidget*>();
    QVERIFY(editor && editor->isVisible());
    capturePage("parameters");

    using Object = ObjectTreeWidget::ModelObject;
    const struct {
        Object object;
        const char* name;
        const char* marker;
    } pages[] = {
        {Object::DataSources, "data-sources", "dataSourceInspector"},
        {Object::Domain, "domain", "domainBuilderWidget"},
        {Object::Buildings, "buildings", "buildingEditor"},
        {Object::Gauges, "gauges", "gaugePointsTable"},
        {Object::Scenario, "scenario", "scenarioEditor"},
    };
    QStringList problems;
    for (const auto& page : pages) {
        tree->selectModelObject(page.object);
        QCOMPARE(tree->currentModelObject(), page.object);
        activateCurrentItem();
        auto* area = qobject_cast<QScrollArea*>(stack->currentWidget());
        QVERIFY(area);
        auto* content = area->findChild<QWidget*>(QString::fromLatin1(page.marker));
        QVERIFY2(content && content->isVisible(), page.marker);
        if (auto* inspector = qobject_cast<DataSourceInspector*>(content))
            QTRY_VERIFY(inspector->state() != DataSourceInspector::State::Loading);
        capturePage(page.name);
        if (page.object != Object::Gauges && page.object != Object::Scenario) continue;

        const bool gauges = page.object == Object::Gauges;
        const char* context = gauges ? "GaugePanel" : "ScenarioEditor";
        const QList<const char*> commands = gauges
            ? QList<const char*>{"Add point", "Place on map", "Remove", "Import points…", "Export points…"}
            : QList<const char*>{"New coastal scenario", "Open RunConfig...", "Apply to project", "Export canonical..."};
        const auto buttons = area->findChildren<QPushButton*>();
        for (const char* command : commands) {
            const QString text = QCoreApplication::translate(context, command);
            QCOMPARE(text == QString::fromUtf8(command), language == QStringLiteral("en"));
            const auto match = std::find_if(buttons.begin(), buttons.end(), [&text](const QPushButton* button) {
                return button->text() == text;
            });
            QVERIFY2(match != buttons.end(), command);
            auto* button = *match;
            const QRect inViewport(button->mapTo(area->viewport(), QPoint()), button->size());
            if (!area->viewport()->rect().contains(inViewport) ||
                button->visibleRegion() != QRegion(button->rect()) ||
                button->width() < button->sizeHint().width())
                problems.append(text);
        }
    }
    QVERIFY2(problems.isEmpty(), qPrintable(QStringLiteral("Clipped commands: %1").arg(problems.join(", "))));
}

void LocalizationTests::captureRussianWindows()
{
#ifdef TSUNAMI_TEST_RUSSIAN_CATALOG
    const qreal scale = qEnvironmentVariable("QT_SCALE_FACTOR").toDouble();
    const QString output = qEnvironmentVariable(scale > 1 ? "TSUNAMI_UI_CAPTURE_DIRECTORY_HIGH_DPI"
                                                          : "TSUNAMI_UI_CAPTURE_DIRECTORY");

    QTemporaryDir fixture;
    QVERIFY(fixture.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, fixture.path());

    QStandardPaths::setTestModeEnabled(false);
    InstallTranslators(*qApp, QStringLiteral("ru"));
    QStandardPaths::setTestModeEnabled(true);
    const auto removeTranslators = qScopeGuard([] { InstallTranslators(*qApp, {}); });
    QVERIFY(BathymetryLabel() != QStringLiteral("Bathymetry"));

    const QDir outputDirectory(output);
    QVERIFY(output.isEmpty() || outputDirectory.exists());
    const auto capture = [&output, &outputDirectory](QWidget& widget, const char* fileName) {
        QCoreApplication::processEvents();
        return output.isEmpty() || widget.grab().save(outputDirectory.filePath(QString::fromLatin1(fileName)));
    };
    UiRetirementTestOwner retirement;
    auto project = QSharedPointer<Project>::create();
    const QString path = fixture.filePath(QStringLiteral("sample.par"));
    ParameterSet parameters;
    QVERIFY(parameters.saveToFile(path));
    project->setParFilePath(path);

    const QByteArray terrain = QByteArrayLiteral(
        "ncols 6\nnrows 4\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n"
        "400 300 200 100 0 -100\n"
        "300 150 0 -200 -500 -1300\n"
        "200 0 -100 -350 -700 -2200\n"
        "100 -80 -200 -450 -1500 -4000\n");
    QFile terrainFile(fixture.filePath(QStringLiteral("sample-terrain.asc")));
    QVERIFY(terrainFile.open(QIODevice::WriteOnly));
    QCOMPARE(terrainFile.write(terrain), qint64(terrain.size()));
    terrainFile.close();
    project->setBathymetryPath(terrainFile.fileName());
    QString terrainError;
    QVERIFY2(project->gridDataset()->loadASC(terrainFile.fileName(), &terrainError),
             qPrintable(terrainError));

    BuildingModel building;
    building.id = QStringLiteral("observation-building");
    building.name = QStringLiteral("Пункт наблюдения");
    building.horizontalCrs = QStringLiteral("local Cartesian metres");
    building.verticalDatum = QStringLiteral("local project datum");
    building.footprint = {{10, 20}, {20, 20}, {20, 30}, {10, 30}};
    ModelDraft draft = project->modelDraft();
    draft.buildings.append(building);
    QString draftError;
    QVERIFY2(project->setModelDraft(draft, &draftError), qPrintable(draftError));

    MainWindow window(project, {}, nullptr, retirement.coordinator());
    auto* tiles = window.findChild<TileProvider*>();
    QVERIFY(tiles);
    tiles->setDownloadsEnabled(false);
    tiles->setCacheDir(fixture.filePath(QStringLiteral("tiles")));
    window.resize(1400, 900);
    window.show();
    QCoreApplication::processEvents();
    QCOMPARE(window.devicePixelRatioF(), scale);
    auto* maps = window.findChild<QMdiArea*>();
    QVERIFY(maps);
    QCOMPARE(maps->subWindowList().size(), 1);
    QCOMPARE(maps->subWindowList().first()->windowTitle(), QStringLiteral("Карта 1"));
    auto* fit = window.findChild<QAction*>(QStringLiteral("mapFitAction"));
    QVERIFY(fit);
    fit->trigger();
    QVERIFY(capture(window, "main-window-ru.png"));

    auto* tree = window.findChild<ObjectTreeWidget*>();
    auto* editor = window.findChild<ParameterEditorWidget*>();
    auto* dock = window.findChild<QDockWidget*>(QStringLiteral("propertiesDock"));
    auto* stack = window.findChild<QStackedWidget*>(QStringLiteral("propertiesStack"));
    QVERIFY(tree);
    QVERIFY(editor);
    QVERIFY(dock);
    QVERIFY(stack);
    QCOMPARE(stack->currentWidget()->objectName(), QStringLiteral("propertiesEmpty"));
    QVERIFY(capture(*dock, "properties-empty-ru.png"));

    const auto activateCurrentItem = [tree] {
        auto* item = tree->currentItem();
        tree->setCurrentItem(nullptr);
        tree->setCurrentItem(item);
    };
    tree->selectLayer(QStringLiteral("bathymetry"));
    QCOMPARE(tree->currentLayerId(), QStringLiteral("bathymetry"));
    activateCurrentItem();
    QCOMPARE(stack->currentWidget()->objectName(), QStringLiteral("layerProperties"));
    auto* layerGrid = stack->currentWidget()->findChild<QTreeWidget*>(QStringLiteral("layerPropertyGrid"));
    QVERIFY(layerGrid);
    QVERIFY(layerGrid->isVisible());
    QVERIFY(capture(*dock, "layer-properties-ru.png"));
    CheckPropertyLabels(layerGrid, {QStringLiteral("Непрозрачность")});
    CheckLayerName(*layerGrid, QFileInfo(terrainFile.fileName()).fileName());
    QCOMPARE(tree->currentItem()->text(0), QFileInfo(terrainFile.fileName()).fileName());
    auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerListView"));
    QVERIFY(layers);
    QCOMPARE(layers->findItems(tree->currentItem()->text(0), Qt::MatchExactly).size(), 1);
    const auto* primaryTerrain = project->document().layer(QStringLiteral("bathymetry"));
    QVERIFY(primaryTerrain);
    const WorkspaceLayerData storedTerrain = *primaryTerrain;
    QCOMPARE(storedTerrain.name, QStringLiteral("Bathymetry"));
    WorkspaceLayerData customTerrain = storedTerrain;
    customTerrain.name = QStringLiteral("<Берег> Survey");
    QVERIFY(project->upsertLayer(customTerrain));
    tree->selectLayer(customTerrain.id);
    activateCurrentItem();
    QTRY_COMPARE(tree->currentItem()->text(0), customTerrain.name);
    QTRY_COMPARE(layers->findItems(customTerrain.name, Qt::MatchExactly).size(), 1);
    CheckLayerName(*layerGrid, customTerrain.name);
    QVERIFY(project->upsertLayer(storedTerrain));

    tree->selectLayer(QStringLiteral("parameters"));
    QCOMPARE(tree->currentLayerId(), QStringLiteral("parameters"));
    QCOMPARE(tree->currentItem()->text(0), QFileInfo(path).fileName());
    activateCurrentItem();
    QVERIFY(stack->currentWidget() == editor || stack->currentWidget()->isAncestorOf(editor));
    QVERIFY(editor->isVisible());
    QVERIFY(capture(*dock, "parameters-ru.png"));
    CheckHorizontalFit(stack->currentWidget());
    CheckPropertyLabels(editor->findChild<QTreeWidget*>(QStringLiteral("parameterPropertyGrid")));

    using ModelObject = ObjectTreeWidget::ModelObject;
    const struct {
        ModelObject object;
        const char* pageMarker;
        const char* fileName;
    } modelPages[] = {
        {ModelObject::DataSources, "dataSourceInspector", "properties-data-sources-ru.png"},
        {ModelObject::Domain, "domainBuilderWidget", "properties-domain-ru.png"},
        {ModelObject::Buildings, "buildingEditor", "properties-buildings-ru.png"},
        {ModelObject::Gauges, "gaugePointsTable", "properties-gauges-ru.png"},
        {ModelObject::Scenario, "scenarioEditor", "properties-scenario-ru.png"},
    };
    for (const auto& page : modelPages) {
        tree->selectModelObject(page.object);
        QCOMPARE(tree->currentModelObject(), page.object);
        activateCurrentItem();
        auto* current = stack->currentWidget();
        const QString marker = QString::fromLatin1(page.pageMarker);
        auto* content = current->objectName() == marker ? current : current->findChild<QWidget*>(marker);
        QVERIFY2(content && content->isVisible(), page.pageMarker);
        if (auto* inspector = qobject_cast<DataSourceInspector*>(content))
            QTRY_VERIFY(inspector->state() != DataSourceInspector::State::Loading);
        QVERIFY2(capture(*dock, page.fileName), page.fileName);
        if (page.object == ModelObject::DataSources) {
            CheckHorizontalFit(current);
            CheckPropertyLabels(current->findChild<QTreeWidget*>(QStringLiteral("dataSourceMetadata")), {
                QStringLiteral("Доступность файла"), QStringLiteral("Сторона квадратной ячейки (ед. источника)"),
                QStringLiteral("Границы покрытия"), QStringLiteral("Минимальная высота по данным [m]"),
                QStringLiteral("Максимальная высота по данным [m]")});
        } else if (page.object == ModelObject::Domain) {
            CheckHorizontalFit(current);
            auto* tabs = current->findChild<QTabWidget*>(QStringLiteral("domainBuilderTabs"));
            QVERIFY(tabs);
            auto* form = qobject_cast<QTreeWidget*>(tabs->currentWidget());
            CheckPropertyLabels(form, {QStringLiteral("Сторона квадратной ячейки [m]"),
                QStringLiteral("Горизонтальная система координат"), QStringLiteral("Коэффициент сгущения сетки"),
                QStringLiteral("Новая папка для результатов")});
            QVERIFY(form);
            form->scrollToBottom();
            QVERIFY(capture(*dock, "properties-domain-output-ru.png"));
            CheckCheckboxLabel(*form, "domainCropEnabled");
            tabs->setCurrentIndex(2);
            QVERIFY(capture(*dock, "properties-domain-runup-ru.png"));
            CheckPropertyLabels(qobject_cast<QTreeWidget*>(tabs->currentWidget()));
            CheckCheckboxLabel(*tabs->currentWidget(), "domainPatchEnabled");
        } else if (page.object == ModelObject::Buildings) {
            auto* buildings = qobject_cast<BuildingEditor*>(content);
            QVERIFY(buildings);
            QVERIFY(buildings->selectBuilding(building.id, &draftError));
            QVERIFY(capture(*dock, page.fileName));
            CheckHorizontalFit(current);
            CheckPropertyLabels(buildings->findChild<QTreeWidget*>(QStringLiteral("buildingPropertyGrid")),
                {QStringLiteral("Тип объекта")});
            CheckBuildingType(*buildings, *project);
            auto* tabs = buildings->findChild<QTabWidget*>(QStringLiteral("buildingEditorTabs"));
            QVERIFY(tabs);
            tabs->setCurrentIndex(1);
            auto* kind = buildings->findChild<QComboBox*>(QStringLiteral("rfProfile_object_kind"));
            QVERIFY(kind);
            QCOMPARE(kind->currentText(), QStringLiteral("Обычное береговое здание"));
            QCOMPARE(kind->itemText(kind->findData(QStringLiteral("bridge"))), QStringLiteral("Мост"));
            QCOMPARE(kind->itemText(kind->findData(QStringLiteral("hydraulic_structure"))), QStringLiteral("Гидротехническое сооружение"));
            QCOMPARE(kind->itemText(kind->findData(QStringLiteral("special_structure"))), QStringLiteral("Специальное сооружение"));
            QCOMPARE(kind->itemText(kind->findData(QStringLiteral("evacuation_structure"))), QStringLiteral("Эвакуационное сооружение"));
            QVERIFY(capture(*dock, "properties-buildings-design-basis-ru.png"));
            CheckHorizontalFit(current);
            CheckPropertyLabels(buildings->findChild<QTreeWidget*>(QStringLiteral("rfDesignBasisPropertyGrid")));
            QStyleOptionComboBox option;
            option.initFrom(kind);
            option.currentText = kind->currentText();
            const auto textRect = kind->style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, kind);
            QVERIFY2(kind->fontMetrics().horizontalAdvance(kind->currentText()) <= textRect.width(),
                qPrintable(QStringLiteral("%1: %2 px available").arg(kind->currentText()).arg(textRect.width())));
            if (!output.isEmpty()) {
                kind->showPopup();
                QVERIFY(capture(*kind->view()->window(), "rf-object-kind-choices-ru.png"));
                kind->hidePopup();
            }
        }
    }

    if (output.isEmpty()) return;

    const struct {
        const char* title;
        const char* fileName;
    } menus[] = {
        {"&Window", "menu-window-ru.png"},
        {"&View", "menu-view-ru.png"},
        {"&File", "menu-file-ru.png"},
    };
    for (const auto& entry : menus) {
        QMenu* menu = nullptr;
        const QString title = QCoreApplication::translate("MainWindow", entry.title);
        for (auto* action : window.menuBar()->actions()) {
            if (action->text() == title) {
                menu = action->menu();
                break;
            }
        }
        QVERIFY2(menu, entry.title);
        const QRect actionRect = window.menuBar()->actionGeometry(menu->menuAction());
        menu->popup(window.menuBar()->mapToGlobal(actionRect.bottomLeft()));
        QVERIFY2(capture(*menu, entry.fileName), entry.fileName);
        menu->hide();
    }

    ColorSchemeEditContext context;
    context.propertyName = BathymetryLabel();
    context.unit = QStringLiteral("m");
    context.dataLow = -4000.0;
    context.dataHigh = 300.0;
    context.paletteReference = QStringLiteral("ocean");
    ColorSchemeDialog palette(std::move(context), &window);
    palette.show();
    QVERIFY(capture(palette, "palette-ru.png"));

    auto* paletteTabs = palette.findChild<QTabWidget*>(QStringLiteral("colorSchemeTabs"));
    QVERIFY(paletteTabs);
    paletteTabs->setCurrentIndex(1);
    QVERIFY(capture(palette, "palette-table-ru.png"));

    ProjectStorageDialog storage(ProjectStorageMode::Hdf5EmbeddedAll, &window);
    storage.show();
    QVERIFY(capture(storage, "storage-dialog-ru.png"));
#endif
}

QTEST_MAIN(LocalizationTests)
#include "LocalizationTests.moc"
