#include "ui/DataSourceInspector.h"
#include "UiRetirementTestOwner.h"
#include "ui/DomainBuilderWidget.h"
#include "model/GridDataset.h"
#include "model/LocalDomainPreparation.h"
#include "model/PreparedDomain.h"
#include "model/Project.h"
#include "io/Hdf5Raster.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHeaderView>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStyle>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <memory>

namespace {
const QByteArray Asc("ncols 2\nnrows 2\nxllcorner 10\nyllcorner 20\ncellsize 2\nNODATA_value -9999\n-1 -2\n3 -9999\n");
const QByteArray CompleteAsc("ncols 2\nnrows 2\nxllcorner 10\nyllcorner 20\ncellsize 2\nNODATA_value -9999\n-1 -2\n3 4\n");
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QString Hash(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
bool Bind(Project& project, const QString& path, QString* error, const RasterImportOptions& options = {},
          const QString& crs = QStringLiteral("LOCAL_METRES"), const QString& datum = QStringLiteral("MSL"), bool load = true)
{
    DomainBuilderWidget defaults;
    auto draft = project.modelDraft(); draft.domainPreparation = defaults.draftState();
    draft.domainPreparation.insert("source_path", path);
    draft.domainPreparation.insert("horizontal_crs", crs); draft.domainPreparation.insert("vertical_datum", datum);
    draft.domainPreparation.insert("raster_import", options.toJson());
    project.setBathymetryPath(path);
    if (!project.setModelDraft(draft, error)) return false;
    return !load || project.gridDataset()->loadFile(path, error, {}, options);
}
bool Hdf(const QString& path, bool elevation)
{
    Hdf5RasterMetadata metadata;
    metadata.rows = 2; metadata.columns = 2; metadata.georeferenced = true;
    metadata.xllCorner = 10; metadata.yllCorner = 20; metadata.cellSize = 2;
    metadata.quantity = elevation ? "terrain_elevation" : "bathymetry_depth";
    metadata.nodataValue = elevation ? -9999 : 9999;
    const std::vector<double> values = elevation ? std::vector<double>{-1, -2, 3, -9999} : std::vector<double>{1, 2, -3, 9999};
    return Hdf5Raster::write(path, metadata, [&values](int row, int column, int count, double* output) {
        std::copy_n(values.data() + static_cast<std::size_t>(row * 2 + column), count, output); return true;
    });
}
}

class DataSourceInspectorTests final : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void ascMetadataAndMaskInspectWithoutMutation();
    void sourceFormatAndSign_data();
    void sourceFormatAndSign();
    void unknownDeclarationsAndChangedImportRequirePreview();
    void changedSourceCannotMatchRetainedLoadedRows();
    void missingLinkRepairAndProjectReload();
    void preparedRootBindingIsVerifiedAndNeverSourceAuthoringContext();
    void embeddedProjectReloadRetainsOwnedSources();
    void canceledAndObsoleteInspectionCannotPublish();
    void inspectionBudgetAndEmptyMaskAreExplicitProblems();
    void geographicAndUnknownCrsNeverClaimMetresOrPhysicalArea_data();
    void geographicAndUnknownCrsNeverClaimMetresOrPhysicalArea();
    void narrowPanelKeepsPropertyAndValueVisibleWithFullTooltips();
};

void DataSourceInspectorTests::ascMetadataAndMaskInspectWithoutMutation()
{
    QTemporaryDir root;
    const auto path = root.filePath(QString::fromUtf8("Рельеф.asc"));
    QVERIFY(Write(path, Asc));
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString error;
    QVERIFY2(Bind(project, path, &error), qPrintable(error));
    const auto before = project.document().encode();
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(projectOwner, &retirementError), qPrintable(retirementError));
    DataSourceInspector panel;
    QSignalSpy complete(&panel, &DataSourceInspector::inspectionFinished);
    panel.setProject(&project);
    QCOMPARE(panel.state(), DataSourceInspector::State::Loading);
    QTRY_COMPARE_WITH_TIMEOUT(complete.count(), 1, 15000);
    QVERIFY(complete.first().first().toBool());
    QCOMPARE(panel.state(), DataSourceInspector::State::Problems); // One missing cell is visible.
    QCOMPARE(panel.metadataValue("format"), QStringLiteral("asc"));
    QCOMPARE(panel.metadataValue("path"), path);
    QCOMPARE(panel.report().value("rows").toInt(), 2); QCOMPARE(panel.report().value("columns").toInt(), 2);
    QCOMPARE(panel.report().value("valid_cells").toInt(), 3); QCOMPARE(panel.report().value("nodata_cells").toInt(), 1);
    QCOMPARE(panel.report().value("valid_percent").toDouble(), 75.0);
    QCOMPARE(panel.report().value("valid_area_m2").toDouble(), 12.0);
    QCOMPARE(panel.report().value("elevation_min").toDouble(), -2.0); QCOMPARE(panel.report().value("elevation_max").toDouble(), 3.0);
    QCOMPARE(panel.metadataValue("source_sha256"), Hash(Asc));
    QCOMPARE(panel.metadataValue("horizontal_crs"), QStringLiteral("LOCAL_METRES"));
    QCOMPARE(panel.metadataValue("vertical_datum"), QStringLiteral("MSL"));
    QCOMPARE(panel.metadataValue("loaded_matches_source"), QStringLiteral("yes"));
    QVERIFY(panel.verifiedDisplayedSource()); QCOMPARE(panel.contextKey().size(), 64);
    QVERIFY(panel.findChild<QTreeWidget*>("dataSourceMetadata")->topLevelItemCount() > 20);
    QVERIFY(panel.problems().join(' ').contains("NODATA"));
    int repairs = 0, previews = 0;
    connect(&panel, &DataSourceInspector::repairRequested, &panel, [&](const QString& selected) { if (selected == path) ++repairs; });
    connect(&panel, &DataSourceInspector::previewRequested, &panel, [&](const QString& selected, const RasterImportOptions& options) {
        if (selected == path && options == RasterImportOptions{}) ++previews;
    });
    panel.findChild<QPushButton*>("dataSourceRepair")->click();
    panel.findChild<QPushButton*>("dataSourcePreview")->click();
    QCOMPARE(repairs, 1); QCOMPARE(previews, 1); QCOMPARE(project.document().encode(), before);
}

void DataSourceInspectorTests::sourceFormatAndSign_data()
{
    QTest::addColumn<QString>("kind");
    QTest::newRow("index-z") << QStringLiteral("z");
    QTest::newRow("registered-z") << QStringLiteral("registered-z");
    QTest::newRow("hdf5-depth") << QStringLiteral("hdf5-depth");
    QTest::newRow("hdf5-elevation") << QStringLiteral("hdf5-elevation");
}
void DataSourceInspectorTests::sourceFormatAndSign()
{
    QFETCH(QString, kind);
    QTemporaryDir root;
    const bool hdf = kind.startsWith("hdf5");
    const auto path = root.filePath(hdf ? "source.h5" : "source.z");
    if (hdf) QVERIFY(Hdf(path, kind.endsWith("elevation")));
    else QVERIFY(Write(path, "1 2\n-3 9999\n"));
    RasterImportOptions options;
    if (kind == "registered-z") {
        options.registrationEnabled = true; options.xllCorner = 10; options.yllCorner = 20; options.cellSize = 2;
        options.noDataEnabled = true; options.noDataValue = 9999;
    }
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString error;
    QVERIFY2(Bind(project, path, &error, options), qPrintable(error));
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(projectOwner, &retirementError), qPrintable(retirementError));
    DataSourceInspector panel; panel.setProject(&project);
    QTRY_VERIFY_WITH_TIMEOUT(!panel.isBusy(), 15000);
    QCOMPARE(panel.metadataValue("format"), hdf ? QStringLiteral("hdf5") : QStringLiteral("z"));
    QCOMPARE(panel.metadataValue("source_convention"), kind.endsWith("elevation") ? QStringLiteral("positive_up") : QStringLiteral("positive_down"));
    QCOMPARE(panel.metadataValue("normalized_convention"), QStringLiteral("positive_up"));
    QCOMPARE(panel.metadataValue("units"), QStringLiteral("m"));
    QCOMPARE(panel.metadataValue("orientation"), QStringLiteral("north_first"));
    QCOMPARE(panel.metadataValue("loaded_matches_source"), QStringLiteral("yes"));
    QVERIFY(panel.verifiedDisplayedSource()); // Exact index-only Z identity is useful before registration.
    QCOMPARE(panel.report().value("nodata_cells").toInt(), kind == "z" ? 0 : 1);
    if (kind == "z") {
        QVERIFY(panel.metadataValue("registration").contains("unregistered"));
        QVERIFY(panel.problems().join(' ').contains("unregistered"));
        QVERIFY(!panel.report().contains("valid_area_m2"));
    } else QCOMPARE(panel.report().value("valid_area_m2").toDouble(), 12.0);
    if (kind == "hdf5-depth") {
        const auto loaded = project.gridDataset()->sharedData();
        auto conflict = options; conflict.verticalConvention = "positive_up";
        auto draft = project.modelDraft(); draft.domainPreparation.insert("raster_import", conflict.toJson());
        QVERIFY(project.setModelDraft(draft, &error));
        QVERIFY(!panel.verifiedDisplayedSource());
        QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Error, 15000);
        QVERIFY(panel.problems().join(' ').contains("conflicts"));
        QVERIFY(project.gridDataset()->sharedData() == loaded);
        QCOMPARE(project.gridDataset()->value(0, 0), 1.0);
    }
}

void DataSourceInspectorTests::unknownDeclarationsAndChangedImportRequirePreview()
{
    QTemporaryDir root;
    const auto path = root.filePath("source.z");
    QVERIFY(Write(path, "1 2\n3 4\n"));
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString error;
    QVERIFY(Bind(project, path, &error, {}, {}, {}));
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(projectOwner, &retirementError), qPrintable(retirementError));
    DataSourceInspector panel; panel.setProject(&project);
    QTRY_VERIFY_WITH_TIMEOUT(!panel.isBusy(), 15000);
    QVERIFY(panel.metadataValue("horizontal_crs").contains("Unknown"));
    QVERIFY(panel.metadataValue("vertical_datum").contains("Unknown"));
    QVERIFY(panel.verifiedDisplayedSource());
    const auto oldKey = panel.contextKey();
    RasterImportOptions changed;
    changed.registrationEnabled = true; changed.xllCorner = 10; changed.yllCorner = 20; changed.cellSize = 2;
    changed.verticalConvention = "positive_up";
    auto draft = project.modelDraft(); draft.domainPreparation.insert("raster_import", changed.toJson());
    draft.domainPreparation.insert("horizontal_crs", "LOCAL_METRES"); draft.domainPreparation.insert("vertical_datum", "MSL");
    QVERIFY(project.setModelDraft(draft, &error));
    QVERIFY(!panel.verifiedDisplayedSource()); QVERIFY(panel.contextKey().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!panel.isBusy(), 15000);
    QCOMPARE(panel.metadataValue("import_matches_preview"), QStringLiteral("no"));
    QCOMPARE(panel.metadataValue("loaded_matches_source"), QStringLiteral("no"));
    QVERIFY(panel.problems().join(' ').contains("Import settings changed"));
    project.beginSharedDataChange();
    QCOMPARE(panel.state(), DataSourceInspector::State::Loading);
    QVERIFY(project.gridDataset()->loadFile(path, &error, {}, changed));
    project.finishSharedDataChange();
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Ready, 15000);
    QVERIFY(panel.verifiedDisplayedSource()); QVERIFY(panel.contextKey() != oldKey);
    QCOMPARE(panel.report().value("elevation_min").toDouble(), 1.0);
}

void DataSourceInspectorTests::changedSourceCannotMatchRetainedLoadedRows()
{
    QTemporaryDir root;
    const auto path = root.filePath("source.asc");
    QVERIFY(Write(path, CompleteAsc));
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString error;
    QVERIFY(Bind(project, path, &error));
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(projectOwner, &retirementError), qPrintable(retirementError));
    DataSourceInspector panel; panel.setProject(&project);
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Ready, 15000);
    const auto rows = project.gridDataset()->sharedData();
    QByteArray replacement = CompleteAsc; replacement.replace("-1 -2", "-7 -8");
    QVERIFY(Write(path, replacement));
    // The file watch invalidates numeric authoring identity and rechecks even
    // when no Project signal is emitted by an external source replacement.
    QTRY_COMPARE_WITH_TIMEOUT(panel.metadataValue("source_sha256"), Hash(replacement), 15000);
    QVERIFY(!panel.verifiedDisplayedSource());
    panel.findChild<QPushButton*>("dataSourceRefresh")->click();
    QVERIFY(!panel.verifiedDisplayedSource());
    QTRY_VERIFY_WITH_TIMEOUT(!panel.isBusy(), 15000);
    QCOMPARE(panel.state(), DataSourceInspector::State::Problems);
    QCOMPARE(panel.metadataValue("source_sha256"), Hash(replacement));
    QCOMPARE(panel.metadataValue("loaded_matches_source"), QStringLiteral("no"));
    QVERIFY(panel.problems().join(' ').contains("differ from the current source"));
    QVERIFY(project.gridDataset()->sharedData() == rows); QCOMPARE(project.gridDataset()->value(0, 0), 1.0);
}

void DataSourceInspectorTests::missingLinkRepairAndProjectReload()
{
    QTemporaryDir root;
    const auto oldPath = root.filePath("missing.asc"), repaired = root.filePath("repaired.asc");
    QVERIFY(Write(oldPath, CompleteAsc)); QVERIFY(Write(repaired, CompleteAsc));
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString error;
    QVERIFY(Bind(project, oldPath, &error));
    QVERIFY(QFile::remove(oldPath));
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(projectOwner, &retirementError), qPrintable(retirementError));
    DataSourceInspector panel; panel.setProject(&project);
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Error, 15000);
    QVERIFY(!panel.verifiedDisplayedSource());
    QCOMPARE(panel.report().value("loaded_rows").toInt(), 2);
    QString requested;
    connect(&panel, &DataSourceInspector::repairRequested, &panel, [&](const QString& path) { requested = path; });
    panel.findChild<QPushButton*>("dataSourceRepair")->click(); QCOMPARE(requested, oldPath);
    QCOMPARE(project.bathymetryPath(), oldPath);
    project.beginSharedDataChange();
    QVERIFY(Bind(project, repaired, &error));
    project.finishSharedDataChange();
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Ready, 15000);
    const auto saved = root.filePath("project.tsunamiproj");
    QVERIFY2(project.saveProject(saved, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    QVERIFY2(project.loadProject(saved, &error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Ready, 15000);
    QCOMPARE(panel.metadataValue("path"), repaired); QVERIFY(panel.verifiedDisplayedSource());
}

void DataSourceInspectorTests::preparedRootBindingIsVerifiedAndNeverSourceAuthoringContext()
{
    QTemporaryDir root;
    const auto source = root.filePath("source.asc");
    const QByteArray terrain("ncols 3\nnrows 3\nxllcorner 10\nyllcorner 20\ncellsize 2\nNODATA_value -9999\n-1 -2 -3\n-1 -2 -3\n-1 -2 -3\n");
    QVERIFY(Write(source, terrain));
    LocalDomainPreparationOptions options;
    options.inputPath = source; options.outputDirectory = root.filePath("prepared");
    options.horizontalCrs = "LOCAL_METRES"; options.verticalDatum = "MSL";
    QString error, manifest;
    QVERIFY2(LocalDomainPreparation::prepare(options, &manifest, &error), qPrintable(error));
    const auto prepared = PreparedDomain::load(manifest, &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QVERIFY(Bind(project, source, &error));
    auto draft = project.modelDraft(); draft.domainPreparation.insert("prepared_manifest_path", manifest);
    QVERIFY(project.setModelDraft(draft, &error));
    project.setBathymetryPath(prepared->gridPath); QVERIFY(project.gridDataset()->loadFile(prepared->gridPath, &error));
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(projectOwner, &retirementError), qPrintable(retirementError));
    DataSourceInspector panel; panel.setProject(&project);
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Ready, 15000);
    QCOMPARE(panel.metadataValue("binding"), QStringLiteral("prepared_root"));
    QCOMPARE(panel.metadataValue("horizontal_crs"), QStringLiteral("LOCAL_METRES"));
    QVERIFY(!panel.verifiedDisplayedSource()); QVERIFY(panel.contextKey().isEmpty());
    const auto unrelated = root.filePath("same-numbers-different-root.asc");
    QVERIFY(Write(unrelated, terrain));
    project.beginSharedDataChange(); project.setBathymetryPath(unrelated);
    QVERIFY(project.gridDataset()->loadFile(unrelated, &error)); project.finishSharedDataChange();
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Error, 15000);
    QVERIFY(panel.problems().join(' ').contains("not the verified prepared root"));
}

void DataSourceInspectorTests::embeddedProjectReloadRetainsOwnedSources()
{
    QTemporaryDir root;
    const auto source = root.filePath("source.asc"), saved = root.filePath("embedded.tsunamiproj");
    QVERIFY(Write(source, CompleteAsc));
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString error;
    QVERIFY(Bind(project, source, &error));
    QVERIFY2(project.saveProject(saved, ProjectStorageMode::Hdf5EmbeddedInputs, &error), qPrintable(error));
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(projectOwner, &retirementError), qPrintable(retirementError));
    DataSourceInspector panel; panel.setProject(&project);
    QVERIFY(QFile::remove(source));
    QVERIFY2(project.loadProject(saved, &error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Ready, 15000);
    QVERIFY(panel.metadataValue("path").startsWith(project.embeddedAssetDirectory() + '/'));
    QCOMPARE(panel.metadataValue("source_sha256"), Hash(CompleteAsc));
    QVERIFY(panel.verifiedDisplayedSource());
    const auto retained = panel.contextKey();
    project.setName("Unrelated project title");
    QCOMPARE(panel.contextKey(), retained);
}

void DataSourceInspectorTests::canceledAndObsoleteInspectionCannotPublish()
{
    QTemporaryDir root;
    const auto bigPath = root.filePath("large.asc"), smallPath = root.filePath("small.asc");
    QByteArray large("ncols 1000\nnrows 1000\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n");
    const QByteArray line = QByteArray("-10 ").repeated(999) + "-10\n";
    for (int row = 0; row < 1000; ++row) large += line;
    QVERIFY(Write(bigPath, large)); QVERIFY(Write(smallPath, CompleteAsc));
    auto big = QSharedPointer<Project>::create();
    auto smallOwner = QSharedPointer<Project>::create();
    Project& small = *smallOwner;
    QString error;
    QVERIFY(Bind(*big, bigPath, &error)); QVERIFY(Bind(small, smallPath, &error));
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(big, &retirementError), qPrintable(retirementError));
    QVERIFY2(retirement_.installInspectorProject(smallOwner, &retirementError), qPrintable(retirementError));
    DataSourceInspector panel;
    QSignalSpy complete(&panel, &DataSourceInspector::inspectionFinished);
    panel.setProject(big.data()); QVERIFY(panel.isBusy());
    panel.findChild<QPushButton*>("dataSourceCancel")->click();
    QCOMPARE(panel.state(), DataSourceInspector::State::Cancelled);
    QTRY_VERIFY_WITH_TIMEOUT(!panel.isBusy(), 15000);
    QCOMPARE(complete.count(), 0); QVERIFY(panel.contextKey().isEmpty());
    panel.refresh(); QVERIFY(panel.isBusy());
    big->gridDataset()->clear(); // The job retains its immutable rows.
    panel.setProject(&small);
    const QPointer<Project> retainedBig(big.data());
    QVERIFY(retirement_.releaseInspectorProject(big.data()));
    big.clear();
    QVERIFY(retainedBig); // Registered owners survive dropping the caller reference.
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Ready, 15000);
    QCOMPARE(panel.metadataValue("path"), smallPath); QCOMPARE(panel.report().value("rows").toInt(), 2);
    QCOMPARE(panel.metadataValue("source_sha256"), Hash(CompleteAsc));
    QCOMPARE(complete.count(), 1); QVERIFY(panel.verifiedDisplayedSource());
    QTRY_VERIFY_WITH_TIMEOUT(retainedBig.isNull(), 15000);
    panel.setProject(nullptr);
    QCOMPARE(panel.state(), DataSourceInspector::State::Unresolved); QVERIFY(panel.report().isEmpty());
    QVERIFY(!panel.verifiedDisplayedSource()); QVERIFY(panel.contextKey().isEmpty());
}

void DataSourceInspectorTests::inspectionBudgetAndEmptyMaskAreExplicitProblems()
{
    QTemporaryDir root;
    const auto large = root.filePath("too-large.asc");
    QFile file(large); QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.resize(static_cast<qint64>(DataSourceInspector::MaximumFileBytes + 1))); file.close();
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString error;
    QVERIFY(Bind(project, large, &error, {}, "LOCAL_METRES", "MSL", false));
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(projectOwner, &retirementError), qPrintable(retirementError));
    DataSourceInspector panel; panel.setProject(&project);
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Error, 15000);
    QVERIFY(!panel.problems().isEmpty()); QVERIFY(!panel.verifiedDisplayedSource());
    const auto missing = root.filePath("all-nodata.asc");
    QByteArray all = Asc; all.replace("-1 -2\n3 -9999", "-9999 -9999\n-9999 -9999");
    project.beginSharedDataChange(); QVERIFY(Write(missing, all)); QVERIFY(Bind(project, missing, &error)); project.finishSharedDataChange();
    QTRY_COMPARE_WITH_TIMEOUT(panel.state(), DataSourceInspector::State::Problems, 15000);
    QCOMPARE(panel.report().value("valid_cells").toInt(), 0); QCOMPARE(panel.report().value("nodata_cells").toInt(), 4);
    QVERIFY(!panel.report().contains("elevation_min"));
    QVERIFY(panel.problems().join(' ').contains("no valid terrain cells"));
}

void DataSourceInspectorTests::geographicAndUnknownCrsNeverClaimMetresOrPhysicalArea_data()
{
    QTest::addColumn<QString>("crs");
    QTest::newRow("geographic-EPSG-4326") << QStringLiteral("EPSG:4326");
    QTest::newRow("undeclared") << QString{};
}
void DataSourceInspectorTests::geographicAndUnknownCrsNeverClaimMetresOrPhysicalArea()
{
    QFETCH(QString, crs);
    QTemporaryDir root;
    const auto path = root.filePath("source.asc");
    QVERIFY(Write(path, Asc));
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner; QString error;
    QVERIFY2(Bind(project, path, &error, {}, crs, "MSL"), qPrintable(error));
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(projectOwner, &retirementError), qPrintable(retirementError));
    DataSourceInspector panel; panel.setProject(&project);
    QTRY_VERIFY_WITH_TIMEOUT(!panel.isBusy(), 15000);
    QCOMPARE(panel.state(), DataSourceInspector::State::Problems);
    QVERIFY(panel.verifiedDisplayedSource()); // Exact source identity does not establish physical XY units.
    QVERIFY(!panel.report().contains("valid_area_m2"));
    QVERIFY(panel.metadataValue("horizontal_units").contains("metres not verified"));
    QVERIFY(panel.metadataValue("extent").contains("source units"));
    QCOMPARE(panel.report().value("xll_corner").toDouble(), 10.0);
    QCOMPARE(panel.report().value("yll_corner").toDouble(), 20.0);
    QCOMPARE(panel.report().value("cell_size").toDouble(), 2.0);
    QCOMPARE(panel.report().value("valid_percent").toDouble(), 75.0);
    QCOMPARE(panel.metadataValue("units"), QStringLiteral("m")); // Only the vertical raster quantity is in metres.
    QVERIFY(panel.findChild<QTreeWidget*>("dataSourceMetadata")->findItems("Lower-left X [m]", Qt::MatchExactly, 0).isEmpty());
    QVERIFY(panel.problems().join(' ').contains("no physical area is calculated"));
}

void DataSourceInspectorTests::narrowPanelKeepsPropertyAndValueVisibleWithFullTooltips()
{
    QTemporaryDir root;
    const auto path = root.filePath("source-with-a-long-name-that-must-remain-readable-in-its-tooltip.asc");
    QVERIFY(Write(path, CompleteAsc));
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner; QString error;
    QVERIFY2(Bind(project, path, &error), qPrintable(error));
    const auto before = project.document().encode();
    // Match the narrow resizable dock viewport, including clipping if other
    // inspector controls need horizontal scrolling. Test the visible table.
    QScrollArea dock;
    dock.setFrameShape(QFrame::NoFrame); dock.setWidgetResizable(true); dock.resize(240, 600);
    QString retirementError;
    QVERIFY2(retirement_.installInspectorProject(projectOwner, &retirementError), qPrintable(retirementError));
    auto* panel = new DataSourceInspector;
    dock.setWidget(panel); panel->setProject(&project); dock.show();
    QTRY_COMPARE_WITH_TIMEOUT(panel->state(), DataSourceInspector::State::Ready, 15000);
    QCOMPARE(dock.width(), 240);
    auto* table = panel->findChild<QTreeWidget*>("dataSourceMetadata");
    QVERIFY(table);
    QCOMPARE(table->header()->sectionResizeMode(0), QHeaderView::Interactive);
    QVERIFY(table->header()->stretchLastSection());
    const auto automaticNameWidth = [table] {
        const int margin = table->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, table) + 1;
        int width = table->header()->sectionSizeHint(0);
        for (int row = 0; row < table->topLevelItemCount(); ++row)
            width = qMax(width, table->fontMetrics().horizontalAdvance(table->topLevelItem(row)->text(0)) + 2 * margin + 1);
        return qMin(width, table->viewport()->visibleRegion().boundingRect().width() * 3 / 5);
    };
    QTRY_COMPARE(table->columnWidth(0), automaticNameWidth());
    QCOMPARE(table->horizontalScrollBar()->maximum(), 0);
    QTreeWidgetItem* sourceRow = nullptr;
    for (int row = 0; row < table->topLevelItemCount(); ++row)
        if (table->topLevelItem(row)->data(0, Qt::UserRole).toString() == "path") sourceRow = table->topLevelItem(row);
    QVERIFY(sourceRow);
    table->scrollToItem(sourceRow); QCoreApplication::processEvents();
    const auto visible = table->viewport()->visibleRegion().boundingRect();
    QVERIFY(!visible.isEmpty());
    const auto columnVisibleWidth = [table, visible](int column) {
        const QRect section(table->header()->sectionViewportPosition(column), 0, table->columnWidth(column), table->viewport()->height());
        return section.intersected(visible).width();
    };
    QVERIFY(columnVisibleWidth(0) >= 70);
    QVERIFY2(columnVisibleWidth(1) >= 70, qPrintable(QStringLiteral("Value column has only %1 visible pixels in a 240px dock.").arg(columnVisibleWidth(1))));
    QCOMPARE(sourceRow->toolTip(0), sourceRow->text(0));
    QCOMPARE(sourceRow->toolTip(1), path);
    QVERIFY(QFontMetrics(table->font()).horizontalAdvance(path) > columnVisibleWidth(1));
    table->header()->resizeSection(0, 110);
    panel->refresh(); QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 15000);
    QCOMPARE(table->columnWidth(0), 110);
    QCOMPARE(project.document().encode(), before);
}

int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("DataSourceInspector-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    DataSourceInspectorTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "DataSourceInspectorTests.moc"
