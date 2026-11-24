#include "solver/SolverLibrary.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <vector>

#if !defined(NSKTSH_TEST_SOLVER_VALID) || !defined(NSKTSH_TEST_SOLVER_ABI_MISMATCH) || \
    !defined(NSKTSH_TEST_SOLVER_MISSING_EXPORT) || !defined(NSKTSH_TEST_SOLVER_MALFORMED)
#error SolverLibraryTests requires all four native fixture library paths.
#endif
#ifndef NSKTSH_TEST_SOLVER_V2
#error SolverLibraryTests requires the native v2 SDK example path.
#endif

namespace {
nsktsh_solver_string_v1 Text(const char* value)
{ return {value, static_cast<uint64_t>(std::strlen(value))}; }

struct Input
{
    std::array<double, 6> values{10.0, 20.0, -3.0, 40.0, 50.0, 60.0};
    std::array<uint8_t, 6> mask{1, 1, 1, 0, 1, 1};
    nsktsh_solver_grid_v1 grid{};
    nsktsh_solver_input_v1 input{};
    Input()
    {
        grid.struct_size = static_cast<uint32_t>(sizeof(grid));
        grid.parent_index = -1;
        grid.id = Text("root");
        grid.rows = 2; grid.columns = 3;
        grid.xll_corner = 100.0; grid.yll_corner = 200.0;
        grid.spacing_x = 2.0; grid.spacing_y = 3.0;
        grid.depth = values.data(); grid.valid = mask.data(); grid.value_count = values.size();
        input.abi_version = NSKTSH_SOLVER_ABI_V1;
        input.struct_size = static_cast<uint32_t>(sizeof(input));
        input.grids = &grid; input.grid_count = 1;
        input.settings_json = Text("{\"source\":\"prepared-by-host\"}");
        input.step_seconds = 0.25; input.steps = 4; input.snapshot_interval_steps = 2;
    }
};

struct Host
{
    std::atomic_bool cancelled{false};
    bool reject = false;
    bool callbackError = false;
    std::size_t cancelAfterFrames = 0;
    std::vector<std::vector<double>> frames;
    std::vector<uint64_t> steps;
    std::vector<double> times;
    std::vector<uint64_t> progressSteps;
    std::vector<QString> logs;
    QThread* frameThread = nullptr;
    std::function<void()> firstFrame;
    nsktsh_solver_host_v1 callbacks{};
    Host()
    {
        callbacks.abi_version = NSKTSH_SOLVER_ABI_V1;
        callbacks.struct_size = static_cast<uint32_t>(sizeof(callbacks));
        callbacks.user = this;
        callbacks.is_cancelled = IsCancelled;
        callbacks.progress = Progress;
        callbacks.frame = Frame;
        callbacks.log = Log;
    }
    static int32_t NSKTSH_SOLVER_CALL IsCancelled(void* user)
    { return static_cast<Host*>(user)->cancelled ? 1 : 0; }
    static int32_t NSKTSH_SOLVER_CALL Progress(void* user, uint64_t step, uint64_t total, double time)
    {
        auto& host = *static_cast<Host*>(user);
        try {
            if (step > total || !std::isfinite(time)) { host.callbackError = true; return 0; }
            host.progressSteps.push_back(step);
            return host.cancelled ? 0 : 1;
        } catch (...) { host.callbackError = true; return 0; }
    }
    static int32_t NSKTSH_SOLVER_CALL Frame(void* user, const nsktsh_solver_frame_v1* frame)
    {
        auto& host = *static_cast<Host*>(user);
        try {
            if (!frame || frame->struct_size != sizeof(*frame) || frame->grid_index != 0 ||
                frame->rows != 2 || frame->columns != 3 || frame->value_count != 6 || !frame->values ||
                QByteArray(frame->quantity.data, static_cast<qsizetype>(frame->quantity.size)) != "water_surface_elevation" ||
                QByteArray(frame->units.data, static_cast<qsizetype>(frame->units.size)) != "m") {
                host.callbackError = true; return 0;
            }
            if (host.reject) return 0;
            host.frames.emplace_back(frame->values, frame->values + frame->value_count);
            host.steps.push_back(frame->timestep);
            host.times.push_back(frame->time_seconds);
            host.frameThread = QThread::currentThread();
            if (host.frames.size() == 1 && host.firstFrame) host.firstFrame();
            if (host.cancelAfterFrames && host.frames.size() >= host.cancelAfterFrames) host.cancelled = true;
            return host.cancelled ? 0 : 1;
        } catch (...) { host.callbackError = true; return 0; }
    }
    static void NSKTSH_SOLVER_CALL Log(void* user, nsktsh_solver_string_v1 message)
    {
        auto& host = *static_cast<Host*>(user);
        try {
            if (!message.data || message.size > 4096) { host.callbackError = true; return; }
            host.logs.push_back(QString::fromUtf8(message.data, static_cast<qsizetype>(message.size)));
        } catch (...) { host.callbackError = true; }
    }
};

struct InputV2
{
    Input source;
    std::array<nsktsh_solver_gauge_point_v2, 2> points{};
    nsktsh_solver_input_v2 input{};
    InputV2()
    {
        source.mask.fill(1);
        for (auto& point : points) point.struct_size = static_cast<uint32_t>(sizeof(point));
        points[0].id = Text("upper-point"); points[0].x_m = 101.25; points[0].y_m = 203.25;
        points[1].id = Text("lower-point"); points[1].x_m = 105; points[1].y_m = 201;
        input.abi_version = NSKTSH_SOLVER_ABI_V2; input.struct_size = static_cast<uint32_t>(sizeof(input));
        input.base = source.input;
        input.gauges.struct_size = static_cast<uint32_t>(sizeof(input.gauges));
        input.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
        input.gauges.points = points.data(); input.gauges.point_count = points.size(); input.gauges.sample_interval_steps = 2;
        input.native_output.struct_size = static_cast<uint32_t>(sizeof(input.native_output));
        input.raster_quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
        input.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT |
            NSKTSH_SOLVER_CAP_CANCELLATION | NSKTSH_SOLVER_CAP_GAUGE_OUTPUT;
    }
    void enableNative(uint64_t basis = NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P1), bool dynamic = true)
    {
        input.native_output.quantity_mask = input.raster_quantity_mask;
        input.native_output.basis_mask = basis;
        input.native_output.allow_dynamic_mesh = dynamic ? 1U : 0U;
        input.required_capabilities |= NSKTSH_SOLVER_CAP_NATIVE_OUTPUT;
    }
};

struct HostV2
{
    struct Field { uint64_t epoch, step, elements, dofs; uint32_t quantity, basis; std::vector<double> values; };
    struct Geometry { uint64_t epoch, firstStep, nodes, elements; std::vector<double> xy; std::vector<uint64_t> triangles; };
    std::atomic_bool cancelled{false};
    bool rejectGauge = false, cancelAfterNative = false, callbackError = false;
    std::vector<uint64_t> progress, rasterSteps, gaugeSteps;
    std::vector<QString> quantities;
    std::vector<std::vector<double>> frames, observations;
    std::vector<Field> fields;
    std::vector<Geometry> geometry;
    nsktsh_solver_host_v2 callbacks{};
    HostV2()
    {
        callbacks.abi_version = NSKTSH_SOLVER_ABI_V2; callbacks.struct_size = static_cast<uint32_t>(sizeof(callbacks));
        callbacks.common = {NSKTSH_SOLVER_ABI_V1, static_cast<uint32_t>(sizeof(callbacks.common)), this, Cancel, Progress, Frame, Log};
        callbacks.gauge_sample = Gauge; callbacks.geometry_epoch = Mesh; callbacks.native_field = Native;
    }
    static int32_t NSKTSH_SOLVER_CALL Cancel(void* user) { return static_cast<HostV2*>(user)->cancelled ? 1 : 0; }
    static int32_t NSKTSH_SOLVER_CALL Progress(void* user, uint64_t step, uint64_t total, double time)
    {
        auto& host = *static_cast<HostV2*>(user);
        try { if (step > total || !std::isfinite(time)) { host.callbackError = true; return 0; } host.progress.push_back(step); return host.cancelled ? 0 : 1; }
        catch (...) { host.callbackError = true; return 0; }
    }
    static void NSKTSH_SOLVER_CALL Log(void*, nsktsh_solver_string_v1) {}
    static int32_t NSKTSH_SOLVER_CALL Frame(void* user, const nsktsh_solver_frame_v1* frame)
    {
        auto& host = *static_cast<HostV2*>(user);
        try {
            if (!frame || frame->struct_size != sizeof(*frame) || frame->grid_index || frame->rows != 2 || frame->columns != 3 || frame->value_count != 6 || !frame->values) {
                host.callbackError = true; return 0;
            }
            host.rasterSteps.push_back(frame->timestep);
            host.quantities.push_back(QString::fromUtf8(frame->quantity.data, static_cast<qsizetype>(frame->quantity.size)));
            host.frames.emplace_back(frame->values, frame->values + frame->value_count);
            return host.cancelled ? 0 : 1;
        } catch (...) { host.callbackError = true; return 0; }
    }
    static int32_t NSKTSH_SOLVER_CALL Gauge(void* user, const nsktsh_solver_gauge_sample_v2* sample)
    {
        auto& host = *static_cast<HostV2*>(user);
        try {
            if (!sample || sample->struct_size != sizeof(*sample) || sample->quantity != NSKTSH_SOLVER_QUANTITY_ETA || sample->value_count != 2 || !sample->values) {
                host.callbackError = true; return 0;
            }
            if (host.rejectGauge) return 0;
            host.gaugeSteps.push_back(sample->completed_step);
            host.observations.emplace_back(sample->values, sample->values + sample->value_count);
            return host.cancelled ? 0 : 1;
        } catch (...) { host.callbackError = true; return 0; }
    }
    static int32_t NSKTSH_SOLVER_CALL Mesh(void* user, const nsktsh_solver_geometry_v2* mesh)
    {
        auto& host = *static_cast<HostV2*>(user);
        try {
            if (!mesh || mesh->struct_size != sizeof(*mesh) || !mesh->xy || !mesh->triangles || mesh->node_count > 1000 || mesh->triangle_count > 1000) {
                host.callbackError = true; return 0;
            }
            host.geometry.push_back({mesh->epoch_id, mesh->first_step, mesh->node_count, mesh->triangle_count,
                std::vector<double>(mesh->xy, mesh->xy + mesh->node_count * 2),
                std::vector<uint64_t>(mesh->triangles, mesh->triangles + mesh->triangle_count * 3)});
            return host.cancelled ? 0 : 1;
        } catch (...) { host.callbackError = true; return 0; }
    }
    static int32_t NSKTSH_SOLVER_CALL Native(void* user, const nsktsh_solver_native_field_v2* field)
    {
        auto& host = *static_cast<HostV2*>(user);
        try {
            if (!field || field->struct_size != sizeof(*field) || !field->values || field->value_count > 1000) {
                host.callbackError = true; return 0;
            }
            host.fields.push_back({field->epoch_id, field->completed_step, field->element_count, field->dofs_per_element,
                field->quantity, field->basis, std::vector<double>(field->values, field->values + field->value_count)});
            if (host.cancelAfterNative) host.cancelled = true;
            return host.cancelled ? 0 : 1;
        } catch (...) { host.callbackError = true; return 0; }
    }
};
}

class SolverLibraryTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void descriptorAndRequiredIdentity();
    void missingAndNonLibraryInputsAreExplicit();
    void incompatibleAbiAndMissingExportAreRejected();
    void malformedDescriptor_data();
    void malformedDescriptor();
    void solveCopiesFramesAndRetainsInput();
    void snapshotIntervalsAreAppliedByTheActualDll();
    void repeatedRunsHaveIndependentCallbacks();
    void cancellationAndFrameRejection();
    void invalidPreparedInputs_data();
    void invalidPreparedInputs();
    void capabilitiesAndCallbacksAreChecked();
    void pluginErrorsDoNotBreakTheNextRun();
    void libraryStaysAliveWhenCallbackReleasesLastExternalOwner();
    void explicitlyLoadedLibraryCanFinishOnWorkerThread();
    void busyInspectionReturnsAndWaitingRunCanBeCancelled();
    void v2NegotiationPreservesV1AndRejectsDowngrade();
    void malformedV2DescriptorCannotHideBehindV1_data();
    void malformedV2DescriptorCannotHideBehindV1();
    void v2GaugesHaveIndependentCadenceAndRequestedVelocities();
    void v2NativeMeshEpochsOwnTheirFieldsAndObservations();
    void v2NodalBasesAreExplicit_data();
    void v2NodalBasesAreExplicit();
    void invalidV2RequestsNeverCallTheModule_data();
    void invalidV2RequestsNeverCallTheModule();
    void v2RequiredPortsAndCallbacksAreChecked();
    void v2CallbacksAndCancellationStopTheProvider();
    void v2GaugeIdsKeepTheFullProjectLimit();
#ifdef NSKTSH_TEST_SOLVER_V2_ONLY
    void v2OnlyModuleDoesNotNeedAV1Export();
#endif
#ifdef NSKTSH_TEST_STRUCTURES_SOLVER
    void v3DescriptorAndPreparedGeometry();
    void olderModulesNeverAcceptV3();
    void invalidV3RequestsNeverCallTheModule_data();
    void invalidV3RequestsNeverCallTheModule();
    void v3LoadCallbackIsRequired();
#endif
#ifdef NSKTSH_TEST_SOLVER_MALFORMED_V3
    void malformedV3DescriptorCannotHideBehindV1_data();
    void malformedV3DescriptorCannotHideBehindV1();
#endif
};

void SolverLibraryTests::initTestCase()
{
    for (const QString& path : {QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID),
        QString::fromUtf8(NSKTSH_TEST_SOLVER_ABI_MISMATCH), QString::fromUtf8(NSKTSH_TEST_SOLVER_MISSING_EXPORT),
        QString::fromUtf8(NSKTSH_TEST_SOLVER_MALFORMED)}) QVERIFY2(QFileInfo(path).isFile(), qPrintable(path));
}

void SolverLibraryTests::descriptorAndRequiredIdentity()
{
    QString error;
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), &error, "sdk-example");
    QVERIFY2(library, qPrintable(error));
    QCOMPARE(library->id(), QStringLiteral("sdk-example"));
    QCOMPARE(library->version(), QStringLiteral("1.0.0"));
    QVERIFY(library->displayName().contains("not physics"));
    QVERIFY((library->capabilities() & NSKTSH_SOLVER_CAP_CANCELLATION) != 0);
    QVERIFY(QFileInfo(library->filePath()).isAbsolute());
    QVERIFY(!SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), &error, "another-solver"));
    QVERIFY2(error.contains("identity mismatch"), qPrintable(error));
}

void SolverLibraryTests::missingAndNonLibraryInputsAreExplicit()
{
    QTemporaryDir root;
    QString error;
    QVERIFY(!SolverLibrary::load(root.filePath("missing.dll"), &error));
    QVERIFY(error.contains("missing"));
    const QString path = root.filePath("not-a-library.dll");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("not a native library"), qint64{20});
    file.close();
    QVERIFY(!SolverLibrary::load(path, &error));
    QVERIFY2(error.contains("Cannot load"), qPrintable(error));
    QVERIFY(!SolverLibrary::load(root.filePath("secrets/absent.dll"), &error));
    QVERIFY(error.contains("not a permitted"));
}

void SolverLibraryTests::incompatibleAbiAndMissingExportAreRejected()
{
    QString error;
    QVERIFY(!SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_ABI_MISMATCH), &error));
    QVERIFY2(error.contains("incompatible ABI"), qPrintable(error));
    QVERIFY(!SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_MISSING_EXPORT), &error));
    QVERIFY2(error.contains("does not export nsktsh_solver_query"), qPrintable(error));
}

void SolverLibraryTests::malformedDescriptor_data()
{
    QTest::addColumn<unsigned>("variant");
    for (unsigned variant = 0; variant < 10; ++variant)
        QTest::newRow(qPrintable(QString::number(variant))) << variant;
}

void SolverLibraryTests::malformedDescriptor()
{
    QFETCH(unsigned, variant);
    QLibrary fixture(QString::fromUtf8(NSKTSH_TEST_SOLVER_MALFORMED));
    QVERIFY2(fixture.load(), qPrintable(fixture.errorString()));
    using SetVariant = void (NSKTSH_SOLVER_CALL *)(uint32_t);
    const auto symbol = fixture.resolve("nsktsh_solver_fixture_variant");
    QVERIFY(symbol);
    SetVariant select = nullptr;
    static_assert(sizeof(select) == sizeof(symbol));
    std::memcpy(&select, &symbol, sizeof(select));
    select(variant);
    QString error;
    QVERIFY(!SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_MALFORMED), &error));
    QVERIFY2(error.contains(variant == 6 ? "incompatible ABI" : "invalid descriptor"), qPrintable(error));
    QVERIFY(fixture.unload());
}

void SolverLibraryTests::solveCopiesFramesAndRetainsInput()
{
    QString error;
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), &error);
    QVERIFY2(library, qPrintable(error));
    Input source;
    const auto original = source.values;
    Host host;
    QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_OK);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!host.callbackError);
    QCOMPARE(source.values, original);
    QCOMPARE(host.steps, (std::vector<uint64_t>{0, 2, 4}));
    QCOMPARE(host.times, (std::vector<double>{0.0, 0.5, 1.0}));
    QCOMPARE(host.frames.size(), std::size_t{3});
    QCOMPARE(host.frames[0][0], 0.1);
    QCOMPARE(host.frames[1][0], 0.05);
    QCOMPARE(host.frames[2][0], 0.0);
    QCOMPARE(host.frames[0][2], -0.03);
    QCOMPARE(host.frames[0][3], 0.0);
    QCOMPARE(host.progressSteps, (std::vector<uint64_t>{0, 1, 2, 3, 4}));
    QCOMPARE(host.logs.size(), std::size_t{1});
    QVERIFY(host.logs[0].contains("not a physical solver"));
}

void SolverLibraryTests::snapshotIntervalsAreAppliedByTheActualDll()
{
    QString error;
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), &error);
    QVERIFY2(library, qPrintable(error));
    const std::array<uint64_t, 4> intervals{0, 1, 2, 99};
    const std::array<std::vector<uint64_t>, 4> expected{{{4}, {0, 1, 2, 3, 4}, {0, 2, 4}, {0, 4}}};
    for (std::size_t index = 0; index < intervals.size(); ++index) {
        Input source;
        source.input.snapshot_interval_steps = intervals[index];
        QVERIFY2(library->validateCapabilities(source.input, &error), qPrintable(error));
        Host host;
        QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_OK);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(!host.callbackError);
        QCOMPARE(host.steps, expected[index]);
        QCOMPARE(host.frames.size(), expected[index].size());
        QCOMPARE(host.progressSteps, (std::vector<uint64_t>{0, 1, 2, 3, 4}));
        QCOMPARE(host.times.back(), 1.0);
        QCOMPARE(host.frames.back(), std::vector<double>(6, 0.0));
    }
}

void SolverLibraryTests::repeatedRunsHaveIndependentCallbacks()
{
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID));
    QVERIFY(library);
    Input source;
    Host first;
    Host second;
    QCOMPARE(library->solve(source.input, first.callbacks), NSKTSH_SOLVER_OK);
    QCOMPARE(library->solve(source.input, second.callbacks), NSKTSH_SOLVER_OK);
    QCOMPARE(first.frames, second.frames);
    QCOMPARE(first.steps, second.steps);
}

void SolverLibraryTests::cancellationAndFrameRejection()
{
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID));
    QVERIFY(library);
    Input source;
    Host before;
    before.cancelled = true;
    QCOMPARE(library->solve(source.input, before.callbacks), NSKTSH_SOLVER_CANCELLED);
    QVERIFY(before.frames.empty() && before.logs.empty());
    Host during;
    during.cancelAfterFrames = 1;
    QCOMPARE(library->solve(source.input, during.callbacks), NSKTSH_SOLVER_CANCELLED);
    QCOMPARE(during.frames.size(), std::size_t{1});
    QCOMPARE(during.frames[0][0], 0.1);
    Host rejected;
    rejected.reject = true;
    QCOMPARE(library->solve(source.input, rejected.callbacks), NSKTSH_SOLVER_CANCELLED);
    QVERIFY(rejected.frames.empty());
}

void SolverLibraryTests::invalidPreparedInputs_data()
{
    QTest::addColumn<int>("variant");
    for (int variant = 0; variant < 10; ++variant)
        QTest::newRow(qPrintable(QString::number(variant))) << variant;
}

void SolverLibraryTests::invalidPreparedInputs()
{
    QFETCH(int, variant);
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID));
    QVERIFY(library);
    Input source;
    switch (variant) {
    case 0: source.input.abi_version += 1; break;
    case 1: source.input.step_seconds = 0.0; break;
    case 2: source.input.step_seconds = std::numeric_limits<double>::infinity(); break;
    case 3: source.input.grids = nullptr; break;
    case 4: source.grid.parent_index = 0; break;
    case 5: source.grid.value_count -= 1; break;
    case 6: source.input.settings_json = Text("not-json"); break;
    case 7: source.grid.valid = nullptr; break;
    case 8: source.grid.struct_size -= 1; break;
    case 9: source.input.step_seconds = std::numeric_limits<double>::max(); break;
    }
    QString error;
    QVERIFY(!library->validateCapabilities(source.input, &error));
    QVERIFY(!error.isEmpty());
    Host host;
    QCOMPARE(library->solve(source.input, host.callbacks), NSKTSH_SOLVER_INVALID_INPUT);
    QVERIFY(host.logs.empty() && host.frames.empty());
}

void SolverLibraryTests::capabilitiesAndCallbacksAreChecked()
{
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID));
    QVERIFY(library);
    Input source;
    std::array<nsktsh_solver_grid_v1, 2> grids{source.grid, source.grid};
    grids[1].parent_index = 0;
    source.input.grids = grids.data(); source.input.grid_count = grids.size();
    QString error;
    QVERIFY(!library->validateCapabilities(source.input, &error));
    QVERIFY2(error.contains("nested grid"), qPrintable(error));
    source.input.grids = &source.grid; source.input.grid_count = 1;
    nsktsh_solver_mesh_v1 mesh{};
    source.input.mesh_count = 1; source.input.meshes = &mesh;
    QVERIFY(!library->validateCapabilities(source.input, &error));
    QVERIFY2(error.contains("triangular meshes"), qPrintable(error));
    source.input.mesh_count = 0; source.input.meshes = nullptr;
    Host host;
    host.callbacks.frame = nullptr;
    QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_INVALID_INPUT);
    QVERIFY(error.contains("callbacks"));
}

void SolverLibraryTests::pluginErrorsDoNotBreakTheNextRun()
{
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID));
    QVERIFY(library);
    Input source;
    source.values[0] = std::numeric_limits<double>::quiet_NaN();
    Host failed;
    QString error;
    QCOMPARE(library->solve(source.input, failed.callbacks, &error), NSKTSH_SOLVER_INVALID_INPUT);
    QVERIFY2(error.contains("finite prepared values"), qPrintable(error));
    source.values[0] = 10.0;
    Host next;
    QCOMPARE(library->solve(source.input, next.callbacks, &error), NSKTSH_SOLVER_OK);
    QVERIFY(error.isEmpty());
    QCOMPARE(next.frames.size(), std::size_t{3});
}

void SolverLibraryTests::libraryStaysAliveWhenCallbackReleasesLastExternalOwner()
{
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID));
    QVERIFY(library);
    const std::weak_ptr<SolverLibrary> observed = library;
    const SolverLibrary* raw = library.get();
    Input source;
    Host host;
    host.firstFrame = [&] { library.reset(); };
    QCOMPARE(raw->solve(source.input, host.callbacks), NSKTSH_SOLVER_OK);
    QVERIFY(!library);
    QVERIFY(observed.expired());
    QCOMPARE(host.frames.size(), std::size_t{3});
}

void SolverLibraryTests::explicitlyLoadedLibraryCanFinishOnWorkerThread()
{
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID));
    QVERIFY(library);
    Input source;
    Host host;
    int32_t result = NSKTSH_SOLVER_FAILED;
    auto worker = std::unique_ptr<QThread>(QThread::create([retained = library, &source, &host, &result] {
        result = retained->solve(source.input, host.callbacks);
    }));
    library.reset();
    worker->start();
    worker->wait();
    QCOMPARE(result, NSKTSH_SOLVER_OK);
    QVERIFY(host.frameThread != QThread::currentThread());
    QVERIFY(!host.callbackError);
}

void SolverLibraryTests::busyInspectionReturnsAndWaitingRunCanBeCancelled()
{
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID));
    QVERIFY(library);
    Input source;
    Host first;
    Host waiting;
    QSemaphore entered;
    QSemaphore resume;
    std::atomic_bool waitingStarted{false};
    int32_t firstStatus = NSKTSH_SOLVER_FAILED;
    int32_t waitingStatus = NSKTSH_SOLVER_FAILED;
    first.firstFrame = [&] { entered.release(); resume.acquire(); };
    auto firstWorker = std::unique_ptr<QThread>(QThread::create([&] {
        firstStatus = library->solve(source.input, first.callbacks);
    }));
    auto waitingWorker = std::unique_ptr<QThread>(QThread::create([&] {
        waitingStarted.store(true);
        waitingStatus = library->solve(source.input, waiting.callbacks);
    }));
    struct Join {
        QSemaphore& resume;
        QThread* first;
        QThread* waiting;
        ~Join() { resume.release(); first->wait(); waiting->wait(); }
    } cleanup{resume, firstWorker.get(), waitingWorker.get()};
    firstWorker->start();
    QVERIFY(entered.tryAcquire(1, 5000));
    QString error;
    QVERIFY(!SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), &error));
    QVERIFY2(error.contains("busy"), qPrintable(error));
    waitingWorker->start();
    QTRY_VERIFY_WITH_TIMEOUT(waitingStarted.load(), 1000);
    QTest::qWait(20);
    waiting.cancelled.store(true);
    QVERIFY(waitingWorker->wait(2000));
    QCOMPARE(waitingStatus, NSKTSH_SOLVER_CANCELLED);
    QVERIFY(waiting.frames.empty() && waiting.logs.empty());
    resume.release();
    QVERIFY(firstWorker->wait(2000));
    QCOMPARE(firstStatus, NSKTSH_SOLVER_OK);
}

void SolverLibraryTests::v2NegotiationPreservesV1AndRejectsDowngrade()
{
    QString error;
    auto previous = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), &error);
    QVERIFY2(previous, qPrintable(error));
    QVERIFY(!previous->supportsV2()); QCOMPARE(previous->abiVersion(), NSKTSH_SOLVER_ABI_V1);
    InputV2 input;
    QVERIFY(!previous->validateCapabilities(input.input, &error));
    QVERIFY(error.contains(QStringLiteral("ABI v1 only")));
    HostV2 untouched;
    QCOMPARE(previous->solve(input.input, untouched.callbacks, &error), NSKTSH_SOLVER_UNSUPPORTED_ABI);
    QVERIFY(untouched.progress.empty() && untouched.frames.empty() && untouched.observations.empty());

    auto current = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2), &error, QStringLiteral("sdk-example-v2"));
    QVERIFY2(current, qPrintable(error));
    QVERIFY(current->supportsV2()); QCOMPARE(current->abiVersion(), NSKTSH_SOLVER_ABI_V2);
    QCOMPARE(current->id(), QStringLiteral("sdk-example-v2"));
    QCOMPARE(current->version(), QStringLiteral("1.0.0"));
    QCOMPARE(current->gaugeEvaluationMethod(), NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE);
    QCOMPARE(current->nativeBasisMask(), uint64_t{7});
    QVERIFY((current->rasterQuantityMask() & NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y)) != 0);
    QVERIFY2(current->validateCapabilities(input.source.input, &error), qPrintable(error));
    Host compatibility;
    QCOMPARE(current->solve(input.source.input, compatibility.callbacks, &error), NSKTSH_SOLVER_OK);
    QCOMPARE(compatibility.steps, (std::vector<uint64_t>{0, 2, 4}));
    QCOMPARE(compatibility.frames.front().front(), 610.0);
    QVERIFY(!compatibility.callbackError);
}

void SolverLibraryTests::malformedV2DescriptorCannotHideBehindV1_data()
{
    QTest::addColumn<unsigned>("variant");
    for (unsigned variant = 1; variant <= 11; ++variant)
        QTest::newRow(qPrintable(QString::number(variant))) << variant;
}

void SolverLibraryTests::malformedV2DescriptorCannotHideBehindV1()
{
    QFETCH(unsigned, variant);
    QLibrary fixture(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2));
    QVERIFY2(fixture.load(), qPrintable(fixture.errorString()));
    using SetVariant = void (NSKTSH_SOLVER_CALL *)(uint32_t);
    const auto symbol = fixture.resolve("nsktsh_solver_fixture_v2_variant");
    QVERIFY(symbol);
    SetVariant select = nullptr;
    static_assert(sizeof(select) == sizeof(symbol));
    std::memcpy(&select, &symbol, sizeof(select));
    struct Reset { SetVariant select; ~Reset() { select(0); } } reset{select};
    select(variant);
    QString error;
    QVERIFY(!SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2), &error));
    QVERIFY2(error.contains(variant <= 2 ? QStringLiteral("incompatible ABI v2")
        : variant == 4 || variant == 5 ? QStringLiteral("identity/version disagree") : QStringLiteral("invalid descriptor")), qPrintable(error));
}

void SolverLibraryTests::v2GaugesHaveIndependentCadenceAndRequestedVelocities()
{
    QString error;
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2), &error);
    QVERIFY2(library, qPrintable(error));
    InputV2 source;
    source.input.base.steps = 5; source.input.base.snapshot_interval_steps = 0;
    source.input.raster_quantity_mask |= NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X) |
        NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y);
    HostV2 host;
    QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_OK);
    QVERIFY2(error.isEmpty(), qPrintable(error)); QVERIFY(!host.callbackError);
    QCOMPARE(host.gaugeSteps, (std::vector<uint64_t>{0, 2, 4, 5}));
    QCOMPARE(host.rasterSteps, (std::vector<uint64_t>{5, 5, 5}));
    QCOMPARE(host.quantities, (std::vector<QString>{QStringLiteral("water_surface_elevation"), QStringLiteral("velocity_u"), QStringLiteral("velocity_v")}));
    QCOMPARE(host.observations.front(), (std::vector<double>{607.75, 507.0}));
    QCOMPARE(host.observations.back(), (std::vector<double>{612.75, 512.0}));
    QCOMPARE(host.frames.front().front(), 615.0);
    QVERIFY(host.frames.front().front() != host.observations.back().front());
    QCOMPARE(host.frames[1].front(), 1.151);
    QCOMPARE(host.progress, (std::vector<uint64_t>{0, 1, 2, 3, 4, 5}));
}

void SolverLibraryTests::v2NativeMeshEpochsOwnTheirFieldsAndObservations()
{
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2));
    QVERIFY(library);
    InputV2 source; source.enableNative();
    HostV2 host;
    QString error;
    QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_OK);
    QVERIFY2(error.isEmpty(), qPrintable(error)); QVERIFY(!host.callbackError);
    QVERIFY(host.frames.empty());
    QCOMPARE(host.geometry.size(), std::size_t{2});
    QCOMPARE(host.geometry[0].epoch, uint64_t{0}); QCOMPARE(host.geometry[0].firstStep, uint64_t{0});
    QCOMPARE(host.geometry[0].nodes, uint64_t{4}); QCOMPARE(host.geometry[0].elements, uint64_t{2});
    QCOMPARE(host.geometry[0].xy.front(), 100.0);
    QCOMPARE(host.geometry[0].triangles, (std::vector<uint64_t>{0, 1, 2, 0, 2, 3}));
    QCOMPARE(host.geometry[1].epoch, uint64_t{1}); QCOMPARE(host.geometry[1].firstStep, uint64_t{2});
    QCOMPARE(host.geometry[1].nodes, uint64_t{9}); QCOMPARE(host.geometry[1].elements, uint64_t{8});
    QCOMPARE(host.fields.size(), std::size_t{3});
    QCOMPARE(host.fields.front().epoch, uint64_t{0}); QCOMPARE(host.fields.front().values.size(), std::size_t{6});
    QCOMPARE(host.fields.front().values, (std::vector<double>{500, 506, 518, 600, 618, 612}));
    QCOMPARE(host.fields[1].epoch, uint64_t{1}); QCOMPARE(host.fields[1].step, uint64_t{2});
    QCOMPARE(host.fields[1].values.size(), std::size_t{24});
    QCOMPARE(host.observations.front().front(), 607.75);
    QCOMPARE(host.observations[1].front(), 1209.75);
    QCOMPARE(host.observations.back().front(), 1211.75);
    QCOMPARE(host.fields.front().basis, NSKTSH_SOLVER_BASIS_TRIANGLE_P1);
}

void SolverLibraryTests::v2NodalBasesAreExplicit_data()
{
    QTest::addColumn<uint32_t>("basis"); QTest::addColumn<uint64_t>("dofs");
    QTest::newRow("P0") << uint32_t{NSKTSH_SOLVER_BASIS_TRIANGLE_P0} << uint64_t{1};
    QTest::newRow("P1") << uint32_t{NSKTSH_SOLVER_BASIS_TRIANGLE_P1} << uint64_t{3};
    QTest::newRow("P2") << uint32_t{NSKTSH_SOLVER_BASIS_TRIANGLE_P2} << uint64_t{6};
}

void SolverLibraryTests::v2NodalBasesAreExplicit()
{
    QFETCH(uint32_t, basis); QFETCH(uint64_t, dofs);
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2));
    QVERIFY(library);
    InputV2 source; source.enableNative(NSKTSH_SOLVER_BASIS_BIT(basis), false);
    HostV2 host;
    QString error;
    QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_OK);
    QVERIFY2(error.isEmpty(), qPrintable(error)); QVERIFY(!host.callbackError);
    QCOMPARE(host.geometry.size(), std::size_t{1}); QCOMPARE(host.fields.size(), std::size_t{3});
    for (const auto& field : host.fields) { QCOMPARE(field.basis, basis); QCOMPARE(field.dofs, dofs); QCOMPARE(field.values.size(), static_cast<std::size_t>(2 * dofs)); }
    QCOMPARE(host.observations.front().front(), basis == NSKTSH_SOLVER_BASIS_TRIANGLE_P0 ? 610.0 : 607.75);
    if (basis == NSKTSH_SOLVER_BASIS_TRIANGLE_P2)
        QCOMPARE(host.fields.front().values, (std::vector<double>{500, 506, 518, 503, 512, 509, 600, 618, 612, 609, 615, 606}));
}

void SolverLibraryTests::invalidV2RequestsNeverCallTheModule_data()
{
    QTest::addColumn<unsigned>("variant");
    for (unsigned variant = 0; variant < 16; ++variant) QTest::newRow(qPrintable(QString::number(variant))) << variant;
}

void SolverLibraryTests::invalidV2RequestsNeverCallTheModule()
{
    QFETCH(unsigned, variant);
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2));
    QVERIFY(library);
    InputV2 source;
    switch (variant) {
    case 0: source.input.abi_version = NSKTSH_SOLVER_ABI_V1; break;
    case 1: --source.input.struct_size; break;
    case 2: --source.input.gauges.struct_size; break;
    case 3: source.input.gauges.quantity = NSKTSH_SOLVER_QUANTITY_DEPTH; break;
    case 4: source.input.gauges.points = nullptr; break;
    case 5: source.input.gauges.sample_interval_steps = 0; break;
    case 6: source.points[1].id = source.points[0].id; break;
    case 7: source.points[0].x_m = std::numeric_limits<double>::quiet_NaN(); break;
    case 8: source.input.gauges.point_count = 0; break;
    case 9: source.input.gauges.point_count = 1025; break;
    case 10: source.input.native_output.allow_dynamic_mesh = 2; break;
    case 11: source.enableNative(); source.input.native_output.basis_mask = 0; break;
    case 12: source.input.raster_quantity_mask |= NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_DEPTH); break;
    case 13: source.input.base.grid_count = 0; break;
    case 14: source.points[0].id = Text("Upper Case"); break;
    case 15: source.input.required_capabilities |= UINT64_C(1) << 42; break;
    }
    QString error;
    QVERIFY(!library->validateCapabilities(source.input, &error)); QVERIFY(!error.isEmpty());
    HostV2 host;
    QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_INVALID_INPUT);
    QVERIFY(host.progress.empty() && host.frames.empty() && host.observations.empty() && host.geometry.empty());
}

void SolverLibraryTests::v2RequiredPortsAndCallbacksAreChecked()
{
    QLibrary fixture(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2));
    QVERIFY(fixture.load());
    using SetVariant = void (NSKTSH_SOLVER_CALL *)(uint32_t);
    const auto symbol = fixture.resolve("nsktsh_solver_fixture_v2_variant");
    QVERIFY(symbol); SetVariant select = nullptr; std::memcpy(&select, &symbol, sizeof(select));
    struct Reset { SetVariant select; ~Reset() { select(0); } } reset{select};
    for (uint32_t variant : {12U, 13U, 14U}) {
        select(variant);
        QString error;
        auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2), &error);
        QVERIFY2(library, qPrintable(error));
        InputV2 source;
        if (variant == 13) source.enableNative();
        if (variant == 14) source.input.raster_quantity_mask |= NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X);
        QVERIFY(!library->validateCapabilities(source.input, &error)); QVERIFY(!error.isEmpty());
    }
    select(0);
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2)); QVERIFY(library);
    InputV2 source; HostV2 host;
    host.callbacks.gauge_sample = nullptr;
    QString error;
    QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_INVALID_INPUT);
    QVERIFY(error.contains(QStringLiteral("callbacks"))); QVERIFY(host.progress.empty());
    host.callbacks.gauge_sample = HostV2::Gauge; source.enableNative(); host.callbacks.geometry_epoch = nullptr;
    QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_INVALID_INPUT);
    QVERIFY(host.progress.empty());
}

void SolverLibraryTests::v2CallbacksAndCancellationStopTheProvider()
{
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2)); QVERIFY(library);
    InputV2 source;
    HostV2 before; before.cancelled = true;
    QCOMPARE(library->solve(source.input, before.callbacks), NSKTSH_SOLVER_CANCELLED);
    QVERIFY(before.progress.empty() && before.geometry.empty());
    HostV2 rejected; rejected.rejectGauge = true;
    QCOMPARE(library->solve(source.input, rejected.callbacks), NSKTSH_SOLVER_CANCELLED);
    QVERIFY(rejected.observations.empty() && rejected.frames.empty());
    source.enableNative(); HostV2 during; during.cancelAfterNative = true;
    QCOMPARE(library->solve(source.input, during.callbacks), NSKTSH_SOLVER_CANCELLED);
    QCOMPARE(during.fields.size(), std::size_t{1});
    HostV2 next;
    QCOMPARE(library->solve(source.input, next.callbacks), NSKTSH_SOLVER_OK);
    QCOMPARE(next.fields.size(), std::size_t{3});
}

void SolverLibraryTests::v2GaugeIdsKeepTheFullProjectLimit()
{
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2)); QVERIFY(library);
    InputV2 source;
    QByteArray id(256, 'g'); source.points[0].id = {id.constData(), static_cast<uint64_t>(id.size())};
    QString error;
    QVERIFY2(library->validateCapabilities(source.input, &error), qPrintable(error));
    HostV2 host;
    QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_OK);
    id.append('g'); source.points[0].id = {id.constData(), static_cast<uint64_t>(id.size())};
    QVERIFY(!library->validateCapabilities(source.input, &error));
}

#ifdef NSKTSH_TEST_SOLVER_V2_ONLY
void SolverLibraryTests::v2OnlyModuleDoesNotNeedAV1Export()
{
    QString error;
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2_ONLY), &error);
    QVERIFY2(library, qPrintable(error)); QVERIFY(library->supportsV2());
    InputV2 source; HostV2 host;
    QCOMPARE(library->solve(source.input, host.callbacks, &error), NSKTSH_SOLVER_OK);
    Host old;
    QCOMPARE(library->solve(source.source.input, old.callbacks, &error), NSKTSH_SOLVER_UNSUPPORTED_ABI);
    QVERIFY(old.progressSteps.empty());
}
#endif

#ifdef NSKTSH_TEST_STRUCTURES_SOLVER
namespace {
struct InputV3
{
    std::array<double, 25> depth{};
    std::array<uint8_t, 25> valid{};
    std::array<uint32_t, 25> owners{};
    std::array<double, 8> footprint{2, 2, 3, 2, 3, 3, 2, 3};
    nsktsh_solver_grid_v1 grid{};
    nsktsh_solver_object_v3 object{};
    std::array<nsktsh_solver_structure_face_v3, 4> faces{};
    nsktsh_solver_input_v3 input{};
    InputV3()
    {
        depth.fill(-1); valid.fill(1); owners[12] = 1;
        grid.struct_size = static_cast<uint32_t>(sizeof(grid)); grid.parent_index = -1;
        grid.id = Text("root"); grid.rows = 5; grid.columns = 5;
        grid.spacing_x = 1; grid.spacing_y = 1;
        grid.depth = depth.data(); grid.valid = valid.data(); grid.value_count = depth.size();
        object.struct_size = static_cast<uint32_t>(sizeof(object)); object.id = Text("building-1");
        object.footprint_xy = footprint.data(); object.vertex_count = 4;
        object.base_elevation = 1; object.top_elevation = 6;
        object.reference_x = 2.5; object.reference_y = 2.5; object.reference_z = 1;
        const std::array<uint64_t, 4> neighbors{11, 13, 7, 17};
        const std::array<double, 4> nx{-1, 1, 0, 0}, ny{0, 0, 1, -1};
        for (std::size_t index = 0; index < faces.size(); ++index) {
            auto& face = faces[index]; face.struct_size = static_cast<uint32_t>(sizeof(face));
            face.solid_cell = 12; face.fluid_cell = neighbors[index];
            face.normal_x = nx[index]; face.normal_y = ny[index];
            face.center_x = 2.5 + nx[index] * 0.5; face.center_y = 2.5 + ny[index] * 0.5;
            face.length = 1; face.bottom_elevation = 1;
        }
        input.abi_version = NSKTSH_SOLVER_ABI_V3; input.struct_size = static_cast<uint32_t>(sizeof(input));
        auto& typed = input.base; typed.abi_version = NSKTSH_SOLVER_ABI_V2;
        typed.struct_size = static_cast<uint32_t>(sizeof(typed));
        typed.base.abi_version = NSKTSH_SOLVER_ABI_V1; typed.base.struct_size = static_cast<uint32_t>(sizeof(typed.base));
        typed.base.grids = &grid; typed.base.grid_count = 1; typed.base.step_seconds = 0.25; typed.base.steps = 4;
        typed.gauges.struct_size = static_cast<uint32_t>(sizeof(typed.gauges)); typed.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
        typed.native_output.struct_size = static_cast<uint32_t>(sizeof(typed.native_output));
        typed.raster_quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
        typed.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
        auto& structures = input.structures; structures.struct_size = static_cast<uint32_t>(sizeof(structures));
        structures.method = NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1;
        structures.geometry_sha256 = Text("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        structures.objects = &object; structures.object_count = 1;
        structures.cell_owners = owners.data(); structures.cell_owner_count = owners.size();
        structures.faces = faces.data(); structures.face_count = faces.size(); structures.sample_interval_steps = 2;
    }
};
}

void SolverLibraryTests::v3DescriptorAndPreparedGeometry()
{
    QString error;
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_STRUCTURES_SOLVER), &error);
    QVERIFY2(library, qPrintable(error)); QVERIFY(library->supportsV3());
    QCOMPARE(library->abiVersion(), NSKTSH_SOLVER_ABI_V3);
    QCOMPARE(library->capabilities() & (NSKTSH_SOLVER_CAP_RIGID_CELLS | NSKTSH_SOLVER_CAP_OBJECT_LOADS),
        NSKTSH_SOLVER_CAP_RIGID_CELLS | NSKTSH_SOLVER_CAP_OBJECT_LOADS);
    InputV3 source;
    QVERIFY2(library->validateCapabilities(source.input, &error), qPrintable(error));
    source.input.structures.sample_interval_steps = 0;
    QVERIFY2(library->validateCapabilities(source.input, &error), qPrintable(error));
    source.input.structures = {};
    source.input.structures.struct_size = static_cast<uint32_t>(sizeof(source.input.structures));
    QVERIFY2(library->validateCapabilities(source.input, &error), qPrintable(error));
}

void SolverLibraryTests::olderModulesNeverAcceptV3()
{
    InputV3 source; HostV2 host;
    const nsktsh_solver_host_v3 callbacks{NSKTSH_SOLVER_ABI_V3,
        static_cast<uint32_t>(sizeof(nsktsh_solver_host_v3)), host.callbacks, nullptr};
    for (const auto* path : {NSKTSH_TEST_SOLVER_VALID, NSKTSH_TEST_SOLVER_V2}) {
        QString error;
        auto library = SolverLibrary::load(QString::fromUtf8(path), &error);
        QVERIFY2(library, qPrintable(error)); QVERIFY(!library->supportsV3());
        QVERIFY(!library->validateCapabilities(source.input, &error));
        QVERIFY(error.contains("ABI v3"));
        QCOMPARE(library->solve(source.input, callbacks, &error), NSKTSH_SOLVER_UNSUPPORTED_ABI);
        QVERIFY(host.progress.empty()); QVERIFY(host.frames.empty());
    }
}

void SolverLibraryTests::invalidV3RequestsNeverCallTheModule_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"abi", "size", "base-abi", "structures-size", "method", "hash", "object-id", "object-reserved",
            "footprint-nan", "reference-nan", "height", "owner-count", "owner-index", "owner-boundary", "invalid-neighbor",
            "missing-face", "duplicate-face", "face-object", "face-normal", "face-center", "face-bottom", "face-reserved-layout",
            "grid-index", "hierarchy", "mesh", "native", "v3-bits-in-v2"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}

void SolverLibraryTests::invalidV3RequestsNeverCallTheModule()
{
    QFETCH(QString, fault);
    QString error;
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_STRUCTURES_SOLVER), &error);
    QVERIFY2(library, qPrintable(error));
    InputV3 source; HostV2 host;
    std::array<nsktsh_solver_grid_v1, 2> grids{source.grid, source.grid};
    grids[1].parent_index = 0; grids[1].id = Text("child");
    auto& input = source.input; auto& request = input.structures;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (fault == "abi") input.abi_version = 2;
    else if (fault == "size") --input.struct_size;
    else if (fault == "base-abi") input.base.abi_version = 3;
    else if (fault == "structures-size") --request.struct_size;
    else if (fault == "method") request.method = 99;
    else if (fault == "hash") request.geometry_sha256 = Text("invalid");
    else if (fault == "object-id") source.object.id = Text("bad/id");
    else if (fault == "object-reserved") source.object.reserved = 1;
    else if (fault == "footprint-nan") source.footprint[0] = nan;
    else if (fault == "reference-nan") source.object.reference_z = nan;
    else if (fault == "height") source.object.top_elevation = source.object.base_elevation;
    else if (fault == "owner-count") --request.cell_owner_count;
    else if (fault == "owner-index") source.owners[12] = 2;
    else if (fault == "owner-boundary") source.owners[0] = 1;
    else if (fault == "invalid-neighbor") source.valid[6] = 0;
    else if (fault == "missing-face") --request.face_count;
    else if (fault == "duplicate-face") source.faces[1] = source.faces[0];
    else if (fault == "face-object") source.faces[0].object_index = 1;
    else if (fault == "face-normal") source.faces[0].normal_x = 1;
    else if (fault == "face-center") source.faces[0].center_x += 0.25;
    else if (fault == "face-bottom") source.faces[0].bottom_elevation += 0.1;
    else if (fault == "face-reserved-layout") --source.faces[0].struct_size;
    else if (fault == "grid-index") request.grid_index = 1;
    else if (fault == "hierarchy") { input.base.base.grids = grids.data(); input.base.base.grid_count = grids.size(); }
    else if (fault == "mesh") input.base.base.mesh_count = 1;
    else if (fault == "native") input.base.native_output.quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
    else if (fault == "v3-bits-in-v2") input.base.required_capabilities |= NSKTSH_SOLVER_CAP_RIGID_CELLS;
    const nsktsh_solver_host_v3 callbacks{NSKTSH_SOLVER_ABI_V3,
        static_cast<uint32_t>(sizeof(nsktsh_solver_host_v3)), host.callbacks, nullptr};
    QVERIFY(!library->validateCapabilities(input, &error)); QVERIFY(!error.isEmpty());
    QCOMPARE(library->solve(input, callbacks, &error), NSKTSH_SOLVER_INVALID_INPUT);
    QVERIFY(host.progress.empty()); QVERIFY(host.frames.empty());
}

void SolverLibraryTests::v3LoadCallbackIsRequired()
{
    InputV3 source; HostV2 host;
    QString error;
    auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_STRUCTURES_SOLVER), &error);
    QVERIFY2(library, qPrintable(error));
    const nsktsh_solver_host_v3 callbacks{NSKTSH_SOLVER_ABI_V3,
        static_cast<uint32_t>(sizeof(nsktsh_solver_host_v3)), host.callbacks, nullptr};
    QCOMPARE(library->solve(source.input, callbacks, &error), NSKTSH_SOLVER_INVALID_INPUT);
    QVERIFY(error.contains("callbacks")); QVERIFY(host.progress.empty());
}
#endif

#ifdef NSKTSH_TEST_SOLVER_MALFORMED_V3
void SolverLibraryTests::malformedV3DescriptorCannotHideBehindV1_data()
{
    QTest::addColumn<unsigned>("variant");
    for (unsigned variant = 0; variant <= 8; ++variant)
        QTest::newRow(qPrintable(QString::number(variant))) << variant;
}

void SolverLibraryTests::malformedV3DescriptorCannotHideBehindV1()
{
    QFETCH(unsigned, variant);
    QLibrary fixture(QString::fromUtf8(NSKTSH_TEST_SOLVER_MALFORMED_V3));
    QVERIFY2(fixture.load(), qPrintable(fixture.errorString()));
    using SetVariant = void (NSKTSH_SOLVER_CALL *)(uint32_t);
    const auto symbol = fixture.resolve("nsktsh_solver_fixture_variant"); QVERIFY(symbol);
    SetVariant select = nullptr;
    static_assert(sizeof(select) == sizeof(symbol)); std::memcpy(&select, &symbol, sizeof(select));
    select(variant);
    QString error;
    QVERIFY(!SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_MALFORMED_V3), &error));
    QVERIFY2(error.contains("ABI v3"), qPrintable(error));
}
#endif

QTEST_GUILESS_MAIN(SolverLibraryTests)
#include "SolverLibraryTests.moc"
