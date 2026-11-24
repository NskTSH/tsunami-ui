#pragma once

#include "io/EngineeringAssetIo.h"
#include "model/ApplicationRetirementCoordinator.h"
#include "ui/ScenarioAuthoringCoordinator.h"
#include <QEnableSharedFromThis>
#include <QFutureWatcher>
#include <QPointer>
#include <QSharedPointer>
#include <QTimer>
#include <atomic>
#include <functional>
#include <mutex>

// One shared controller per Project, registered with the application retirement
// owner BEFORE any job starts. The widget never owns/destructs a running worker.
class EngineeringWorkflowController final : public QObject,
    public QEnableSharedFromThis<EngineeringWorkflowController>
{
    Q_OBJECT
public:
    static QSharedPointer<EngineeringWorkflowController> create(
        ScenarioAuthoringCoordinator*, ApplicationRetirementCoordinator&,
        const RetirementProjectToken&, QString* error = nullptr);
    ~EngineeringWorkflowController() override;
    ScenarioAuthoringCoordinator* settlement() const { return settlement_; }
    bool isBusy() const;
    bool isStopped() const;
    bool isRetiring() const { return retiring_; }
    quint64 operationSerial() const { return serial_; } // Owner-thread modal witness; no IO.
    void cancelCurrent();
    void requestStop(); // Latched; later UI admission is forbidden.
    void setCacheBaseForTests(const QString& value); // Owner values only, idle only.

    bool createStructural(const QString& buildingId, const QString& assetId,
        const StructuralModelAsset& form, QString* error = nullptr);
    bool importStructural(const QString& buildingId, const QString& assetId,
        const QString& path, QString* error = nullptr);
    bool loadStructural(const StructuralModelAssetRef&, const BuildingModel&,
        const RfDesignProfile&, QString* error = nullptr);
    bool openRecorded(const QString& directory, const QString& expectedRunId = {},
        const QString& expectedManifestSha256 = {}, ProjectMountLeaseSet lifetime = {},
        QString* error = nullptr);
    bool bindRecorded(const QString& buildingId, const QString& caseId,
        const QString& rfCaseId, const QString& actionId, const QString& basis,
        QString* error = nullptr);
    bool exportRequest(const QString& buildingId, const QString& destination,
        QString* error = nullptr);
    bool openExactRequest(const QString& directory, QString* error = nullptr);
    bool importResponse(const QString& directory, QString* error = nullptr);

    std::shared_ptr<const EngineeringRecordedPackage> recorded() const { return recorded_; }
    const std::optional<StructuralModelAsset>& loadedModel() const { return loadedModel_; }
    QString loadedModelSha256() const { return loadedModelSha256_; }
    quint64 loadedModelBytes() const { return loadedModelBytes_; }
    const std::optional<EngineeringRequest>& request() const { return request_; }
    const std::optional<EngineeringResult>& response() const { return response_; }
    const EngineeringCompleteness& completeness() const { return completeness_; }
    QString requestDirectory() const { return requestDirectory_; }
    QString requestManifestSha256() const { return requestManifestSha256_; }
    QString diagnostic() const { return diagnostic_; }

signals:
    void operationStarted(quint64 serial, const QString& operation);
    void busyChanged(bool busy);
    void stopped();
    void progressChanged(const QString& phase, quint64 bytesDone, quint64 bytesTotal);
    void operationFinished(quint64 serial, const QString& operation, bool success, const QString& error);

private:
    struct Work;
    explicit EngineeringWorkflowController(ScenarioAuthoringCoordinator*);
    bool admit(QString* error) const;
    bool startRead(const QString& operation,
        std::function<bool(Work&, const LoadControl&)>, QString* error);
    bool startEdit(const QString& operation,
        std::function<bool(const WorkspaceDocument&, ScenarioAuthoringWorkerValues&, Work&, QString*, const LoadControl&)>,
        QString* error);
    void finish(const std::shared_ptr<Work>& work, bool success, const QString& error);
    LoadControl controlFor(const std::shared_ptr<Work>&) const;
    void pollProgress();
    QPointer<ScenarioAuthoringCoordinator> settlement_;
    QPointer<ApplicationRetirementCoordinator> retirement_;
    RetirementParticipantToken retirementToken_;
    QFutureWatcher<bool>* watcher_ = nullptr;
    std::shared_ptr<Work> work_;
    bool waitingSettlement_ = false, retiring_ = false;
    quint64 serial_ = 0;
    QString cacheBase_, diagnostic_, requestDirectory_, requestManifestSha256_;
    QTimer progressTimer_;
    std::shared_ptr<const EngineeringRecordedPackage> recorded_;
    std::optional<StructuralModelAsset> loadedModel_;
    QString loadedModelSha256_;
    quint64 loadedModelBytes_ = 0;
    EngineeringPackageBytes requestBytes_;
    std::optional<EngineeringRequest> request_;
    std::optional<EngineeringResult> response_;
    EngineeringCompleteness completeness_;
};
