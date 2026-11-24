#include "solver/SolverResultPackage.h"
#include "model/GaugeSeries.h"
#include "model/NativeResultIndex.h"
#include "model/PreparedResultGeometry.h"
#include "model/ResultDataset.h"
#include "model/SolverGridProvenance.h"
#include "model/TerminalRunManifest.h"

#include <QDir>
#include <QDirIterator>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <array>
#include <limits>
#include <string_view>
#include <vector>

namespace {
constexpr quint64 Eta = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
constexpr quint64 U = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X);
constexpr quint64 V = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y);

struct Input {
    std::array<double, 4> depth{10, 20, 30, 40};
    std::array<uint8_t, 4> valid{1, 1, 1, 1};
    std::array<double, 4> values{1, 2, 3, 4};
    nsktsh_solver_grid_v1 root{};
    nsktsh_solver_gauge_point_v2 point{};
    nsktsh_solver_input_v2 input{};
    Input()
    {
        root.struct_size = static_cast<uint32_t>(sizeof(root)); root.parent_index = -1; root.id = {"root", 4};
        root.rows = 2; root.columns = 2; root.spacing_x = 2; root.spacing_y = 1;
        root.depth = depth.data(); root.valid = valid.data(); root.value_count = depth.size();
        point.struct_size = static_cast<uint32_t>(sizeof(point)); point.id = {"g1", 2}; point.x_m = 1; point.y_m = 1.5;
        input.abi_version = NSKTSH_SOLVER_ABI_V2; input.struct_size = static_cast<uint32_t>(sizeof(input));
        input.base.abi_version = NSKTSH_SOLVER_ABI_V1; input.base.struct_size = static_cast<uint32_t>(sizeof(input.base));
        input.base.grids = &root; input.base.grid_count = 1; input.base.settings_json = {"{}", 2};
        input.base.steps = 2; input.base.step_seconds = 0.25; input.base.snapshot_interval_steps = 1;
        input.gauges.struct_size = static_cast<uint32_t>(sizeof(input.gauges)); input.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
        input.native_output.struct_size = static_cast<uint32_t>(sizeof(input.native_output));
        input.raster_quantity_mask = Eta;
        input.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    }
    void enableGauges(quint64 interval)
    {
        input.gauges.points = &point; input.gauges.point_count = 1; input.gauges.sample_interval_steps = interval;
        input.required_capabilities |= NSKTSH_SOLVER_CAP_GAUGE_OUTPUT;
    }
    void enableNative()
    {
        input.native_output.quantity_mask = Eta;
        input.native_output.basis_mask = NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P1);
        input.native_output.allow_dynamic_mesh = 1; input.required_capabilities |= NSKTSH_SOLVER_CAP_NATIVE_OUTPUT;
    }
    nsktsh_solver_frame_v1 frame(quint64 step, const char* quantity = "water_surface_elevation", uint64_t quantitySize = 23)
    {
        nsktsh_solver_frame_v1 result{};
        result.struct_size = static_cast<uint32_t>(sizeof(result)); result.quantity = {quantity, quantitySize};
        result.units = {quantity == std::string_view("water_surface_elevation") ? "m" : "m/s", quantity == std::string_view("water_surface_elevation") ? 1U : 3U};
        result.timestep = step; result.time_seconds = static_cast<double>(step) * input.base.step_seconds;
        result.rows = root.rows; result.columns = root.columns; result.values = values.data(); result.value_count = values.size();
        return result;
    }
};

QString Destination(const QTemporaryDir& root, const QString& id)
{ return root.filePath("runs/" + id); }
QStringList Staging(const QTemporaryDir& root)
{ return QDir(root.filePath("runs")).entryList({".solver-run-*"}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot); }
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }

bool Gauge(SolverResultPackage& package, quint64 step, double value, double dt, QString* error)
{
    nsktsh_solver_gauge_sample_v2 sample{};
    sample.struct_size = static_cast<uint32_t>(sizeof(sample)); sample.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
    sample.completed_step = step; sample.time_seconds = static_cast<double>(step) * dt; sample.values = &value; sample.value_count = 1;
    return package.appendGauge(sample, error);
}

struct Geometry {
    std::array<double, 8> xy{0, 0, 4, 0, 4, 2, 0, 2};
    std::array<double, 4> depth{1, 2, 3, 4};
    std::array<uint64_t, 6> triangles{0, 1, 2, 0, 2, 3};
    std::array<uint64_t, 8> edges{0, 1, 1, 2, 2, 3, 3, 0};
    std::array<uint32_t, 4> tags{1, 2, 3, 4};
    nsktsh_solver_geometry_v2 geometry{};
    Geometry()
    {
        geometry.struct_size = static_cast<uint32_t>(sizeof(geometry)); geometry.xy = xy.data(); geometry.node_depth = depth.data();
        geometry.node_count = depth.size(); geometry.triangles = triangles.data(); geometry.triangle_count = triangles.size() / 3;
        geometry.boundary_edges = edges.data(); geometry.boundary_tags = tags.data(); geometry.boundary_edge_count = tags.size();
    }
};
}

class SolverResultPackageV2Tests final : public QObject
{
    Q_OBJECT
private slots:
    void finalOnlyRastersKeepIndependentGaugeCadenceAndStaticBathymetry();
    void nonSquareNativeMeshProjectsAndRetainsOwnedFields();
    void incompleteStreamsNeverPublish_data();
    void incompleteStreamsNeverPublish();
    void ignoredCallbackRejectionIsLatched();
    void sharedBudgetAndCancellationRemoveUnpublishedStreams();
    void versionOneStillRequiresEveryEtaSample();
    void versionOneHonorsHostBathymetryAndNormalizesTypedRequest();
    void versionOnePreservesArbitraryQuantitiesAndOptionalFields();
    void versionOneRejectsPartialCustomSeries();
    void longHorizonDoesNotRelaxEarlySampleTime();
    void requestedBathymetryMustMatchHostInput();
};

void SolverResultPackageV2Tests::finalOnlyRastersKeepIndependentGaugeCadenceAndStaticBathymetry()
{
    QTemporaryDir root; Input source; QString error;
    source.input.base.steps = 5; source.input.base.snapshot_interval_steps = 0; source.enableGauges(2);
    const QString destination = Destination(root, "gauges-and-final");
    SolverResultPackage package(destination, "gauges-and-final", "fixture", "1.0.0", "local_cartesian_unspecified", "MSL",
        source.input, NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE, 1024 * 1024, 1024 * 1024, {});
    QVERIFY2(package.begin(&error), qPrintable(error));
    for (quint64 step : {quint64{0}, quint64{2}, quint64{4}, quint64{5}})
        QVERIFY2(Gauge(package, step, 1000 + 2 * static_cast<double>(step), source.input.base.step_seconds, &error), qPrintable(error));
    QVERIFY(package.appendFrame(source.frame(5), &error));
    const QJsonObject settings{{"solver_output", QJsonObject{{"save_bathymetry", true}}}};
    QVERIFY2(package.finish(settings, &error), qPrintable(error));
    const auto manifest = TerminalRunManifest::load(destination, "gauges-and-final");
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    GaugeSeries gauges; QVERIFY2(gauges.load(manifest, &error), qPrintable(error));
    QCOMPARE(gauges.completedSteps(), QList<quint64>({0, 2, 4, 5}));
    QCOMPARE(gauges.etaValues("g1"), QList<double>({1000, 1004, 1008, 1010}));
    ResultDataset result; QVERIFY2(result.loadRunPackage(destination, "gauges-and-final", &error), qPrintable(error));
    QCOMPARE(result.timesteps(), QList<int>({5})); QCOMPARE(result.datasetCount(), 2);
    QString bathymetry;
    for (const auto& id : result.datasetIds())
        if (result.datasetMetadata(id)->datasetType == "bathymetry_depth") bathymetry = id;
    QVERIFY(!bathymetry.isEmpty()); QCOMPARE(result.frame(bathymetry)->values, std::vector<double>({10, 20, 30, 40}));
    SolverGridProvenance provenance; QVERIFY(SolverGridProvenance::load(manifest, provenance, &error)); QVERIFY(provenance.isValid());
    const auto effective = QJsonDocument::fromJson(Read(QDir(destination).filePath("run_manifest.json"))).object().value("effective_config").toObject().value("solver_output").toObject();
    QCOMPARE(effective.value("steps").toString(), QStringLiteral("5"));
    QCOMPARE(effective.value("gauge_request").toObject().value("evaluation_method").toInt(), int(NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE));
    QVERIFY(Staging(root).isEmpty());
}

void SolverResultPackageV2Tests::nonSquareNativeMeshProjectsAndRetainsOwnedFields()
{
    QTemporaryDir root; Input source; source.enableNative(); source.enableGauges(1); Geometry mesh; QString error;
    const QString destination = Destination(root, "native-mesh");
    SolverResultPackage package(destination, "native-mesh", "fixture", "1.0.0", "local_cartesian_unspecified", "MSL",
        source.input, NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE, 1024 * 1024, 1024 * 1024, {});
    QVERIFY2(package.begin(&error), qPrintable(error));
    QVERIFY2(package.appendGeometry(mesh.geometry, &error), qPrintable(error));
    for (quint64 step = 0; step <= source.input.base.steps; ++step) {
        std::array<double, 6> values{0, 4, 8, 100, 108, 104};
        for (auto& value : values) value += static_cast<double>(step);
        nsktsh_solver_native_field_v2 field{};
        field.struct_size = static_cast<uint32_t>(sizeof(field)); field.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
        field.completed_step = step; field.time_seconds = static_cast<double>(step) * source.input.base.step_seconds;
        field.basis = NSKTSH_SOLVER_BASIS_TRIANGLE_P1; field.element_count = 2; field.dofs_per_element = 3;
        field.values = values.data(); field.value_count = values.size();
        QVERIFY2(package.appendNativeField(field, &error), qPrintable(error));
        QVERIFY2(Gauge(package, step, 104 + static_cast<double>(step), source.input.base.step_seconds, &error), qPrintable(error));
        values.fill(9999); // Callback memory may be reused immediately.
    }
    mesh.xy.fill(9999); mesh.depth.fill(9999);
    QVERIFY2(package.finish({}, &error), qPrintable(error));
    ResultDataset result; QVERIFY2(result.loadRunPackage(destination, "native-mesh", &error), qPrintable(error));
    GaugeSeries gauges; QVERIFY2(gauges.loadRunPackage(destination, "native-mesh", &error), qPrintable(error));
    QCOMPARE(gauges.etaValues("g1"), QList<double>({104, 105, 106}));
    QCOMPARE(result.timesteps(), QList<int>({0, 1, 2}));
    QCOMPARE(result.frame(0)->values, std::vector<double>({104, 6, 2, 4}));
    QCOMPARE(result.frame(2)->values, std::vector<double>({106, 8, 4, 6}));
    const auto geometry = result.preparedGeometry(); QVERIFY(geometry);
    QCOMPARE(geometry->spacingX(), 2.0); QCOMPARE(geometry->spacingY(), 1.0);
    const auto native = result.nativeResults(); QVERIFY(native); QCOMPARE(native->epochs().size(), qsizetype{1}); QCOMPARE(native->fields().size(), qsizetype{3});
    std::vector<double> original; QVERIFY2(native->readField(0, original, &error), qPrintable(error));
    QCOMPARE(original, std::vector<double>({0, 4, 8, 100, 108, 104}));
    std::vector<double> projected; QVERIFY(native->projectField(0, projected, &error)); QCOMPARE(projected, result.frame(0)->values);
    QVERIFY(Staging(root).isEmpty());
}

void SolverResultPackageV2Tests::incompleteStreamsNeverPublish_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"missing-raster-final", "missing-velocity", "missing-gauge-final", "missing-native-final", "native-raster-bypass"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}

void SolverResultPackageV2Tests::incompleteStreamsNeverPublish()
{
    QFETCH(QString, fault);
    QTemporaryDir root; Input source; QString error;
    if (fault == "missing-velocity") source.input.raster_quantity_mask = Eta | U | V;
    if (fault == "missing-gauge-final") source.enableGauges(1);
    if (fault.startsWith("native") || fault == "missing-native-final") source.enableNative();
    const QString destination = Destination(root, "incomplete");
    {
        SolverResultPackage package(destination, "incomplete", "fixture", "1.0.0", "local", "MSL", source.input,
            NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE, 1024 * 1024, 1024 * 1024, {});
        QVERIFY2(package.begin(&error), qPrintable(error));
        if (fault == "native-raster-bypass") QVERIFY(!package.appendFrame(source.frame(0), &error));
        else if (fault == "missing-native-final") {
            Geometry mesh; QVERIFY(package.appendGeometry(mesh.geometry, &error));
            std::array<double, 6> values{};
            nsktsh_solver_native_field_v2 field{}; field.struct_size = static_cast<uint32_t>(sizeof(field)); field.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
            field.basis = NSKTSH_SOLVER_BASIS_TRIANGLE_P1; field.element_count = 2; field.dofs_per_element = 3; field.values = values.data(); field.value_count = values.size();
            QVERIFY(package.appendNativeField(field, &error));
        } else {
            for (quint64 step = 0; step <= source.input.base.steps; ++step) {
                if (fault == "missing-raster-final" && step == source.input.base.steps) break;
                QVERIFY(package.appendFrame(source.frame(step), &error));
            }
            if (fault == "missing-gauge-final") QVERIFY(Gauge(package, 0, 1, source.input.base.step_seconds, &error));
        }
        QVERIFY(!package.finish({}, &error)); QVERIFY(!error.isEmpty());
    }
    QVERIFY(!QFileInfo::exists(destination)); QVERIFY(Staging(root).isEmpty());
}

void SolverResultPackageV2Tests::ignoredCallbackRejectionIsLatched()
{
    for (const auto* fault : {"cadence", "gauge", "geometry", "native"}) {
        QTemporaryDir root; Input source; source.input.base.snapshot_interval_steps = 2; QString error;
        const QString destination = Destination(root, "rejection");
        SolverResultPackage package(destination, "rejection", "fixture", "1.0.0", "local", "MSL", source.input,
            NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE, 1024 * 1024, 1024 * 1024, {});
        QVERIFY(package.begin(&error)); QVERIFY(package.appendFrame(source.frame(0), &error));
        if (std::string_view(fault) == "cadence") { QVERIFY(!package.appendFrame(source.frame(1), &error)); QVERIFY(error.contains("cadence")); }
        else if (std::string_view(fault) == "gauge") QVERIFY(!Gauge(package, 0, 1, source.input.base.step_seconds, &error));
        else if (std::string_view(fault) == "geometry") { Geometry mesh; QVERIFY(!package.appendGeometry(mesh.geometry, &error)); }
        else { const nsktsh_solver_native_field_v2 field{}; QVERIFY(!package.appendNativeField(field, &error)); }
        QVERIFY(!package.appendFrame(source.frame(2), &error)); QVERIFY(!package.finish({}, &error));
        QVERIFY(!QFileInfo::exists(destination));
    }
}

void SolverResultPackageV2Tests::sharedBudgetAndCancellationRemoveUnpublishedStreams()
{
    QTemporaryDir root; Input source; source.input.base.steps = 100; source.input.base.snapshot_interval_steps = 0; source.enableGauges(1);
    QString error; const QString destination = Destination(root, "bounded");
    {
        SolverResultPackage package(destination, "bounded", "fixture", "1.0.0", "local", "MSL", source.input,
            NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE, 1024 * 1024, 256, {});
        QVERIFY2(package.begin(&error), qPrintable(error));
        bool rejected = false;
        for (quint64 step = 0; step <= source.input.base.steps; ++step)
            if (!Gauge(package, step, 1000 + static_cast<double>(step), source.input.base.step_seconds, &error)) { rejected = true; break; }
        QVERIFY(rejected); QVERIFY(error.contains("byte") || error.contains("limit"));
        quint64 physicalBytes = 0;
        QDirIterator files(root.filePath("runs"), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (files.hasNext()) { files.next(); physicalBytes += static_cast<quint64>(files.fileInfo().size()); }
        QVERIFY(physicalBytes <= 256); QVERIFY(!package.finish({}, &error));
    }
    QVERIFY(!QFileInfo::exists(destination)); QVERIFY(Staging(root).isEmpty());
    source.input.base.steps = 1;
    bool stop = false;
    const LoadControl control{[&] { return stop; }, {}};
    const QString cancelled = Destination(root, "cancelled");
    {
        SolverResultPackage package(cancelled, "cancelled", "fixture", "1.0.0", "local", "MSL", source.input,
            NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE, 1024 * 1024, 1024 * 1024, control);
        QVERIFY(package.begin(&error)); QVERIFY(Gauge(package, 0, 1, source.input.base.step_seconds, &error)); stop = true;
        QVERIFY(!Gauge(package, 1, 2, source.input.base.step_seconds, &error)); QVERIFY(!package.finish({}, &error));
    }
    QVERIFY(!QFileInfo::exists(cancelled)); QVERIFY(Staging(root).isEmpty());
}

void SolverResultPackageV2Tests::versionOneStillRequiresEveryEtaSample()
{
    QTemporaryDir root; Input source; QString error;
    const QString destination = Destination(root, "v1-incomplete");
    {
        SolverResultPackage package(destination, "v1-incomplete", "fixture", "1.0.0", "local", "MSL", source.input.base,
            1024 * 1024, 1024 * 1024, {});
        QVERIFY(package.begin(&error)); QVERIFY(package.appendFrame(source.frame(0), &error));
        QVERIFY(!package.finish({}, &error)); QVERIFY(error.contains("every requested"));
    }
    QVERIFY(!QFileInfo::exists(destination)); QVERIFY(Staging(root).isEmpty());
}

void SolverResultPackageV2Tests::versionOneHonorsHostBathymetryAndNormalizesTypedRequest()
{
    QTemporaryDir root; Input source; QString error;
    const QString destination = Destination(root, "v1-host-bathymetry");
    SolverResultPackage package(destination, "v1-host-bathymetry", "fixture", "1.0.0", "local", "MSL", source.input.base,
        1024 * 1024, 1024 * 1024, {});
    QVERIFY(package.begin(&error));
    for (quint64 step = 0; step <= source.input.base.steps; ++step) QVERIFY(package.appendFrame(source.frame(step), &error));
    const QJsonObject settings{{"solver_output", QJsonObject{{"save_bathymetry", true}, {"steps", "999"}, {"snapshot_interval_steps", "99"}}}};
    QVERIFY2(package.finish(settings, &error), qPrintable(error));
    ResultDataset result; QVERIFY2(result.loadRunPackage(destination, "v1-host-bathymetry", &error), qPrintable(error));
    QCOMPARE(result.datasetCount(), 4);
    QString bathymetry;
    for (const auto& id : result.datasetIds()) if (result.datasetMetadata(id)->datasetType == "bathymetry_depth") bathymetry = id;
    QVERIFY(!bathymetry.isEmpty()); QCOMPARE(result.frame(bathymetry)->values, std::vector<double>({10, 20, 30, 40}));
    const auto output = QJsonDocument::fromJson(Read(QDir(destination).filePath("run_manifest.json"))).object().value("effective_config").toObject().value("solver_output").toObject();
    QCOMPARE(output.value("steps").toString(), QStringLiteral("2"));
    QCOMPARE(output.value("snapshot_interval_steps").toString(), QStringLiteral("1"));
    QCOMPARE(output.value("gauge_request").toObject().value("evaluation_method").toInt(-1), 0);
    QCOMPARE(output.value("gauge_request").toObject().value("points").toArray().size(), qsizetype{0});
}

void SolverResultPackageV2Tests::versionOnePreservesArbitraryQuantitiesAndOptionalFields()
{
    for (const auto* primary : {"water_depth", "custom_energy"}) {
        QTemporaryDir root; Input source; QString error;
        const QString destination = Destination(root, "v1-custom");
        SolverResultPackage package(destination, "v1-custom", "fixture", "1.0.0", "local", "MSL", source.input.base,
            1024 * 1024, 1024 * 1024, {});
        QVERIFY(package.begin(&error));
        auto staticField = source.frame(0, "bathymetry_depth", 16); staticField.units = {"m", 1}; staticField.values = source.depth.data();
        QVERIFY2(package.appendFrame(staticField, &error), qPrintable(error));
        const bool energy = std::string_view(primary) == "custom_energy";
        for (quint64 step = 0; step <= source.input.base.steps; ++step) {
            auto frame = source.frame(step, primary, energy ? 13U : 11U); frame.units = {energy ? "J" : "m", 1};
            QVERIFY2(package.appendFrame(frame, &error), qPrintable(error));
        }
        auto diagnostic = source.frame(source.input.base.steps, "custom_diagnostic", 17); diagnostic.units = {"arb", 3};
        QVERIFY(package.appendFrame(diagnostic, &error));
        QVERIFY2(package.finish(QJsonObject{{"solver_output", QJsonObject{{"source", "project"}}}}, &error), qPrintable(error));
        ResultDataset result; QVERIFY2(result.loadRunPackage(destination, "v1-custom", &error), qPrintable(error));
        QCOMPARE(result.datasetCount(), 5);
        QString selected;
        for (const auto& id : result.datasetIds()) {
            const auto metadata = result.datasetMetadata(id);
            if (metadata->datasetType == QLatin1String(primary)) {
                selected = id; QCOMPARE(metadata->units, energy ? QStringLiteral("J") : QStringLiteral("m"));
            }
        }
        QVERIFY(!selected.isEmpty()); QCOMPARE(result.seriesDatasetIds(selected).size(), qsizetype{3});
        const auto output = QJsonDocument::fromJson(Read(QDir(destination).filePath("run_manifest.json"))).object().value("effective_config").toObject().value("solver_output").toObject();
        QCOMPARE(output.value("abi_version").toInt(), 1); QCOMPARE(output.value("raster_quantity_mask").toString(), QStringLiteral("0"));
        QCOMPARE(output.value("legacy_raster_series").toArray().size(), qsizetype{3});
    }
    // A final-only ABI v1 request can use an arbitrary terminal quantity as
    // its primary output without inventing an ETA contract.
    QTemporaryDir root; Input source; source.input.base.snapshot_interval_steps = 0; QString error;
    const QString destination = Destination(root, "v1-terminal-primary");
    SolverResultPackage package(destination, "v1-terminal-primary", "fixture", "1.0.0", "local", "MSL", source.input.base,
        1024 * 1024, 1024 * 1024, {});
    QVERIFY(package.begin(&error));
    auto terminal = source.frame(source.input.base.steps, "custom_energy", 13); terminal.units = {"J", 1};
    QVERIFY(package.appendFrame(terminal, &error));
    QVERIFY2(package.finish(QJsonObject{{"solver_output", QJsonObject{{"source", "project"}}}}, &error), qPrintable(error));
    ResultDataset result; QVERIFY2(result.loadRunPackage(destination, "v1-terminal-primary", &error), qPrintable(error));
}

void SolverResultPackageV2Tests::versionOneRejectsPartialCustomSeries()
{
    QTemporaryDir root; Input source; QString error;
    const QString destination = Destination(root, "v1-partial-custom");
    {
        SolverResultPackage package(destination, "v1-partial-custom", "fixture", "1.0.0", "local", "MSL", source.input.base,
            1024 * 1024, 1024 * 1024, {});
        QVERIFY(package.begin(&error));
        auto first = source.frame(0, "custom_energy", 13); first.units = {"J", 1};
        QVERIFY(package.appendFrame(first, &error));
        auto final = source.frame(source.input.base.steps, "custom_energy", 13); final.units = {"J", 1};
        QVERIFY(!package.appendFrame(final, &error)); QVERIFY(error.contains("cadence"));
        QVERIFY(!package.finish({}, &error));
    }
    QVERIFY(!QFileInfo::exists(destination)); QVERIFY(Staging(root).isEmpty());
}

void SolverResultPackageV2Tests::longHorizonDoesNotRelaxEarlySampleTime()
{
    QTemporaryDir root; Input source; QString error;
    source.input.base.steps = 1'000'000'000; source.input.base.step_seconds = 1;
    source.input.base.snapshot_interval_steps = source.input.base.steps;
    const QString invalid = Destination(root, "wrong-early-time");
    {
        SolverResultPackage package(invalid, "wrong-early-time", "fixture", "1.0.0", "local", "MSL", source.input,
            NSKTSH_SOLVER_GAUGE_REGULAR_STATE, 1024 * 1024, 1024 * 1024, {});
        QVERIFY(package.begin(&error));
        auto frame = source.frame(0); frame.time_seconds = 0.25;
        QVERIFY(!package.appendFrame(frame, &error));
        QVERIFY(!package.finish({}, &error));
    }
    QVERIFY(!QFileInfo::exists(invalid));
    const QString valid = Destination(root, "exact-early-time");
    SolverResultPackage package(valid, "exact-early-time", "fixture", "1.0.0", "local", "MSL", source.input,
        NSKTSH_SOLVER_GAUGE_REGULAR_STATE, 1024 * 1024, 1024 * 1024, {});
    QVERIFY(package.begin(&error));
    QVERIFY(package.appendFrame(source.frame(0), &error));
    QVERIFY(package.appendFrame(source.frame(source.input.base.steps), &error));
    QVERIFY2(package.finish({}, &error), qPrintable(error));
    ResultDataset result; QVERIFY2(result.loadRunPackage(valid, "exact-early-time", &error), qPrintable(error));
    QCOMPARE(result.datasetCount(), 2);
}

void SolverResultPackageV2Tests::requestedBathymetryMustMatchHostInput()
{
    for (const auto* mode : {"unrequested", "requested-wrong", "requested-exact"}) {
        QTemporaryDir root; Input source; QString error;
        const bool requested = std::string_view(mode) != "unrequested";
        const bool exact = std::string_view(mode) == "requested-exact";
        const QString destination = Destination(root, "v1-provider-bathymetry");
        {
            SolverResultPackage package(destination, "v1-provider-bathymetry", "fixture", "1.0.0", "local", "MSL", source.input.base,
                1024 * 1024, 1024 * 1024, {});
            QVERIFY(package.begin(&error));
            for (quint64 step = 0; step <= source.input.base.steps; ++step) QVERIFY(package.appendFrame(source.frame(step), &error));
            auto bath = source.frame(source.input.base.steps, "bathymetry_depth", 16); bath.units = {"m", 1};
            bath.values = exact ? source.depth.data() : source.values.data();
            QVERIFY(package.appendFrame(bath, &error));
            const QJsonObject settings{{"solver_output", QJsonObject{{"save_bathymetry", requested}}}};
            if (requested && !exact) {
                QVERIFY(!package.finish(settings, &error)); QVERIFY(error.contains("differs"));
            } else {
                QVERIFY2(package.finish(settings, &error), qPrintable(error));
                ResultDataset positive; QVERIFY2(positive.loadRunPackage(destination, "v1-provider-bathymetry", &error), qPrintable(error));
                QCOMPARE(positive.datasetCount(), 4); // Reuse the admitted single static series.
            }
        }
        QCOMPARE(QFileInfo::exists(destination), !requested || exact);
        QVERIFY(Staging(root).isEmpty());
    }
}

QTEST_GUILESS_MAIN(SolverResultPackageV2Tests)
#include "SolverResultPackageV2Tests.moc"
