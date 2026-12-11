#include "ui/AnalysisPanel.h"
#include "ui/MapLegend.h"
#include "ui/ProfileTool.h"
#include "model/Project.h"
#include "model/SolverGridProvenance.h"

#include <QCryptographicHash>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QSpinBox>
#include <QPlainTextEdit>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QXmlStreamReader>
#include <QtTest>
#include <algorithm>
#include <array>
#include <cmath>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }

QString Hash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

struct PackageField {
    QString id, type, units;
    QByteArray bytes;
    int timestep = 2;
    double timeSeconds = 8.5;
};

QString Package(const QString& root, const QString& runId, double step = 1.0, bool bathymetry = true,
                const QByteArray& inputIdentity = QByteArray("same grid with georeferencing"),
                const QJsonObject& diagnostics = {}, const QString& diagnosticId = QStringLiteral("diagnostics_summary"),
                const QList<PackageField>& extraFields = {},
                const QString& horizontalCrs = QStringLiteral("local_cartesian_unspecified"),
                const QString& verticalDatum = QStringLiteral("simulation_input_unspecified"))
{
    const QString path = QDir(root).filePath(runId);
    if (!QDir().mkpath(QDir(path).filePath(QStringLiteral("results")))) return {};
    QList<PackageField> fields{{"state_eta", "water_surface_elevation", "m", "1 2\n3 4\n"}};
    if (bathymetry) fields.append(PackageField{"coastal_bathymetry", "bathymetry_depth", "m", "10 10\n10 10\n"});
    fields.append(extraFields);
    QStringList index{QStringLiteral("NSKTSH-RESULT-INDEX-V1"), QStringLiteral("schema_version=1"),
        QStringLiteral("run_id=") + runId, QStringLiteral("dataset_count=%1").arg(fields.size())};
    QJsonArray artifacts;
    const auto artifact = [](const QString& id, const QString& relative, const QByteArray& bytes,
                             const QString& dtype, const QJsonArray& shape) {
        return QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("path"), relative},
            {QStringLiteral("media_type"), QStringLiteral("text/plain; charset=utf-8")},
            {QStringLiteral("required"), true}, {QStringLiteral("sha256"), Hash(bytes)},
            {QStringLiteral("shape"), shape}, {QStringLiteral("dtype"), dtype},
            {QStringLiteral("size_bytes"), static_cast<double>(bytes.size())}};
    };
    for (qsizetype i = 0; i < fields.size(); ++i) {
        const auto& field = fields.at(i);
        const QString& id = field.id;
        const QByteArray& bytes = field.bytes;
        const QString relative = QStringLiteral("results/") + id + QStringLiteral(".txt");
        if (!Write(QDir(path).filePath(relative), bytes)) return {};
        artifacts.append(artifact(id, relative, bytes, QStringLiteral("float64-text-matrix"), {2, 2}));
        const QString prefix = QStringLiteral("dataset.%1.").arg(i);
        index.append({prefix + QStringLiteral("id=") + id,
            prefix + QStringLiteral("artifact_id=") + id, prefix + QStringLiteral("dataset_type=") + field.type,
            prefix + QStringLiteral("timestep=%1").arg(field.timestep),
            prefix + QStringLiteral("time_seconds=%1").arg(field.timeSeconds),
            prefix + QStringLiteral("rows=2"), prefix + QStringLiteral("columns=2"),
            prefix + QStringLiteral("orientation=x_rows_y_columns"), prefix + QStringLiteral("dtype=float64"),
            prefix + QStringLiteral("units=") + field.units, prefix + QStringLiteral("horizontal_crs=") + horizontalCrs,
            prefix + QStringLiteral("vertical_datum=") + verticalDatum,
            prefix + QStringLiteral("sha256=") + Hash(bytes)});
    }
    const QByteArray indexBytes = (index.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    if (!Write(QDir(path).filePath(QStringLiteral("results/index.v1")), indexBytes)) return {};
    artifacts.append(artifact(QStringLiteral("result_index"), QStringLiteral("results/index.v1"),
        indexBytes, QStringLiteral("result-index-v1"), {fields.size()}));
    if (!diagnostics.isEmpty()) {
        const QByteArray bytes = QJsonDocument(diagnostics).toJson(QJsonDocument::Compact);
        if (!Write(QDir(path).filePath("results/diagnostics.json"), bytes)) return {};
        artifacts.append(artifact(diagnosticId, QStringLiteral("results/diagnostics.json"), bytes,
            QStringLiteral("json-v1"), {bytes.size()}));
    }
    const QJsonObject grid{{QStringLiteral("x"), QJsonObject{{QStringLiteral("step"), step}}},
                          {QStringLiteral("y"), QJsonObject{{QStringLiteral("step"), step}}}};
    const QJsonObject manifest{{QStringLiteral("schema_version"), 1}, {QStringLiteral("run_id"), runId},
        {QStringLiteral("artifacts"), artifacts}, {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("runtime"), QJsonObject{}},
        {QStringLiteral("effective_config"), QJsonObject{{QStringLiteral("grid"), grid},
            {QStringLiteral("inputs"), QJsonArray{QJsonObject{{QStringLiteral("role"), QStringLiteral("bathymetry")},
                {QStringLiteral("sha256"), Hash(inputIdentity)}}}},
            {QStringLiteral("domain"), QJsonObject{{QStringLiteral("coordinate_system"), QStringLiteral("cartesian")}}}}},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-09-22T00:00:00Z")},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-09-22T00:00:01Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{{QStringLiteral("code"), QStringLiteral("completed")},
            {QStringLiteral("status"), QStringLiteral("completed")}, {QStringLiteral("exit_code"), 0},
            {QStringLiteral("message"), QStringLiteral("fixture")}, {QStringLiteral("details"), QJsonArray{}}}}};
    return Write(QDir(path).filePath(QStringLiteral("run_manifest.json")), QJsonDocument(manifest).toJson()) ? path : QString();
}

QString InundationPackage(const QString& root, const QString& runId, const QByteArray& values,
                          const QByteArray& extent, int extentTimestep = 2, double extentTimeSeconds = 8.5)
{
    return Package(root, runId, 1, true, "same grid with georeferencing", {}, {},
        {{"arrival", "first_inundation_arrival_time", "s", values},
         {"initial_land", "land_mask", "1", "1 1\n1 0\n", 0, 0.0},
         {"observed_extent", "inundation_extent_mask", "1", extent, extentTimestep, extentTimeSeconds}},
        QStringLiteral("EPSG:32654"), QStringLiteral("MSL"));
}

QPointF PositionOf(const FrameData& frame, double marker)
{
    const auto value = std::find(frame.values.cbegin(), frame.values.cend(), marker);
    if (value == frame.values.cend()) return {-1, -1};
    const auto index = value - frame.values.cbegin();
    return {static_cast<double>(index % frame.cols), static_cast<double>(index / frame.cols)};
}
}

class AnalysisPanelTests : public QObject {
    Q_OBJECT
private slots:
    void polylineProfileUsesSampleCoordinatesAndEmitsPersistence();
    void exactGridSelfComparisonPublishesZeroWithoutReplacingProject();
    void inundationComparisonUsesIntersectionOfBothRuns();
    void inundationProfileRequiresItsOwnLandAndExtentSupport();
    void inundationProfileRejectsAnExtentFromAnotherTime();
    void rowProfileOmitsInundationWithoutSupport();
    void rowProfileKeepsObservedZerosAndGaps();
    void identicalBathyValuesWithDifferentSpacingAreRejected();
    void identicalDepthMatricesWithDifferentGridOriginsAreRejected();
    void replacedManifestCannotRedefineTheSelectedModelGrid();
    void absentGridProvenanceAndCanceledComparisonDoNotPublish();
    void mapAndGraphExportsRetainContext();
    void indexedSequenceAndCancellationAreAtomic();
    void runDiagnosticsDistinguishZeroUnknownAndLayerChanges();
    void localGridDiagnosticsShowActualPerGridUpdates();
    void physicalProfileUsesOwnedMetricRoot();
    void recipeSaveOpenUndoAndStrictOptionalCodec();
    void recipeConflictResetAndRemovedLayerAreExplicit();
    void activeSourcesFollowMapWhilePersistedAndExplicitSourcesStayExact();
    void narrowDockLayoutFitsLongSourcesAndPlotPixmaps();
};

void AnalysisPanelTests::runDiagnosticsDistinguishZeroUnknownAndLayerChanges()
{
    QTemporaryDir root;
    const QJsonObject diagnostics{{"schema_version", 1}, {"solver", "prepared-adaptive-dg-cpu"},
        {"accepted_steps", 100}, {"accepted_internal_steps", 1826}, {"initial_elements", 64},
        {"final_elements", 128}, {"mesh_epochs", 11}, {"coarsened_parents", 0},
        {"max_cfl_observed", QJsonValue(QJsonValue::Null)}, {"initial_volume_m3", 15.0},
        {"final_volume_m3", 15.0}, {"maximum_relative_volume_error", 0.0}};
    const QString path = Package(root.path(), "dg", 1.0, true, "input", diagnostics);
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(path, {}, &error), qPrintable(error));
    AnalysisPanel panel(nullptr, "view");
    panel.setActiveResult(&dataset, "state_eta", dataset.frame("state_eta"), nullptr, {});
    const auto* tree = panel.findChild<QTreeWidget*>("analysisRunDiagnostics");
    QVERIFY(tree);
    const auto value = [tree](const QString& label) {
        const auto items = tree->findItems(label, Qt::MatchExactly, 0);
        return items.size() == 1 ? items.first()->text(1) : QString();
    };
    QCOMPARE(value("Output steps"), QStringLiteral("100"));
    QCOMPARE(value("Internal steps"), QStringLiteral("1826"));
    QCOMPARE(value("Coarsened parents"), QStringLiteral("0"));
    QCOMPARE(value("Measured maximum CFL"), QStringLiteral("Not reported"));
    QCOMPARE(value("Maximum triangles"), QStringLiteral("Not reported"));
    QCOMPARE(value("Maximum relative volume error"), QStringLiteral("0"));
    QVERIFY(value("Scientific qualification").contains("Not established"));
    // Diagnostic display is an admitted snapshot; repaint/selection reads no
    // mutable package JSON after admission.
    QVERIFY(Write(QDir(path).filePath("results/diagnostics.json"), "corrupt after admission"));
    panel.setActiveResult(&dataset, "state_eta", dataset.frame("state_eta"), nullptr, {});
    QCOMPARE(value("Output steps"), QStringLiteral("100"));
    const QString plain = Package(root.path(), "plain");
    ResultDataset withoutDiagnostics;
    QVERIFY(withoutDiagnostics.loadRunPackage(plain, {}, &error));
    panel.setActiveResult(&withoutDiagnostics, "state_eta", withoutDiagnostics.frame("state_eta"), nullptr, {});
    QCOMPARE(value("Run"), QStringLiteral("plain"));
    QVERIFY(value("Solver").isEmpty());
    QVERIFY(value("Availability").contains("does not publish"));
    panel.setActiveResult(nullptr, {}, {}, nullptr, {});
    QVERIFY(value("Run").isEmpty());
    QVERIFY(value("Availability").contains("Select"));
}

void AnalysisPanelTests::localGridDiagnosticsShowActualPerGridUpdates()
{
    QTemporaryDir root;
    const QJsonObject diagnostics{{"schema_version", 1}, {"solver", "prepared-hierarchy-fv-cpu"},
        {"time_stepping", "local"}, {"completed_steps", 10}, {"internal_steps", 10},
        {"total_grid_updates", 90}, {"max_cfl_observed", 0.12},
        {"maximum_interface_flux_residual_m3", 0.0},
        {"per_level_steps", QJsonArray{QJsonObject{{"level_id", "root"}, {"steps", 10}},
            QJsonObject{{"level_id", "child"}, {"steps", 20}},
            QJsonObject{{"level_id", "grandchild"}, {"steps", 40}},
            QJsonObject{{"level_id", "sibling"}, {"steps", 20}}}}};
    const QString path = Package(root.path(), "lts", 1.0, true, "input", diagnostics, "hierarchy_diagnostics");
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(path, {}, &error), qPrintable(error));
    AnalysisPanel panel(nullptr, "view");
    panel.setActiveResult(&dataset, "state_eta", dataset.frame("state_eta"), nullptr, {});
    const auto* tree = panel.findChild<QTreeWidget*>("analysisRunDiagnostics");
    QVERIFY(tree);
    for (const auto& pair : {qMakePair(QString("Grid updates"), QString("90")),
            qMakePair(QString("Updates: root"), QString("10")),
            qMakePair(QString("Updates: grandchild"), QString("40")),
            qMakePair(QString("Measured maximum CFL"), QString("0.12"))}) {
        const auto items = tree->findItems(pair.first, Qt::MatchExactly, 0);
        QCOMPARE(items.size(), 1);
        QCOMPARE(items.first()->text(1), pair.second);
    }
}

void AnalysisPanelTests::polylineProfileUsesSampleCoordinatesAndEmitsPersistence()
{
    QTemporaryDir root;
    const QString path = Package(root.path(), QStringLiteral("profile"));
    QVERIFY(!path.isEmpty());
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(path, {}, &error), qPrintable(error));
    AnalysisPanel panel(nullptr, QStringLiteral("view"));
    QGraphicsScene scene;
    panel.setActiveResult(&dataset, QStringLiteral("state_eta"), dataset.frame(QStringLiteral("state_eta")), &scene, {});
    panel.setProfilePolyline({QPointF(0, 0), QPointF(1, 1)});
    QSignalSpy changed(&panel, &AnalysisPanel::profilePolylineChanged);
    QVERIFY2(panel.calculateProfile(&error), qPrintable(error));
    QCOMPARE(changed.count(), 1);
    QCOMPARE(panel.curves().size(), qsizetype(1));
    QCOMPARE(panel.curves().first().points.first().y(), 1.0);
    QCOMPARE(panel.curves().first().points.last().y(), 4.0);
    const auto previous = panel.curves().first().points;
    panel.setProfilePolyline({QPointF(-1, 0), QPointF(1, 1)});
    QVERIFY(!panel.calculateProfile(&error));
    QCOMPARE(panel.curves().first().points, previous);
    QCOMPARE(changed.count(), 1);
}

void AnalysisPanelTests::exactGridSelfComparisonPublishesZeroWithoutReplacingProject()
{
    QTemporaryDir root;
    const QString path = Package(root.path(), QStringLiteral("self"));
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(path, {}, &error), qPrintable(error));
    const auto original = dataset.frame(QStringLiteral("state_eta"));
    AnalysisPanel panel(nullptr, QStringLiteral("view"));
    panel.setActiveResult(&dataset, QStringLiteral("state_eta"), original, nullptr, {});
    QVERIFY(panel.selectComparisonLayers({}, {}));
    QSignalSpy finished(&panel, &AnalysisPanel::comparisonFinished);
    panel.compareSelected();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QVERIFY2(finished.first().at(0).toBool(), qPrintable(panel.statusText()));
    QVERIFY(panel.differenceFrame());
    for (double value : panel.differenceFrame()->values) QCOMPARE(value, 0.0);
    QCOMPARE(dataset.frame(QStringLiteral("state_eta")), original);
    QCOMPARE(original->values.front(), 1.0);
    panel.setProfilePolyline({QPointF(0, 0), QPointF(1, 1)});
    QVERIFY2(panel.calculateProfile(&error), qPrintable(error));
    QCOMPARE(panel.curves().size(), qsizetype(2));
    QCOMPARE(panel.curves().at(0).points, panel.curves().at(1).points);
}

void AnalysisPanelTests::inundationComparisonUsesIntersectionOfBothRuns()
{
    QTemporaryDir root;
    const auto pathA = InundationPackage(root.path(), "inundation-a", "0 5\n0 0\n", "1 1\n0 1\n");
    const auto pathB = InundationPackage(root.path(), "inundation-b", "3 0\n9 0\n", "1 0\n1 1\n");
    QVERIFY(!pathA.isEmpty() && !pathB.isEmpty());
    Project project;
    QString error;
    auto* a = project.resultDatasetForPath(pathA, &error);
    QVERIFY2(a, qPrintable(error));
    auto* b = project.resultDatasetForPath(pathB, &error);
    QVERIFY2(b, qPrintable(error));
    const auto aFrame = a->frame("arrival");
    const auto bFrame = b->frame("arrival");
    QVERIFY(aFrame && bFrame);
    const auto shared = PositionOf(*bFrame, 3.0);
    const auto onlyA = PositionOf(*aFrame, 5.0);
    const auto onlyB = PositionOf(*bFrame, 9.0);
    QVERIFY(shared.x() >= 0 && onlyA.x() >= 0 && onlyB.x() >= 0);

    const auto referenceLayer = project.addResultLayer("Run B", pathB, "arrival");
    QVERIFY(!referenceLayer.isEmpty());
    AnalysisPanel panel(&project, project.views().front().id);
    panel.setActiveResult(a, "arrival", aFrame, nullptr, {});
    QVERIFY(panel.selectComparisonLayers({}, referenceLayer));
    QSignalSpy finished(&panel, &AnalysisPanel::comparisonFinished);
    panel.compareSelected();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QVERIFY2(finished.first().first().toBool(), qPrintable(panel.statusText()));
    QVERIFY(panel.comparisonNorms());
    QCOMPARE(panel.comparisonNorms()->validSamples, quint64{1});
    QCOMPARE(panel.comparisonNorms()->excludedSamples, quint64{3});
    QCOMPARE(panel.comparisonNorms()->supportArea, 1.0);
    QCOMPARE(panel.comparisonNorms()->rms, 3.0);
    QVERIFY(panel.differenceFrame());
    QCOMPARE(panel.differenceFrame()->minVal, -3.0);
    QCOMPARE(panel.differenceFrame()->maxVal, -3.0);

    // Both curves can show the genuine zero arrival in common support.
    panel.setProfilePolyline({shared, shared + (onlyA - shared) / 4.0});
    QVERIFY2(panel.calculateProfile(&error), qPrintable(error));
    QCOMPARE(panel.curves().size(), qsizetype(2));
    QCOMPARE(panel.curves().at(0).points.first().y(), 0.0);
    QCOMPARE(panel.curves().at(1).points.first().y(), 3.0);
    const auto previousA = panel.curves().at(0).points;
    const auto previousB = panel.curves().at(1).points;
    // A accepts all samples on this line. B excludes the endpoint.
    panel.setProfilePolyline({shared, onlyA});
    QVERIFY(!panel.calculateProfile(&error));
    QVERIFY(error.contains("support"));
    QCOMPARE(panel.curves().at(0).points, previousA);
    QCOMPARE(panel.curves().at(1).points, previousB);
    // The other direction checks that the primary curve has its own mask too.
    panel.setProfilePolyline({shared, onlyB});
    QVERIFY(!panel.calculateProfile(&error));
    QVERIFY(error.contains("support"));
}

void AnalysisPanelTests::inundationProfileRequiresItsOwnLandAndExtentSupport()
{
    QTemporaryDir root;
    const auto path = InundationPackage(root.path(), "profile-support", "2 4\n0 0\n", "1 1\n0 1\n");
    QVERIFY(!path.isEmpty());
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(path, {}, &error), qPrintable(error));
    const auto frame = dataset.frame("arrival");
    QVERIFY(frame);
    const auto start = PositionOf(*frame, 2.0);
    const auto end = PositionOf(*frame, 4.0);
    QVERIFY(start.x() >= 0 && end.x() >= 0);
    AnalysisPanel panel(nullptr, "view");
    panel.setActiveResult(&dataset, "arrival", frame, nullptr, {});
    panel.setProfilePolyline({start, end});
    QVERIFY2(panel.calculateProfile(&error), qPrintable(error));
    QCOMPARE(panel.curves().first().points.first().y(), 2.0);
    QCOMPARE(panel.curves().first().points.last().y(), 4.0);
    const auto previous = panel.curves().first().points;
    const QPointF across = start.x() == end.x() ? QPointF(1 - start.x(), start.y()) : QPointF(start.x(), 1 - start.y());
    for (const QPointF& point : {across, across + end - start}) {
        panel.setProfilePolyline({start, point});
        QVERIFY(!panel.calculateProfile(&error));
        QVERIFY(error.contains("support"));
        QCOMPARE(panel.curves().first().points, previous);
    }
}

void AnalysisPanelTests::inundationProfileRejectsAnExtentFromAnotherTime()
{
    QTemporaryDir root;
    const auto path = InundationPackage(root.path(), "wrong-extent-time", "2 4\n0 0\n", "1 1\n0 0\n", 1, 5.0);
    QVERIFY(!path.isEmpty());
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(path, {}, &error), qPrintable(error));
    const auto frame = dataset.frame("arrival");
    QVERIFY(frame);
    AnalysisPanel panel(nullptr, "view");
    panel.setActiveResult(&dataset, "arrival", frame, nullptr, {});
    panel.setProfilePolyline({PositionOf(*frame, 2.0), PositionOf(*frame, 4.0)});
    QVERIFY(!panel.calculateProfile(&error));
    QVERIFY(error.contains("inundation_extent_mask"));
    QVERIFY(panel.curves().isEmpty());
}

void AnalysisPanelTests::rowProfileOmitsInundationWithoutSupport()
{
    ProfileTool tool;
    tool.setFrameData({0.0, 0.0}, 1, 2);
    AnalysisContext context;
    context.field = QStringLiteral("first_inundation_arrival_time");
    context.units = QStringLiteral("s");
    tool.setAnalysisContext(context);
    QVERIFY(tool.profileValues().empty());
    QVERIFY(tool.exportCurves().isEmpty());
}

void AnalysisPanelTests::rowProfileKeepsObservedZerosAndGaps()
{
    const auto mask = [](const std::vector<double>& values) {
        auto frame = std::make_shared<FrameData>();
        frame->rows = 1;
        frame->cols = 5;
        frame->values = values;
        return frame;
    };
    ProfileTool tool;
    tool.resize(640, 380);
    tool.setFrameData({0.0, 0.0, 0.0, 4.0, 6.0}, 1, 5);
    AnalysisContext context;
    context.runId = QStringLiteral("observed-arrival");
    context.datasetId = QStringLiteral("arrival");
    context.field = QStringLiteral("first_inundation_arrival_time");
    context.units = QStringLiteral("s");
    context.timeSeconds = 8.5;
    context.horizontalCrs = QStringLiteral("EPSG:32654");
    context.verticalDatum = QStringLiteral("MSL");
    tool.setAnalysisContext(context);
    tool.setInundationSupport({mask({1, 0, 1, 1, 1}), mask({1, 1, 0, 1, 1})});
    QCOMPARE(tool.profileValues().size(), std::size_t{5});
    QCOMPARE(tool.profileValues().at(0), 0.0);
    QVERIFY(std::isnan(tool.profileValues().at(1)));
    QVERIFY(std::isnan(tool.profileValues().at(2)));
    QCOMPARE(tool.profileValues().at(3), 4.0);
    QCOMPARE(tool.profileValues().at(4), 6.0);
    const auto curves = tool.exportCurves();
    QCOMPARE(curves.size(), qsizetype{2});
    QCOMPARE(curves.at(0).points, QVector<QPointF>({{0, 0}}));
    QCOMPARE(curves.at(1).points, QVector<QPointF>({{3, 4}, {4, 6}}));
    QTemporaryDir root;
    const auto csv = root.filePath("supported-profile.csv");
    QString error;
    QVERIFY2(tool.exportCsv(csv, &error), qPrintable(error));
    const auto bytes = Read(csv);
    QCOMPARE(bytes.count('\n'), qsizetype{4});
    QVERIFY(bytes.contains(",0,0,0,0\r\n"));
    QVERIFY(bytes.contains(",3,0,3,4\r\n"));

    const auto capture = qEnvironmentVariable("TSUNAMI_PROFILE_CAPTURE");
    if (!capture.isEmpty()) {
        tool.show();
        QCoreApplication::processEvents();
        QVERIFY(tool.grab().save(capture));
    }

    tool.setFrameData({0, 0, 0, 0, 0}, 1, 5);
    QVERIFY(tool.profileValues().empty());
    QVERIFY(tool.exportCurves().isEmpty());
}

void AnalysisPanelTests::identicalBathyValuesWithDifferentSpacingAreRejected()
{
    QTemporaryDir root;
    const QString pathA = Package(root.path(), QStringLiteral("a"), 1.0);
    const QString pathB = Package(root.path(), QStringLiteral("b"), 2.0);
    Project project;
    QString error;
    auto* a = project.resultDatasetForPath(pathA, &error);
    QVERIFY2(a, qPrintable(error));
    auto* b = project.resultDatasetForPath(pathB, &error);
    QVERIFY2(b, qPrintable(error));
    const QString layer = project.addResultLayer(QStringLiteral("b"), pathB, QStringLiteral("state_eta"));
    AnalysisPanel panel(&project, project.views().front().id);
    panel.setActiveResult(a, QStringLiteral("state_eta"), a->frame(QStringLiteral("state_eta")), nullptr, {});
    QVERIFY(panel.selectComparisonLayers({}, layer));
    QSignalSpy finished(&panel, &AnalysisPanel::comparisonFinished);
    panel.compareSelected();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QVERIFY(!finished.first().at(0).toBool());
    QVERIFY(!panel.differenceFrame());
    QVERIFY(panel.statusText().contains(QStringLiteral("Incompatible")));
}

void AnalysisPanelTests::absentGridProvenanceAndCanceledComparisonDoNotPublish()
{
    QTemporaryDir root;
    const QString path = Package(root.path(), QStringLiteral("no-grid"), 1.0, false);
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(path, {}, &error), qPrintable(error));
    AnalysisPanel panel(nullptr, QStringLiteral("view"));
    panel.setActiveResult(&dataset, QStringLiteral("state_eta"), dataset.frame(QStringLiteral("state_eta")), nullptr, {});
    QVERIFY(panel.selectComparisonLayers({}, {}));
    QSignalSpy finished(&panel, &AnalysisPanel::comparisonFinished);
    panel.compareSelected();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QVERIFY(!finished.first().at(0).toBool());
    QVERIFY(panel.statusText().contains(QStringLiteral("bathymetry")));
    panel.compareSelected();
    panel.cancelWork();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 5000);
    QVERIFY(!finished.last().at(0).toBool());
    QVERIFY(!panel.differenceFrame());
}

void AnalysisPanelTests::identicalDepthMatricesWithDifferentGridOriginsAreRejected()
{
    QTemporaryDir root;
    const QString pathA = Package(root.path(), QStringLiteral("origin-a"), 1.0, true, QByteArray("ASC origin 0 0"));
    const QString pathB = Package(root.path(), QStringLiteral("origin-b"), 1.0, true, QByteArray("ASC origin 100 100"));
    Project project;
    QString error;
    auto* a = project.resultDatasetForPath(pathA, &error);
    QVERIFY2(a, qPrintable(error));
    QVERIFY2(project.resultDatasetForPath(pathB, &error), qPrintable(error));
    const QString layer = project.addResultLayer(QStringLiteral("origin-b"), pathB, QStringLiteral("state_eta"));
    AnalysisPanel panel(&project, project.views().front().id);
    panel.setActiveResult(a, QStringLiteral("state_eta"), a->frame(QStringLiteral("state_eta")), nullptr, {});
    QVERIFY(panel.selectComparisonLayers({}, layer));
    QSignalSpy finished(&panel, &AnalysisPanel::comparisonFinished);
    panel.compareSelected();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QVERIFY(!finished.first().at(0).toBool());
    QVERIFY(!panel.differenceFrame());
}

void AnalysisPanelTests::replacedManifestCannotRedefineTheSelectedModelGrid()
{
    QTemporaryDir root;
    const QString path = Package(root.path(), QStringLiteral("same-id"));
    ResultDataset admitted;
    QString error;
    QVERIFY2(admitted.loadRunPackage(path, {}, &error), qPrintable(error));
    const QString originalSha = admitted.manifestSha256();
    const auto original = admitted.frame(QStringLiteral("state_eta"));
    QVERIFY(original);
    const QString manifestPath = QDir(path).filePath(QStringLiteral("run_manifest.json"));
    QFile file(manifestPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    auto changed = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    auto effective = changed.value(QStringLiteral("effective_config")).toObject();
    effective.insert(QStringLiteral("grid"), QJsonObject{{QStringLiteral("x"), QJsonObject{{QStringLiteral("step"), 3.0}}},
        {QStringLiteral("y"), QJsonObject{{QStringLiteral("step"), 3.0}}}});
    changed.insert(QStringLiteral("effective_config"), effective);
    QVERIFY(Write(manifestPath, QJsonDocument(changed).toJson()));
    ResultDataset positiveControl;
    QVERIFY2(positiveControl.loadRunPackage(path, QStringLiteral("same-id"), &error), qPrintable(error));
    QVERIFY(positiveControl.manifestSha256() != originalSha);
    AnalysisPanel panel(nullptr, QStringLiteral("view"));
    panel.setActiveResult(&admitted, QStringLiteral("state_eta"), original, nullptr, {});
    QVERIFY(panel.selectComparisonLayers({}, {}));
    QSignalSpy finished(&panel, &AnalysisPanel::comparisonFinished);
    panel.compareSelected();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QVERIFY(!finished.front().front().toBool());
    QVERIFY(panel.statusText().contains(QStringLiteral("selected admitted result")));
    QVERIFY(!panel.differenceFrame());
    QCOMPARE(admitted.manifestSha256(), originalSha);
    QCOMPARE(admitted.frame(QStringLiteral("state_eta")), original);
}

void AnalysisPanelTests::mapAndGraphExportsRetainContext()
{
    QTemporaryDir root;
    AnalysisContext context;
    context.runId = QStringLiteral("run-export");
    context.datasetId = QStringLiteral("eta-8.5");
    context.field = QStringLiteral("water_surface_elevation");
    context.units = QStringLiteral("m");
    context.timeSeconds = 8.5;
    QGraphicsScene scene;
    scene.addRect(0, 0, 20, 20, QPen(Qt::blue), QBrush(Qt::blue));
    QGraphicsView view(&scene);
    view.resize(500, 300);
    MapLegend legend(view.viewport());
    legend.setTitle(QStringLiteral("Peak surface"));
    legend.setUnit(QStringLiteral("metres"));
    legend.setRange(3.0, 17.0);
    legend.setScheme(ColorScheme::fromStops({}, {{0.0, qRgb(100, 25, 115)}, {1.0, qRgb(250, 70, 180)}}));
    legend.show();
    view.show();
    QCoreApplication::processEvents();
    QVERIFY(legend.isVisible());
    QString error;
    const QString png = root.filePath(QStringLiteral("map.png"));
    QVERIFY2(AnalysisExport::writeMapPng(png, scene, QRectF(0, 0, 20, 20), QSize(800, 600), {}, context, &error), qPrintable(error));
    QImage read(png);
    QVERIFY(!read.isNull());
    const auto metadata = QJsonDocument::fromJson(read.text(QStringLiteral("AnalysisContext")).toUtf8()).object();
    QCOMPARE(metadata.value(QStringLiteral("run_id")).toString(), context.runId);
    QCOMPARE(metadata.value(QStringLiteral("time_seconds")).toDouble(), 8.5);
    const QString svg = root.filePath(QStringLiteral("map.svg"));
    QVERIFY2(AnalysisExport::writeMapSvg(svg, scene, QRectF(0, 0, 20, 20), {}, context, &error), qPrintable(error));
    QFile svgFile(svg);
    QVERIFY(svgFile.open(QIODevice::ReadOnly));
    const QByteArray svgBytes = svgFile.readAll();
    QXmlStreamReader xml(svgBytes);
    QString description;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == QStringLiteral("desc")) description = xml.readElementText();
    }
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    const auto svgContext = QJsonDocument::fromJson(description.toUtf8()).object();
    QCOMPARE(svgContext.value(QStringLiteral("run_id")).toString(), context.runId);
    QCOMPARE(svgContext.value(QStringLiteral("time_seconds")).toDouble(), 8.5);
    QVERIFY(svgBytes.contains("Peak surface"));
    QVERIFY(svgBytes.contains("metres"));
    QVERIFY(svgBytes.contains("<image")); // The visible legend's colour bar is rasterized.
    const QVector<AnalysisCurve> curves{{QStringLiteral("A"), {{1.25, 2}, {8.5, 3}}, Qt::blue}};
    QVERIFY2(AnalysisExport::writeGraphPdf(root.filePath(QStringLiteral("profile.pdf")), curves,
        QStringLiteral("time"), QStringLiteral("s"), context, &error), qPrintable(error));
    QFile pdf(root.filePath(QStringLiteral("profile.pdf")));
    QVERIFY(pdf.open(QIODevice::ReadOnly));
    QVERIFY(pdf.read(5) == QByteArray("%PDF-"));
}

void AnalysisPanelTests::indexedSequenceAndCancellationAreAtomic()
{
    QTemporaryDir root;
    const QString sequence = root.filePath(QStringLiteral("sequence"));
    const QVector<AnimationExportFrame> frames{{QStringLiteral("first"), 1.25}, {QStringLiteral("last"), 8.5}};
    AnalysisContext context;
    context.runId = QStringLiteral("series");
    context.field = QStringLiteral("eta");
    context.units = QStringLiteral("m");
    QString error;
    const auto renderer = [](const AnimationExportFrame&, QImage* image, QString*) {
        *image = QImage(640, 300, QImage::Format_RGB32);
        image->fill(Qt::blue);
        return true;
    };
    QVERIFY2(AnalysisExport::writeAnimationSequence(sequence, frames, context, renderer, {}, &error), qPrintable(error));
    QFile manifest(QDir(sequence).filePath(QStringLiteral("manifest.json")));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    const auto index = QJsonDocument::fromJson(manifest.readAll()).object().value(QStringLiteral("frames")).toArray();
    QCOMPARE(index.size(), qsizetype(2));
    QCOMPARE(index.at(0).toObject().value(QStringLiteral("time_seconds")).toDouble(), 1.25);
    QCOMPARE(index.at(1).toObject().value(QStringLiteral("time_seconds")).toDouble(), 8.5);
    QImage last(QDir(sequence).filePath(index.at(1).toObject().value(QStringLiteral("file")).toString()));
    const auto imageContext = QJsonDocument::fromJson(last.text(QStringLiteral("AnalysisContext")).toUtf8()).object();
    QCOMPARE(imageContext.value(QStringLiteral("dataset_id")).toString(), QStringLiteral("last"));
    QCOMPARE(imageContext.value(QStringLiteral("time_seconds")).toDouble(), 8.5);
    const QString canceled = root.filePath(QStringLiteral("canceled"));
    int count = 0;
    QVERIFY(!AnalysisExport::writeAnimationSequence(canceled, frames, context,
        [&](const AnimationExportFrame& frame, QImage* image, QString* outputError) {
            ++count;
            return renderer(frame, image, outputError);
        }, [&] { return count == 1; }, &error));
    QVERIFY(!QFileInfo::exists(canceled));
    QVERIFY(!AnalysisExport::writeAnimationSequence(sequence, frames, context, renderer, {}, &error));
    QVERIFY(QFileInfo::exists(manifest.fileName()));
}

void AnalysisPanelTests::physicalProfileUsesOwnedMetricRoot()
{
    QTemporaryDir root;
    const auto path = Package(root.path(), "metric"); QVERIFY(!path.isEmpty());
    const auto manifestPath = QDir(path).filePath("run_manifest.json"), indexPath = QDir(path).filePath("results/index.v1");
    auto manifest = QJsonDocument::fromJson(Read(manifestPath)).object();
    auto index = Read(indexPath); index.replace("local_cartesian_unspecified", "LOCAL_METRES");
    index.replace("simulation_input_unspecified", "MSL"); QVERIFY(Write(indexPath, index));
    auto artifacts = manifest.value("artifacts").toArray();
    for (qsizetype i = 0; i < artifacts.size(); ++i) {
        auto artifact = artifacts.at(i).toObject();
        if (artifact.value("id") == QJsonValue("result_index")) {
            artifact.insert("sha256", Hash(index)); artifact.insert("size_bytes", index.size()); artifacts[i] = artifact;
        }
    }
    std::array<double, 4> depth{10, 10, 10, 10}; std::array<std::uint8_t, 4> valid{1, 1, 1, 1};
    nsktsh_solver_grid_v1 grid{}; grid.struct_size = static_cast<uint32_t>(sizeof(grid)); grid.parent_index = -1;
    grid.rows = grid.columns = 2; grid.xll_corner = 100; grid.yll_corner = 200; grid.spacing_x = 3; grid.spacing_y = 4;
    grid.depth = depth.data(); grid.valid = valid.data(); grid.value_count = 4;
    SolverGridProvenance provenance; QString error;
    QVERIFY2(SolverGridProvenance::write(path, grid, "LOCAL_METRES", "MSL", artifacts, provenance, &error), qPrintable(error));
    manifest.insert("artifacts", artifacts); QVERIFY(Write(manifestPath, QJsonDocument(manifest).toJson()));
    ResultDataset dataset; QVERIFY2(dataset.loadRunPackage(path, "metric", &error), qPrintable(error));
    AnalysisPanel panel(nullptr, "view"); panel.setActiveResult(&dataset, "state_eta", dataset.frame("state_eta"), nullptr, {});
    panel.setProfilePolyline({{0, 0}, {1, 1}});
    QVERIFY2(panel.calculateProfile(&error), qPrintable(error));
    QCOMPARE(panel.curves().first().points.last().x(), 5.0); QCOMPARE(panel.analysisContext().distanceUnits, QStringLiteral("m"));
    QVERIFY(panel.statusText().contains("Verified metric"));
    QCOMPARE(panel.analysisContext().sourceManifestSha256, dataset.manifestSha256());
    QVERIFY(!panel.analysisContext().recipe.isEmpty());
    QVERIFY(panel.selectComparisonLayers({}, {})); QSignalSpy compared(&panel, &AnalysisPanel::comparisonFinished);
    panel.compareSelected(); QTRY_COMPARE_WITH_TIMEOUT(compared.size(), 1, 5000);
    QVERIFY2(compared.first().first().toBool(), qPrintable(panel.statusText())); QVERIFY(panel.comparisonNorms());
    QCOMPARE(panel.comparisonNorms()->areaUnits, QStringLiteral("m2")); QCOMPARE(panel.comparisonNorms()->supportArea, 48.0);
    QCOMPARE(panel.comparisonNorms()->rms, 0.0);
    const auto report = root.filePath("metric-report.json"); QVERIFY2(panel.exportComparisonReport(report, &error), qPrintable(error));
    const auto exported = QJsonDocument::fromJson(Read(report)).object().value("context").toObject();
    QCOMPARE(exported.value("source_manifest_sha256").toString(), dataset.manifestSha256());
    QCOMPARE(exported.value("comparison_norms").toObject().value("area_units").toString(), QStringLiteral("m2"));
    QCOMPARE(exported.value("comparison_norms").toObject().value("cell_area").toDouble(), 12.0);
    QCOMPARE(exported.value("profile_grid_geometry").toObject().value("row_step").toDouble(), -4.0);
    const auto retained = Read(report); panel.setActiveResult(nullptr, {}, {}, nullptr, {});
    QVERIFY(!panel.comparisonNorms()); QVERIFY(!panel.exportComparisonReport(report, &error)); QCOMPARE(Read(report), retained);
}

void AnalysisPanelTests::recipeSaveOpenUndoAndStrictOptionalCodec()
{
    QTemporaryDir directory; Project project; const auto viewId = project.views().front().id; QString error;
    WorkspaceAnalysisRecipe recipe; recipe.sampleCount = 37; recipe.interpolation = "bilinear";
    recipe.profilePolyline = {{0.25, 0.5}, {4, 5}}; recipe.sourceA = {"removed-source", "state_eta"};
    QVERIFY2(project.setAnalysisRecipe(viewId, recipe, &error), qPrintable(error)); QVERIFY(project.isDirty());
    auto changed = recipe; changed.sampleCount = 101; QVERIFY(project.setAnalysisRecipe(viewId, changed, &error));
    QVERIFY(project.undo()); QVERIFY(project.view(viewId)->analysisRecipe == recipe);
    QVERIFY(project.redo()); QVERIFY(project.view(viewId)->analysisRecipe == changed);
    const auto path = directory.filePath("analysis.tsunamiproj"); QVERIFY2(project.saveProject(path, &error), qPrintable(error));
    Project reopened; QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QVERIFY(reopened.view(viewId)->analysisRecipe == changed);
    AnalysisPanel restored(&reopened, viewId);
    QCOMPARE(restored.findChild<QSpinBox*>("analysisSampleCount")->value(), 101);
    QCOMPARE(restored.profilePolyline(), changed.profilePolyline); QVERIFY(restored.statusText().contains("without calculation"));
    QVERIFY(!restored.hasPendingRecipe()); QVERIFY(!restored.differenceFrame()); QVERIFY(restored.curves().isEmpty());
    auto json = QJsonDocument::fromJson(project.document().encode()).object(); auto views = json.value("views").toArray();
    auto first = views.first().toObject(); first.remove("analysis_recipe"); views[0] = first; json.insert("views", views);
    WorkspaceDocument decoded; QVERIFY2(WorkspaceDocument::decode(QJsonDocument(json).toJson(), &decoded, nullptr, &error), qPrintable(error));
    QVERIFY(!decoded.views().first().analysisRecipe); QCOMPARE(decoded.views().first().profilePolyline, changed.profilePolyline);
    const auto unchanged = decoded.encode();
    auto invalid = changed.toJson(); invalid.insert("sample_count", 2.5); first.insert("analysis_recipe", invalid); views[0] = first; json.insert("views", views);
    QVERIFY(!WorkspaceDocument::decode(QJsonDocument(json).toJson(), &decoded, nullptr, &error)); QCOMPARE(decoded.encode(), unchanged);
    invalid = changed.toJson(); invalid.insert("unexpected", true); first.insert("analysis_recipe", invalid); views[0] = first; json.insert("views", views);
    QVERIFY(!WorkspaceDocument::decode(QJsonDocument(json).toJson(), &decoded, nullptr, &error)); QCOMPARE(decoded.encode(), unchanged);
}

void AnalysisPanelTests::recipeConflictResetAndRemovedLayerAreExplicit()
{
    Project project; const auto viewId = project.views().first().id;
    AnalysisPanel first(&project, viewId), second(&project, viewId);
    auto* text = first.findChild<QPlainTextEdit*>("analysisPolyline");
    text->setPlainText("0,0\n1,1"); QVERIFY(first.hasPendingRecipe());
    second.findChild<QSpinBox*>("analysisSampleCount")->setValue(246);
    QString error; QVERIFY(!first.commitPendingRecipe(&error)); QVERIFY(error.contains("shared"));
    QCOMPARE(text->toPlainText(), QStringLiteral("0,0\n1,1")); first.restoreRecipe(); QVERIFY(!first.hasPendingRecipe());
    text->setPlainText("unfinished"); const auto shared = project.view(viewId)->analysisRecipe;
    project.setName("Unrelated change"); auto camera = project.view(viewId)->camera; camera.centerX += 3;
    QVERIFY(project.setViewCamera(viewId, camera)); QCOMPARE(text->toPlainText(), QStringLiteral("unfinished"));
    QVERIFY(!first.commitPendingRecipe(&error)); QVERIFY(project.view(viewId)->analysisRecipe == shared);
    first.restoreRecipe();
    WorkspaceLayerData layer; layer.id = "analysis-source"; layer.name = "Saved result"; layer.kind = WorkspaceLayerKind::ResultField;
    layer.sourcePath = QDir::current().filePath("missing-analysis-result"); layer.datasetId = "state_eta";
    QVERIFY(project.upsertLayer(layer, &error));
    WorkspaceAnalysisRecipe recipe; recipe.sampleCount = 246; recipe.sourceA = {layer.id, layer.datasetId};
    QSignalSpy loads(&project, &Project::resultPackageProgress);
    QVERIFY(project.setAnalysisRecipe(viewId, recipe, &error));
    QVERIFY(project.removeLayer(layer.id, &error)); QCOMPARE(loads.size(), 0);
    QCOMPARE(project.view(viewId)->analysisRecipe->sourceA.layerId, layer.id); QVERIFY(first.statusText().contains("removed"));
    first.resetRecipe(); QCOMPARE(project.view(viewId)->analysisRecipe->sampleCount, 200);
    QVERIFY(project.view(viewId)->analysisRecipe->sourceA.layerId.isEmpty());
    QVERIFY(project.undo()); QCOMPARE(project.view(viewId)->analysisRecipe->sourceA.layerId, layer.id);
    QCOMPARE(first.findChild<QSpinBox*>("analysisSampleCount")->value(), 246);
}

void AnalysisPanelTests::activeSourcesFollowMapWhilePersistedAndExplicitSourcesStayExact()
{
    QTemporaryDir directory;
    const QString package = Package(directory.path(), "active-source");
    QVERIFY(!package.isEmpty());
    Project project;
    QString error;
    auto* dataset = project.resultDatasetForPath(package, &error);
    QVERIFY2(dataset, qPrintable(error));
    const QString etaLayer = project.addResultLayer("Eta", package, "state_eta");
    const QString bathLayer = project.addResultLayer("Bathymetry", package, "coastal_bathymetry");
    QVERIFY(!etaLayer.isEmpty() && !bathLayer.isEmpty());
    const auto viewId = project.views().front().id;
    AnalysisPanel panel(&project, viewId);
    auto* sourceA = panel.findChild<QComboBox*>("analysisSourceA");
    auto* sourceB = panel.findChild<QComboBox*>("analysisSourceB");
    QVERIFY(sourceA && sourceB);
    panel.setActiveResult(dataset, "state_eta", dataset->frame("state_eta"), nullptr, {});
    panel.setProfilePolyline({{0, 0}, {1, 1}});
    QVERIFY2(panel.calculateProfile(&error), qPrintable(error));
    QCOMPARE(panel.curves().first().points.first().y(), 1.0);
    QCOMPARE(sourceA->currentData().toString(), QStringLiteral("@active"));
    QVERIFY(project.view(viewId)->analysisRecipe);
    QCOMPARE(project.view(viewId)->analysisRecipe->sourceA.layerId, etaLayer);
    QCOMPARE(project.view(viewId)->analysisRecipe->sourceA.datasetId, QStringLiteral("state_eta"));

    panel.setActiveResult(dataset, "coastal_bathymetry", dataset->frame("coastal_bathymetry"), nullptr, {});
    QVERIFY(panel.curves().isEmpty());
    QVERIFY2(panel.calculateProfile(&error), qPrintable(error));
    QCOMPARE(panel.curves().first().points.first().y(), 10.0);
    QCOMPARE(panel.curves().first().points.last().y(), 10.0);
    QCOMPARE(panel.analysisContext().datasetId, QStringLiteral("coastal_bathymetry"));
    QCOMPARE(project.view(viewId)->analysisRecipe->sourceA.layerId, bathLayer);
    QCOMPARE(project.view(viewId)->analysisRecipe->sourceA.datasetId, QStringLiteral("coastal_bathymetry"));
    QCOMPARE(sourceA->currentData().toString(), QStringLiteral("@active"));
    project.setName("Unrelated change");
    QCOMPARE(sourceA->currentData().toString(), QStringLiteral("@active"));

    // Both dynamic ports keep following the map while the saved recipe owns
    // exact source identities suitable for a later explicit restoration.
    QVERIFY(panel.selectComparisonLayers({}, {}));
    QCOMPARE(sourceB->currentData().toString(), QStringLiteral("@active"));
    panel.setActiveResult(dataset, "state_eta", dataset->frame("state_eta"), nullptr, {});
    QVERIFY2(panel.calculateProfile(&error), qPrintable(error));
    QCOMPARE(panel.curves().first().points.first().y(), 1.0);
    QCOMPARE(sourceA->currentData().toString(), QStringLiteral("@active"));
    QCOMPARE(sourceB->currentData().toString(), QStringLiteral("@active"));
    QCOMPARE(project.view(viewId)->analysisRecipe->sourceB.layerId, etaLayer);
    QCOMPARE(project.view(viewId)->analysisRecipe->sourceB.datasetId, QStringLiteral("state_eta"));

    const QString pinned = QStringLiteral("@frame:") + etaLayer + QChar(0x1f) + QStringLiteral("state_eta");
    sourceA->setCurrentIndex(sourceA->findData(etaLayer));
    QCOMPARE(sourceA->currentData().toString(), pinned);
    panel.setActiveResult(dataset, "coastal_bathymetry", dataset->frame("coastal_bathymetry"), nullptr, {});
    QVERIFY2(panel.calculateProfile(&error), qPrintable(error));
    QCOMPARE(panel.curves().first().points.first().y(), 1.0);
    QCOMPARE(sourceA->currentData().toString(), pinned);

    AnalysisPanel restored(&project, viewId);
    QVERIFY(restored.curves().isEmpty());
    restored.setActiveResult(dataset, "coastal_bathymetry", dataset->frame("coastal_bathymetry"), nullptr, {});
    QCOMPARE(restored.findChild<QComboBox*>("analysisSourceA")->currentData().toString(), pinned);
    QVERIFY2(restored.calculateProfile(&error), qPrintable(error));
    QCOMPARE(restored.curves().first().points.first().y(), 1.0);
}

void AnalysisPanelTests::narrowDockLayoutFitsLongSourcesAndPlotPixmaps()
{
    QTemporaryDir root; const auto path = Package(root.path(), "narrow");
    ResultDataset dataset; QString error;
    QVERIFY2(dataset.loadRunPackage(path, "narrow", &error), qPrintable(error));
    QScrollArea scroll; scroll.setWidgetResizable(true); scroll.resize(480, 700);
    auto* panel = new AnalysisPanel(nullptr, "view"); panel->setFont(QFont("Segoe UI", 9));
    scroll.setWidget(panel);
    panel->setActiveResult(&dataset, "state_eta", dataset.frame("state_eta"), nullptr, {});
    panel->setProfilePolyline({{0, 0}, {1, 1}}); QVERIFY2(panel->calculateProfile(&error), qPrintable(error));
    auto* a = panel->findChild<QComboBox*>("analysisSourceA"); auto* b = panel->findChild<QComboBox*>("analysisSourceB");
    QVERIFY(a && b);
    a->addItem(QStringLiteral("A long immutable result identity ").repeated(50));
    b->addItem(QStringLiteral("Another long reference identity ").repeated(50));
    auto* loads = panel->findChild<QComboBox*>("buildingLoadObject"); QVERIFY(loads);
    loads->addItem(QStringLiteral("Long building name and immutable identifier ").repeated(50));
    auto* forcePlot = panel->findChild<QLabel*>("buildingLoadForcePlot"); QVERIFY(forcePlot);
    QPixmap oversized(1600, 300); oversized.fill(Qt::white); forcePlot->setPixmap(oversized); forcePlot->show();
    auto* status = panel->findChild<QLabel*>("analysisStatus"); QVERIFY(status);
    status->setText(QStringLiteral("Analysis provenance ") + QString(512, QLatin1Char('a')));
    scroll.show(); QCoreApplication::processEvents();
    QTRY_COMPARE(scroll.horizontalScrollBar()->maximum(), 0);
    QVERIFY(panel->width() <= scroll.viewport()->width());
    QVERIFY(b->geometry().top() > a->geometry().top());
    QVERIFY(panel->findChild<QSpinBox*>("analysisSampleCount")->geometry().top() >
        panel->findChild<QComboBox*>("analysisInterpolation")->geometry().top());
    for (auto* button : panel->findChildren<QPushButton*>()) {
        if (!button->isVisible()) continue;
        const auto point = button->mapTo(panel, QPoint());
        QVERIFY2(point.x() >= 0 && point.x() + button->width() <= panel->width(), qPrintable(button->text()));
    }
    auto* preview = panel->findChild<QLabel*>("analysisPreview"); QVERIFY(preview);
    QVERIFY(!preview->pixmap().isNull()); QVERIFY(preview->pixmap().width() <= preview->contentsRect().width());
}

QTEST_MAIN(AnalysisPanelTests)
#include "AnalysisPanelTests.moc"
