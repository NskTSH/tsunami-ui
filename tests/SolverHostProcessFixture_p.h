#pragma once

#include "model/RunnerProcessControl.h"
#include "model/ProjectStorage.h"

#include <QFileInfo>
#include <QString>

#include <algorithm>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

#ifndef NSKTSH_TEST_SOLVER_HOST
#error This fixture must be pinned to the compiled application solver host
#endif

// Test-only fault injection for the already-running HANG_SOLVE fixture. The
// caller must first verify its owned run has reached the running phase. This
// helper never starts, terminates or discovers a solver run by executable name.
class SuspendedSolverHostFixture final
{
public:
    SuspendedSolverHostFixture() = default;
    SuspendedSolverHostFixture(const SuspendedSolverHostFixture&) = delete;
    SuspendedSolverHostFixture& operator=(const SuspendedSolverHostFixture&) = delete;
    ~SuspendedSolverHostFixture() { resume(); }

    bool suspend(const RunnerProcessIdentity& identity, const QString& expectedHostPath,
                 QString* error = nullptr)
    {
        if (error) error->clear();
#ifdef Q_OS_WIN
        if (!threads_.empty()) {
            resume();
            return fail(error, QStringLiteral("The previous host suspension was resumed; use a fresh fixture."));
        }
        try {
            const QFileInfo expected(expectedHostPath);
            if (!identity.isValid() || identity.processId > std::numeric_limits<DWORD>::max() ||
                !expected.isAbsolute() || !expected.isFile() || expected.isSymLink() || expected.isJunction() ||
                expected.fileName().compare(QStringLiteral("NskTshSolverHost.exe"), Qt::CaseInsensitive) != 0 ||
                !ProjectStorage::sameFilePath(expectedHostPath, QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST)) ||
                !ProjectStorage::sameFilePath(identity.executablePath, expectedHostPath) ||
                !RunnerProcessControl::isAlive(identity))
                return fail(error, QStringLiteral("Suspension requires the exact live compiled solver-host identity."));

            // Pending items own their native resume obligations even if a
            // later identity check, snapshot, allocation or assertion fails.
            std::vector<SuspendedThread> pending;
            pending.reserve(MaximumThreads);
            const auto processId = static_cast<DWORD>(identity.processId);
            for (int pass = 0; pass < MaximumSnapshots; ++pass) {
                UniqueHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0));
                if (snapshot.get() == INVALID_HANDLE_VALUE)
                    return fail(error, QStringLiteral("Cannot snapshot solver-host threads (Windows error %1).")
                        .arg(GetLastError()));
                THREADENTRY32 entry{};
                entry.dwSize = static_cast<DWORD>(sizeof(entry));
                if (!Thread32First(static_cast<HANDLE>(snapshot.get()), &entry))
                    return fail(error, QStringLiteral("Cannot enumerate solver-host threads (Windows error %1).")
                        .arg(GetLastError()));
                bool added = false;
                std::size_t seen = 0;
                do {
                    if (entry.th32OwnerProcessID != processId) continue;
                    ++seen;
                    const auto existing = std::find_if(pending.cbegin(), pending.cend(),
                        [&entry](const auto& thread) { return thread.id() == entry.th32ThreadID; });
                    if (existing != pending.cend()) {
                        DWORD exitCode = 0;
                        if (!GetExitCodeThread(existing->handle(), &exitCode) || exitCode != STILL_ACTIVE)
                            return fail(error, QStringLiteral("A suspended solver-host thread exited during the snapshot."));
                        continue;
                    }
                    if (pending.size() == MaximumThreads)
                        return fail(error, QStringLiteral("Solver-host suspension exceeds the 64-thread fixture budget."));
                    SuspendedThread thread(OpenThread(THREAD_SUSPEND_RESUME | THREAD_QUERY_LIMITED_INFORMATION,
                        FALSE, entry.th32ThreadID), entry.th32ThreadID);
                    if (!thread.handle() || GetProcessIdOfThread(thread.handle()) != processId ||
                        !RunnerProcessControl::isAlive(identity))
                        return fail(error, QStringLiteral("Solver-host thread ownership or process birth identity changed."));
                    // No intervening Qt work between the final authenticated
                    // process check and the native suspension operation.
                    if (!thread.pause())
                        return fail(error, QStringLiteral("Cannot suspend an owned solver-host thread (Windows error %1).")
                            .arg(GetLastError()));
                    pending.push_back(std::move(thread));
                    added = true;
                } while (Thread32Next(static_cast<HANDLE>(snapshot.get()), &entry));
                const DWORD enumerationError = GetLastError();
                if (enumerationError != ERROR_NO_MORE_FILES)
                    return fail(error, QStringLiteral("Solver-host thread snapshot ended unexpectedly (Windows error %1).")
                        .arg(enumerationError));
                if (!RunnerProcessControl::isAlive(identity) || seen == 0)
                    return fail(error, QStringLiteral("The authenticated solver host exited during suspension."));
                if (!added && seen == pending.size()) {
                    threads_ = std::move(pending);
                    return true;
                }
            }
            return fail(error, QStringLiteral("Solver-host threads did not stabilize within eight bounded snapshots."));
        } catch (...) {
            // Local pending handles have already unwound before this catch.
            resume();
            return fail(error, QStringLiteral("Solver-host suspension failed; all acquired resume obligations were released."));
        }
#else
        Q_UNUSED(identity);
        Q_UNUSED(expectedHostPath);
        return fail(error, QStringLiteral("This owned solver-host fault fixture is available on Windows only."));
#endif
    }

    void resume() noexcept
    {
#ifdef Q_OS_WIN
        // Each item decrements exactly the count it incremented and closes its
        // handle. Destruction also covers every early return in suspend().
        for (auto it = threads_.rbegin(); it != threads_.rend(); ++it) it->resume();
        threads_.clear();
#endif
    }

    qsizetype count() const noexcept
    {
#ifdef Q_OS_WIN
        return static_cast<qsizetype>(threads_.size());
#else
        return 0;
#endif
    }

private:
    static bool fail(QString* error, const QString& message)
    {
        if (error) *error = message;
        return false;
    }

#ifdef Q_OS_WIN
    static constexpr std::size_t MaximumThreads = 64;
    static constexpr int MaximumSnapshots = 8;

    struct HandleCloser {
        void operator()(void* value) const noexcept {
            if (value && value != INVALID_HANDLE_VALUE) CloseHandle(static_cast<HANDLE>(value));
        }
    };
    using UniqueHandle = std::unique_ptr<void, HandleCloser>;

    class SuspendedThread final
    {
    public:
        SuspendedThread(HANDLE value, DWORD id) noexcept : handle_(value), id_(id) {}
        SuspendedThread(const SuspendedThread&) = delete;
        SuspendedThread& operator=(const SuspendedThread&) = delete;
        SuspendedThread(SuspendedThread&& other) noexcept
            : handle_(std::move(other.handle_)), id_(other.id_), paused_(std::exchange(other.paused_, false)) {}
        ~SuspendedThread() { resume(); }
        HANDLE handle() const noexcept { return static_cast<HANDLE>(handle_.get()); }
        DWORD id() const noexcept { return id_; }
        bool pause() noexcept {
            if (SuspendThread(handle()) == static_cast<DWORD>(-1)) return false;
            paused_ = true;
            return true;
        }
        void resume() noexcept {
            if (std::exchange(paused_, false)) static_cast<void>(ResumeThread(handle()));
        }
    private:
        UniqueHandle handle_;
        DWORD id_ = 0;
        bool paused_ = false;
    };

    std::vector<SuspendedThread> threads_;
#endif
};
