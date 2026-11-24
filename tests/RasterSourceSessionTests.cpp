#include "model/RasterSourceSession.h"
#include "model/RasterSessionBackend_p.h"
#include "model/RasterWorkspaceSourceAdapter.h"
#include "io/Hdf5Raster.h"
#include "io/Hdf5Support.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <map>
#include <optional>
#include <type_traits>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

static_assert(!std::is_convertible_v<RasterDisplayBlock, NormalizedRasterWindow>);
static_assert(!std::is_convertible_v<RasterDisplayBlock, RasterExactBlock>);

namespace {
// The harness never force-stops a thread or removes a source while its worker
// remains alive. A failed bounded shutdown preserves the owned fixture root.
struct Harness
{
    QTemporaryDir root;
    RasterSourceWorker worker;
    std::map<quint64, RasterSourceCompletion> pending;
    Harness() { root.setAutoRemove(false); }
    ~Harness()
    {
        worker.requestStop();
        QElapsedTimer timer; timer.start();
        while (!worker.isStopped() && timer.elapsed() < 10000) QTest::qWait(5);
        if (worker.isStopped()) root.remove();
        else qWarning("Raster candidate test worker did not stop; owned fixture preserved: %s", qPrintable(root.path()));
    }
    std::optional<RasterSourceCompletion> wait(quint64 id)
    {
        QElapsedTimer timer; timer.start();
        while (timer.elapsed() < 10000) {
            for (auto& value : worker.takeCompletions()) pending.emplace(value.requestId, std::move(value));
            const auto found = pending.find(id);
            if (found != pending.end()) {
                auto value = std::move(found->second); pending.erase(found); return value;
            }
            QTest::qWait(5);
        }
        return {};
    }
    RasterSourceSession open(const QString& path, QString* error)
    {
        RasterSessionOpenRequest request; request.locator = path;
        const quint64 id = worker.enqueueOpen(request, error);
        if (!id) return {};
        const auto completion = wait(id);
        if (!completion) { if (error) *error = QStringLiteral("No bounded open completion."); return {}; }
        if (error) *error = completion->error;
        return completion->session;
    }
};

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size();
}

QByteArray Asc()
{
    return "ncols 4\nnrows 3\nxllcorner 10\nyllcorner 20\ncellsize 2\nNODATA_value -9999\n"
        "0 1 2 3\n10 11 12 -9999\n20 21 22 23\n";
}

// Independent expected grid: 32GiB logical F64 data, tiny physical storage,
// explicit fill, one actual nonzero ROI. This is not physical-resource proof.
bool SparseTerrain(const QString& path)
{
    using Hdf5Support::Id;
    Hdf5Support::Guard guard;
    if (!guard.ready()) return false;
    const QJsonObject metadata{{"format", "nsktsh-raster-hdf5"}, {"schema_version", 1},
        {"rows", 65536}, {"columns", 65536}, {"quantity", "bathymetry_depth"},
        {"units", "m"}, {"orientation", "row_major_north_first"}, {"georeferenced", true},
        {"xll_corner", 10}, {"yll_corner", 20}, {"cell_size", 2}, {"nodata_value", 9999}};
    const QByteArray bytes = QJsonDocument(metadata).toJson(QJsonDocument::Compact);
    Id access = Hdf5Support::FileAccess();
    Id file(H5Fcreate(path.toUtf8().constData(), H5F_ACC_EXCL, H5P_DEFAULT, access.get()), H5Fclose);
    const hsize_t metadataShape[1]{static_cast<hsize_t>(bytes.size())};
    Id metadataSpace(H5Screate_simple(1, metadataShape, nullptr), H5Sclose);
    Id metadataDataset(file ? H5Dcreate2(file.get(), "/metadata", H5T_STD_U8LE, metadataSpace.get(),
        H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1, H5Dclose);
    if (!metadataDataset || H5Dwrite(metadataDataset.get(), H5T_NATIVE_UCHAR, H5S_ALL, H5S_ALL,
        H5P_DEFAULT, bytes.constData()) < 0) return false;
    const hsize_t shape[2]{65536, 65536}, chunks[2]{16, 16};
    Id space(H5Screate_simple(2, shape, nullptr), H5Sclose);
    Id properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
    const double fill = 9999;
    if (!space || !properties || H5Pset_chunk(properties.get(), 2, chunks) < 0 ||
        H5Pset_fill_value(properties.get(), H5T_NATIVE_DOUBLE, &fill) < 0 ||
        H5Pset_shuffle(properties.get()) < 0 || H5Pset_deflate(properties.get(), 4) < 0 ||
        H5Pset_fletcher32(properties.get()) < 0) return false;
    Id values(H5Dcreate2(file.get(), "/values", H5T_IEEE_F64LE, space.get(), H5P_DEFAULT,
        properties.get(), H5P_DEFAULT), H5Dclose);
    const hsize_t start[2]{60000, 61000}, count[2]{2, 3};
    Id memory(H5Screate_simple(2, count, nullptr), H5Sclose);
    const double expected[6]{11, 12, 13, 21, 22, 23};
    return values && memory && H5Sselect_hyperslab(space.get(), H5S_SELECT_SET, start, nullptr, count, nullptr) >= 0 &&
        H5Dwrite(values.get(), H5T_NATIVE_DOUBLE, memory.get(), space.get(), H5P_DEFAULT, expected) >= 0;
}
} // namespace

class RasterSourceSessionTests final : public QObject
{
    Q_OBJECT
private slots:
    void exactOriginalGeometryMaskAndCacheAreRetained();
    void writerAndAncestorRenameAreDeniedUntilTicketRelease();
    void wrongExpectedIdentityForeignAndOldSessionsAreRejected();
    void displayCarriesOriginalIndicesAndCannotBecomeExact();
    void cancellationAndSupersededCompletionCannotPublish();
    void queueAndRetainedResultMemoryStayBounded();
    void largeLogicalHdfUsesExactWindowAndDoesNotClaimPayloadValidation();
    void workspaceBindingAdapterKeepsLocatorSeparateAndRejectsAuxiliary();
    void nativeBackendRejectsOwnerThreadBeforeFileAccess();
};

void RasterSourceSessionTests::exactOriginalGeometryMaskAndCacheAreRetained()
{
#ifndef Q_OS_WIN
    QSKIP("Retained immutable source sessions require the verified Windows pin backend.");
#endif
    Harness test; const QString path = test.root.filePath(QString::fromUtf8("terrain-\xD1\x80\xD0\xB5\xD0\xBB.asc"));
    const QByteArray bytes = Asc(); QVERIFY(Write(path, bytes));
    QString error; const auto session = test.open(path, &error); QVERIFY2(session.isValid(), qPrintable(error));
    const auto* descriptor = session.descriptor(); QVERIFY(descriptor);
    QCOMPARE(descriptor->source.rows, 3); QCOMPARE(descriptor->source.columns, 4);
    QCOMPARE(descriptor->encodedBytes, static_cast<quint64>(bytes.size()));
    QCOMPARE(descriptor->source.sourceSha256, QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()));
    QVERIFY(descriptor->completePayloadValidated);
    const RasterWindowSelection selected{1, 1, 2, 3};
    const auto first = test.wait(test.worker.enqueueExact(session, selected, &error)); QVERIFY(first);
    QVERIFY2(first->exact, qPrintable(first->error));
    QCOMPARE(first->exact->window().elevations, (std::vector<double>{11, 12, -9999, 21, 22, 23}));
    QCOMPARE(first->exact->window().valid, (std::vector<std::uint8_t>{1, 1, 0, 1, 1, 1}));
    QCOMPARE(first->exact->window().source.rows, 3); QCOMPARE(first->exact->window().source.columns, 4);
    QCOMPARE(first->exact->window().xllCorner(), 12.0); QCOMPARE(first->exact->window().yllCorner(), 20.0);
    const auto second = test.wait(test.worker.enqueueExact(session, selected, &error)); QVERIFY(second);
    QCOMPARE(second->exact, first->exact);
    QCOMPARE(test.worker.stats().completedBackendReads, quint64{1});
    QCOMPARE(test.worker.stats().cacheHits, quint64{1});
    QVERIFY(test.worker.stats().peakReservedBytes <= RasterSourceWorker::MaximumReservedBytes);
}

void RasterSourceSessionTests::writerAndAncestorRenameAreDeniedUntilTicketRelease()
{
#ifndef Q_OS_WIN
    QSKIP("Windows native ownership control.");
#else
    Harness test; QVERIFY(QDir(test.root.path()).mkdir("held"));
    const QString path = test.root.filePath("held/terrain.asc"); QVERIFY(Write(path, Asc()));
    QString error; auto session = test.open(path, &error); QVERIFY2(session.isValid(), qPrintable(error));
    const QString native = QDir::toNativeSeparators(path);
    HANDLE write = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    const DWORD failure = GetLastError();
    if (write != INVALID_HANDLE_VALUE) CloseHandle(write);
    QVERIFY(write == INVALID_HANDLE_VALUE); QCOMPARE(failure, static_cast<DWORD>(ERROR_SHARING_VIOLATION));
    QVERIFY(!QDir(test.root.path()).rename("held", "renamed"));
    session = {};
    QTRY_COMPARE_WITH_TIMEOUT(test.worker.stats().activeSessions, qsizetype{0}, 5000);
    QVERIFY(QDir(test.root.path()).rename("held", "renamed"));
    QFile changed(test.root.filePath("renamed/terrain.asc")); QVERIFY(changed.open(QIODevice::ReadWrite));
#endif
}

void RasterSourceSessionTests::wrongExpectedIdentityForeignAndOldSessionsAreRejected()
{
#ifndef Q_OS_WIN
    QSKIP("Windows retained source sessions.");
#endif
    Harness test; const QString path = test.root.filePath("terrain.asc"); QVERIFY(Write(path, Asc()));
    RasterSessionOpenRequest captured; captured.locator = path; captured.expectedSourceSha256 = QString(64, QLatin1Char('a'));
    QString error; const auto rejected = test.wait(test.worker.enqueueOpen(captured, &error)); QVERIFY(rejected);
    QCOMPARE(rejected->status, RasterSourceCompletion::Status::Error); QVERIFY(!rejected->session.isValid());
    QVERIFY(rejected->error.contains("repair"));
    auto session = test.open(path, &error); QVERIFY2(session.isValid(), qPrintable(error));
    RasterSourceWorker other;
    QCOMPARE(other.enqueueExact(session, {0, 0, 1, 1}, &error), quint64{0});
    other.requestStop(); QTRY_VERIFY_WITH_TIMEOUT(other.isStopped(), 5000);
    test.worker.advanceGeneration();
    QCOMPARE(test.worker.enqueueExact(session, {0, 0, 1, 1}, &error), quint64{0});
    QTRY_COMPARE_WITH_TIMEOUT(test.worker.stats().activeSessions, qsizetype{0}, 5000);
    // Metadata is still an immutable value; it grants no new read admission.
    QCOMPARE(session.descriptor()->source.rows, 3);
}

void RasterSourceSessionTests::displayCarriesOriginalIndicesAndCannotBecomeExact()
{
#ifndef Q_OS_WIN
    QSKIP("Windows retained source sessions.");
#endif
    Harness test; const QString path = test.root.filePath("terrain.asc"); QVERIFY(Write(path, Asc()));
    QString error; const auto session = test.open(path, &error); QVERIFY2(session.isValid(), qPrintable(error));
    RasterDisplayRequest request; request.sourceWindow = {0, 0, 3, 4}; request.outputRows = 1; request.outputColumns = 2;
    const auto completion = test.wait(test.worker.enqueueDisplay(session, request, &error)); QVERIFY(completion);
    QVERIFY2(completion->display, qPrintable(completion->error)); QVERIFY(!completion->exact);
    QCOMPARE(completion->display->sourceRows(), (std::vector<int>{1}));
    QCOMPARE(completion->display->sourceColumns(), (std::vector<int>{1, 3}));
    QCOMPARE(completion->display->elevations(), (std::vector<double>{11, -9999}));
    QCOMPARE(completion->display->valid(), (std::vector<std::uint8_t>{1, 0}));
    QCOMPARE(session.descriptor()->source.rows, 3); QCOMPARE(session.descriptor()->source.columns, 4);
    request.sourceWindow = {0, 0, 1001, 1000};
    QCOMPARE(test.worker.enqueueDisplay(session, request, &error), quint64{0});
}

void RasterSourceSessionTests::cancellationAndSupersededCompletionCannotPublish()
{
#ifndef Q_OS_WIN
    QSKIP("Windows retained source sessions.");
#endif
    Harness test; const QString path = test.root.filePath("terrain.asc"); QVERIFY(Write(path, Asc()));
    RasterSessionOpenRequest request; request.locator = path;
    QString error; const quint64 cancelled = test.worker.enqueueOpen(request, &error); QVERIFY(cancelled != 0);
    QVERIFY(test.worker.cancel(cancelled));
    const auto first = test.wait(cancelled); QVERIFY(first);
    QCOMPARE(first->status, RasterSourceCompletion::Status::Cancelled); QVERIFY(!first->session.isValid());
    const quint64 superseded = test.worker.enqueueOpen(request, &error); QVERIFY(superseded != 0);
    test.worker.advanceGeneration();
    const auto second = test.wait(superseded); QVERIFY(second);
    QCOMPARE(second->status, RasterSourceCompletion::Status::Superseded); QVERIFY(!second->session.isValid());
    QTRY_COMPARE_WITH_TIMEOUT(test.worker.stats().activeSessions, qsizetype{0}, 5000);
}

void RasterSourceSessionTests::queueAndRetainedResultMemoryStayBounded()
{
#ifndef Q_OS_WIN
    QSKIP("Windows retained source sessions.");
#endif
    Harness test; const QString path = test.root.filePath("bounded.h5");
    Hdf5RasterMetadata metadata; metadata.rows = 1024; metadata.columns = 1024;
    QVERIFY(Hdf5Raster::write(path, metadata, [](int row, int column, int count, double* values) {
        for (int index = 0; index < count; ++index) values[index] = 1.0 + row + column + index;
        return true;
    }));
    QString error; const auto session = test.open(path, &error); QVERIFY2(session.isValid(), qPrintable(error));
    std::vector<quint64> ids;
    for (int index = 0; index < RasterSourceWorker::MaximumOutstanding; ++index) {
        const quint64 id = test.worker.enqueueExact(session, {2000, 0, 1, 1}, &error); QVERIFY2(id != 0, qPrintable(error)); ids.push_back(id);
    }
    QCOMPARE(test.worker.enqueueExact(session, {0, 0, 1, 1}, &error), quint64{0});
    QVERIFY(error.contains("queue"));
    for (const auto id : ids) { const auto completion = test.wait(id); QVERIFY(completion); QCOMPARE(completion->status, RasterSourceCompletion::Status::Error); }
    std::vector<std::shared_ptr<const RasterExactBlock>> held;
    bool memoryRejected = false;
    for (int row = 0; row < 24; ++row) {
        const auto completion = test.wait(test.worker.enqueueExact(session, {row, 0, 1000, 1000}, &error)); QVERIFY(completion);
        if (!completion->exact) { QVERIFY(completion->error.contains("budget")); memoryRejected = true; break; }
        held.push_back(completion->exact);
    }
    QVERIFY(memoryRejected); QVERIFY(held.size() >= 2);
    const auto measured = test.worker.stats();
    QVERIFY(measured.reservedBytes <= RasterSourceWorker::MaximumReservedBytes);
    QVERIFY(measured.peakReservedBytes <= RasterSourceWorker::MaximumReservedBytes);
    QVERIFY(measured.cacheBytes <= RasterSourceWorker::MaximumCacheBytes);
    // Cache eviction does not free accounted values held by a tool.
    QCOMPARE(held.front()->window().elevations.front(), -1.0);
    held.clear();
    const auto retry = test.wait(test.worker.enqueueExact(session, {23, 0, 1000, 1000}, &error)); QVERIFY(retry);
    QVERIFY2(retry->exact, qPrintable(retry->error));
}

void RasterSourceSessionTests::largeLogicalHdfUsesExactWindowAndDoesNotClaimPayloadValidation()
{
#ifndef Q_OS_WIN
    QSKIP("Windows retained source sessions.");
#endif
    Harness test; const QString path = test.root.filePath("logical-32g.h5"); QVERIFY(SparseTerrain(path));
    QVERIFY(QFileInfo(path).size() < 1024 * 1024); // tiny physical fixture, no throughput claim
    NormalizedRaster full; QString error; QVERIFY(!RasterSource::read(path, full, &error)); QVERIFY(full.elevations.empty());
    const auto session = test.open(path, &error); QVERIFY2(session.isValid(), qPrintable(error));
    QCOMPARE(session.descriptor()->source.rows, 65536); QCOMPARE(session.descriptor()->source.columns, 65536);
    QVERIFY(!session.descriptor()->completePayloadValidated);
    const auto result = test.wait(test.worker.enqueueExact(session, {60000, 61000, 2, 3}, &error)); QVERIFY(result);
    QVERIFY2(result->exact, qPrintable(result->error));
    QCOMPARE(result->exact->window().elevations, (std::vector<double>{-11, -12, -13, -21, -22, -23}));
    QCOMPARE(result->exact->window().valid, (std::vector<std::uint8_t>{1, 1, 1, 1, 1, 1}));
    QCOMPARE(result->exact->window().xllCorner(), 122010.0); QCOMPARE(result->exact->window().yllCorner(), 11088.0);
    QVERIFY(!session.descriptor()->completePayloadValidated);
    const auto fill = test.wait(test.worker.enqueueExact(session, {60000, 60999, 1, 2}, &error)); QVERIFY(fill); QVERIFY(fill->exact);
    QCOMPARE(fill->exact->window().valid, (std::vector<std::uint8_t>{0, 1}));
    QVERIFY(test.worker.stats().peakReservedBytes <= RasterSourceWorker::MaximumReservedBytes);
}

void RasterSourceSessionTests::workspaceBindingAdapterKeepsLocatorSeparateAndRejectsAuxiliary()
{
#ifndef Q_OS_WIN
    QSKIP("Windows retained source sessions.");
#endif
    Harness test; const QString path = test.root.filePath("terrain.asc"); QVERIFY(Write(path, Asc()));
    QString error; const auto session = test.open(path, &error); QVERIFY2(session.isValid(), qPrintable(error));
    WorkspaceSourceBinding binding;
    QVERIFY2(RasterWorkspaceSourceAdapter::admitted(session, {}, {}, binding, &error), qPrintable(error));
    QVERIFY(binding.terrain); QVERIFY(binding.terrain->horizontalCrs.isEmpty()); QVERIFY(binding.terrain->verticalDatum.isEmpty());
    QVERIFY(!QJsonDocument(binding.toJson()).toJson(QJsonDocument::Compact).contains(path.toUtf8()));
    const auto fingerprint = binding.fingerprint();
    RasterSessionOpenRequest captured;
    QVERIFY(RasterWorkspaceSourceAdapter::capture(path, binding, {}, captured, &error));
    QCOMPARE(captured.expectedSourceSha256, session.descriptor()->source.sourceSha256);
    QCOMPARE(captured.locator, path); QCOMPARE(binding.fingerprint(), fingerprint);
    auto auxiliary = binding; auxiliary.quantity = WorkspaceInputQuantity::ManningCoefficient;
    auxiliary.terrain.reset(); auxiliary.format = QStringLiteral("opaque-manning-v1"); QVERIFY(auxiliary.validate(&error));
    const auto old = captured.locator;
    QVERIFY(!RasterWorkspaceSourceAdapter::capture(path, auxiliary, {}, captured, &error)); QCOMPARE(captured.locator, old);
}

void RasterSourceSessionTests::nativeBackendRejectsOwnerThreadBeforeFileAccess()
{
#ifndef Q_OS_WIN
    QSKIP("Windows backend owner-thread boundary.");
#else
    QString error;
    const auto backend = RasterSessionBackend::open(QStringLiteral("missing-source-that-must-not-be-opened.h5"), {}, {}, &error);
    QVERIFY(!backend); QVERIFY(error.contains("worker"));
#endif
}

QTEST_GUILESS_MAIN(RasterSourceSessionTests)
#include "RasterSourceSessionTests.moc"
