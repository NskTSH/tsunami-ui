#pragma once

#include <QCoreApplication>
#include <QHash>
#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QSharedPointer>
#include <QString>
#include <QTimer>
#include <functional>

class ApplicationRetirementCoordinator;

// Tokens are instance-specific runtime capabilities, never project data.
class RetirementProjectToken final
{
public:
    RetirementProjectToken() = default;
    bool isValid() const;
    bool operator==(const RetirementProjectToken& other) const;
private:
    friend class ApplicationRetirementCoordinator;
    QPointer<ApplicationRetirementCoordinator> owner_;
    quint64 id_ = 0;
};

class RetirementViewToken final
{
public:
    RetirementViewToken() = default;
    bool isValid() const;
    bool operator==(const RetirementViewToken& other) const;
private:
    friend class ApplicationRetirementCoordinator;
    QPointer<ApplicationRetirementCoordinator> owner_;
    quint64 id_ = 0;
};

class RetirementParticipantToken final
{
public:
    RetirementParticipantToken() = default;
    bool isValid() const;
    bool operator==(const RetirementParticipantToken& other) const;
private:
    friend class ApplicationRetirementCoordinator;
    QPointer<ApplicationRetirementCoordinator> owner_;
    quint64 id_ = 0;
};

// All hooks run on the coordinator's owner thread and perform memory operations
// only. beginRetire permanently closes admission; isStopped proves actual task
// completion/teardown, not a cancellation request or destruction of a watcher.
// poll is optional (raster drains immutable completions; QFutureWatcher already
// delivers engineering completion). Missing QObject observation is UNKNOWN,
// never a stopped proof. lifetimeOwner must be QShared-owned with no parent.
struct RetirementParticipant
{
    QString key;
    QSharedPointer<QObject> lifetimeOwner;
    std::function<void()> beginRetire;
    std::function<bool()> isStopped;
    std::function<void()> poll;
};

class ApplicationRetirementCoordinator final : public QObject
{
    Q_OBJECT
public:
    enum class CloseDisposition { Ready, Waiting, Refused };
    Q_ENUM(CloseDisposition)
    static constexpr int MaximumProjects = 16;
    static constexpr int MaximumViewsPerProject = 8;
    static constexpr int MaximumParticipantsPerProject = 16;
    static constexpr int PollIntervalMs = 16;

    explicit ApplicationRetirementCoordinator(QCoreApplication& application);
    ~ApplicationRetirementCoordinator() override;

    bool ensureProject(const QSharedPointer<QObject>& owner, RetirementProjectToken& output,
        QString* error = nullptr);
    bool attachView(const RetirementProjectToken& project, RetirementViewToken& output,
        QString* error = nullptr);
    bool registerParticipant(const RetirementProjectToken& project, const RetirementParticipant& participant,
        RetirementParticipantToken& output, QString* error = nullptr);
    QSharedPointer<QObject> participantOwner(const RetirementProjectToken& project, const QString& key) const;
    QSharedPointer<QObject> projectOwner(const RetirementProjectToken& project) const;
    bool isAdmissionOpen(const RetirementParticipantToken& participant) const;
    bool isLastActiveView(const RetirementViewToken& view, QString* error = nullptr) const;

    // Call ONLY after D has committed every draft/runner/save decision. A
    // rejected/cancelled settlement must not call this method. The first call
    // marks this view committed-closing, independently of destructor timing.
    CloseDisposition beginViewClose(const RetirementViewToken& view, quint64 settlementGeneration,
        QString* error = nullptr);
    bool completeViewClose(const RetirementViewToken& view, quint64 currentSettlementGeneration,
        QString* error = nullptr);
    // Recovery from a detected stale settlement: D must settle again, then
    // explicitly renew. No new worker admission/restart is authorized by this.
    bool renewStoppedViewClose(const RetirementViewToken& view, quint64 previousSettlementGeneration,
        quint64 newlySettledGeneration, QString* error = nullptr);
    bool renewViewClose(const RetirementViewToken& view, quint64 previousSettlementGeneration,
        quint64 newlySettledGeneration, QString* error = nullptr);
    // A stale/cancelled non-last decision can restore this view's active count
    // while another view still uses this unretired Project. Final retirement
    // is irreversible and is never cancelled/restarted through this method.
    bool cancelNonLastViewClose(const RetirementViewToken& view, quint64 expectedSettlementGeneration,
        QString* error = nullptr);
    // Destructor/fault path: retain Project and retire its last worker set even
    // if a window disappears without the normal committed-close handshake.
    void abandonView(const RetirementViewToken& view);

    // Main calls this after all user windows close. Only readyToQuit may call
    // app.quit; setQuitOnLastWindowClosed(false) belongs to the main adapter.
    void requestApplicationRetirement();
    bool applicationRetirementRequested() const { return applicationRetiring_; }
    bool isStopped() const;
    bool hasPendingRetirement() const;

signals:
    void closeReady(const RetirementViewToken& view, quint64 settlementGeneration);
    void readyToQuit();
    void retirementFault(const QString& diagnostic);

private:
    struct ProjectEntry {
        QSharedPointer<QObject> owner;
        QPointer<QObject> observed;
        bool retiring = false;
    };
    struct ViewEntry {
        quint64 project = 0, settlement = 0;
        bool closing = false, readyQueued = false, mayCloseWithoutStop = false;
    };
    struct ParticipantEntry {
        quint64 project = 0;
        RetirementParticipant hooks;
        QPointer<QObject> observed;
        bool retirementRequested = false, provenStopped = false;
        QString fault;
    };
    bool onOwner(QString* error = nullptr) const;
    bool valid(const RetirementProjectToken& token) const;
    bool valid(const RetirementViewToken& token) const;
    bool valid(const RetirementParticipantToken& token) const;
    bool hasActiveView(quint64 project) const;
    bool hasAnyView(quint64 project) const;
    bool projectStopped(quint64 project) const;
    void retireProject(quint64 project);
    void poll();
    void fault(quint64 participant, const QString& diagnostic);
    void pruneStoppedProjects();

    QPointer<QCoreApplication> application_;
    QHash<quint64, ProjectEntry> projects_;
    QHash<quint64, ViewEntry> views_;
    QHash<quint64, ParticipantEntry> participants_;
    QTimer pollTimer_;
    quint64 nextProject_ = 1, nextView_ = 1, nextParticipant_ = 1;
    bool applicationRetiring_ = false, quitReadyEmitted_ = false, polling_ = false;
};

Q_DECLARE_METATYPE(RetirementProjectToken)
Q_DECLARE_METATYPE(RetirementViewToken)
Q_DECLARE_METATYPE(RetirementParticipantToken)
