#include "CanonicalScenarioExport.h"
#include "model/NativeFilePath.h"
#include "model/ProjectAssetPromotion.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSaveFile>
#include <QThread>
#include <algorithm>
#include <vector>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
constexpr qint64 MaximumExportBytes=16LL*1024*1024;
bool Fail(QString* e,const QString& message){if(e)*e=message;return false;}
bool Worker(QString* e){const auto* app=QCoreApplication::instance();return(app&&QThread::currentThread()!=app->thread())||Fail(e,"Canonical disk I/O requires an application worker.");}
struct Disk {bool exists=false;quint64 size=0;QString sha;};
bool Same(const Disk& a,const ScenarioDiskRevision& b){return a.exists==b.exists()&&a.size==b.size()&&a.sha==b.sha256();}
bool ReadOnce(const QString& path,Disk& out,QString* e,const LoadControl& control,QByteArray* exactBytes=nullptr)
{
    if(control.isCancelled())return Fail(e,"Canonical export cancelled.");
    if(!ProjectAssetPromotion::validatePath(path,false,e))return false;const QFileInfo info(path);
    if(!info.exists()){out={};if(exactBytes)exactBytes->clear();return true;}
    QFile input(path);if(!info.isFile()||!input.open(QIODevice::ReadOnly))return Fail(e,"Canonical destination is unavailable.");
    const auto size=input.size();if(size<0||size>MaximumExportBytes)return Fail(e,"Canonical destination exceeds16 MiB.");
    QString hash;QByteArray captured;
    if(exactBytes){QCryptographicHash digest(QCryptographicHash::Sha256);while(!input.atEnd()){if(control.isCancelled())return Fail(e,"Canonical observation cancelled.");const auto chunk=input.read(LoadIo::ChunkBytes);if(chunk.isEmpty()||chunk.size()>MaximumExportBytes-captured.size())return Fail(e,"Canonical observation changed or exceeded16 MiB.");digest.addData(chunk);captured.append(chunk);LoadIo::ReportFile(control,"canonical_export_revision",input);}hash=QString::fromLatin1(digest.result().toHex());}
    else {
        // Hash only the admitted initial size, never a moving EOF. A foreign
        // writer/progress callback cannot extend this worker's read budget.
        QCryptographicHash digest(QCryptographicHash::Sha256);qint64 remaining=size;
        while(remaining>0){if(control.isCancelled())return Fail(e,"Canonical observation cancelled.");const auto chunk=input.read(std::min<qint64>(LoadIo::ChunkBytes,remaining));if(chunk.isEmpty())return Fail(e,"Canonical destination shortened while reading its revision.");digest.addData(chunk);remaining-=chunk.size();LoadIo::ReportFile(control,"canonical_export_revision",input);}
        const auto tail=input.read(1);if(!tail.isEmpty()||input.error()!=QFileDevice::NoError)return Fail(e,"Canonical destination grew or failed while reading its revision.");
        hash=QString::fromLatin1(digest.result().toHex());
    }
    if(hash.isEmpty()||input.size()!=size||input.pos()!=size)return Fail(e,"Canonical destination changed while reading its revision.");
    if(!ProjectAssetPromotion::validatePath(path,false,e)||control.isCancelled())return false;
    out={true,static_cast<quint64>(size),hash};if(exactBytes)*exactBytes=std::move(captured);return true;
}
bool ReadStable(const QString& path,Disk& out,QString* e,const LoadControl& control,QByteArray* exactBytes=nullptr)
{
    Disk first,second;QByteArray captured;if(!ReadOnce(path,first,e,control)||!ReadOnce(path,second,e,control,exactBytes?&captured:nullptr))return false;
    if(first.exists!=second.exists||first.size!=second.size||first.sha!=second.sha)return Fail(e,"Canonical destination changed during revision observation.");
    out=second;if(exactBytes)*exactBytes=std::move(captured);return true;
}
#ifdef Q_OS_WIN
struct DirectoryHandle {
    HANDLE value=INVALID_HANDLE_VALUE;
    explicit DirectoryHandle(HANDLE h=INVALID_HANDLE_VALUE):value(h){}
    ~DirectoryHandle(){if(value!=INVALID_HANDLE_VALUE&&value!=nullptr)CloseHandle(value);}
    DirectoryHandle(const DirectoryHandle&)=delete;DirectoryHandle& operator=(const DirectoryHandle&)=delete;
    DirectoryHandle(DirectoryHandle&& other)noexcept:value(other.value){other.value=INVALID_HANDLE_VALUE;}
};
#endif
struct ParentContext {
#ifdef Q_OS_WIN
    std::vector<DirectoryHandle> pins;
#endif
    QString lockPath;
    bool open(const QString& target,QString* e)
    {
        const auto parent=QFileInfo(target).absolutePath();if(!ProjectAssetPromotion::validatePath(parent,false,e)||!QFileInfo(parent).isDir())return Fail(e,"Canonical destination parent is unavailable.");
        QString identity;
#ifdef Q_OS_WIN
        QStringList ancestry;QString current=parent;
        for(int count=0;count<1024;++count){ancestry.prepend(current);const auto next=QFileInfo(current).absolutePath();if(next==current)break;current=next;if(count==1023)return Fail(e,"Canonical parent ancestry exceeds its bound.");}
        BY_HANDLE_FILE_INFORMATION info{};
        for(const auto& path:ancestry){const auto native=NativeFilePath(path);DirectoryHandle pin(CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),FILE_READ_ATTRIBUTES|FILE_TRAVERSE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(pin.value==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(pin.value,&info)||!(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))return Fail(e,"Canonical parent could not be pinned without reparse traversal.");pins.emplace_back(std::move(pin));}
        // One lock for the actual parent directory object, not a case-folded
        // destination spelling. Serializes cooperative aliases/new-file names.
        identity=QStringLiteral("directory-v1:%1:%2:%3").arg(info.dwVolumeSerialNumber,8,16,QLatin1Char('0')).arg(info.nFileIndexHigh,8,16,QLatin1Char('0')).arg(info.nFileIndexLow,8,16,QLatin1Char('0'));
#else
        identity=QFileInfo(parent).canonicalFilePath();if(identity.isEmpty())return Fail(e,"Canonical parent identity is unavailable.");
#endif
        const auto hash=QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(),QCryptographicHash::Sha256).toHex());
        lockPath=QDir(parent).filePath(".nsktsh-canonical-directory-"+hash+".lock");return ProjectAssetPromotion::validatePath(lockPath,true,e);
    }
};
}

std::shared_ptr<const ScenarioDiskRevision> CanonicalScenarioExport::observeDestination(const QString& path,QString* e,const LoadControl& control,QByteArray* exactBytes)
{
    if(e)e->clear();if(!Worker(e))return{};const auto destination=ScenarioRevisionLedger::normalizedDestination(path,e);if(destination.isEmpty())return{};
    if(!ProjectAssetPromotion::validatePath(destination,false,e))return{};ProjectMountLeaseSet lifetime;if(!ProjectMountStore::retainPaths({destination},lifetime,e,control))return{};
    ParentContext parent;if(!parent.open(destination,e))return{};QLockFile lock(NativeFilePath(parent.lockPath));lock.setStaleLockTime(0);if(!lock.tryLock(0)){Fail(e,"Another canonical publication owns this destination directory.");return{};}
    Disk value;QByteArray captured;if(!ReadStable(destination,value,e,control,exactBytes?&captured:nullptr))return{};auto result=std::shared_ptr<ScenarioDiskRevision>(new ScenarioDiskRevision);result->path_=destination;result->exists_=value.exists;result->size_=value.size;result->sha256_=value.sha;result->lifetime_=std::move(lifetime);if(exactBytes)*exactBytes=std::move(captured);return result;
}
std::shared_ptr<ScenarioExportReceipt> CanonicalScenarioExport::receipt(const ScenarioExportTicket& ticket)
{
    auto result=std::shared_ptr<ScenarioExportReceipt>(new ScenarioExportReceipt);result->ledgerId_=ticket.ledgerId_;result->operationId_=ticket.operationId_;result->sequence_=ticket.sequence_;result->destination_=ticket.destination_;result->captureId_=ticket.capture_->captureId();result->authoringRevision_=ticket.capture_->authoringRevision();result->workspaceSha256_=ticket.capture_->workspaceSha256();result->canonicalSha256_=ticket.capture_->canonicalSha256();return result;
}
std::shared_ptr<const ScenarioExportReceipt> CanonicalScenarioExport::cancelBeforeStart(const std::shared_ptr<const ScenarioExportTicket>& ticket,QString* e)
{
    if(!ticket){Fail(e,"Missing canonical export ticket.");return{};}bool expected=false;if(!ticket->claimed_.compare_exchange_strong(expected,true)){Fail(e,"Canonical export ticket was already claimed.");return{};}
    auto result=receipt(*ticket);result->outcome_=ScenarioExportOutcome::Cancelled;result->error_="Canonical export cancelled before worker start.";return result;
}
std::shared_ptr<const ScenarioExportReceipt> CanonicalScenarioExport::publish(const std::shared_ptr<const ScenarioExportTicket>& ticket,QString* e,const LoadControl& control)
{
    if(e)e->clear();if(!Worker(e))return{};if(!ticket){Fail(e,"Missing canonical export ticket.");return{};}
    if(QThread::currentThreadId()==ticket->ownerThreadId_){Fail(e,"Canonical export cannot perform I/O on its ticket owner thread.");return{};}
    bool unclaimed=false;if(!ticket->claimed_.compare_exchange_strong(unclaimed,true)){Fail(e,"Canonical export ticket was already claimed.");return{};}
    auto result=receipt(*ticket);bool publicationAttempted=false;
    const auto reject=[&](ScenarioExportOutcome outcome,const QString& message)->std::shared_ptr<const ScenarioExportReceipt>{result->outcome_=outcome;result->error_=message;if(e)*e=message;return result;};
    try{
        if(control.isCancelled())return reject(ScenarioExportOutcome::Cancelled,"Canonical export cancelled.");
        QString reason;if(!ticket->capture_->verifyIntegrity(&reason))return reject(ScenarioExportOutcome::Failed,reason);
        const auto& destination=ticket->destination_;
        if(!ticket->expected_||ticket->expected_->path()!=destination||!ProjectAssetPromotion::validatePath(destination,true,&reason))return reject(ScenarioExportOutcome::Failed,reason.isEmpty()?QStringLiteral("Canonical export revision is not bound to its destination."):reason);
        ProjectMountLeaseSet lifetime;if(!ProjectMountStore::retainPaths({destination},lifetime,&reason,control))return reject(ScenarioExportOutcome::Failed,reason);
        ParentContext parent;if(!parent.open(destination,&reason))return reject(ScenarioExportOutcome::Failed,reason);
        QLockFile lock(NativeFilePath(parent.lockPath));lock.setStaleLockTime(0);if(!lock.tryLock(0))return reject(ScenarioExportOutcome::Failed,"Another canonical publication owns this destination directory.");
        Disk before;if(!ReadStable(destination,before,&reason,control))return reject(control.isCancelled()?ScenarioExportOutcome::Cancelled:ScenarioExportOutcome::Failed,reason);
        if(!Same(before,*ticket->expected_))return reject(ScenarioExportOutcome::Conflict,"Canonical destination changed externally; no captured state was published.");
        std::shared_ptr<ProjectAssetPromotion> promotion;QJsonObject promoted;
        const auto sourceContext=ticket->capture_->sourceProjectPath().isEmpty()?destination:ticket->capture_->sourceProjectPath();
        if(!ProjectAssetPromotion::prepareScenario(ticket->capture_->canonicalConfiguration(),sourceContext,destination,promoted,promotion,&reason,control))return reject(control.isCancelled()?ScenarioExportOutcome::Cancelled:ScenarioExportOutcome::Failed,reason);
        const auto encoded=CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::AuthoringExport,promoted,&reason);if(!encoded)return reject(ScenarioExportOutcome::Failed,reason);
        QSaveFile file(destination);file.setDirectWriteFallback(false);if(!file.open(QIODevice::WriteOnly))return reject(ScenarioExportOutcome::Failed,file.errorString());
        const auto& bytes=encoded->bytes();for(qsizetype at=0;at<bytes.size();){if(control.isCancelled())return reject(ScenarioExportOutcome::Cancelled,"Canonical export cancelled before publication.");const auto wanted=std::min<qsizetype>(LoadIo::ChunkBytes,bytes.size()-at);if(file.write(bytes.constData()+at,wanted)!=wanted)return reject(ScenarioExportOutcome::Failed,file.errorString());at+=wanted;control.report({"canonical_export_write",destination,static_cast<quint64>(at),static_cast<quint64>(bytes.size()),0,0});}
        control.report({"canonical_export_before_commit",destination,0,0,0,0});
        Disk current;if(!ReadStable(destination,current,&reason,control))return reject(control.isCancelled()?ScenarioExportOutcome::Cancelled:ScenarioExportOutcome::Failed,reason);
        if(!Same(current,*ticket->expected_))return reject(ScenarioExportOutcome::Conflict,"Canonical destination changed before commit; captured export was not published.");
        if(control.isCancelled())return reject(ScenarioExportOutcome::Cancelled,"Canonical export cancelled before commit.");
        if(!ProjectAssetPromotion::validatePath(destination,true,&reason))return reject(ScenarioExportOutcome::Failed,reason);
        if(promotion)promotion->beginPublication();publicationAttempted=true;const bool committed=file.commit();
        control.report({"canonical_export_after_commit_attempt",destination,0,0,0,0});
        // Publication cannot be rewritten into cancellation after the commit.
        // Confirm exact destination bytes even if commit reported an ambiguous error.
        Disk written;LoadControl confirmation;
        if(!ReadStable(destination,written,&reason,confirmation)||!written.exists||written.size!=static_cast<quint64>(bytes.size())||written.sha!=QString::fromLatin1(encoded->sha256()))return reject(ScenarioExportOutcome::PublicationUncertain,committed?QStringLiteral("Canonical publication could not be confirmed; refresh the disk revision."):QStringLiteral("Canonical commit failed and its outcome is uncertain; refresh the disk revision."));
        if(promotion)promotion->commit();auto revision=std::shared_ptr<ScenarioDiskRevision>(new ScenarioDiskRevision);revision->path_=destination;revision->exists_=true;revision->size_=written.size;revision->sha256_=written.sha;revision->lifetime_=std::move(lifetime);result->written_=revision;result->outcome_=ScenarioExportOutcome::Published;return result;
    }catch(...){return reject(publicationAttempted?ScenarioExportOutcome::PublicationUncertain:ScenarioExportOutcome::Failed,"Canonical export failed unexpectedly; accepted Project state was not changed.");}
}
