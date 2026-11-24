#pragma once

#include "LoadControl.h"
#include "ProjectStorage.h"
#include "RunnerProcessControl.h"

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <memory>
#include <optional>

// DLL jobs have an application-owned journal. They never masquerade as the
// independent command-line RunRequest wire format.
struct SolverRunRecord
{
    QString runId;
    QString jobDirectory;
    QString packageDirectory;
    QString phase;
    QString status;
    QString code;
    QString error;
    QDateTime updatedAtUtc;
    QJsonObject request;
    QJsonObject state;
    QJsonObject outcome;
    std::optional<RunnerProcessIdentity> owner;
    bool valid = false;
    bool unsupportedVersion = false;
    bool inputsAvailable = false;
    bool preparedAvailable = false;
    bool needsRecovery = false;
    QString selectionKey() const;
};

class SolverRunStore final
{
public:
    static constexpr qint64 MaximumMetadataBytes = 1024 * 1024;
    static constexpr quint64 MaximumLogBytes = 1024 * 1024;

    // Creates solver-jobs/<id>/request.json before source decoding or DLL load.
    // packageDirectory is fixed to applicationRoot/runs/<id>. Workspace paths
    // must already be absolute locators; the request itself contains no code.
    static std::unique_ptr<SolverRunStore> begin(
        const QString& applicationRoot, const QString& runId,
        const WorkspaceDocument& workspace, const QString& repeatedFrom,
        QString* error = nullptr);
    ~SolverRunStore();
    SolverRunStore(const SolverRunStore&) = delete;
    SolverRunStore& operator=(const SolverRunStore&) = delete;

    QString jobDirectory() const;
    QString packageDirectory() const;
    // Own HDF5 input bundle, then mount only its verified data for preparation.
    bool stageSources(ProjectStorageDocument& staged, QString* error = nullptr,
                      const LoadControl& control = {});
    bool recordPrepared(const QString& manifestPath, QString* error = nullptr,
                        const LoadControl& control = {});
    bool bindExecution(const QString& solverId, const QString& solverVersion,
                       const QString& libraryPath, quint32 abiVersion,
                       QString* error = nullptr, const LoadControl& control = {});
    QJsonObject resultBinding() const;
    bool updateState(const QString& phase, quint64 step, quint64 total,
                     double physicalSeconds, QString* error = nullptr);
    bool appendLog(const QString& text, QString* error = nullptr);
    bool cancellationRequested() const;
    QString cancellationReason() const; // Empty, cancelled, or timeout; first stop wins.
    // Exactly one terminal outcome; completed requires the verified bound
    // package. Cancellation after package publication cannot rewrite success.
    bool finish(const QString& status, const QString& code, const QString& message,
                int nativeStatus, QString* error = nullptr,
                const LoadControl& control = {});

    // Metadata-only admission. No input mounts, numerical decoding or DLL load.
    static SolverRunRecord readSummary(const QString& jobDirectory);
    static bool requestCancellation(const QString& jobDirectory, QString* error = nullptr,
                                    const QString& reason = QStringLiteral("cancelled"),
                                    const std::optional<RunnerProcessIdentity>& expectedOwner = {});
    // Explicit background operations. Restore returns a workspace backed by
    // owned job inputs; the caller opens it as a new unsaved project draft.
    static bool restoreInputs(const QString& jobDirectory, ProjectStorageDocument& output,
                              QString* error = nullptr, const LoadControl& control = {});
    static bool verifyPrepared(const QString& jobDirectory, QJsonObject& manifest,
                               QString* error = nullptr, const LoadControl& control = {});
    // Completed historical result admission, bound to the immutable outcome.
    // Input bundles, prepared blobs and the installed DLL may be unavailable;
    // displaying an admitted result never loads native solver code.
    static bool verifyResult(const QString& jobDirectory, QString* error = nullptr,
                             const LoadControl& control = {},
                             const std::optional<RunnerProcessIdentity>& expectedOwner = {});
    static bool recoverAbandoned(const QString& jobDirectory, QString* error = nullptr,
                                 const LoadControl& control = {},
                                 const QString& disposition = QStringLiteral("interrupted"),
                                 const QString& code = {}, const QString& message = {},
                                 const std::optional<RunnerProcessIdentity>& expectedOwner = {});

private:
    SolverRunStore();
    struct State;
    std::unique_ptr<State> state_;
};
