#include "SolverRunQueueIndex.h"
#include "SolverRunQueueStorage_p.h"
#include "WorkspaceDocument.h"
#include "SolverRunStore.h"
#include "SolverDispatcherIndex.h"
#include <QDirIterator>
#include <algorithm>
#include <cmath>
using namespace NskTshSolverQueueStorage;
SolverQueuedRunRecord SolverRunQueueIndex::readSummary(const QString& directory) {
    SolverQueuedRunRecord r;r.directory=QDir::cleanPath(QFileInfo(directory).absoluteFilePath());r.runId=QFileInfo(r.directory).fileName();r.state=QStringLiteral("corrupt");
    const auto invalid=[&](const QString& error){r.valid=false;r.state=QStringLiteral("corrupt");r.error=error;return r;};
    if(!EntryPath(r.directory)||!Read(File(r.directory,"request.json"),r.request,&r.requestSha256))return invalid(QStringLiteral("Queued request is missing, unsafe or malformed."));
    const auto& j=r.request;
    if (j.value("format")==QJsonValue("nsktsh-solver-queue")&&j.value("schema_version").isDouble()&&
        std::floor(j.value("schema_version").toDouble())==j.value("schema_version").toDouble()&&j.value("schema_version").toDouble()>1) {
        r.unsupportedVersion=true;r.state=QStringLiteral("unsupported_version");r.error=QStringLiteral("Queued request uses a newer unsupported schema.");return r;
    }
    WorkspaceDocument workspace;const auto encoded=QJsonDocument(j.value("workspace").toObject()).toJson(QJsonDocument::Compact);
    if(!Keys(j,{"format","schema_version","run_id","created_at_utc","creator","workspace","repeated_from","host_executable","cancellation_grace_ms"})||j.value("format")!=QJsonValue("nsktsh-solver-queue")||j.value("schema_version")!=QJsonValue(1)||j.value("run_id")!=QJsonValue(r.runId)||!j.value("creator").isObject()||!(r.creator=Owner(j.value("creator").toObject()))||!j.value("workspace").isObject()||!WorkspaceDocument::decode(encoded,&workspace,nullptr,&r.error)||workspace.runProfile().engine!=RunEngine::SolverLibrary||!j.value("repeated_from").isString()||!j.value("host_executable").isString()||(!j.value("host_executable").toString().isEmpty()&&!Safe(j.value("host_executable").toString()))||!j.value("cancellation_grace_ms").isDouble()||j.value("cancellation_grace_ms").toDouble()<100||j.value("cancellation_grace_ms").toDouble()>10000||std::floor(j.value("cancellation_grace_ms").toDouble())!=j.value("cancellation_grace_ms").toDouble())return invalid(QStringLiteral("Queued request identity, workspace or process policy is invalid."));
    r.createdAtUtc=QDateTime::fromString(j.value("created_at_utc").toString(),Qt::ISODateWithMs);if(!r.createdAtUtc.isValid())return invalid(QStringLiteral("Queued timestamp is invalid."));
    r.valid=true;r.state=QStringLiteral("preparing");
    const auto hasReady=Presence(File(r.directory,"ready.json"),&r.error),hasCancel=Presence(File(r.directory,"cancel.json"),&r.error),
        hasDispatch=Presence(File(r.directory,"dispatch.json"),&r.error),hasOutcome=Presence(File(r.directory,"outcome.json"),&r.error);
    if(!hasReady||!hasCancel||!hasDispatch||!hasOutcome)return invalid(r.error);
    if(*hasReady){
        if(!Read(File(r.directory,"ready.json"),r.ready,&r.readySha256)||!Keys(r.ready,{"format","schema_version","run_id","request_sha256","state","time_utc","inputs_sha256","inputs_size_bytes","prepared_manifest_sha256","provider_sha256","provider","effective_output"})||!BoundMarker(r.ready,r)||r.ready.value("state")!=QJsonValue("queued")||!Digest(r.ready.value("inputs_sha256").toString())||!Digest(r.ready.value("prepared_manifest_sha256").toString())||!Digest(r.ready.value("provider_sha256").toString())||!r.ready.value("provider").isObject()||!r.ready.value("effective_output").isObject())return invalid(QStringLiteral("Queue ready receipt is invalid."));
        quint64 n=0;const auto provider=r.ready.value("provider").toObject();if(!Decimal(r.ready.value("inputs_size_bytes"),n)||!n||!Keys(provider,{"id","version","abi_version","capabilities","gauge_evaluation_method","native_basis_mask","raster_quantity_mask"})||!provider.value("id").isString()||provider.value("id").toString().isEmpty()||!provider.value("version").isString()||provider.value("version").toString().isEmpty()||!provider.value("abi_version").isDouble()||provider.value("abi_version").toDouble()<1||provider.value("abi_version").toDouble()>3||std::floor(provider.value("abi_version").toDouble())!=provider.value("abi_version").toDouble())return invalid(QStringLiteral("Queued provider or owned source binding is invalid."));r.state=QStringLiteral("queued");
    }
    if(*hasCancel){QJsonObject marker;if(!Read(File(r.directory,"cancel.json"),marker)||!Keys(marker,{"format","schema_version","run_id","request_sha256","state","time_utc"})||!BoundMarker(marker,r)||marker.value("state")!=QJsonValue("cancelled"))return invalid(QStringLiteral("Queue cancellation receipt is invalid."));r.state=QStringLiteral("cancelled");}
    if(*hasDispatch){
        if(!Read(File(r.directory,"dispatch.json"),r.dispatch))return invalid(QStringLiteral("Queued dispatch receipt cannot be read."));
        QStringList keys{"format","schema_version","run_id","request_sha256","state","time_utc","ready_sha256","owner"};
        if(r.dispatch.contains("dispatcher_required")){
            keys.append(QStringLiteral("dispatcher_required"));
            if(r.dispatch.value("dispatcher_required")!=QJsonValue(true))return invalid(QStringLiteral("Queued common dispatcher requirement is invalid."));
        }
        if(!Keys(r.dispatch,keys)||!BoundMarker(r.dispatch,r)||r.dispatch.value("state")!=QJsonValue("dispatched")||r.ready.isEmpty()||
            r.dispatch.value("ready_sha256")!=QJsonValue(r.readySha256)||!r.dispatch.value("owner").isObject()||
            !(r.dispatcher=Owner(r.dispatch.value("owner").toObject()))||r.state==QStringLiteral("cancelled"))return invalid(QStringLiteral("Queued dispatch receipt or cancellation winner is invalid."));
        r.state=QStringLiteral("dispatched");if(ProvenDead(*r.dispatcher)){r.state=QStringLiteral("interrupted");r.needsRecovery=true;}
    }
    if(*hasOutcome){if(!Read(File(r.directory,"outcome.json"),r.outcome)||!Keys(r.outcome,{"format","schema_version","run_id","request_sha256","state","time_utc","error"})||!BoundMarker(r.outcome,r)||!r.outcome.value("error").isString()||!QStringList{"completed","failed","cancelled","interrupted"}.contains(r.outcome.value("state").toString()))return invalid(QStringLiteral("Queued terminal receipt is invalid."));r.state=r.outcome.value("state").toString();r.error=r.outcome.value("error").toString();r.needsRecovery=false;}
    if(r.state==QStringLiteral("preparing")&&ProvenDead(*r.creator)){r.state=QStringLiteral("interrupted");r.needsRecovery=true;r.error=QStringLiteral("Queue preparation owner exited before ready publication.");}
    const auto hostPresent=Presence(File(r.directory,"host.json"),&r.error),revokedPresent=Presence(File(r.directory,"startup-revoked.json"),&r.error);
    if(!hostPresent||!revokedPresent)return invalid(r.error);
    if(*revokedPresent){
        QJsonObject revoked;
        if(!r.dispatcher||*hostPresent||!Read(File(r.directory,"startup-revoked.json"),revoked)||
            !Keys(revoked,{"format","schema_version","run_id","request_sha256","state","time_utc","ready_sha256","dispatcher"})||
            !BoundMarker(revoked,r)||revoked.value("state")!=QJsonValue("startup_revoked")||revoked.value("ready_sha256")!=QJsonValue(r.readySha256))return invalid(QStringLiteral("Queue startup revocation is malformed or contradicts a host receipt."));
        const auto owner=Owner(revoked.value("dispatcher").toObject());if(!owner||!SameOwner(*owner,*r.dispatcher))return invalid(QStringLiteral("Queue startup revocation belongs to another dispatcher."));
    }
    if(r.dispatcher&&!r.dispatch.isEmpty()&&ProvenDead(*r.dispatcher)&&!*hostPresent&&!*revokedPresent){
        const QString root=QFileInfo(QFileInfo(r.directory).absolutePath()).absolutePath();
        const auto registered=Presence(File(root,"dispatcher-attempts/"+r.runId),&r.error);if(!registered)return invalid(r.error);
        if(!*registered){r.needsRecovery=true;if(r.error.isEmpty())r.error=QStringLiteral("Consumed startup has no host or revocation proof; explicit recovery is required.");}
    }
    if(r.state==QStringLiteral("completed")&&!completedExecutionBound(r))return invalid(QStringLiteral("Completed queue receipt is not bound to its provider and actual terminal job."));
    if(!r.dispatch.isEmpty()&&r.outcome.isEmpty()&&completedExecutionBound(r)){r.state=QStringLiteral("completed");r.needsRecovery=false;}
    return r;
}

QList<SolverQueuedRunRecord> SolverRunQueueIndex::scan(const QString& root) {
    QList<SolverQueuedRunRecord> result;const QString queue=File(root,"solver-queue");if(!Safe(queue))return result;
    QDirIterator directories(queue,QDir::Dirs|QDir::NoDotAndDotDot);qsizetype visited=0;qint64 bytes=0;
    while(directories.hasNext()&&visited++<MaximumEntries){directories.next();const auto dir=directories.fileInfo();if(!dir.isSymLink()&&!dir.isJunction()&&Id(dir.fileName())){
        qint64 entryBytes=0;for(const auto* name:{"request.json","ready.json","dispatch.json","cancel.json","outcome.json","host.json","startup-revoked.json"}){const auto size=QFileInfo(File(dir.absoluteFilePath(),QString::fromLatin1(name))).size();entryBytes+=qBound<qint64>(0,size,MaximumMetadataBytes);}
        if(entryBytes>MaximumScanBytes-bytes)break;bytes+=entryBytes;result.append(readSummary(dir.absoluteFilePath()));}}
    std::sort(result.begin(),result.end(),[](const auto& a,const auto& b){return a.createdAtUtc==b.createdAtUtc?a.runId<b.runId:a.createdAtUtc<b.createdAtUtc;});return result;
}

bool SolverRunQueueIndex::completedExecutionBound(const SolverQueuedRunRecord& record)
{
    if(record.ready.isEmpty()||record.dispatch.isEmpty())return false;
    const QString root=QFileInfo(QFileInfo(record.directory).absolutePath()).absolutePath();
    const QString job=File(root,"solver-jobs/"+record.runId);const auto journal=SolverRunStore::readSummary(job);
    if(!journal.valid||journal.status!=QStringLiteral("completed")||journal.outcome.isEmpty()||
        journal.state.value("prepared_manifest_sha256")!=record.ready.value("prepared_manifest_sha256"))return false;
    QJsonObject host;
    if(!Read(File(record.directory,"host.json"),host)||!Keys(host,{"format","schema_version","run_id","request_sha256","state","time_utc","ready_sha256","owner","dispatcher"})||
        !BoundMarker(host,record)||host.value("state")!=QJsonValue("host_started")||host.value("ready_sha256")!=QJsonValue(record.readySha256)||!host.value("owner").isObject()||!host.value("dispatcher").isObject()||!journal.owner||!record.dispatcher)return false;
    const auto owner=Owner(host.value("owner").toObject());const auto dispatcher=Owner(host.value("dispatcher").toObject());
    if(!owner||!dispatcher||!SameOwner(*owner,*journal.owner)||!SameOwner(*dispatcher,*record.dispatcher))return false;
    const QString attemptPath=File(root,"dispatcher-attempts/"+record.runId);
    const auto attemptPresent=Presence(attemptPath);if(!attemptPresent)return false;
    if(record.dispatch.value("dispatcher_required")==QJsonValue(true)||*attemptPresent){
        const auto attempt=SolverDispatcherIndex::readSummary(attemptPath);const auto origin=attempt.intent.value("queue_origin").toObject();
        if(!attempt.valid||!attempt.host||!attempt.dispatcher||attempt.admission.isEmpty()||!attempt.revocation.isEmpty()||
            !SameOwner(*attempt.host,*journal.owner)||!SameOwner(*attempt.dispatcher,*record.dispatcher)||
            origin.value("request_sha256")!=QJsonValue(record.requestSha256)||origin.value("ready_sha256")!=QJsonValue(record.readySha256))return false;
    }
    QJsonObject binding;QString checksum;
    if(!Read(File(job,"execution-binding.json"),binding,&checksum)||checksum!=journal.state.value("binding_sha256").toString())return false;
    const auto provider=record.ready.value("provider").toObject();
    return binding.value("format")==QJsonValue("nsktsh-solver-binding")&&binding.value("schema_version")==QJsonValue(1)&&
        binding.value("run_id")==QJsonValue(record.runId)&&binding.value("request_sha256")==journal.state.value("request_sha256")&&
        binding.value("prepared_manifest_sha256")==record.ready.value("prepared_manifest_sha256")&&
        binding.value("library_sha256")==record.ready.value("provider_sha256")&&binding.value("solver_id")==provider.value("id")&&
        binding.value("solver_version")==provider.value("version")&&binding.value("abi_version")==provider.value("abi_version");
}

