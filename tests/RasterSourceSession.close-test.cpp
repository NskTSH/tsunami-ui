// TEST-ONLY VARIANT: do not register in production or link alongside normal session object.
#ifndef TSUNAMI_UI_RASTER_CLOSE_TEST_HOOKS
#error This object is exclusively the controlled actual-HDF-close fixture variant.
#endif
#include "RasterCloseTestProgress_p.h"

#include "RasterSourceSession.h"
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "RasterSessionBackend_p.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <limits>
#include <list>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

namespace {
constexpr quint64 StateBytes = 8ULL * 1024 * 1024;
constexpr quint64 RequestBytes = 64ULL * 1024;
constexpr quint64 SessionBytes = 256ULL * 1024;
constexpr quint64 ResultOverheadBytes = 64ULL * 1024;
constexpr quint64 DecoderScratchBytes = 16ULL * 1024 * 1024;
static_assert(sizeof(double) == 8 && sizeof(std::uint8_t) == 1);

bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }

bool Hash(const QString& value)
{
    if (value.size() != 64) return false;
    for (const QChar character : value)
        if (!(character >= QLatin1Char('0') && character <= QLatin1Char('9')) &&
            !(character >= QLatin1Char('a') && character <= QLatin1Char('f'))) return false;
    return true;
}

bool Window(const RasterWindowSelection& window, QString* error)
{
    if (window.row < 0 || window.column < 0 || window.rows <= 0 || window.columns <= 0)
        return Fail(error, QStringLiteral("Select a positive source rectangle with nonnegative original indices."));
    const quint64 cells = static_cast<quint64>(window.rows) * static_cast<quint64>(window.columns);
    const RasterWindowLimits limits;
    if (cells > limits.maximumCells || cells > limits.maximumDecodedBytes / 9)
        return Fail(error, QStringLiteral("Select at most 1,000,000 exact source cells within the 16 MiB values-and-mask budget."));
    return true;
}

bool SameMetadata(const RasterSourceMetadata& left, const RasterSourceMetadata& right)
{
    return left.rows == right.rows && left.columns == right.columns &&
        left.format == right.format && left.sourceSha256 == right.sourceSha256 &&
        left.importOptions == right.importOptions &&
        left.normalizationRecord() == right.normalizationRecord();
}

QString ContentKey(const RasterSourceMetadata& metadata, quint64 encodedBytes)
{
    const QJsonObject identity{{QStringLiteral("version"), 1},
        {QStringLiteral("source_sha256"), metadata.sourceSha256},
        {QStringLiteral("encoded_bytes"), QString::number(encodedBytes)},
        {QStringLiteral("rows"), metadata.rows}, {QStringLiteral("columns"), metadata.columns},
        {QStringLiteral("format"), metadata.format},
        {QStringLiteral("normalization"), metadata.normalizationRecord()},
        {QStringLiteral("import"), metadata.importOptions.toJson()}};
    return QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(identity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
}

QString WindowKey(const QString& content, const RasterWindowSelection& window)
{
    return content + QLatin1Char(':') + QString::number(window.row) + QLatin1Char(':') +
        QString::number(window.column) + QLatin1Char(':') + QString::number(window.rows) +
        QLatin1Char(':') + QString::number(window.columns);
}

struct NativeThreadExit
{
    std::atomic_bool issued{false}, entered{false}, failed{false};
    std::atomic<quintptr> handle{0};
    ~NativeThreadExit()
    {
#ifdef Q_OS_WIN
        if (const auto owned = handle.load()) CloseHandle(reinterpret_cast<HANDLE>(owned));
#endif
    }
};

struct BudgetState
{
    std::mutex mutex;
    quint64 used = 0, peak = 0;
};
} // namespace

class RasterBudgetReservation final
{
public:
    ~RasterBudgetReservation()
    {
        std::lock_guard lock(state_->mutex);
        state_->used -= bytes_;
    }
    quint64 bytes() const { return bytes_; } // immutable after publication
    static std::shared_ptr<RasterBudgetReservation> reserve(
        const std::shared_ptr<BudgetState>& state, quint64 bytes)
    {
        // Allocate the control block before taking the accounting mutex. An
        // allocation failure must not invoke a deleter which relocks it.
        auto reservation = std::shared_ptr<RasterBudgetReservation>(new RasterBudgetReservation(state, 0));
        std::lock_guard lock(state->mutex);
        if (bytes > RasterSourceWorker::MaximumReservedBytes - state->used) return {};
        reservation->bytes_ = bytes;
        state->used += bytes;
        state->peak = std::max(state->peak, state->used);
        return reservation;
    }
    // Transfer already reserved scratch to a completed vector's actual
    // capacity, without an unaccounted allocation interval or widening budget.
    bool transferFrom(RasterBudgetReservation& scratch, quint64 bytes)
    {
        if (state_ != scratch.state_) return false;
        std::lock_guard lock(state_->mutex);
        if (bytes > scratch.bytes_ || bytes > std::numeric_limits<quint64>::max() - bytes_) return false;
        scratch.bytes_ -= bytes; bytes_ += bytes;
        return true;
    }
private:
    RasterBudgetReservation(std::shared_ptr<BudgetState> state, quint64 bytes)
        : state_(std::move(state)), bytes_(bytes) {}
    std::shared_ptr<BudgetState> state_;
    quint64 bytes_;
};

struct RasterSessionTicket
{
    quint64 id = 0, generation = 0;
    RasterSessionDescriptor descriptor;
    std::weak_ptr<void> owner;
    std::shared_ptr<RasterBudgetReservation> reservation;
    std::function<void()> released;
    ~RasterSessionTicket() { if (released) released(); }
};

struct RasterSourceWorker::State
{
    struct Job {
        quint64 id = 0, generation = 0;
        RasterSourceCompletion::Kind kind = RasterSourceCompletion::Kind::Open;
        RasterSessionOpenRequest open;
        RasterSourceSession session;
        RasterWindowSelection window;
        RasterDisplayRequest display;
        std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
        std::shared_ptr<RasterBudgetReservation> reservation;
    };
    struct Session {
        std::weak_ptr<const RasterSessionTicket> ticket;
        quint64 generation = 0;
        std::unique_ptr<RasterSessionBackend> backend;
        ProjectMountLeaseSet lifetime;
    };
    struct Cached {
        QString key;
        std::shared_ptr<const RasterExactBlock> block;
        quint64 bytes = 0;
    };

    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Job> jobs;
    std::vector<RasterSourceCompletion> completions;
    std::shared_ptr<std::atomic_bool> activeCancel;
    quint64 activeId = 0, nextRequest = 1, nextSession = 1;
    std::atomic<quint64> generation{1}, retireEpoch{0};
    std::atomic_bool stopping{false}, stopped{false};
    std::shared_ptr<NativeThreadExit> nativeExit = std::make_shared<NativeThreadExit>();
    std::shared_ptr<BudgetState> budget = std::make_shared<BudgetState>();
    std::shared_ptr<RasterBudgetReservation> baseReservation;

    // Accessed only by the serial reader, never under a GUI-held mutex.
    std::map<quint64, Session> sessions;
    std::list<Cached> cache;
    std::atomic<quint64> cacheBytes{0}, hits{0}, misses{0}, reads{0}, cells{0};
    std::atomic<qsizetype> sessionCount{0};

    void reap()
    {
        const quint64 current = generation.load();
        for (auto iterator = sessions.begin(); iterator != sessions.end();) {
            if (iterator->second.generation != current || iterator->second.ticket.expired())
                iterator = sessions.erase(iterator); // close pins/release leases on worker
            else ++iterator;
        }
        sessionCount = static_cast<qsizetype>(sessions.size());
    }
    void evictOne()
    {
        if (cache.empty()) return;
        cacheBytes.fetch_sub(cache.back().bytes);
        cache.pop_back(); // consumers may still own an accounted immutable block
    }
    std::shared_ptr<RasterBudgetReservation> reserve(quint64 bytes)
    {
        auto value = RasterBudgetReservation::reserve(budget, bytes);
        while (!value && !cache.empty()) { evictOne(); value = RasterBudgetReservation::reserve(budget, bytes); }
        return value;
    }
};

RasterSourceSession::RasterSourceSession(std::shared_ptr<const RasterSessionTicket> ticket)
    : ticket_(std::move(ticket)) {}
const RasterSessionDescriptor* RasterSourceSession::descriptor() const
{ return ticket_ ? &ticket_->descriptor : nullptr; }

RasterSourceWorker::RasterSourceWorker() : state_(std::make_shared<State>())
{
    state_->baseReservation = RasterBudgetReservation::reserve(state_->budget, StateBytes);
    state_->completions.reserve(MaximumOutstanding);
    const auto retained = state_;
    state_->nativeExit->issued = true;
    std::thread([retained] {
#ifdef Q_OS_WIN
        HANDLE owned = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &owned,
                SYNCHRONIZE | THREAD_QUERY_LIMITED_INFORMATION, FALSE, 0)) retained->nativeExit->failed = true;
        else retained->nativeExit->handle.store(reinterpret_cast<quintptr>(owned), std::memory_order_release);
        retained->nativeExit->entered.store(true, std::memory_order_release);
#endif
        run(retained);
        // Cleanup flag is set by run; this closure/CRT/TLS tail still belongs
        // to the native thread. The outer worker/registry owns its handle.
    }).detach();
}

RasterSourceWorker::~RasterSourceWorker() { requestStop(); }
quint64 RasterSourceWorker::generation() const { return state_->generation.load(); }

quint64 RasterSourceWorker::advanceGeneration()
{
    std::lock_guard lock(state_->mutex);
    const quint64 previous = state_->generation.load();
    if (previous == std::numeric_limits<quint64>::max()) state_->stopping = true;
    else state_->generation = previous + 1;
    if (state_->activeCancel) *state_->activeCancel = true;
    for (const auto& job : state_->jobs) *job.cancelled = true;
    state_->retireEpoch.fetch_add(1);
    state_->wake.notify_one();
    return state_->generation.load();
}

quint64 RasterSourceWorker::enqueueOpen(const RasterSessionOpenRequest& request, QString* error)
{
    if (error) error->clear();
    if (request.locator.isEmpty() || request.locator.size() > 32767 ||
        request.locator.contains(QChar::Null) || !request.importOptions.validate(error)) {
        if (error && error->isEmpty()) *error = QStringLiteral("Select a bounded ordinary source locator.");
        return 0;
    }
    if (request.capturedLifetime.size() > static_cast<std::size_t>(MaximumCapturedRoots)) {
        Fail(error, QStringLiteral("Capture only the retained source roots needed by this raster request (at most 64).")); return 0;
    }
    if ((!request.expectedSourceSha256.isEmpty() && !Hash(request.expectedSourceSha256)) ||
        (request.expectedEncodedBytes && (*request.expectedEncodedBytes == 0 ||
            *request.expectedEncodedBytes > RasterSourceLimits{}.maximumFileBytes))) {
        Fail(error, QStringLiteral("The captured original source identity is invalid or exceeds source admission.")); return 0;
    }
    if (request.expectedMetadata && (request.expectedSourceSha256.isEmpty() ||
        request.expectedMetadata->sourceSha256 != request.expectedSourceSha256 ||
        request.expectedMetadata->importOptions != request.importOptions)) {
        Fail(error, QStringLiteral("Captured metadata, original SHA and interpretation disagree.")); return 0;
    }
    if (request.expectedMetadata) {
        const auto& metadata = *request.expectedMetadata;
        if (metadata.rows <= 0 || metadata.columns <= 0 ||
            static_cast<quint64>(metadata.rows) > RasterSourceLimits{}.maximumSourceCells / static_cast<quint64>(metadata.columns) ||
            (metadata.format != QStringLiteral("asc") && metadata.format != QStringLiteral("z") && metadata.format != QStringLiteral("hdf5")) ||
            !RasterSource::validateNormalizationRecord(metadata.normalizationRecord(), error)) {
            if (error && error->isEmpty()) *error = QStringLiteral("Captured terrain metadata exceeds its original geometry/type contract.");
            return 0;
        }
    }
    auto reservation = RasterBudgetReservation::reserve(state_->budget, RequestBytes);
    if (!reservation) { Fail(error, QStringLiteral("The project raster memory budget is held by active consumers; close a tool or retry.")); return 0; }
    std::lock_guard lock(state_->mutex);
    if (state_->stopping || state_->jobs.size() + state_->completions.size() + (state_->activeId ? 1 : 0) >=
        static_cast<std::size_t>(MaximumOutstanding) || state_->nextRequest == std::numeric_limits<quint64>::max()) {
        Fail(error, QStringLiteral("The raster worker is stopping or its 64-request queue is full. Drain results and retry.")); return 0;
    }
    State::Job job;
    job.id = state_->nextRequest++; job.generation = state_->generation;
    job.open = request; job.reservation = std::move(reservation);
    const quint64 id = job.id;
    state_->jobs.push_back(std::move(job)); state_->wake.notify_one();
    return id;
}

quint64 RasterSourceWorker::enqueueExact(const RasterSourceSession& session,
    const RasterWindowSelection& window, QString* error)
{
    if (error) error->clear();
    if (!Window(window, error)) return 0;
    if (!session.ticket_ || session.ticket_->owner.lock().get() != state_.get() ||
        session.ticket_->generation != state_->generation.load()) {
        Fail(error, QStringLiteral("The source session belongs to an old project generation or another worker.")); return 0;
    }
    auto reservation = RasterBudgetReservation::reserve(state_->budget, RequestBytes);
    if (!reservation) { Fail(error, QStringLiteral("The project raster memory budget is held by active consumers.")); return 0; }
    std::lock_guard lock(state_->mutex);
    if (state_->stopping || state_->jobs.size() + state_->completions.size() + (state_->activeId ? 1 : 0) >=
        static_cast<std::size_t>(MaximumOutstanding) || state_->nextRequest == std::numeric_limits<quint64>::max()) {
        Fail(error, QStringLiteral("The raster worker is stopping or its 64-request queue is full.")); return 0;
    }
    State::Job job;
    job.id = state_->nextRequest++; job.generation = state_->generation;
    job.kind = RasterSourceCompletion::Kind::Exact; job.session = session;
    job.window = window; job.reservation = std::move(reservation);
    const quint64 id = job.id;
    state_->jobs.push_back(std::move(job)); state_->wake.notify_one();
    return id;
}

quint64 RasterSourceWorker::enqueueDisplay(const RasterSourceSession& session,
    const RasterDisplayRequest& display, QString* error)
{
    if (error) error->clear();
    if (!Window(display.sourceWindow, error)) return 0;
    if (display.outputRows <= 0 || display.outputColumns <= 0 || display.outputRows > 1024 ||
        display.outputColumns > 1024 || display.outputRows > display.sourceWindow.rows ||
        display.outputColumns > display.sourceWindow.columns) {
        Fail(error, QStringLiteral("Display samples need 1..1024 rows/columns within the exact bounded source rectangle.")); return 0;
    }
    if (!session.ticket_ || session.ticket_->owner.lock().get() != state_.get() ||
        session.ticket_->generation != state_->generation.load()) {
        Fail(error, QStringLiteral("The source session belongs to an old project generation or another worker.")); return 0;
    }
    auto reservation = RasterBudgetReservation::reserve(state_->budget, RequestBytes);
    if (!reservation) { Fail(error, QStringLiteral("The project raster memory budget is held by active consumers.")); return 0; }
    std::lock_guard lock(state_->mutex);
    if (state_->stopping || state_->jobs.size() + state_->completions.size() + (state_->activeId ? 1 : 0) >=
        static_cast<std::size_t>(MaximumOutstanding) || state_->nextRequest == std::numeric_limits<quint64>::max()) {
        Fail(error, QStringLiteral("The raster worker is stopping or its 64-request queue is full.")); return 0;
    }
    State::Job job;
    job.id = state_->nextRequest++; job.generation = state_->generation;
    job.kind = RasterSourceCompletion::Kind::Display; job.session = session;
    job.display = display; job.reservation = std::move(reservation);
    const quint64 id = job.id;
    state_->jobs.push_back(std::move(job)); state_->wake.notify_one();
    return id;
}

bool RasterSourceWorker::cancel(quint64 requestId)
{
    std::lock_guard lock(state_->mutex);
    if (state_->activeId == requestId && state_->activeCancel) { *state_->activeCancel = true; return true; }
    for (const auto& job : state_->jobs) if (job.id == requestId) { *job.cancelled = true; return true; }
    for (auto& completion : state_->completions) if (completion.requestId == requestId) {
        completion.status = RasterSourceCompletion::Status::Cancelled;
        completion.session = {}; completion.exact.reset(); completion.display.reset();
        completion.error = QStringLiteral("Raster request cancelled before publication.");
        return true;
    }
    return false;
}

std::vector<RasterSourceCompletion> RasterSourceWorker::takeCompletions()
{
    std::lock_guard lock(state_->mutex);
    std::vector<RasterSourceCompletion> output;
    output.swap(state_->completions);
    for (auto& completion : output) if (completion.generation != state_->generation.load()) {
        completion.status = RasterSourceCompletion::Status::Superseded;
        completion.session = {}; completion.exact.reset(); completion.display.reset();
        completion.error = QStringLiteral("Raster request superseded by a new source/project generation.");
    }
    return output;
}

RasterSourceWorkerStats RasterSourceWorker::stats() const
{
    RasterSourceWorkerStats output;
    {
        std::lock_guard lock(state_->mutex);
        output.queued = static_cast<qsizetype>(state_->jobs.size());
        output.completed = static_cast<qsizetype>(state_->completions.size());
        output.active = state_->activeId != 0;
    }
    {
        std::lock_guard lock(state_->budget->mutex);
        output.reservedBytes = state_->budget->used; output.peakReservedBytes = state_->budget->peak;
    }
    output.generation = state_->generation; output.cacheBytes = state_->cacheBytes;
    output.cacheHits = state_->hits; output.cacheMisses = state_->misses;
    output.completedBackendReads = state_->reads; output.completedBackendCells = state_->cells;
    output.activeSessions = state_->sessionCount;
    output.stopping = state_->stopping; output.cleanupComplete = state_->stopped; output.stopped = isStopped();
    return output;
}

void RasterSourceWorker::requestStop()
{
    state_->stopping = true;
    std::lock_guard lock(state_->mutex);
    if (state_->activeCancel) *state_->activeCancel = true;
    for (const auto& job : state_->jobs) *job.cancelled = true;
    state_->wake.notify_one();
}
bool RasterSourceWorker::isStopped() const
{
    if (!state_->stopped.load()) return false;
#ifdef Q_OS_WIN
    const auto& native = state_->nativeExit;
    if (!native->issued.load() || !native->entered.load(std::memory_order_acquire) || native->failed.load()) return false;
    const auto owned = native->handle.load(std::memory_order_acquire);
    return owned && WaitForSingleObject(reinterpret_cast<HANDLE>(owned), 0) == WAIT_OBJECT_0;
#else
    // No source admission/runtime integration is offered off Windows by this
    // candidate. This fallback is only the original unsupported core harness.
    return state_->stopped.load();
#endif
}

std::shared_ptr<const RasterExactBlock> RasterSourceWorker::exact(
    const std::shared_ptr<State>& state, const RasterSourceSession& session,
    const RasterWindowSelection& selection, const LoadControl& control, QString* error)
{
    if (control.isCancelled()) return {};
    if (!session.ticket_ || session.ticket_->generation != state->generation.load()) {
        Fail(error, QStringLiteral("The source session is superseded.")); return {};
    }
    const auto found = state->sessions.find(session.ticket_->id);
    if (found == state->sessions.end() || found->second.ticket.lock() != session.ticket_ ||
        !found->second.backend->verify(error)) {
        if (error && error->isEmpty()) *error = QStringLiteral("The native source session is no longer admitted.");
        return {};
    }
    const auto& metadata = session.ticket_->descriptor.source;
    if (!Window(selection, error) || selection.row >= metadata.rows || selection.column >= metadata.columns ||
        selection.rows > metadata.rows - selection.row || selection.columns > metadata.columns - selection.column) {
        if (error && error->isEmpty()) *error = QStringLiteral("The selected rectangle is outside the original source.");
        return {};
    }
    const QString key = WindowKey(session.ticket_->descriptor.contentKey, selection);
    for (auto iterator = state->cache.begin(); iterator != state->cache.end(); ++iterator) if (iterator->key == key) {
        const auto block = iterator->block;
        state->cache.splice(state->cache.begin(), state->cache, iterator);
        state->hits.fetch_add(1);
        return control.isCancelled() ? std::shared_ptr<const RasterExactBlock>{} : block;
    }
    state->misses.fetch_add(1);
    const quint64 count = static_cast<quint64>(selection.rows) * static_cast<quint64>(selection.columns);
    auto reservation = state->reserve(count * 9 + ResultOverheadBytes);
    auto scratch = state->reserve(DecoderScratchBytes);
    if (!reservation || !scratch) {
        Fail(error, QStringLiteral("The 128 MiB project raster budget is held by active tools/results; release a consumer and retry.")); return {};
    }
    auto block = std::shared_ptr<RasterExactBlock>(new RasterExactBlock);
    block->reservation_ = std::move(reservation);
    if (!found->second.backend->readWindow(selection.row, selection.column, selection.rows, selection.columns,
        block->window_, control, error) || control.isCancelled()) return {};
    const quint64 capacity = static_cast<quint64>(block->window_.elevations.capacity()) * sizeof(double) +
        static_cast<quint64>(block->window_.valid.capacity());
    const quint64 needed = capacity + ResultOverheadBytes;
    if (needed > block->reservation_->bytes() &&
        !block->reservation_->transferFrom(*scratch, needed - block->reservation_->bytes())) {
        Fail(error, QStringLiteral("Decoder allocation capacity exceeded its reserved bounded workspace.")); return {};
    }
    block->contentKey_ = session.ticket_->descriptor.contentKey;
    state->reads.fetch_add(1); state->cells.fetch_add(count);
    const quint64 bytes = block->reservation_->bytes();
    while (!state->cache.empty() && (state->cache.size() >= static_cast<std::size_t>(MaximumCacheEntries) ||
        bytes > MaximumCacheBytes - state->cacheBytes.load())) state->evictOne();
    if (bytes <= MaximumCacheBytes && !control.isCancelled()) {
        state->cache.push_front({key, block, bytes}); state->cacheBytes.fetch_add(bytes);
    }
    return control.isCancelled() ? std::shared_ptr<const RasterExactBlock>{} : block;
}

void RasterSourceWorker::run(const std::shared_ptr<State>& state)
{
    quint64 observedRetireEpoch = state->retireEpoch.load();
    for (;;) {
        State::Job job;
        {
            std::unique_lock lock(state->mutex);
            state->wake.wait(lock, [&] { return state->stopping || !state->jobs.empty() ||
                state->retireEpoch.load() != observedRetireEpoch; });
            observedRetireEpoch = state->retireEpoch.load();
            if (state->stopping) break;
            if (state->jobs.empty()) {
                lock.unlock(); state->reap(); continue;
            }
            job = std::move(state->jobs.front()); state->jobs.pop_front();
            state->activeId = job.id; state->activeCancel = job.cancelled;
        }
        state->reap();
        RasterSourceCompletion completion;
        completion.requestId = job.id; completion.generation = job.generation;
        completion.kind = job.kind; completion.metadataReservation_ = job.reservation;
        const LoadControl control{[state, cancelled = job.cancelled, generation = job.generation] {
            return state->stopping || cancelled->load() || state->generation.load() != generation;
        }, [](const LoadProgress& progress) { RasterCloseTestProgress(progress); }};
        try {
            if (!control.isCancelled() && job.kind == RasterSourceCompletion::Kind::Open) {
                auto sessionReservation = state->reserve(SessionBytes);
                if (!sessionReservation || state->sessions.size() >= static_cast<std::size_t>(MaximumSessions))
                    completion.error = QStringLiteral("The project raster budget or 64 retained source-session limit is occupied.");
                else if (state->nextSession == std::numeric_limits<quint64>::max())
                    completion.error = QStringLiteral("The raster source session identity counter is exhausted.");
                else {
                    ProjectMountLeaseSet lifetime = job.open.capturedLifetime;
                    if (ProjectMountStore::retainPaths({job.open.locator}, lifetime, &completion.error, control)) {
                        auto backend = RasterSessionBackend::open(job.open.locator, job.open.importOptions, control, &completion.error);
                        if (backend && ((!job.open.expectedSourceSha256.isEmpty() &&
                            backend->metadata().sourceSha256 != job.open.expectedSourceSha256) ||
                            (job.open.expectedEncodedBytes && backend->encodedBytes() != *job.open.expectedEncodedBytes) ||
                            (job.open.expectedMetadata && !SameMetadata(backend->metadata(), *job.open.expectedMetadata)))) {
                            completion.error = QStringLiteral("The source bytes or original metadata changed; explicitly repair/replace its project binding.");
                            backend.reset();
                        }
                        if (backend && !control.isCancelled()) {
                            auto ticket = std::make_shared<RasterSessionTicket>();
                            ticket->id = state->nextSession++; ticket->generation = job.generation;
                            ticket->descriptor.source = backend->metadata();
                            ticket->descriptor.encodedBytes = backend->encodedBytes();
                            ticket->descriptor.contentKey = ContentKey(backend->metadata(), backend->encodedBytes());
                            ticket->descriptor.completePayloadValidated = backend->metadata().format != QStringLiteral("hdf5");
                            ticket->reservation = std::move(sessionReservation); ticket->owner = state;
                            const std::weak_ptr<State> weak = state;
                            ticket->released = [weak] { if (const auto retained = weak.lock()) {
                                retained->retireEpoch.fetch_add(1); retained->wake.notify_one();
                            }};
                            State::Session admitted;
                            admitted.ticket = ticket; admitted.generation = job.generation;
                            admitted.backend = std::move(backend); admitted.lifetime = std::move(lifetime);
                            state->sessions.emplace(ticket->id, std::move(admitted));
                            state->sessionCount = static_cast<qsizetype>(state->sessions.size());
                            completion.session = RasterSourceSession(std::move(ticket));
                            completion.status = RasterSourceCompletion::Status::Ready;
                        }
                    }
                }
            } else if (!control.isCancelled() && job.kind == RasterSourceCompletion::Kind::Exact) {
                completion.exact = exact(state, job.session, job.window, control, &completion.error);
                if (completion.exact) completion.status = RasterSourceCompletion::Status::Ready;
            } else if (!control.isCancelled()) {
                const auto input = exact(state, job.session, job.display.sourceWindow, control, &completion.error);
                if (input && !control.isCancelled()) {
                    const quint64 count = static_cast<quint64>(job.display.outputRows) *
                        static_cast<quint64>(job.display.outputColumns);
                    const quint64 bytes = count * 9 + static_cast<quint64>(job.display.outputRows +
                        job.display.outputColumns) * sizeof(int) + ResultOverheadBytes;
                    auto reservation = state->reserve(bytes);
                    auto allocationScratch = state->reserve(DecoderScratchBytes);
                    if (!reservation || !allocationScratch) completion.error = QStringLiteral("The raster display result would exceed the 128 MiB project budget.");
                    else {
                        auto display = std::shared_ptr<RasterDisplayBlock>(new RasterDisplayBlock);
                        display->reservation_ = std::move(reservation);
                        display->sourceWindow_ = job.display.sourceWindow;
                        display->rows_ = job.display.outputRows; display->columns_ = job.display.outputColumns;
                        display->contentKey_ = input->contentKey();
                        display->elevations_.resize(static_cast<std::size_t>(count));
                        display->valid_.resize(static_cast<std::size_t>(count));
                        display->sourceRows_.resize(static_cast<std::size_t>(display->rows_));
                        display->sourceColumns_.resize(static_cast<std::size_t>(display->columns_));
                        for (int row = 0; row < display->rows_; ++row)
                            display->sourceRows_[static_cast<std::size_t>(row)] = display->sourceWindow_.row +
                                static_cast<int>((2ULL * static_cast<quint64>(row) + 1) *
                                    static_cast<quint64>(display->sourceWindow_.rows) / (2ULL * static_cast<quint64>(display->rows_)));
                        for (int column = 0; column < display->columns_; ++column)
                            display->sourceColumns_[static_cast<std::size_t>(column)] = display->sourceWindow_.column +
                                static_cast<int>((2ULL * static_cast<quint64>(column) + 1) *
                                    static_cast<quint64>(display->sourceWindow_.columns) / (2ULL * static_cast<quint64>(display->columns_)));
                        for (int row = 0; row < display->rows_ && !control.isCancelled(); ++row)
                            for (int column = 0; column < display->columns_; ++column) {
                                const auto target = static_cast<std::size_t>(row) * display->columns_ + column;
                                const auto sourceRow = display->sourceRows_[static_cast<std::size_t>(row)] - display->sourceWindow_.row;
                                const auto sourceColumn = display->sourceColumns_[static_cast<std::size_t>(column)] - display->sourceWindow_.column;
                                const auto source = static_cast<std::size_t>(sourceRow) * input->window().columns + sourceColumn;
                                display->elevations_[target] = input->window().elevations[source];
                                display->valid_[target] = input->window().valid[source];
                            }
                        const quint64 capacity = static_cast<quint64>(display->elevations_.capacity()) * sizeof(double) +
                            static_cast<quint64>(display->valid_.capacity()) +
                            (static_cast<quint64>(display->sourceRows_.capacity()) +
                                static_cast<quint64>(display->sourceColumns_.capacity())) * sizeof(int) + ResultOverheadBytes;
                        const bool accounted = capacity <= display->reservation_->bytes() ||
                            display->reservation_->transferFrom(*allocationScratch, capacity - display->reservation_->bytes());
                        if (!accounted) completion.error = QStringLiteral("Display allocation capacity exceeded its reserved workspace.");
                        else if (!control.isCancelled()) {
                            completion.display = std::move(display); completion.status = RasterSourceCompletion::Status::Ready;
                        }
                    }
                }
            }
        } catch (const std::exception& exception) {
            completion.error = QString::fromUtf8(exception.what()).left(4096);
        } catch (...) { completion.error = QStringLiteral("Unexpected raster worker failure; no source or result was published."); }
        if (job.generation != state->generation.load()) {
            completion.status = RasterSourceCompletion::Status::Superseded;
            completion.error = QStringLiteral("Raster request superseded by a new source/project generation.");
        } else if (control.isCancelled()) {
            completion.status = RasterSourceCompletion::Status::Cancelled;
            completion.error = QStringLiteral("Raster request cancelled.");
        }
        if (completion.status != RasterSourceCompletion::Status::Ready) {
            completion.session = {}; completion.exact.reset(); completion.display.reset();
            if (completion.error.isEmpty()) completion.error = QStringLiteral("Raster request did not produce an admitted result.");
        }
        {
            std::lock_guard lock(state->mutex);
            state->activeId = 0; state->activeCancel.reset();
            if (!state->stopping) state->completions.push_back(std::move(completion));
        }
    }
    // Sole native teardown location, including cancellation and destructor-led
    // retirement. Never depends on a QWidget/QObject remaining alive.
    state->sessions.clear(); state->sessionCount = 0;
    while (!state->cache.empty()) state->evictOne();
    {
        std::lock_guard lock(state->mutex);
        state->jobs.clear(); state->completions.clear();
        state->activeId = 0; state->activeCancel.reset();
    }
    state->stopped = true;
}
