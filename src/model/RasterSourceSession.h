#pragma once

#include "ProjectMountLease.h"
#include "RasterSource.h"

#include <QString>
#include <QtGlobal>
#include <atomic>
#include <memory>
#include <optional>
#include <vector>

// Captured adapter input, not a second persisted WorkspaceSourceBinding.
// WorkspaceLayerData.sourcePath remains its only persisted locator. The shared
// binding supplies SHA/size/metadata; runtime generation is never serialized.
struct RasterSessionOpenRequest
{
    QString locator;
    RasterImportOptions importOptions;
    QString expectedSourceSha256; // empty only for explicit first admission
    std::optional<quint64> expectedEncodedBytes;
    std::optional<RasterSourceMetadata> expectedMetadata;
    ProjectMountLeaseSet capturedLifetime;
};

struct RasterSessionDescriptor
{
    RasterSourceMetadata source; // original dimensions and positive-up metadata
    quint64 encodedBytes = 0;
    QString contentKey; // SHA of original identity + interpretation, no locator
    // HDF5 admission has NOT decoded unselected payload. ASC/Z admission has.
    bool completePayloadValidated = false;
};

struct RasterWindowSelection
{
    int row = 0, column = 0, rows = 0, columns = 0;
    bool operator==(const RasterWindowSelection&) const = default;
};

class RasterSourceWorker;
class RasterBudgetReservation;
struct RasterSessionTicket;

// Copying/destroying a handle performs no file I/O. The serial worker retains
// and eventually releases the native backend while a ticket is still held.
class RasterSourceSession final
{
public:
    RasterSourceSession() = default;
    bool isValid() const { return static_cast<bool>(ticket_); }
    const RasterSessionDescriptor* descriptor() const;
private:
    friend class RasterSourceWorker;
    explicit RasterSourceSession(std::shared_ptr<const RasterSessionTicket> ticket);
    std::shared_ptr<const RasterSessionTicket> ticket_;
};

class RasterExactBlock final
{
public:
    const NormalizedRasterWindow& window() const { return window_; }
    const QString& contentKey() const { return contentKey_; }
private:
    friend class RasterSourceWorker;
    NormalizedRasterWindow window_;
    QString contentKey_;
    std::shared_ptr<RasterBudgetReservation> reservation_;
};

// A display result is intentionally not an exact block/window. Every pixel
// carries its original source index and an explicit mask. No numerical caller
// may substitute these selected samples for the complete source rectangle.
class RasterDisplayBlock final
{
public:
    const RasterWindowSelection& sourceWindow() const { return sourceWindow_; }
    int rows() const { return rows_; }
    int columns() const { return columns_; }
    const std::vector<double>& elevations() const { return elevations_; }
    const std::vector<std::uint8_t>& valid() const { return valid_; }
    const std::vector<int>& sourceRows() const { return sourceRows_; }
    const std::vector<int>& sourceColumns() const { return sourceColumns_; }
    const QString& contentKey() const { return contentKey_; }
private:
    friend class RasterSourceWorker;
    RasterWindowSelection sourceWindow_;
    int rows_ = 0, columns_ = 0;
    std::vector<double> elevations_;
    std::vector<std::uint8_t> valid_;
    std::vector<int> sourceRows_, sourceColumns_;
    QString contentKey_;
    std::shared_ptr<RasterBudgetReservation> reservation_;
};

struct RasterDisplayRequest
{
    RasterWindowSelection sourceWindow;
    int outputRows = 0, outputColumns = 0;
    // First core slice only: exact bounded input rectangle, then deterministic
    // nearest sample display. Whole-source sparse/progressive overview is not
    // implemented by widening these existing 1M/16MiB input bounds.
};

struct RasterSourceCompletion
{
    enum class Kind { Open, Exact, Display };
    enum class Status { Ready, Cancelled, Superseded, Error };
    quint64 requestId = 0, generation = 0;
    Kind kind = Kind::Open;
    Status status = Status::Error;
    RasterSourceSession session;
    std::shared_ptr<const RasterExactBlock> exact;
    std::shared_ptr<const RasterDisplayBlock> display;
    QString error;
private:
    friend class RasterSourceWorker;
    std::shared_ptr<RasterBudgetReservation> metadataReservation_;
};

struct RasterSourceWorkerStats
{
    quint64 generation = 0, reservedBytes = 0, peakReservedBytes = 0;
    quint64 cacheBytes = 0, cacheHits = 0, cacheMisses = 0;
    quint64 completedBackendReads = 0, completedBackendCells = 0;
    qsizetype queued = 0, completed = 0, activeSessions = 0;
    bool active = false, stopping = false, stopped = false;
    bool cleanupComplete = false; // backend cleanup only; stopped also proves native/TLS exit on Windows
};

// One instance per Project. Enqueue/drain/generation/cancel never access files.
// There are no GUI callbacks or QObject pointers: an owner polls/drains bounded
// immutable completions and publishes only its captured current generation.
// Destruction requests retirement without joining a worker on the GUI thread.
class RasterSourceWorker final
{
public:
    static constexpr quint64 MaximumReservedBytes = 128ULL * 1024 * 1024;
    static constexpr quint64 MaximumCacheBytes = 48ULL * 1024 * 1024;
    static constexpr qsizetype MaximumOutstanding = 64;
    static constexpr qsizetype MaximumSessions = 64;
    static constexpr qsizetype MaximumCacheEntries = 256;
    static constexpr qsizetype MaximumCapturedRoots = 64;

    RasterSourceWorker();
    ~RasterSourceWorker();
    RasterSourceWorker(const RasterSourceWorker&) = delete;
    RasterSourceWorker& operator=(const RasterSourceWorker&) = delete;

    quint64 generation() const;
    quint64 advanceGeneration(); // cancels older requests, retires old sessions
    quint64 enqueueOpen(const RasterSessionOpenRequest& request, QString* error = nullptr);
    quint64 enqueueExact(const RasterSourceSession& session, const RasterWindowSelection& window,
        QString* error = nullptr);
    quint64 enqueueDisplay(const RasterSourceSession& session, const RasterDisplayRequest& display,
        QString* error = nullptr);
    bool cancel(quint64 requestId);
    std::vector<RasterSourceCompletion> takeCompletions();
    RasterSourceWorkerStats stats() const;
    void requestStop();
    bool isStopped() const;

private:
    struct State;
    std::shared_ptr<State> state_;
    static void run(const std::shared_ptr<State>& state);
    static std::shared_ptr<const RasterExactBlock> exact(
        const std::shared_ptr<State>& state, const RasterSourceSession& session,
        const RasterWindowSelection& selection, const LoadControl& control, QString* error);
};
