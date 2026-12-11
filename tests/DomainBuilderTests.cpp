#include "ui/DomainBuilderWidget.h"
#include "ui/DomainHierarchyEditor.h"
#include "ui/PropertyGrid.h"
#include "model/ScenarioDocument.h"
#include "model/Project.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDoubleSpinBox>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPointF>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readBytes(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QString sha256(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

struct Fixture
{
    static constexpr int MeshColumns = 32;
    static constexpr int MeshRows = 24;
    static constexpr int MeshTriangles = 4 * MeshColumns * MeshRows;
    QTemporaryDir directory;
    QString manifestPath() const { return directory.filePath(QStringLiteral("prepared-domain.json")); }
    QString gridPath() const { return directory.filePath(QStringLiteral("grid.asc")); }
    bool create(bool hierarchy = false)
    {
        if (!directory.isValid()) return false;
        QByteArray grid = "ncols 8\nnrows 6\nxllcorner 100\nyllcorner 200\ncellsize 10\nNODATA_value -9999\n";
        for (int row = 0; row < 6; ++row) grid += hierarchy ? "-10 -10 -10 -10 -10 -10 -10 -10\n" : "-10 -10 -10 -10 -10 1 1 1\n";
        if (!writeBytes(gridPath(), grid)) return false;
        QJsonObject manifest{{"schema_version", 1}, {"kind", "nsktsh-prepared-domain"},
            {"solver_binding", "asset_only"},
            {"source", QJsonObject{{"path", directory.filePath("original.asc")}, {"sha256", sha256(grid)},
                {"rows", 6}, {"columns", 8}}},
            {"grid", QJsonObject{{"path", "grid.asc"}, {"sha256", sha256(grid)}, {"rows", 6}, {"columns", 8},
                {"xllcorner", 100.0}, {"yllcorner", 200.0}, {"cell_size", 10.0},
                {"first_center_x", 105.0}, {"first_center_y", 205.0}, {"orientation", "north_to_south"}}},
            {"provenance", QJsonObject{{"horizontal_crs", "EPSG:32654"}, {"vertical_datum", "MSL"},
                {"horizontal_units", "m"}, {"coordinate_system", "cartesian"},
                {"vertical_units", "m"}, {"vertical_value_convention", "positive_up"},
                {"sampling", "nearest_cell_replication"}, {"refinement_ratio", 1},
                {"crop_row", 0}, {"crop_column", 0}, {"crop_rows", 6}, {"crop_columns", 8}}},
            {"mesh", QJsonValue::Null}};
        if (hierarchy) {
            manifest.insert("schema_version", 2);
            manifest.insert("solver_binding", "prepared_domain_v2");
            const QJsonObject adaptation{{"enabled", true}, {"max_passes", 12}, {"max_triangles", 200000},
                {"coast_band_m", 0.0}, {"slope_threshold", 0.0}, {"target_size", 1.0}};
            manifest.insert("adaptation", QJsonObject{{"options", adaptation},
                {"stats", QJsonObject{{"passes", 5}, {"marked_elements", 2976}, {"split_edges", 1530},
                    {"target_satisfied", true}}}});
            QJsonArray levels;
            const auto addLevel = [&](const QString& id, const QString& parent, int column, double x, double y, double cell) {
                const QByteArray bytes = QStringLiteral("ncols 4\nnrows 4\nxllcorner %1\nyllcorner %2\ncellsize %3\nNODATA_value -9999\n")
                    .arg(x).arg(y).arg(cell).toUtf8() + QByteArrayLiteral("-10 -10 -10 -10\n-10 -10 -10 -10\n-10 -10 -10 -10\n-10 -10 -10 -10\n");
                const QString fileName = QStringLiteral("grid_%1.asc").arg(id);
                if (!writeBytes(directory.filePath(fileName), bytes)) return false;
                levels.append(QJsonObject{{"id", id}, {"parent", parent}, {"row", 1}, {"column", column},
                    {"rows", 2}, {"columns", 2}, {"ratio", 2}, {"grid", QJsonObject{
                        {"path", fileName}, {"sha256", sha256(bytes)}, {"rows", 4}, {"columns", 4},
                        {"xllcorner", x}, {"yllcorner", y}, {"cell_size", cell}, {"first_center_x", x + cell * 0.5},
                        {"first_center_y", y + cell * 0.5}, {"orientation", "north_to_south"}}}});
                return true;
            };
            if (!addLevel("west", "root", 1, 110, 230, 5) ||
                !addLevel("east", "root", 4, 140, 230, 5) ||
                !addLevel("harbour", "west", 1, 115, 235, 2.5)) return false;
            manifest.insert("hierarchy", QJsonObject{{"model", "aligned_integer_tree_v1"}, {"levels", levels}});
            // Every edge is at most 2.5 m, satisfying the finest child ROI.
            // The offset interior vertex proves the preview uses admitted
            // coordinates instead of reconstructing a regular root lattice.
            constexpr double spacing = 2.5;
            const auto corner = [](int row, int column) { return row * (MeshColumns + 1) + column + 1; };
            QVector<QPointF> nodes;
            for (int row = 0; row <= MeshRows; ++row)
                for (int column = 0; column <= MeshColumns; ++column)
                    nodes.push_back({100.0 + column * spacing, 200.0 + row * spacing});
            const int cornerNodes = static_cast<int>(nodes.size());
            for (int row = 0; row < MeshRows; ++row)
                for (int column = 0; column < MeshColumns; ++column)
                    nodes.push_back({100.0 + (column + (row == 0 && column == 0 ? 0.25 : 0.5)) * spacing,
                        200.0 + (row + 0.5) * spacing});
            QByteArray mesh = "$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$PhysicalNames\n5\n"
                "1 1 \"bottom\"\n1 2 \"right\"\n1 3 \"top\"\n1 4 \"left\"\n2 5 \"domain\"\n$EndPhysicalNames\n$Nodes\n";
            mesh += QByteArray::number(nodes.size()) + '\n';
            for (qsizetype index = 0; index < nodes.size(); ++index)
                mesh += QByteArray::number(index + 1) + ' ' + QByteArray::number(nodes.at(index).x(), 'g', 17) + ' ' +
                    QByteArray::number(nodes.at(index).y(), 'g', 17) + " 0\n";
            constexpr int boundaries = 2 * (MeshColumns + MeshRows);
            mesh += "$EndNodes\n$Elements\n" + QByteArray::number(boundaries + MeshTriangles) + '\n';
            int element = 0;
            const auto boundary = [&](int tag, int a, int b) {
                mesh += QByteArray::number(++element) + " 1 2 " + QByteArray::number(tag) + ' ' +
                    QByteArray::number(tag) + ' ' + QByteArray::number(a) + ' ' + QByteArray::number(b) + '\n';
            };
            for (int column = 0; column < MeshColumns; ++column) boundary(1, corner(0, column), corner(0, column + 1));
            for (int row = 0; row < MeshRows; ++row) boundary(2, corner(row, MeshColumns), corner(row + 1, MeshColumns));
            for (int column = 0; column < MeshColumns; ++column) boundary(3, corner(MeshRows, column + 1), corner(MeshRows, column));
            for (int row = 0; row < MeshRows; ++row) boundary(4, corner(row + 1, 0), corner(row, 0));
            double minArea = std::numeric_limits<double>::max();
            const auto triangle = [&](int a, int b, int c) {
                const QPointF u = nodes.at(b - 1) - nodes.at(a - 1);
                const QPointF v = nodes.at(c - 1) - nodes.at(a - 1);
                minArea = std::min(minArea, 0.5 * (u.x() * v.y() - u.y() * v.x()));
                mesh += QByteArray::number(++element) + " 2 2 5 5 " + QByteArray::number(a) + ' ' +
                    QByteArray::number(b) + ' ' + QByteArray::number(c) + '\n';
            };
            for (int row = 0; row < MeshRows; ++row) {
                for (int column = 0; column < MeshColumns; ++column) {
                    const int center = cornerNodes + row * MeshColumns + column + 1;
                    triangle(corner(row, column), corner(row, column + 1), center);
                    triangle(corner(row, column + 1), corner(row + 1, column + 1), center);
                    triangle(corner(row + 1, column + 1), corner(row + 1, column), center);
                    triangle(corner(row + 1, column), corner(row, column), center);
                }
            }
            mesh += "$EndElements\n";
            if (!writeBytes(directory.filePath("mesh.msh"), mesh)) return false;
            manifest.insert("mesh", QJsonObject{{"path", "mesh.msh"}, {"sha256", sha256(mesh)},
                {"generator", "conforming_longest_edge_v1"}, {"node_count", static_cast<int>(nodes.size())},
                {"triangle_count", MeshTriangles}, {"boundary_edge_count", boundaries}, {"min_area", minArea}});
        }
        return writeBytes(manifestPath(), QJsonDocument(manifest).toJson());
    }
};

void setText(DomainBuilderWidget& widget, const char* name, const QString& text)
{
    auto* edit = widget.findChild<QLineEdit*>(QString::fromLatin1(name));
    Q_ASSERT(edit);
    edit->setText(text);
}

} // namespace

class DomainBuilderTests : public QObject
{
    Q_OBJECT
private slots:
    void preparationRequiresCoordinatesAndNewDestination();
    void cropAndMeshArgumentsPreserveNorthFirstSelection();
    void preparedAdmissionAndExplicitGridOpen();
    void cancelledOrInvalidAdmissionPreservesPreviousDomain();
    void referenceSelectionClearsUnsupportedPatch();
    void structuresSelectionRetainsUnsupportedPatchAndRequiresLibrary();
    void structuresProfileSelectionPersistsAndUndoes();
    void savedRunupRetainsWaveAndProvenance();
    void invalidOptionsCannotOverwriteScenario();
    void cannotOverwritePreparedAssets();
    void preparationDefinitionHasPrivateFileAndRoundTrips();
    void preparedHierarchyAndDgUseRealGeometryAndProfiles();
    void localTimeAndDynamicMeshOptionsReachScenario();
    void scenarioPreflightTracksAdaptiveOptions();
    void scenarioPreflightTracksWetDomainAndWave();
    void scenarioPreflightTracksTimeAndProvenance();
    void scenarioPreflightTracksAdmissionLifecycle();
    void propertyGridsKeepEditorsAndProfileControls();
};

void DomainBuilderTests::scenarioPreflightTracksAdaptiveOptions()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    auto* solver = widget.findChild<QComboBox*>("domainSolver");
    auto* save = widget.findChild<QPushButton*>("domainSaveScenarioButton");
    auto* validation = widget.findChild<QLabel*>("domainScenarioValidation");
    QVERIFY(solver && save && validation);
    solver->setCurrentIndex(solver->findData(QStringLiteral("prepared-adaptive-dg-cpu")));
    widget.findChild<QCheckBox*>("domainDynamicAdaptation")->setChecked(true);
    QTRY_VERIFY(save->isEnabled());
    const QString workStatus = widget.findChild<QLabel*>("domainBuilderStatus")->text();
    auto* refine = widget.findChild<QDoubleSpinBox*>("domainRefineThreshold");
    auto* coarsen = widget.findChild<QDoubleSpinBox*>("domainCoarsenThreshold");
    coarsen->setValue(refine->value());
    QVERIFY(!save->isEnabled());
    QTRY_VERIFY(validation->text().contains(QStringLiteral("coarsen < refine")));
    QCOMPARE(coarsen->value(), refine->value());
    QCOMPARE(widget.findChild<QLabel*>("domainBuilderStatus")->text(), workStatus);
    QCOMPARE(save->toolTip(), validation->text());
    coarsen->setValue(0.005);
    QTRY_VERIFY(save->isEnabled());
    QVERIFY(validation->text().contains(QStringLiteral("ready to save")));

    auto* elements = widget.findChild<QSpinBox*>("domainAdaptationElements");
    elements->setValue(Fixture::MeshTriangles - 1);
    QVERIFY(!save->isEnabled());
    QTRY_VERIFY(validation->text().contains(QStringLiteral("maximum element count")));
    elements->setValue(Fixture::MeshTriangles);
    QTRY_VERIFY(save->isEnabled());
    QVERIFY(widget.findChild<QLabel*>("domainProfileNote")->text().contains(QStringLiteral("not complete")));
}

void DomainBuilderTests::scenarioPreflightTracksWetDomainAndWave()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    auto* solver = widget.findChild<QComboBox*>("domainSolver");
    auto* save = widget.findChild<QPushButton*>("domainSaveScenarioButton");
    auto* validation = widget.findChild<QLabel*>("domainScenarioValidation");
    solver->setCurrentIndex(solver->findData(QStringLiteral("prepared-mesh-dg-cpu")));
    QTRY_VERIFY(save->isEnabled());
    auto* water = widget.findChild<QDoubleSpinBox*>("domainStillWaterLevel");
    water->setValue(-10.0);
    QVERIFY(!save->isEnabled());
    QTRY_VERIFY(validation->text().contains(QStringLiteral("fully wet")));
    water->setValue(0.0);
    QTRY_VERIFY(save->isEnabled());
    widget.findChild<QCheckBox*>("domainWaveEnabled")->setChecked(true);
    auto* amplitude = widget.findChild<QDoubleSpinBox*>("domainWaveAmplitude");
    amplitude->setValue(-11.0);
    QTRY_VERIFY(validation->text().contains(QStringLiteral("initial wave trough")));
    QVERIFY(!save->isEnabled());
    amplitude->setValue(0.1);
    QTRY_VERIFY(save->isEnabled());
    amplitude->setValue(0.0);
    QTRY_VERIFY(validation->text().contains(QStringLiteral("nonzero amplitude")));
    QVERIFY(!save->isEnabled());
    widget.findChild<QCheckBox*>("domainWaveEnabled")->setChecked(false);
    QTRY_VERIFY(save->isEnabled());
}

void DomainBuilderTests::scenarioPreflightTracksTimeAndProvenance()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    auto* save = widget.findChild<QPushButton*>("domainSaveScenarioButton");
    auto* validation = widget.findChild<QLabel*>("domainScenarioValidation");
    QTRY_VERIFY(save->isEnabled());
    widget.findChild<QDoubleSpinBox*>("domainTimeStep")->setValue(0.02);
    QVERIFY(!save->isEnabled());
    QTRY_VERIFY(save->isEnabled());
    widget.findChild<QSpinBox*>("domainSteps")->setValue(50);
    QVERIFY(!save->isEnabled());
    QTRY_VERIFY(save->isEnabled());
    setText(widget, "domainSourceLicense", QStringLiteral(" "));
    QVERIFY(!save->isEnabled());
    QTRY_VERIFY(validation->text().contains(QStringLiteral("license or source version")));
    setText(widget, "domainSourceLicense", QStringLiteral("survey-2026"));
    QTRY_VERIFY(save->isEnabled());
    setText(widget, "domainSourceVersion", QString());
    QTRY_VERIFY(validation->text().contains(QStringLiteral("license or source version")));
    QVERIFY(!save->isEnabled());
    setText(widget, "domainSourceVersion", QStringLiteral("2"));
    QTRY_VERIFY(save->isEnabled());
    QString error;
    const QString path = fixture.directory.filePath(QStringLiteral("preflight.json"));
    QVERIFY2(widget.saveRunupScenario(path, &error), qPrintable(error));
    ScenarioDocument saved;
    QVERIFY(saved.load(path));
    QCOMPARE(saved.value("time.step_seconds").toDouble(), 0.02);
    QCOMPARE(saved.value("time.steps").toInt(), 50);
    QCOMPARE(saved.value("time.horizon_seconds").toDouble(), 1.0);
}

void DomainBuilderTests::scenarioPreflightTracksAdmissionLifecycle()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    auto* save = widget.findChild<QPushButton*>("domainSaveScenarioButton");
    auto* validation = widget.findChild<QLabel*>("domainScenarioValidation");
    QVERIFY(save && validation);
    QVERIFY(!save->isEnabled());
    QVERIFY(validation->text().contains(QStringLiteral("verified domain")));
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QVERIFY(widget.isBusy());
    QVERIFY(!save->isEnabled());
    QVERIFY(validation->text().contains(QStringLiteral("verification to finish")));
    widget.cancelWork();
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(!save->isEnabled());
    QVERIFY(validation->text().contains(QStringLiteral("verified domain")));
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 2);
    QTRY_VERIFY(save->isEnabled());

    const QString invalid = fixture.directory.filePath(QStringLiteral("invalid-preflight-domain.json"));
    QVERIFY(writeBytes(invalid, QByteArrayLiteral("{}")));
    QVERIFY(widget.openPreparedDomain(invalid));
    QVERIFY(!save->isEnabled());
    QTRY_COMPARE(finished.count(), 3);
    QVERIFY(save->isEnabled());
    QVERIFY(validation->text().contains(QStringLiteral("ready to save")));
    QVERIFY(widget.findChild<QLabel*>("domainBuilderStatus")->text().contains(QStringLiteral("could not be opened")));

    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QVERIFY(!save->isEnabled());
    widget.cancelWork();
    QTRY_COMPARE(finished.count(), 4);
    QVERIFY(save->isEnabled());
    QVERIFY(widget.findChild<QLabel*>("domainBuilderStatus")->text().contains(QStringLiteral("cancelled")));
}

void DomainBuilderTests::preparationDefinitionHasPrivateFileAndRoundTrips()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    QString privatePath;
    {
        DomainBuilderWidget widget;
        widget.setInputPath(fixture.gridPath());
        setText(widget, "domainHorizontalCrs", QStringLiteral("EPSG:32654"));
        setText(widget, "domainVerticalDatum", QStringLiteral("MSL"));
        auto definition = widget.preparationDefinition();
        definition.insert("levels", QJsonArray{QJsonObject{{"id", "bay"}, {"parent", "root"},
            {"row", 1}, {"column", 1}, {"rows", 2}, {"columns", 2}, {"ratio", 2}}});
        QString error;
        QVERIFY2(widget.setPreparationDefinition(definition, &error), qPrintable(error));
        QCOMPARE(widget.preparationDefinition(), definition);
        const auto args = widget.preparationArguments(&error);
        QVERIFY2(!args.isEmpty(), qPrintable(error));
        QVERIFY(args.contains(QStringLiteral("--definition")));
        QVERIFY(args.contains(QStringLiteral("--mesh")));
        privatePath = args.at(args.indexOf(QStringLiteral("--definition")) + 1);
        QVERIFY(QFile::exists(privatePath));
        QCOMPARE(QJsonDocument::fromJson(readBytes(privatePath)).object(), definition);
        widget.findChild<QCheckBox*>("domainDefinitionEnabled")->setChecked(false);
        const auto legacyArgs = widget.preparationArguments(&error);
        QVERIFY(!legacyArgs.contains(QStringLiteral("--definition")));
        QVERIFY(!QFile::exists(privatePath));
        widget.findChild<QCheckBox*>("domainDefinitionEnabled")->setChecked(true);
        const auto finalArgs = widget.preparationArguments(&error);
        privatePath = finalArgs.at(finalArgs.indexOf(QStringLiteral("--definition")) + 1);
        QVERIFY(QFile::exists(privatePath));
    }
    QVERIFY(!QFile::exists(privatePath));
    QVERIFY(QFile::exists(fixture.gridPath()));
}

void DomainBuilderTests::preparedHierarchyAndDgUseRealGeometryAndProfiles()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QSignalSpy created(&widget, &DomainBuilderWidget::scenarioCreated);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    const QString status = widget.findChild<QLabel*>("domainBuilderStatus")->text();
    QVERIFY2(status.contains(QStringLiteral("verified")), qPrintable(status));
    const auto definition = widget.preparationDefinition();
    QCOMPARE(definition.value("levels").toArray().size(), 3);
    auto* preview = widget.findChild<QWidget*>("domainGeometryPreview");
    QCOMPARE(preview->property("meshTriangleCount").toLongLong(), Fixture::MeshTriangles);
    QCOMPARE(preview->property("meshPreviewEdgeCount").toLongLong(), Fixture::MeshTriangles * 3);
    QCOMPARE(preview->property("hierarchyRegionCount").toInt(), 3);
    preview->resize(480, 360);
    QVERIFY(!preview->grab().isNull());
    auto* solver = widget.findChild<QComboBox*>("domainSolver");
    for (const QString& id : {QStringLiteral("prepared-hierarchy-fv-cpu"), QStringLiteral("prepared-mesh-dg-cpu")}) {
        const int index = solver->findData(id);
        QVERIFY(index >= 0);
        solver->setCurrentIndex(index);
        QVERIFY(!widget.findChild<QCheckBox*>("domainPatchEnabled")->isChecked());
        QVERIFY(!widget.findChild<QCheckBox*>("domainPatchEnabled")->isEnabled());
        QVERIFY(!widget.findChild<QComboBox*>("domainBoundary")->isEnabled());
        const QString target = fixture.directory.filePath(id + ".json");
        QString error;
        QVERIFY2(widget.saveRunupScenario(target, &error), qPrintable(error));
        ScenarioDocument saved;
        QVERIFY(saved.load(target));
        QCOMPARE(saved.value("solver.id").toString(), id);
        QCOMPARE(saved.value("execution_mode").toString(), QStringLiteral("developer"));
        QCOMPARE(saved.value("domain.boundary_model").toString(), QStringLiteral("reflective"));
        QVERIFY(saved.value("coastal_patch").isUndefined());
    }
    QCOMPARE(created.count(), 2);
    QString error;
    QVERIFY(!widget.saveRunupScenario(fixture.directory.filePath("grid_west.asc"), &error));
    QVERIFY(error.contains(QStringLiteral("child-grid")));
}

void DomainBuilderTests::localTimeAndDynamicMeshOptionsReachScenario()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    auto* solver = widget.findChild<QComboBox*>("domainSolver");
    auto* stepping = widget.findChild<QComboBox*>("domainHierarchyTimeStepping");
    QVERIFY(solver && stepping);
    solver->setCurrentIndex(solver->findData(QStringLiteral("prepared-hierarchy-fv-cpu")));
    stepping->setCurrentIndex(stepping->findData(QStringLiteral("local")));
    QString error;
    const QString localPath = fixture.directory.filePath("local.json");
    QVERIFY2(widget.saveRunupScenario(localPath, &error), qPrintable(error));
    ScenarioDocument local;
    QVERIFY(local.load(localPath));
    QCOMPARE(local.value("solver.options.time_stepping").toString(), QStringLiteral("local"));

    solver->setCurrentIndex(solver->findData(QStringLiteral("prepared-adaptive-dg-cpu")));
    widget.findChild<QCheckBox*>("domainDynamicAdaptation")->setChecked(true);
    widget.findChild<QSpinBox*>("domainAdaptationInterval")->setValue(3);
    widget.findChild<QSpinBox*>("domainAdaptationLevels")->setValue(1);
    widget.findChild<QSpinBox*>("domainAdaptationElements")->setValue(10000);
    widget.findChild<QDoubleSpinBox*>("domainRefineThreshold")->setValue(0.02);
    widget.findChild<QDoubleSpinBox*>("domainCoarsenThreshold")->setValue(0.005);
    widget.findChild<QDoubleSpinBox*>("domainDgDryDepth")->setValue(1e-7);
    const QString adaptivePath = fixture.directory.filePath("adaptive.json");
    QVERIFY2(widget.saveRunupScenario(adaptivePath, &error), qPrintable(error));
    ScenarioDocument adaptive;
    QVERIFY(adaptive.load(adaptivePath));
    QCOMPARE(adaptive.value("product_scope").toString(), QStringLiteral("onshore_inundation"));
    QCOMPARE(adaptive.value("domain.wet_dry_model").toString(), QStringLiteral("positivity_preserving_p1_v1"));
    QCOMPARE(adaptive.value("solver.options.adaptation").toString(), QStringLiteral("dynamic"));
    QCOMPARE(adaptive.value("solver.options.adapt_interval_steps").toString(), QStringLiteral("3"));
    QCOMPARE(adaptive.value("solver.options.adapt_max_levels").toString(), QStringLiteral("1"));
    QCOMPARE(adaptive.value("solver.options.adapt_max_elements").toString(), QStringLiteral("10000"));
    QCOMPARE(adaptive.value("solver.options.adapt_refine_threshold").toString().toDouble(), 0.02);
    QCOMPARE(adaptive.value("solver.options.adapt_coarsen_threshold").toString().toDouble(), 0.005);
    QCOMPARE(adaptive.value("solver.options.dry_depth").toString().toDouble(), 1e-7);
    QVERIFY(adaptive.value("solver.options.time_stepping").isUndefined());
    QVERIFY(adaptive.value("safety.max_cfl").isDouble());
    QVERIFY(adaptive.value("safety.max_cfl").toDouble() <= 0.25);

    solver->setCurrentIndex(solver->findData(QStringLiteral("prepared-mesh-dg-cpu")));
    const QString p2Path = fixture.directory.filePath("p2.json");
    QVERIFY2(widget.saveRunupScenario(p2Path, &error), qPrintable(error));
    ScenarioDocument p2;
    QVERIFY(p2.load(p2Path));
    QVERIFY(p2.value("solver.options.adaptation").isUndefined());
    QVERIFY(p2.value("solver.options.time_stepping").isUndefined());
}

void DomainBuilderTests::preparationRequiresCoordinatesAndNewDestination()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    widget.setInputPath(fixture.gridPath());
    QString error;
    QVERIFY(widget.preparationArguments(&error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("CRS")));
    setText(widget, "domainHorizontalCrs", QStringLiteral("EPSG:32654"));
    setText(widget, "domainVerticalDatum", QStringLiteral("MSL"));
    const auto args = widget.preparationArguments(&error);
    QVERIFY2(!args.isEmpty(), qPrintable(error));
    QCOMPARE(args.first(), QStringLiteral("prepare-domain"));
    QVERIFY(!args.contains(QStringLiteral("--row")));
    QVERIFY(!args.contains(QStringLiteral("--mesh")));
    setText(widget, "domainOutputDirectory", fixture.directory.path());
    QVERIFY(widget.preparationArguments(&error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("new output folder")));
    QVERIFY(!widget.isBusy());
}

void DomainBuilderTests::cropAndMeshArgumentsPreserveNorthFirstSelection()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    widget.setInputPath(fixture.gridPath());
    setText(widget, "domainHorizontalCrs", QStringLiteral("LOCAL_CARTESIAN_METRES"));
    setText(widget, "domainVerticalDatum", QStringLiteral("site-survey-2026"));
    widget.findChild<QCheckBox*>("domainCropEnabled")->setChecked(true);
    widget.findChild<QSpinBox*>("domainCropColumn")->setValue(2);
    widget.findChild<QSpinBox*>("domainCropRow")->setValue(1);
    widget.findChild<QSpinBox*>("domainCropColumns")->setValue(4);
    widget.findChild<QSpinBox*>("domainCropRows")->setValue(3);
    widget.findChild<QSpinBox*>("domainRefinement")->setValue(4);
    widget.findChild<QCheckBox*>("domainExportMesh")->setChecked(true);
    QString error;
    const auto args = widget.preparationArguments(&error);
    QVERIFY2(!args.isEmpty(), qPrintable(error));
    QCOMPARE(args.value(args.indexOf("--column") + 1), QStringLiteral("2"));
    QCOMPARE(args.value(args.indexOf("--row") + 1), QStringLiteral("1"));
    QCOMPARE(args.value(args.indexOf("--columns") + 1), QStringLiteral("4"));
    QCOMPARE(args.value(args.indexOf("--rows") + 1), QStringLiteral("3"));
    QCOMPARE(args.value(args.indexOf("--refinement") + 1), QStringLiteral("4"));
    QVERIFY(args.contains(QStringLiteral("--mesh")));
}

void DomainBuilderTests::preparedAdmissionAndExplicitGridOpen()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QSignalSpy gridOpen(&widget, &DomainBuilderWidget::gridOpenRequested);
    QSignalSpy scenario(&widget, &DomainBuilderWidget::scenarioCreated);
    QString error;
    QVERIFY2(widget.openPreparedDomain(fixture.manifestPath(), &error), qPrintable(error));
    QVERIFY(widget.isBusy());
    QVERIFY(!widget.openPreparedDomain(fixture.manifestPath(), &error));
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(!widget.isBusy());
    QCOMPARE(gridOpen.count(), 0);
    QCOMPARE(scenario.count(), 0);
    const auto* summary = widget.findChild<QLabel*>("domainGeometrySummary");
    QVERIFY(summary->text().contains(QStringLiteral("48 total")));
    QVERIFY(summary->text().contains(QStringLiteral("180")));
    QVERIFY(summary->text().contains(QStringLiteral("260")));
    QVERIFY(summary->text().contains(QStringLiteral("MSL")));
    auto* preview = widget.findChild<QWidget*>("domainGeometryPreview");
    QVERIFY(preview);
    preview->resize(420, 300);
    QVERIFY(!preview->grab().isNull());
    widget.findChild<QPushButton*>("domainShowGridButton")->click();
    QCOMPARE(gridOpen.count(), 1);
    QCOMPARE(gridOpen.first().first().toString(), fixture.gridPath());
}

void DomainBuilderTests::cancelledOrInvalidAdmissionPreservesPreviousDomain()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    const QString summary = widget.findChild<QLabel*>("domainGeometrySummary")->text();
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    widget.cancelWork();
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY(widget.findChild<QLabel*>("domainBuilderStatus")->text().contains("cancelled"));
    QCOMPARE(widget.findChild<QLabel*>("domainGeometrySummary")->text(), summary);
    const QString invalid = fixture.directory.filePath(QStringLiteral("invalid.json"));
    QVERIFY(writeBytes(invalid, QByteArrayLiteral("{}")));
    QVERIFY(widget.openPreparedDomain(invalid));
    QTRY_COMPARE(finished.count(), 3);
    QVERIFY(widget.findChild<QLabel*>("domainBuilderStatus")->text().contains("could not be opened"));
    QCOMPARE(widget.findChild<QLabel*>("domainGeometrySummary")->text(), summary);
    QVERIFY(widget.findChild<QPushButton*>("domainShowGridButton")->isEnabled());
}

void DomainBuilderTests::referenceSelectionClearsUnsupportedPatch()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    auto* patch = widget.findChild<QCheckBox*>("domainPatchEnabled");
    patch->setChecked(true);
    QVERIFY(widget.findChild<QSpinBox*>("domainPatchInterface")->isEnabled());
    auto* solver = widget.findChild<QComboBox*>("domainSolver");
    solver->setCurrentIndex(solver->findData(QStringLiteral("coastal-fv-reference-cpu")));
    QVERIFY(!patch->isChecked());
    QVERIFY(!patch->isEnabled());
    QString error;
    const QString target = fixture.directory.filePath(QStringLiteral("reference.json"));
    QVERIFY2(widget.saveRunupScenario(target, &error), qPrintable(error));
    ScenarioDocument saved;
    QVERIFY(saved.load(target));
    QCOMPARE(saved.value("solver.id").toString(), QStringLiteral("coastal-fv-reference-cpu"));
    QVERIFY(saved.value("coastal_patch").isUndefined());
    solver->setCurrentIndex(solver->findData(QStringLiteral("coastal-legacy-fv-cpu")));
    QVERIFY(patch->isEnabled());
    QVERIFY(!patch->isChecked());
}

void DomainBuilderTests::structuresSelectionRetainsUnsupportedPatchAndRequiresLibrary()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    widget.setApplicationOwnedOutput(true);
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    auto* solver = widget.findChild<QComboBox*>("domainSolver");
    auto* patch = widget.findChild<QCheckBox*>("domainPatchEnabled");
    auto* save = widget.findChild<QPushButton*>("domainSaveScenarioButton");
    auto* validation = widget.findChild<QLabel*>("domainScenarioValidation");
    const int index = solver->findData(QStringLiteral("coastal-structures-reference-cpu"));
    QVERIFY(index >= 0);
    QVERIFY(solver->itemText(index).contains("hydrostatic pressure only"));
    patch->setChecked(true);
    solver->setCurrentIndex(index);
    QVERIFY(patch->isChecked());
    QVERIFY(patch->isEnabled()); // The user can explicitly remove the unsupported patch.
    QTRY_VERIFY(validation->text().contains("coastal patch"));
    QVERIFY(!save->isEnabled());
    QVERIFY(widget.findChild<QLabel*>("domainProfileNote")->text().contains("RF compliance are not calculated"));
    patch->click();
    QVERIFY(!patch->isChecked());
    QTRY_VERIFY(save->isEnabled());
    QString error;
    const auto path = fixture.directory.filePath("buildings.json");
    QVERIFY2(widget.saveRunupScenario(path, &error), qPrintable(error));
    ScenarioDocument saved;
    QVERIFY2(saved.load(path, &error), qPrintable(error));
    QCOMPARE(saved.value("solver.id").toString(), QStringLiteral("coastal-structures-reference-cpu"));
    QCOMPARE(saved.value("solver.version").toString(), QStringLiteral("1.0.0"));
    QCOMPARE(saved.value("bathymetry.minimum_calculation_depth").toDouble(-1), 0.0);
    QVERIFY(!saved.value("output.save_velocities").toBool(true));
    QVERIFY(!saved.value("output.save_bathymetry").toBool(true));
    const auto before = QJsonDocument(saved.configuration()).toJson();
    widget.setApplicationOwnedOutput(false);
    QTRY_VERIFY(validation->text().contains("solver library"));
    QVERIFY(!save->isEnabled());
    QVERIFY(!widget.saveRunupScenario(path, &error));
    QVERIFY(error.contains("CLI"));
    ScenarioDocument unchanged;
    QVERIFY(unchanged.load(path, &error));
    QCOMPARE(QJsonDocument(unchanged.configuration()).toJson(), before);
}

void DomainBuilderTests::structuresProfileSelectionPersistsAndUndoes()
{
    QTemporaryDir root;
    Project project;
    DomainBuilderWidget widget, peer;
    widget.setProject(&project); peer.setProject(&project);
    auto* solver = widget.findChild<QComboBox*>("domainSolver");
    const auto previous = solver->currentData().toString();
    solver->setCurrentIndex(solver->findData(QStringLiteral("coastal-structures-reference-cpu")));
    QString error;
    QVERIFY2(widget.commitPendingDraft(&error), qPrintable(error));
    QCOMPARE(project.modelDraft().domainPreparation.value("runup").toObject().value("solver_id").toString(),
        QStringLiteral("coastal-structures-reference-cpu"));
    QCOMPARE(peer.findChild<QComboBox*>("domainSolver")->currentData().toString(), QStringLiteral("coastal-structures-reference-cpu"));
    QVERIFY(project.undo());
    QCOMPARE(solver->currentData().toString(), previous);
    QVERIFY(project.redo());
    QCOMPARE(solver->currentData().toString(), QStringLiteral("coastal-structures-reference-cpu"));
    const auto path = root.filePath("building-profile.tsunamiproj");
    QVERIFY2(project.saveProject(path, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    DomainBuilderWidget restored;
    restored.setProject(&reopened);
    QCOMPARE(restored.findChild<QComboBox*>("domainSolver")->currentData().toString(), QStringLiteral("coastal-structures-reference-cpu"));
}

void DomainBuilderTests::savedRunupRetainsWaveAndProvenance()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QSignalSpy created(&widget, &DomainBuilderWidget::scenarioCreated);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    widget.findChild<QCheckBox*>("domainPatchEnabled")->setChecked(true);
    widget.findChild<QSpinBox*>("domainPatchInterface")->setValue(3);
    widget.findChild<QCheckBox*>("domainWaveEnabled")->setChecked(true);
    widget.findChild<QDoubleSpinBox*>("domainWaveAmplitude")->setValue(0.25);
    widget.findChild<QDoubleSpinBox*>("domainWaveRotation")->setValue(90);
    setText(widget, "domainSourceLicense", QStringLiteral("survey-permission-17"));
    setText(widget, "domainSourceVersion", QStringLiteral("2026-10"));
    const QString target = fixture.directory.filePath(QStringLiteral("runup.json"));
    QString error;
    QVERIFY2(widget.saveRunupScenario(target, &error), qPrintable(error));
    QCOMPARE(created.count(), 1);
    QCOMPARE(created.first().first().toString(), target);
    ScenarioDocument saved;
    QVERIFY(saved.load(target));
    QCOMPARE(saved.value("coastal_patch.interface_column").toInt(), 3);
    QCOMPARE(saved.value("coastal_patch.refinement_ratio").toInt(), 2);
    QCOMPARE(saved.value("sources.0.parameters.amplitude_m").toDouble(), 0.25);
    QVERIFY(std::abs(saved.value("sources.0.parameters.rotation_radians").toDouble() - 1.5707963267948966) < 1e-12);
    QCOMPARE(saved.value("coastal_data.topobathymetry.asset.path").toString(), fixture.gridPath());
    QCOMPARE(saved.value("coastal_data.topobathymetry.provenance.sources.0.license").toString(),
        QStringLiteral("survey-permission-17"));
}

void DomainBuilderTests::invalidOptionsCannotOverwriteScenario()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QSignalSpy created(&widget, &DomainBuilderWidget::scenarioCreated);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    const QString target = fixture.directory.filePath(QStringLiteral("runup.json"));
    QVERIFY(widget.saveRunupScenario(target));
    const auto original = readBytes(target);
    widget.findChild<QCheckBox*>("domainWaveEnabled")->setChecked(true);
    widget.findChild<QDoubleSpinBox*>("domainWaveAmplitude")->setValue(0);
    QString error;
    QVERIFY(!widget.saveRunupScenario(target, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(readBytes(target), original);
    QCOMPARE(created.count(), 1);
}

void DomainBuilderTests::cannotOverwritePreparedAssets()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    QSignalSpy finished(&widget, &DomainBuilderWidget::workFinished);
    QSignalSpy created(&widget, &DomainBuilderWidget::scenarioCreated);
    QVERIFY(widget.openPreparedDomain(fixture.manifestPath()));
    QTRY_COMPARE(finished.count(), 1);
    for (const QString& asset : {fixture.manifestPath(), fixture.gridPath()}) {
        const QByteArray original = readBytes(asset);
        QString error;
        QVERIFY(!widget.saveRunupScenario(asset, &error));
        QVERIFY(error.contains(QStringLiteral("must not overwrite")));
        QCOMPARE(readBytes(asset), original);
    }
    QCOMPARE(created.count(), 0);
}

void DomainBuilderTests::propertyGridsKeepEditorsAndProfileControls()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    DomainBuilderWidget widget;
    auto* tabs = widget.findChild<QTabWidget*>("domainBuilderTabs");
    QVERIFY(tabs);
    auto* preparation = qobject_cast<PropertyGrid*>(tabs->widget(0));
    auto* runup = qobject_cast<PropertyGrid*>(tabs->widget(2));
    QVERIFY(preparation && runup);
    QStringList categories;
    for (int i = 0; i < preparation->topLevelItemCount(); ++i)
        categories.append(preparation->topLevelItem(i)->text(0));
    QCOMPARE(categories, (QStringList{"Source raster", "Interpretation and registration",
        "Coordinates", "Crop / region", "Output"}));
    auto* sourceRow = preparation->itemWidget(preparation->topLevelItem(0)->child(0), 1);
    auto* sourcePath = widget.findChild<QLineEdit*>("domainInputPath");
    QVERIFY(sourceRow && sourcePath && sourceRow->isAncestorOf(sourcePath));
    QVERIFY(sourceRow->findChild<QPushButton*>());
    auto* crop = widget.findChild<QCheckBox*>("domainCropEnabled");
    auto* rows = widget.findChild<QSpinBox*>("domainCropRows");
    auto* columns = widget.findChild<QSpinBox*>("domainCropColumns");
    QVERIFY(crop && rows && columns && preparation->isAncestorOf(rows));
    QVERIFY(!rows->isEnabled());
    crop->setChecked(true);
    QVERIFY(rows->isEnabled());
    rows->setValue(5);
    columns->setValue(6);
    widget.setInputPath(fixture.gridPath());
    setText(widget, "domainHorizontalCrs", "EPSG:32654");
    setText(widget, "domainVerticalDatum", "MSL");
    QCOMPARE(widget.draftState().value("crop_rows").toInt(), 5);

    const QString capturePath = qEnvironmentVariable("NSKTSH_DOMAIN_BUILDER_CAPTURE_DIR");
    if (!capturePath.isEmpty()) widget.setFont(QFont(QStringLiteral("Segoe UI"), 9));
    widget.resize(540, 1080);
    widget.show();
    auto* cropRowCount = preparation->topLevelItem(3)->child(4);
    QCOMPARE(preparation->itemWidget(cropRowCount, 1), static_cast<QWidget*>(rows));
    auto* interpretation = preparation->topLevelItem(1);
    auto* registrationNote = interpretation->child(interpretation->childCount() - 1);
    auto* registrationText = qobject_cast<QLabel*>(preparation->itemWidget(registrationNote, 0));
    QVERIFY(registrationText);
    QTRY_VERIFY(preparation->visualItemRect(cropRowCount).contains(rows->geometry().center()));
    const auto noteFits = [preparation, registrationNote, registrationText] {
        const QRect rowBounds = preparation->visualItemRect(registrationNote);
        const int centre = registrationText->geometry().center().y();
        return centre >= rowBounds.top() && centre <= rowBounds.bottom() &&
            registrationText->height() >= registrationText->heightForWidth(registrationText->width());
    };
    QTRY_VERIFY2(noteFits(), qPrintable(QStringLiteral("Note y=%1, row y=%2, note height=%3, required height=%4")
        .arg(registrationText->y()).arg(preparation->visualItemRect(registrationNote).top())
        .arg(registrationText->height()).arg(registrationText->heightForWidth(registrationText->width()))));
    if (!capturePath.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(widget.grab().save(QDir(capturePath).filePath("shot.png")));
    }

    widget.resize(540, 600);
    auto* scrollBar = preparation->verticalScrollBar();
    QTRY_VERIFY(scrollBar->maximum() > 0);
    scrollBar->setValue(0);
    QVERIFY(!rows->hasFocus());
    QWheelEvent wheel(QPointF(5, 5), rows->mapToGlobal(QPointF(5, 5)), {}, QPoint(0, -120),
        Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(rows, &wheel);
    QCOMPARE(rows->value(), 5);
    QVERIFY(scrollBar->value() > 0);
    scrollBar->setValue(scrollBar->maximum());
    QCoreApplication::sendEvent(rows, &wheel);
    QCOMPARE(rows->value(), 5);
    widget.resize(540, 920);

    tabs->setCurrentWidget(runup);
    auto* solver = widget.findChild<QComboBox*>("domainSolver");
    auto* timeStepping = widget.findChild<QComboBox*>("domainHierarchyTimeStepping");
    auto* dryDepth = widget.findChild<QDoubleSpinBox*>("domainDgDryDepth");
    auto* adaptation = widget.findChild<QCheckBox*>("domainDynamicAdaptation");
    auto* interval = widget.findChild<QSpinBox*>("domainAdaptationInterval");
    QVERIFY(solver && timeStepping && dryDepth && adaptation && interval);
    QTRY_VERIFY(!timeStepping->isVisible() && !dryDepth->isVisible());
    solver->setCurrentIndex(solver->findData("prepared-hierarchy-fv-cpu"));
    QTRY_VERIFY(timeStepping->isVisible() && !dryDepth->isVisible());
    solver->setCurrentIndex(solver->findData("prepared-adaptive-dg-cpu"));
    QTRY_VERIFY(dryDepth->isVisible() && !timeStepping->isVisible());
    QVERIFY(!interval->isEnabled());
    adaptation->setChecked(true);
    QVERIFY(interval->isEnabled());
    QCOMPARE(widget.findChild<QSpinBox*>("domainAdaptationInterval"), interval);
    if (!capturePath.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(widget.grab().save(QDir(capturePath).filePath("shot-runup.png")));
        runup->scrollToBottom();
        QCoreApplication::processEvents();
        QVERIFY(widget.grab().save(QDir(capturePath).filePath("shot-runup-scenario.png")));
    }
}

QTEST_MAIN(DomainBuilderTests)
#include "DomainBuilderTests.moc"
