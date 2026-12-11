#pragma once

#include "ApplicationRetirementCoordinator.h"

#include <QPointer>
#include <QThread>
#include <array>
#include <functional>
#include <memory>

// Exact ownership bridge for the existing Project package/frame and window
// grid QThreads. Their existing destructor wait stays as a safety fallback;
// this group releases/deletes them only after actual native thread exit.
class QtThreadRetirementGroup final : public QObject
{
    Q_OBJECT
public:
    enum class Kind { Package = 0, Frame = 1, Grid = 2, Authoring = 3, Inspection = 4,
        Preparation = 5, DomainInspection = 6 };
    static constexpr int MaximumRetainedJobs = 64;
    static constexpr int MaximumResultReaders = 2;
    static constexpr int MaximumPackageReaders = 1;
    static constexpr int MaximumGridReaders = 1;
    static constexpr int MaximumAuthoringWorkers = 1;
    static constexpr int MaximumInspectionWorkers = 8; // one per admitted view
    static constexpr int MaximumPreparationWorkers = 1;
    static constexpr int MaximumDomainInspectionWorkers = 1;
    static bool attach(ApplicationRetirementCoordinator& coordinator,
        const RetirementProjectToken& project, QSharedPointer<QtThreadRetirementGroup>& output,
        QString* error = nullptr);
    ~QtThreadRetirementGroup() override;

    QObject* projectOwner() const { return projectOwner_.data(); }
    bool isAdmissionOpen() const;
    // Ownership transfers only on success. The loader must be parentless,
    // unstarted and owner-thread-affine. No other consumer may delete it.
    bool adoptBeforeStart(QThread* loader, Kind kind, std::function<void()> cancel,
        QString* error = nullptr);
    bool requestStart(QThread* loader, QString* error = nullptr);
    bool afterNativeExit(QThread* loader, std::function<void()> completion, QString* error = nullptr);
    void releaseAfterExit(QThread* loader);
    void retireKind(Kind kind);
    quint64 generation(Kind kind) const;
    int activeReaders(Kind kind) const;
    bool hasStarted(QThread* loader) const;
    bool owns(QThread* loader) const;
    int retainedJobs() const;
    bool isStopped() const;

signals:
    // Project clears its pending maps/increments epochs before final cancellation.
    void retirementBeginning();
    void capacityChanged();
    void retirementFault(const QString& diagnostic);

private:
    friend class AsyncPackageLoaderTests; // Observes/calls the real scheduler; never fabricates state.
    friend class WorkspaceRendererTests;  // Same: starts queued terrain readers without dispatching publication.
    friend class UiProductionWorkflowTests; // Same.
    struct NativeState;
    struct Record;
    explicit QtThreadRetirementGroup(ApplicationRetirementCoordinator& coordinator,
        const QSharedPointer<QObject>& projectOwner);
    bool onOwner(QString* error = nullptr) const;
    bool nativeExited(const std::shared_ptr<Record>& record);
    bool canStart(Kind kind) const;
    void beginRetire();
    void poll();
    void recordFault(const std::shared_ptr<Record>& record, const QString& diagnostic);
    void queueCapacityChanged();
    std::shared_ptr<Record> find(QThread* thread) const;

    QPointer<ApplicationRetirementCoordinator> coordinator_;
    QPointer<QObject> projectOwner_;
    RetirementParticipantToken admission_;
    QHash<quint64, std::shared_ptr<Record>> records_;
    std::array<quint64, 7> generations_{1, 1, 1, 1, 1, 1, 1};
    quint64 nextRecord_ = 1;
    bool retiring_ = false, polling_ = false, capacityQueued_ = false;
};
