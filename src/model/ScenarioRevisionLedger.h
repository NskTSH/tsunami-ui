#pragma once
#include "CanonicalScenarioCapture.h"
#include <QMap>
#include <QThread>
#include <atomic>

class CanonicalScenarioExport;
class ScenarioDiskRevision final
{
public:
    const QString& path()const{return path_;}
    bool exists()const{return exists_;}
    quint64 size()const{return size_;}
    const QString& sha256()const{return sha256_;}
private:
    friend class CanonicalScenarioExport;
    friend class ScenarioRevisionLedger;
    ScenarioDiskRevision()=default;
    QString path_,sha256_;
    quint64 size_=0;
    bool exists_=false;
    ProjectMountLeaseSet lifetime_; // Runtime backing only; never serialized.
};
class ScenarioExportTicket final
{
public:
    const QString& operationId()const{return operationId_;}
    const QString& destination()const{return destination_;}
    const std::shared_ptr<const CanonicalScenarioCapture>& capture()const{return capture_;}
private:
    friend class ScenarioRevisionLedger;
    friend class CanonicalScenarioExport;
    ScenarioExportTicket()=default;
    QString ledgerId_,operationId_,destination_;
    quint64 sequence_=0;
    Qt::HANDLE ownerThreadId_=nullptr;
    std::shared_ptr<const CanonicalScenarioCapture> capture_;
    std::shared_ptr<const ScenarioDiskRevision> expected_;
    mutable std::atomic_bool claimed_{false}; // One worker OR cancel-before-start, never both.
};
enum class ScenarioExportOutcome { Published, Conflict, Cancelled, Failed, PublicationUncertain };
class ScenarioExportReceipt final
{
public:
    ScenarioExportOutcome outcome()const{return outcome_;}
    const QString& error()const{return error_;}
    const std::shared_ptr<const ScenarioDiskRevision>& writtenRevision()const{return written_;}
    const QString& captureId()const{return captureId_;}
private:
    friend class CanonicalScenarioExport;
    friend class ScenarioRevisionLedger;
    ScenarioExportReceipt()=default;
    QString ledgerId_,operationId_,destination_,captureId_,error_;
    quint64 sequence_=0,authoringRevision_=0;
    QByteArray workspaceSha256_,canonicalSha256_;
    ScenarioExportOutcome outcome_=ScenarioExportOutcome::Failed;
    std::shared_ptr<const ScenarioDiskRevision> written_;
};
struct ScenarioLastPublication
{
    std::shared_ptr<const ScenarioDiskRevision> revision;
    QString captureId;
    quint64 authoringRevision=0;
    QByteArray workspaceSha256,canonicalSha256;
};

// Owner-thread runtime state ONLY. Not Project, Workspace, Undo or a clean flag.
// A canonical export never authorizes adoption or Project::setClean.
class ScenarioRevisionLedger final
{
public:
    ScenarioRevisionLedger();
    ScenarioRevisionLedger(const ScenarioRevisionLedger&)=delete;
    ScenarioRevisionLedger& operator=(const ScenarioRevisionLedger&)=delete;
    static QString normalizedDestination(const QString&,QString* error=nullptr);
    // Initial disk observation is private worker evidence. A changed existing
    // ledger baseline is a conflict, not an automatic overwrite authorization.
    bool admitInitialObservation(const std::shared_ptr<const ScenarioDiskRevision>&,QString* error=nullptr);
    // Explicit owner repair decision after a conflict, not implicit refresh.
    // Existing last-publication history remains unchanged.
    bool acknowledgeExternalObservation(const std::shared_ptr<const ScenarioDiskRevision>&,
        const std::shared_ptr<const ScenarioDiskRevision>& expectedPrior,QString* error=nullptr);
    std::shared_ptr<const ScenarioExportTicket> beginExport(
        const std::shared_ptr<const CanonicalScenarioCapture>&,const QString& destination,QString* error=nullptr);
    bool complete(const std::shared_ptr<const ScenarioExportReceipt>&,QString* error=nullptr);
    std::shared_ptr<const ScenarioDiskRevision> baseline(const QString&)const;
    std::optional<ScenarioLastPublication> lastPublication(const QString&)const;
    bool requiresRefresh(const QString&)const;
    bool hasPendingExport()const{return owner(nullptr)&&pending_!=nullptr;}
private:
    struct Entry{std::shared_ptr<const ScenarioDiskRevision> baseline;std::optional<ScenarioLastPublication> last;bool requiresRefresh=false;};
    bool owner(QString*)const;
    Qt::HANDLE ownerThreadId_=nullptr;
    QString ledgerId_;
    quint64 sequence_=0;
    QMap<QString,Entry> entries_;
    std::shared_ptr<const ScenarioExportTicket> pending_;
};
