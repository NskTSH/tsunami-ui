#include "SolverDispatcher.h"
#include "SolverHostProtocol.h"
#include "SolverRunJob.h"
#include "model/SolverRunQueueStorage_p.h"
#include "model/SolverRunStore.h"
#include <QCoreApplication>
#include <QDebug>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <QThread>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <system_error>
#include <thread>
#ifndef Q_OS_WIN
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace NskTshSolverQueueStorage;
namespace {
constexpr char HostStorageContext[] = "NSKTSH_SOLVER_STORAGE_CONTEXT_V1";

bool Fail(QString* error, const QString& message) { if(error)*error=message;return false; }

bool AdoptHostStorageContext(QString* error)
{
    const QByteArray context = qgetenv(HostStorageContext);
    if (context.isEmpty()) return true; // Older launchers do not provide a context.
    const auto fields = QJsonDocument::fromJson(
        QByteArray::fromBase64(context, QByteArray::AbortOnBase64DecodingErrors)).object();
    const auto application = fields.value(QStringLiteral("application"));
    const auto organization = fields.value(QStringLiteral("organization"));
    const auto testMode = fields.value(QStringLiteral("test_mode"));
    const auto component = [](const QString& name) {
        return name.size() <= 255 && name != QStringLiteral(".") && name != QStringLiteral("..") &&
            !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\')) &&
            !name.contains(QLatin1Char(':')) && !name.contains(QChar::Null);
    };
    if (fields.size() != 3 || !application.isString() || application.toString().isEmpty() ||
        !component(application.toString()) || !organization.isString() || !component(organization.toString()) ||
        !testMode.isBool())
        return Fail(error, QCoreApplication::translate(
            "SolverDispatcher", "Solver host received an invalid application storage context."));
    QCoreApplication::setApplicationName(application.toString());
    QCoreApplication::setOrganizationName(organization.toString());
    QStandardPaths::setTestModeEnabled(testMode.toBool());
    qunsetenv(HostStorageContext);
    return true;
}

QString Now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
QString Root(const QString& directory) { return QFileInfo(QFileInfo(directory).absolutePath()).absolutePath(); }
bool Directory(const QString& path) { return Safe(path,true)&&QDir().mkpath(path)&&Safe(path,true)&&QFileInfo(path).isDir(); }
class NewAttemptDirectory final
{
public:
    ~NewAttemptDirectory(){
#ifdef Q_OS_WIN
        if(handle_!=INVALID_HANDLE_VALUE)CloseHandle(handle_);
#else
        if(descriptor_>=0)close(descriptor_);
#endif
    }
    bool capture(const QString& path,QString* error){
        path_=path;
#ifdef Q_OS_WIN
        const auto native=NativeFilePath(path);handle_=CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),FILE_READ_ATTRIBUTES|DELETE,
            FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        BY_HANDLE_FILE_INFORMATION identity{};
        if(handle_==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(handle_,&identity)||(identity.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||!(identity.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY))
            return Fail(error,QStringLiteral("Cannot protect the newly-created run-start directory identity; evidence was preserved."));
#else
        descriptor_=open(QFile::encodeName(path).constData(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
        if(descriptor_<0||fstat(descriptor_,&identity_)!=0||!S_ISDIR(identity_.st_mode))return Fail(error,QStringLiteral("Cannot protect the newly-created run-start directory identity; evidence was preserved."));
#endif
        return true;
    }
    bool removeIfStillEmpty(){
#ifdef Q_OS_WIN
        wchar_t buffer[32768]{};const DWORD length=GetFinalPathNameByHandleW(handle_,buffer,32768,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
        if(!length||length>=32768)return false;
        const auto normalized=[](QString value){value=QDir::fromNativeSeparators(value);if(value.startsWith("//?/UNC/",Qt::CaseInsensitive))value="//"+value.mid(8);else if(value.startsWith("//?/"))value.remove(0,4);return QDir::cleanPath(value);};
        if(normalized(QString::fromWCharArray(buffer,length)).compare(normalized(path_),Qt::CaseInsensitive)!=0)return false;
#else
        struct stat current{};if(lstat(QFile::encodeName(path_).constData(),&current)!=0||current.st_dev!=identity_.st_dev||current.st_ino!=identity_.st_ino||!S_ISDIR(current.st_mode))return false;
#endif
        if(!Safe(path_,true))return false;
#ifdef Q_OS_WIN
        // The retained DELETE handle denies rename/delete sharing, so this is
        // still the exact object created by this factory. FileDispositionInfo
        // refuses nonempty directories; no recursive deletion is possible.
        FILE_DISPOSITION_INFO disposition{TRUE};
        if(!SetFileInformationByHandle(handle_,FileDispositionInfo,&disposition,static_cast<DWORD>(sizeof(disposition))))return false;
        CloseHandle(handle_);handle_=INVALID_HANDLE_VALUE;return true;
#else
        return rmdir(QFile::encodeName(path_).constData())==0;
#endif
    }
private:
    QString path_;
#ifdef Q_OS_WIN
    HANDLE handle_=INVALID_HANDLE_VALUE;
#else
    int descriptor_=-1;struct stat identity_{};
#endif
};
std::unique_ptr<QLockFile> Decision(const QString& directory, QString* error)
{
    if(!SolverDispatcherIndex::entryPath(directory)||!QFileInfo(directory).isDir()||!Safe(File(directory,".decision.lock"),true)){Fail(error,QStringLiteral("Unsafe dispatcher attempt directory."));return {};}
    auto lock=std::make_unique<QLockFile>(NativeFilePath(File(directory,".decision.lock")));lock->setStaleLockTime(0);
    if(!lock->tryLock(0)){Fail(error,QStringLiteral("Another worker owns this run-start record; retry after it finishes."));return {};}
    return lock;
}
bool Publish(const QString& directory, const QString& name, const QJsonObject& object, QString* error)
{
    const auto bytes=QJsonDocument(object).toJson(QJsonDocument::Compact);const QString path=File(directory,name);
    const auto present=Presence(path,error);
    if(!present||!SolverDispatcherIndex::entryPath(directory)||!Safe(path,true)||*present||bytes.size()>SolverDispatcherIndex::MaximumMetadataBytes)
        return Fail(error,QStringLiteral("Dispatcher receipt is occupied, unsafe or exceeds its metadata budget."));
    QSaveFile file(path);file.setDirectWriteFallback(false);
    if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())return Fail(error,QStringLiteral("Cannot publish dispatcher receipt: %1").arg(file.errorString()));
    return true;
}
QJsonObject Marker(const SolverDispatcherRecord& record,const QString& state)
{
    return {{"format","nsktsh-solver-dispatch-marker"},{"schema_version",1},{"run_id",record.runId},
        {"intent_sha256",record.intentSha256},{"state",state},{"time_utc",Now()}};
}
QString WorkspaceSha(const WorkspaceDocument& document,QString* error)
{
    const auto encoded=document.encode(error);if(encoded.isEmpty())return {};
    return Sha(QJsonDocument::fromJson(encoded).toJson(QJsonDocument::Compact));
}
bool ManualWorkspaceMatches(const SolverDispatcherRecord& record,const SolverRunOptions& options,QString* error)
{
    if(!record.intent.value("queue_origin").toObject().isEmpty())return true;
    QString admission;const auto workspace=SolverRunJob::workspaceIntent(options,admission);
    const QString digest=WorkspaceSha(workspace,&admission);
    if(!admission.isEmpty()||digest.isEmpty()||digest!=record.intent.value("workspace_intent_sha256").toString())
        return Fail(error,QStringLiteral("Manual solver options differ from the immutable run-start workspace intent."));
    return true;
}
bool ParentFallbackOrNoExecution(const QString& root,const QString& id,const RunnerProcessIdentity& parent,
    const QString& workspaceSha,bool allowAbsent,QString* error)
{
    const auto resultPresent=Presence(File(root,"runs/"+id),error);
    if(!resultPresent)return false;
    if(*resultPresent)return Fail(error,QStringLiteral("The run has result evidence; startup cannot be revoked as unobserved."));
    const QString directory=File(root,"solver-jobs/"+id);
    const auto journalPresent=Presence(directory,error);if(!journalPresent)return false;
    if(!*journalPresent)return allowAbsent||Fail(error,QStringLiteral("Host startup has not been authenticated and no terminal pre-host journal proves completion."));
    const auto record=SolverRunStore::readSummary(directory);
    const bool code=(record.status=="failed"&&record.code=="host_start_failed")||
        (record.status=="cancelled"&&record.code=="cancelled")||(record.status=="timeout"&&record.code=="hard_timeout");
    if(!record.valid||!record.owner||!SameOwner(*record.owner,parent)||record.outcome.isEmpty()||!code||
        record.outcome.value("native_status")!=QJsonValue(-1)||!record.state.value("inputs_sha256").toString().isEmpty()||
        !record.state.value("prepared_manifest_sha256").toString().isEmpty()||!record.state.value("binding_sha256").toString().isEmpty())
        return Fail(error,QStringLiteral("An existing journal is not the exact parent-owned terminal pre-host fallback."));
    for(const auto* name:{"inputs.tsunamiproj","prepared-input","execution-binding.json"}){
        const auto present=Presence(File(directory,QString::fromLatin1(name)),error);if(!present)return false;
        if(*present)return Fail(error,QStringLiteral("The pre-host fallback has execution artifacts; startup revocation is not admitted."));
    }
    if(!workspaceSha.isEmpty()&&Sha(QJsonDocument(record.request.value("workspace").toObject()).toJson(QJsonDocument::Compact))!=workspaceSha)
        return Fail(error,QStringLiteral("The parent-owned fallback belongs to another immutable workspace intent."));
    return true;
}
bool Revoke(const SolverDispatcherRecord& expected,const QString& reason,QString* error)
{
    auto lock=Decision(expected.directory,error);if(!lock)return false;
    const auto current=SolverDispatcherIndex::readSummary(expected.directory);
    if(!current.valid||current.intentSha256!=expected.intentSha256||!current.dispatcher||!expected.dispatcher||
        !SameOwner(*current.dispatcher,*expected.dispatcher))return Fail(error,QStringLiteral("Dispatcher intent changed before startup revocation."));
    if(current.host||!current.hostReceipt.isEmpty()||!current.admission.isEmpty())return Fail(error,QStringLiteral("Host startup was already authenticated; wait for its exact process to exit."));
    const QString workspaceSha=current.intent.value("queue_origin").toObject().isEmpty()?current.intent.value("workspace_intent_sha256").toString():QString();
    if(!ParentFallbackOrNoExecution(Root(current.directory),current.runId,*current.dispatcher,workspaceSha,true,error))return false;
    if(!current.revocation.isEmpty())return true;
    auto marker=Marker(current,"startup_revoked");marker.insert("reason",reason);
    return Publish(current.directory,"revoked.json",marker,error);
}
bool ReconcileExitedHost(const SolverDispatcherRecord& expected,const RunnerProcessIdentity& observed,QString* error,bool* startupRevoked=nullptr)
{
    if(startupRevoked)*startupRevoked=false;
    if(!ProvenDead(observed))return Fail(error,QStringLiteral("Observed host exit is not proven."));
    {
        auto lock=Decision(expected.directory,error);if(!lock)return false;
        const auto current=SolverDispatcherIndex::readSummary(expected.directory);
        if(!current.valid||current.intentSha256!=expected.intentSha256)return Fail(error,QStringLiteral("Exited host ownership intent changed or is malformed."));
        if(current.host)return SameOwner(*current.host,observed)||Fail(error,QStringLiteral("Durable ownership names another host creation identity."));
        if(!current.hostReceipt.isEmpty()||!current.admission.isEmpty())return Fail(error,QStringLiteral("Exited host ownership has contradictory receipt evidence."));
        if(!current.revocation.isEmpty()){if(startupRevoked)*startupRevoked=true;return true;}
    }
    // Revoke re-reads under the same decision lock and refuses a competing
    // host/admission. A failed bind never becomes an apparently live start.
    const bool revoked=Revoke(expected,QStringLiteral("authenticated host exited before startup receipt publication"),error);
    if(revoked&&startupRevoked)*startupRevoked=true;
    return revoked;
}
bool LegacyQueueGate(const QString& root,const QList<SolverDispatcherRecord>& attempts,QString* error)
{
    const QString queue=File(root,"solver-queue");
    if(!Safe(queue))return Fail(error,QStringLiteral("Legacy queue ownership storage is unsafe."));
    std::error_code enumeration;
#ifdef Q_OS_WIN
    const std::filesystem::path native(NativeFilePath(queue).toStdWString());
#else
    const std::filesystem::path native(QFile::encodeName(queue).constData());
#endif
    const auto queueStatus=std::filesystem::symlink_status(native,enumeration);
    if(enumeration==std::errc::no_such_file_or_directory)return true;
    if(enumeration||!std::filesystem::is_directory(queueStatus))return Fail(error,QStringLiteral("Cannot establish queue ownership directory type."));
    std::filesystem::directory_iterator entries(native,enumeration),end;qsizetype count=0;qint64 bytes=0;
    if(enumeration)return Fail(error,QStringLiteral("Cannot enumerate queue ownership storage (OS error %1).").arg(enumeration.value()));
    for(;entries!=end;entries.increment(enumeration)){
        if(enumeration)return Fail(error,QStringLiteral("Queue ownership enumeration did not complete."));
        const auto status=entries->symlink_status(enumeration);if(enumeration)return Fail(error,QStringLiteral("Queue ownership entry type is unknown."));
        if(std::filesystem::is_symlink(status))return Fail(error,QStringLiteral("Queue ownership contains a symbolic link."));
        if(!std::filesystem::is_directory(status))continue;
#ifdef Q_OS_WIN
        const QString name=QString::fromStdWString(entries->path().filename().native());
#else
        const QString name=QFile::decodeName(entries->path().filename().native().c_str());
#endif
        const QFileInfo info(File(queue,name));
        if(++count>SolverDispatcherIndex::MaximumEntries)return Fail(error,QStringLiteral("Queue ownership gate exceeds 4096 directories; archive verified old history before starting another calculation."));
        if(info.isSymLink()||info.isJunction()||!Id(info.fileName())||!Safe(info.absoluteFilePath()))return Fail(error,QStringLiteral("Queue ownership gate encountered an unsafe directory."));
        const auto consumed=Presence(File(info.absoluteFilePath(),"dispatch.json"),error);if(!consumed)return false;if(!*consumed)continue;
        if(!Safe(File(info.absoluteFilePath(),".decision.lock"),true))return Fail(error,QStringLiteral("Queue ownership lock path is unsafe."));
        QLockFile decision(NativeFilePath(File(info.absoluteFilePath(),".decision.lock")));decision.setStaleLockTime(0);
        if(!decision.tryLock(0))return Fail(error,QStringLiteral("A queue ownership record is being changed; retry after its worker finishes."));
        for(const auto* receiptName:{"request.json","ready.json","dispatch.json","host.json","startup-revoked.json","outcome.json"}){
            const auto size=QFileInfo(File(info.absoluteFilePath(),QString::fromLatin1(receiptName))).size();
            if(size>SolverDispatcherIndex::MaximumMetadataBytes||size>SolverDispatcherIndex::MaximumScanBytes-bytes)return Fail(error,QStringLiteral("Queue ownership metadata exceeds its byte budget."));
            bytes+=qMax<qint64>(0,size);
        }
        const auto record=SolverRunQueueIndex::readSummary(info.absoluteFilePath());
        if(!record.dispatcher||record.dispatch.isEmpty()||!Digest(record.requestSha256)||!Digest(record.readySha256))return Fail(error,QStringLiteral("Consumed queued ownership is corrupt or uses an unsupported schema; preserve and recover its evidence before dispatch."));
        const auto registered=std::find_if(attempts.cbegin(),attempts.cend(),[&](const auto& attempt){return attempt.runId==record.runId;});
        if(registered!=attempts.cend()){
            const auto origin=registered->intent.value("queue_origin").toObject();
            if(!registered->dispatcher||!SameOwner(*registered->dispatcher,*record.dispatcher)||origin.value("request_sha256")!=QJsonValue(record.requestSha256)||origin.value("ready_sha256")!=QJsonValue(record.readySha256))
                return Fail(error,QStringLiteral("Queue and common dispatcher ownership disagree for the same run identity."));
            const auto queuedHostPresent=Presence(File(record.directory,"host.json"),error);if(!queuedHostPresent)return false;
            if(*queuedHostPresent){
                QJsonObject queuedHost;
                if(!Read(File(record.directory,"host.json"),queuedHost)||!Keys(queuedHost,{"format","schema_version","run_id","request_sha256","state","time_utc","ready_sha256","owner","dispatcher"})||
                    !BoundMarker(queuedHost,record)||queuedHost.value("state")!=QJsonValue("host_started")||queuedHost.value("ready_sha256")!=QJsonValue(record.readySha256))
                    return Fail(error,QStringLiteral("Queued and common host lineage cannot be reconciled."));
                const auto queuedOwner=Owner(queuedHost.value("owner").toObject());const auto queuedDispatcher=Owner(queuedHost.value("dispatcher").toObject());
                if(!queuedOwner||!queuedDispatcher||!registered->host||!SameOwner(*queuedOwner,*registered->host)||!SameOwner(*queuedDispatcher,*registered->dispatcher))
                    return Fail(error,QStringLiteral("Queued and common receipts name different process creation identities."));
            }
            continue;
        }
        // Historical queued attempts may precede the common registry. Their
        // bound host still prevents a new solve, irrespective of final status.
        QJsonObject host;
        const auto hostPresent=Presence(File(record.directory,"host.json"),error);if(!hostPresent)return false;
        if(*hostPresent){
            if(!Read(File(record.directory,"host.json"),host)||!Keys(host,{"format","schema_version","run_id","request_sha256","state","time_utc","ready_sha256","owner","dispatcher"})||
                !BoundMarker(host,record)||host.value("state")!=QJsonValue("host_started")||host.value("ready_sha256")!=QJsonValue(record.readySha256))
                return Fail(error,QStringLiteral("Historical queued host lineage is malformed; dispatch remains blocked."));
            const auto child=Owner(host.value("owner").toObject());const auto dispatcher=Owner(host.value("dispatcher").toObject());
            const QString configured=record.request.value("host_executable").toString();
            const QString expected=configured.isEmpty()?File(QFileInfo(record.dispatcher->executablePath).absolutePath(),QStringLiteral("NskTshSolverHost.exe")):configured;
            if(!child||!dispatcher||!SameOwner(*dispatcher,*record.dispatcher)||!ProjectStorage::sameFilePath(child->executablePath,expected)||!ProvenDead(*child))return Fail(error,QStringLiteral("A historical authenticated queued host is alive or its exit cannot be proven."));
            continue;
        }
        QJsonObject revoked;
        if(!Read(File(record.directory,"startup-revoked.json"),revoked)||!Keys(revoked,{"format","schema_version","run_id","request_sha256","state","time_utc","ready_sha256","dispatcher"})||
            !BoundMarker(revoked,record)||revoked.value("state")!=QJsonValue("startup_revoked")||revoked.value("ready_sha256")!=QJsonValue(record.readySha256))
            return Fail(error,QStringLiteral("A consumed queue entry has no authenticated host or startup revocation proof. Use explicit recovery before dispatch."));
        const auto dispatcher=Owner(revoked.value("dispatcher").toObject());
        if(!dispatcher||!SameOwner(*dispatcher,*record.dispatcher)||!ParentFallbackOrNoExecution(root,record.runId,*record.dispatcher,{},true,error))return false;
    }
    if(enumeration)return Fail(error,QStringLiteral("Queue ownership enumeration did not complete."));
    return true;
}
bool Gate(const QString& root,QString* error)
{
    const auto scan=SolverDispatcherIndex::scan(root);
    if(!scan.complete)return Fail(error,scan.error);
    for(const auto& record:scan.records){
        if(!record.revocation.isEmpty()){
            // A create-only startup revocation already won the admission
            // decision. Recheck its complete immutable identity, without
            // creating/flushing a native lock for every historical record.
            const auto sealed=[](const auto& entry){return entry.valid&&!entry.revocation.isEmpty()&&!entry.host&&entry.hostReceipt.isEmpty()&&entry.admission.isEmpty();};
            const auto fresh=SolverDispatcherIndex::readSummary(record.directory);
            if(!sealed(record)||!sealed(fresh)||fresh.intentSha256!=record.intentSha256||fresh.revocation!=record.revocation)
                return Fail(error,QStringLiteral("Sealed startup revocation changed during ownership admission; dispatch remains blocked."));
            continue;
        }
        auto lock=Decision(record.directory,error);if(!lock)return false;
        const auto current=SolverDispatcherIndex::readSummary(record.directory);
        if(!current.valid||current.intentSha256!=record.intentSha256)return Fail(error,QStringLiteral("Dispatcher lineage changed during ownership admission."));
        if(current.host){if(!ProvenDead(*current.host))return Fail(error,QStringLiteral("An authenticated solver host is alive or its exit is unknown; the solve slot remains reserved."));}
        else if(current.revocation.isEmpty())return Fail(error,QStringLiteral("A prior start has no authenticated host or revocation proof. Recover its run-start record before dispatch."));
    }
    return LegacyQueueGate(root,scan.records,error);
}
}

SolverDispatcherLease::SolverDispatcherLease(QString root,std::unique_ptr<QLockFile> lock):root_(std::move(root)),lock_(std::move(lock)){}
SolverDispatcherLease::~SolverDispatcherLease(){if(auto* lock=lock_.release())QThreadPool::globalInstance()->start([lock]{delete lock;});}
void SolverDispatcherLease::release(){std::unique_ptr<QLockFile> lock;{std::lock_guard guard(mutex_);lock=std::move(lock_);}lock.reset();}
void SolverDispatcherLease::retainForProcessLifetime(){std::lock_guard guard(mutex_);static_cast<void>(lock_.release());}

SolverDispatchAttempt::~SolverDispatchAttempt()
{
    if(!lease_)return;
    const auto lease=std::move(lease_);const auto record=record_;const auto callback=abandonBeforeHost_;
    if(!observedHost_){
        QThreadPool::globalInstance()->start([lease,record,callback]{QString error;
            try{
                if(!Revoke(record,QStringLiteral("coordinator released before host startup"),&error))qWarning().noquote()<<error;
                else if(callback&&!callback(&error))qWarning().noquote()<<error;
            }catch(...){qWarning("Run-start revocation failed unexpectedly; its immutable evidence was preserved.");}
            lease->release();});
        return;
    }
    const auto host=*observedHost_;std::thread* retainer=nullptr;
    try{
        // Detached ownership cannot hold QThreadPool's shutdown waiting for a
        // child which itself observes parent termination. No QObject is owned.
        retainer=new std::thread([lease,host,record,callback]{bool reported=false;while(!ProvenDead(host)){
            if(!reported){qWarning().noquote()<<"DLL dispatcher remains reserved: authenticated host is alive or its exit cannot be proven. PID"<<host.processId<<"birth"<<host.processStartToken;reported=true;}
            std::this_thread::sleep_for(std::chrono::milliseconds(50));}
            QString error;bool startupRevoked=false;if(!ReconcileExitedHost(record,host,&error,&startupRevoked)){lease->retainForProcessLifetime();qWarning().noquote()<<"Exited host ownership cannot be reconciled; the native slot remains reserved until application exit:"<<error;return;}
            if(startupRevoked&&callback){try{if(!callback(&error))qWarning().noquote()<<"Queued startup reconciliation requires attention:"<<error;}catch(...){qWarning("Queued startup reconciliation failed unexpectedly; its immutable evidence was preserved.");}}
            lease->release();});
        retainer->detach();delete retainer;
    }catch(...){if(!retainer){lease->retainForProcessLifetime();qWarning("Cannot create the dispatcher retainer; its slot remains reserved until this application process exits.");}
        else qWarning("Cannot detach the dispatcher retainer; its one thread object remains alive until authenticated host exit.");}
}
bool SolverDispatchAttempt::bindHost(const RunnerProcessIdentity& host,QString* error)
{
    std::lock_guard lifecycle(lifecycleMutex_);
    if(!lease_||observedHost_||!ProjectStorage::sameFilePath(host.executablePath,record_.intent.value("host_executable").toString())||!RunnerProcessControl::isAlive(host))
        return Fail(error,QStringLiteral("Dispatcher lease or exact authenticated host identity is unavailable."));
    observedHost_=host;
    auto lock=Decision(record_.directory,error);if(!lock)return false;
    const auto current=SolverDispatcherIndex::readSummary(record_.directory);
    if(!current.valid||current.intentSha256!=record_.intentSha256||!current.revocation.isEmpty()||current.host)
        return Fail(error,QStringLiteral("Dispatcher intent changed or startup revocation already won."));
    auto marker=Marker(current,"host_started");marker.insert("host",Owner(host));return Publish(current.directory,"host.json",marker,error);
}
bool SolverDispatchAttempt::finish(QString* error,const Finalizer& beforeRelease)
{
    std::lock_guard lifecycle(lifecycleMutex_);
    if(!observedHost_){
        const QString workspaceSha=record_.intent.value("queue_origin").toObject().isEmpty()?record_.intent.value("workspace_intent_sha256").toString():QString();
        if(!record_.dispatcher||!ParentFallbackOrNoExecution(Root(record_.directory),record_.runId,*record_.dispatcher,workspaceSha,false,error))return false;
        if(!Revoke(record_,QStringLiteral("terminal parent-owned pre-host fallback"),error))return false;
    }else{
        if(!ProvenDead(*observedHost_))return Fail(error,QStringLiteral("The authenticated queued host has not been proven exited; the DLL dispatcher remains reserved."));
        if(!ReconcileExitedHost(record_,*observedHost_,error))return false;
    }
    struct Release{std::shared_ptr<SolverDispatcherLease> lease;~Release(){if(lease)lease->release();}} release{std::move(lease_)};
    return !beforeRelease||beforeRelease(error);
}
bool SolverDispatchAttempt::revokeBeforeStart(QString* error,const Finalizer& beforeRelease)
{
    std::lock_guard lifecycle(lifecycleMutex_);
    if(observedHost_)return Fail(error,QStringLiteral("The authenticated host has started; cancel its job and wait for exit."));
    if(!Revoke(record_,QStringLiteral("cancelled before host authentication"),error))return false;
    struct Release{std::shared_ptr<SolverDispatcherLease> lease;~Release(){if(lease)lease->release();}} release{std::move(lease_)};
    return !beforeRelease||beforeRelease(error);
}
std::shared_ptr<SolverDispatcherLease> SolverDispatcher::acquire(const QString& root,QString* error)
{
    if(error)error->clear();const QString directory=File(root,"solver-queue");
    if(!Directory(directory)||!Safe(File(directory,".dispatcher.lock"),true)){Fail(error,QStringLiteral("Dispatcher storage is unsafe or unavailable."));return {};}
    auto lock=std::make_unique<QLockFile>(NativeFilePath(File(directory,".dispatcher.lock")));lock->setStaleLockTime(0);
    if(!lock->tryLock(0)){Fail(error,QStringLiteral("Another application window or process owns the DLL dispatcher."));return {};}
    if(!Gate(root,error))return {};
    return std::shared_ptr<SolverDispatcherLease>(new SolverDispatcherLease(root,std::move(lock)));
}
std::shared_ptr<SolverDispatchAttempt> SolverDispatcher::create(const std::shared_ptr<SolverDispatcherLease>& lease,
    const SolverRunOptions& options,const QJsonObject& queueOrigin,const SolverDispatchAttempt::Finalizer& abandon,QString* error)
{
    if(!lease||!ProjectStorage::sameFilePath(lease->root_,options.applicationDataDirectory)||!Id(options.runId)){Fail(error,QStringLiteral("A run-start intent needs its own held global dispatcher lease."));return {};}
    {
        std::lock_guard guard(lease->mutex_);
        if(!lease->lock_||!lease->lock_->isLocked()||lease->attemptCreated_){Fail(error,QStringLiteral("This dispatcher lease is no longer held or already consumed by another start."));return {};}
        lease->attemptCreated_=true;
    }
    QString admission;const auto workspace=SolverRunJob::workspaceIntent(options,admission);const QString workspaceSha=WorkspaceSha(workspace,&admission);
    const QString host=options.hostExecutablePath.isEmpty()?SolverHostProtocol::defaultHostPath():options.hostExecutablePath;
    if(!admission.isEmpty()||workspaceSha.isEmpty()||!Safe(host)||!QFileInfo(host).isFile()||
        (!queueOrigin.isEmpty()&&(!Keys(queueOrigin,{"request_sha256","ready_sha256"})||!Digest(queueOrigin.value("request_sha256").toString())||!Digest(queueOrigin.value("ready_sha256").toString())))){
        Fail(error,admission.isEmpty()?QStringLiteral("Run-start identity, host or queued origin is invalid."):admission);return {};}
    const auto parent=RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()),QCoreApplication::applicationFilePath(),error);if(!parent)return {};
    const auto scan=SolverDispatcherIndex::scan(options.applicationDataDirectory,SolverDispatcherIndex::ScanPurpose::NewAttempt);
    if(!scan.complete){Fail(error,scan.error);return {};}
    const QString directory=File(options.applicationDataDirectory,"dispatcher-attempts/"+options.runId);
    if(QFileInfo::exists(File(options.applicationDataDirectory,"solver-jobs/"+options.runId))||QFileInfo::exists(File(options.applicationDataDirectory,"runs/"+options.runId))||
        QFileInfo::exists(File(options.applicationDataDirectory,"requests/"+options.runId))||(queueOrigin.isEmpty()&&QFileInfo::exists(File(options.applicationDataDirectory,"solver-queue/"+options.runId)))){
        Fail(error,QStringLiteral("Run identity already belongs to another calculation or queued model."));return {};
    }
    const QJsonObject intent{{"format","nsktsh-solver-dispatch"},{"schema_version",1},{"run_id",options.runId},{"created_at_utc",Now()},
        {"dispatcher",Owner(*parent)},{"host_executable",host},{"workspace_intent_sha256",workspaceSha},{"queue_origin",queueOrigin}};
    SolverDispatcherRecord prototype;prototype.runId=options.runId;prototype.intentSha256=QString(64,QLatin1Char('f'));
    auto hostMarker=Marker(prototype,"host_started");
    hostMarker.insert("host",Owner(RunnerProcessIdentity{std::numeric_limits<quint32>::max(),std::numeric_limits<quint64>::max(),QDir::cleanPath(QFileInfo(host).absoluteFilePath())}));
    auto revokeMarker=Marker(prototype,"startup_revoked");revokeMarker.insert("reason",QString(256,QLatin1Char('r')));
    const qint64 reserve=QJsonDocument(intent).toJson(QJsonDocument::Compact).size()+
        2*QJsonDocument(hostMarker).toJson(QJsonDocument::Compact).size()+QJsonDocument(revokeMarker).toJson(QJsonDocument::Compact).size()+64*1024;
    if(scan.metadataBytes<0||reserve>SolverDispatcherIndex::MaximumScanBytes-scan.metadataBytes){Fail(error,QStringLiteral("Run-start metadata leaves insufficient space in the 64 MiB budget for its intent, host, admission and revocation receipts."));return {};}
    if(!Safe(directory,true)||QFileInfo::exists(directory)||!Directory(QFileInfo(directory).absolutePath())||!QDir().mkdir(directory)){Fail(error,QStringLiteral("Run-start identity already exists or cannot be reserved."));return {};}
    NewAttemptDirectory newDirectory;if(!newDirectory.capture(directory,error))return {};
    if(!Publish(directory,"intent.json",intent,error)){
        const QString original=error?*error:QStringLiteral("Cannot publish run-start intent.");
        if(!newDirectory.removeIfStillEmpty()&&error)*error=original+QStringLiteral(" Incomplete ownership evidence was preserved at %1.").arg(directory);
        return {};
    }
    auto result=std::make_shared<SolverDispatchAttempt>();result->record_=SolverDispatcherIndex::readSummary(directory);
    if(!result->record_.valid){Fail(error,result->record_.error);return {};}
    result->lease_=lease;result->abandonBeforeHost_=abandon;return result;
}
void SolverDispatcher::bindOptions(SolverRunOptions& options,const std::shared_ptr<SolverDispatchAttempt>& attempt)
{
    // The launcher inherits the process environment. Carry the Qt namespace
    // shared by this application's dispatches, including test-mode storage.
    // The authenticated host applies it before reading mounted inputs.
    const QJsonObject storage{{QStringLiteral("application"), QCoreApplication::applicationName()},
        {QStringLiteral("organization"), QCoreApplication::organizationName()},
        {QStringLiteral("test_mode"), QStandardPaths::isTestModeEnabled()}};
    qputenv(HostStorageContext, QJsonDocument(storage).toJson(QJsonDocument::Compact).toBase64());
    options.dispatcherAttemptDirectory=attempt->record().directory;options.dispatcherIntentSha256=attempt->record().intentSha256;
    const std::weak_ptr<SolverDispatchAttempt> weak=attempt;
    options.onHostStarted=[weak](const RunnerProcessIdentity& host,QString* error){const auto current=weak.lock();return current?current->bindHost(host,error):Fail(error,QStringLiteral("Dispatcher coordinator expired before host startup."));};
}
std::shared_ptr<SolverDispatchAttempt> SolverDispatcher::claimImmediate(SolverRunOptions& options,QString* error)
{
    auto lease=acquire(options.applicationDataDirectory,error);if(!lease)return {};
    auto attempt=create(lease,options,{}, {},error);
    if(attempt&&!SolverRunJob::retainSourcesForDispatch(options,error)){QString ignored;attempt->revokeBeforeStart(&ignored);return {};}
    if(attempt)bindOptions(options,attempt);return attempt;
}
bool SolverDispatcher::recoverAbandoned(const QString& directory,QString* error)
{
    const auto record=SolverDispatcherIndex::readSummary(directory);
    if(!record.valid||!record.dispatcher)return Fail(error,record.error.isEmpty()?QStringLiteral("Run-start lineage is not admitted."):record.error);
    if(record.host)return ProvenDead(*record.host)||Fail(error,QStringLiteral("The authenticated solver host is alive or its exit cannot be proven."));
    if(!ProvenDead(*record.dispatcher)&&record.revocation.isEmpty())return Fail(error,QStringLiteral("The run-start owner has not been proven exited."));
    return Revoke(record,QStringLiteral("explicit recovery before host authentication"),error);
}
bool SolverDispatcher::verifyAdmission(const SolverRunOptions& options,const RunnerProcessIdentity& parent,QString* error)
{
    const QString expected=File(options.applicationDataDirectory,"dispatcher-attempts/"+options.runId);
    if(!ProjectStorage::sameFilePath(expected,options.dispatcherAttemptDirectory)||!Digest(options.dispatcherIntentSha256))return Fail(error,QStringLiteral("Private dispatcher locator or intent digest is invalid."));
    QElapsedTimer waiting;waiting.start();
    while(!QFileInfo::exists(File(expected,"host.json"))&&!QFileInfo::exists(File(expected,"revoked.json"))&&waiting.elapsed()<1000&&RunnerProcessControl::isAlive(parent))QThread::msleep(5);
    std::unique_ptr<QLockFile> lock;QElapsedTimer admissionWait;admissionWait.start();
    while(!lock&&admissionWait.elapsed()<1000&&RunnerProcessControl::isAlive(parent)){
        lock=Decision(expected,error);if(!lock)QThread::msleep(5);
    }
    if(!lock)return Fail(error,QStringLiteral("The child could not obtain its bounded final-admission decision lock."));
    if(error)error->clear();
    const auto record=SolverDispatcherIndex::readSummary(expected);
    if(!record.valid||record.intentSha256!=options.dispatcherIntentSha256||!record.dispatcher||!SameOwner(*record.dispatcher,parent)||
        !record.revocation.isEmpty()||!RunnerProcessControl::isAlive(parent))return Fail(error,QStringLiteral("Dispatcher intent, live parent or startup revocation does not admit this child."));
    const auto origin=record.intent.value("queue_origin").toObject();
    if(origin.isEmpty()!=options.queuedPreparedInputDirectory.isEmpty())return Fail(error,QStringLiteral("Private queued input and dispatcher origin disagree."));
    if(!ManualWorkspaceMatches(record,options,error))return false;
    if(!origin.isEmpty()){
        const auto queue=SolverRunQueueIndex::readSummary(File(options.applicationDataDirectory,"solver-queue/"+options.runId));
        if(!queue.valid||queue.requestSha256!=origin.value("request_sha256").toString()||queue.readySha256!=origin.value("ready_sha256").toString())
            return Fail(error,QStringLiteral("Queued request or ready identity differs from the common dispatcher intent."));
    }
    const auto self=RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()),record.intent.value("host_executable").toString(),error);
    if(!self||!record.host||!SameOwner(*record.host,*self)||record.hostReceipt.isEmpty())return Fail(error,QStringLiteral("The application has not authenticated this exact solver host."));
    if (!AdoptHostStorageContext(error)) return false;
    if(!record.admission.isEmpty())return true;
    auto marker=Marker(record,"host_admitted");marker.insert("host",Owner(*self));return Publish(expected,"admission.json",marker,error);
}
bool SolverDispatcher::validateExecutionAdmission(const SolverRunOptions& options,QString* error)
{
    const auto record=SolverDispatcherIndex::readSummary(options.dispatcherAttemptDirectory);
    if(!record.valid||record.intentSha256!=options.dispatcherIntentSha256||record.admission.isEmpty()||!record.host||
        record.hostReceipt.isEmpty()||!record.revocation.isEmpty()||!record.dispatcher||!RunnerProcessControl::isAlive(*record.dispatcher))
        return Fail(error,QStringLiteral("This direct execution has no admitted live application dispatcher."));
    if(!ManualWorkspaceMatches(record,options,error))return false;
    const auto current=RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()),record.intent.value("host_executable").toString(),error);
    return (current&&SameOwner(*current,*record.host))||Fail(error,QStringLiteral("Direct execution does not own the admitted host process creation identity."));
}
