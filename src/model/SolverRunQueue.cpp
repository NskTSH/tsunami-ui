#include "SolverRunQueue.h"
#include "SolverRunQueueStorage_p.h"
#include "ProjectAssetPromotion.h"
#include "SolverInputSnapshot.h"
#include "SolverRunStore.h"
#include "solver/PreparedSolverInput.h"
#include "solver/PreparedSolverPorts.h"
#include "solver/PreparedBuildingGeometry.h"
#include "solver/SolverHostProtocol.h"
#include "solver/SolverLibrary.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStorageInfo>
#include <QElapsedTimer>
#include <QThread>
#include <QThreadPool>
#include <QDirIterator>
#include <QDebug>
#include <algorithm>
#include <cmath>
#include <limits>
#include <exception>
#include <thread>
#include <chrono>
using namespace NskTshSolverQueueStorage;
namespace {
bool Fail(QString* error, const QString& text) { if(error)*error=text;return false; }
QString Now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
bool Directory(const QString& path) { return Safe(path,true)&&QDir().mkpath(path)&&Safe(path,true)&&QFileInfo(path).isDir(); }
bool Publish(const QString& dir,const QString& name,const QJsonObject& value,QString* error) {
    const QString path=File(dir,name);const auto bytes=QJsonDocument(value).toJson(QJsonDocument::Compact);
    const auto present=Presence(path,error);
    if(!present||!EntryPath(dir)||!Safe(path,true)||*present||bytes.size()>SolverRunQueue::MaximumMetadataBytes)return Fail(error,QStringLiteral("Queue receipt path is occupied, unsafe or oversized."));
    QSaveFile file(path);file.setDirectWriteFallback(false);
    if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())return Fail(error,QStringLiteral("Cannot publish queue receipt: %1").arg(file.errorString()));return true;
}
std::unique_ptr<QLockFile> Decision(const QString& dir,QString* error) {
    if(!EntryPath(dir)||!QFileInfo(dir).isDir()||!Safe(File(dir,".decision.lock"),true)){Fail(error,QStringLiteral("Unsafe queue entry."));return {};}
    auto lock=std::make_unique<QLockFile>(NativeFilePath(File(dir,".decision.lock")));lock->setStaleLockTime(0);
    if(!lock->tryLock(0)){Fail(error,QStringLiteral("Another queue operation owns this entry; retry after it finishes."));return {};}return lock;
}
QJsonObject Marker(const SolverQueuedRunRecord& r,const QString& state) { return {{"format","nsktsh-solver-queue-marker"},{"schema_version",1},{"run_id",r.runId},{"request_sha256",r.requestSha256},{"state",state},{"time_utc",Now()}}; }
bool Stop(const QString& dir,const LoadControl& control) {return control.isCancelled()||QFileInfo::exists(File(dir,"cancel.json"));}
bool FinishFailure(const QString& dir,const QString& status,const QString& message,QString* error) {
    auto lock=Decision(dir,error);if(!lock)return false;const auto record=SolverRunQueue::readSummary(dir);
    if(!record.valid)return Fail(error,record.error);if(!record.outcome.isEmpty())return true;
    auto marker=Marker(record,status);marker.insert("error",message);return Publish(dir,"outcome.json",marker,error);
}
bool NoHostExecutionOrParentFallback(const SolverQueuedRunRecord& record,QString* error)
{
    const QString root=QFileInfo(QFileInfo(record.directory).absolutePath()).absolutePath();
    for(const auto& path:{File(record.directory,"host.json"),File(record.directory,"host-admission.json"),File(root,"runs/"+record.runId)}){
        const auto present=Presence(path,error);if(!present)return false;if(*present)return Fail(error,QStringLiteral("Queued dispatch has host, admission or result evidence."));
    }
    const QString path=File(root,"solver-jobs/"+record.runId);
    const auto journalPresent=Presence(path,error);if(!journalPresent)return false;if(!*journalPresent)return true;
    const auto journal=SolverRunStore::readSummary(path);
    const bool fallback=(journal.status==QStringLiteral("failed")&&journal.code==QStringLiteral("host_start_failed"))||
        (journal.status==QStringLiteral("cancelled")&&journal.code==QStringLiteral("cancelled"))||
        (journal.status==QStringLiteral("timeout")&&journal.code==QStringLiteral("hard_timeout"));
    if(!journal.valid||!record.dispatcher||!journal.owner||!SameOwner(*journal.owner,*record.dispatcher)||
        journal.outcome.isEmpty()||!fallback||journal.outcome.value("native_status")!=QJsonValue(-1)||
        !journal.state.value("inputs_sha256").toString().isEmpty()||!journal.state.value("prepared_manifest_sha256").toString().isEmpty()||
        !journal.state.value("binding_sha256").toString().isEmpty())
        return Fail(error,QStringLiteral("Queued journal is not an exact parent-owned terminal pre-host fallback."));
    for(const auto* name:{"execution-binding.json","prepared-input","inputs.tsunamiproj"}){
        const auto present=Presence(File(path,QString::fromLatin1(name)),error);if(!present)return false;
        if(*present)return Fail(error,QStringLiteral("Queued pre-host fallback has execution artifacts; startup revocation is not admitted."));
    }
    return true;
}
bool EnsureQueueStartupRevoked(const SolverQueuedRunRecord& record,QString* error)
{
    if(!record.dispatcher||!NoHostExecutionOrParentFallback(record,error))return false;
    const QString path=File(record.directory,"startup-revoked.json");
    const auto present=Presence(path,error);if(!present)return false;
    if(*present){
        QJsonObject marker;
        if(!Read(path,marker)||!Keys(marker,{"format","schema_version","run_id","request_sha256","state","time_utc","ready_sha256","dispatcher"})||
            !BoundMarker(marker,record)||marker.value("state")!=QJsonValue("startup_revoked")||marker.value("ready_sha256")!=QJsonValue(record.readySha256))return Fail(error,QStringLiteral("Existing queue startup revocation is malformed."));
        const auto owner=Owner(marker.value("dispatcher").toObject());
        return (owner&&SameOwner(*owner,*record.dispatcher))||Fail(error,QStringLiteral("Queue startup revocation belongs to another dispatcher."));
    }
    auto marker=Marker(record,"startup_revoked");marker.insert("ready_sha256",record.readySha256);marker.insert("dispatcher",Owner(*record.dispatcher));
    return Publish(record.directory,"startup-revoked.json",marker,error);
}
bool AbandonBeforeAuthentication(const SolverQueuedRunRecord& expected,QString* error)
{
    auto lock=Decision(expected.directory,error);if(!lock)return false;
    const auto current=SolverRunQueue::readSummary(expected.directory);
    if(!current.valid||expected.dispatch.isEmpty()||current.requestSha256!=expected.requestSha256||
        current.readySha256!=expected.readySha256||current.dispatch!=expected.dispatch||!current.dispatcher||
        !expected.dispatcher||!SameOwner(*current.dispatcher,*expected.dispatcher))
        return Fail(error,QStringLiteral("Unobserved queue dispatch identity changed; its history was preserved."));
    if(!EnsureQueueStartupRevoked(current,error))return false;
    if(!current.outcome.isEmpty())return true; // An existing diagnostic always wins.
    auto marker=Marker(current,"interrupted");marker.insert("error",QStringLiteral("coordinator released before host startup"));
    return Publish(expected.directory,"outcome.json",marker,error);
}
[[maybe_unused]] bool Reserve(const QString& path,quint64 bytes) {QStorageInfo disk(QFileInfo(path).absolutePath());disk.refresh();return disk.isValid()&&disk.isReady()&&disk.bytesAvailable()>=0&&bytes<=std::numeric_limits<quint64>::max()-16*1024*1024&&static_cast<quint64>(disk.bytesAvailable())>=bytes+16*1024*1024;}
constexpr quint64 QueueMetadataReserve=8ULL*1024*1024;
bool OwnedBytes(const QString& directory,quint64 maximum,quint64& bytes,QString* error,const LoadControl& control)
{
    bytes=0;quint64 entries=0;
    QDirIterator files(directory,QDir::Files|QDir::Dirs|QDir::Hidden|QDir::NoDotAndDotDot,QDirIterator::Subdirectories);
    while(files.hasNext()){
        if(control.isCancelled())return Fail(error,QStringLiteral("Queue byte accounting cancelled."));
        files.next();const auto file=files.fileInfo();
        if(++entries>100000||file.isSymLink()||file.isJunction()||!Safe(file.absoluteFilePath()))return Fail(error,QStringLiteral("Queued staging has unsafe or excessive entries."));
        if(file.isDir())continue;
        if(!file.isFile()||file.size()<0||static_cast<quint64>(file.size())>maximum-qMin(bytes,maximum))return Fail(error,QStringLiteral("Queued owned data exceeds the staging byte budget."));
        bytes+=static_cast<quint64>(file.size());
    }
    return true;
}
bool CountPayload(const nsktsh_solver_input_v1& input,quint64 maximum,quint64& bytes) {
    bytes=0;const auto take=[&](quint64 n,quint64 width){if(width&&n>(maximum-qMin(bytes,maximum))/width)return false;bytes+=n*width;return true;};
    if(!take(input.settings_json.size,1)||!take(input.grid_count,sizeof(nsktsh_solver_grid_v1))||!take(input.mesh_count,sizeof(nsktsh_solver_mesh_v1)))return false;
    for(quint64 i=0;i<input.grid_count;++i)if(!take(input.grids[i].value_count,9)||!take(input.grids[i].id.size,1))return false;
    for(quint64 i=0;i<input.mesh_count;++i)if(!take(input.meshes[i].node_count,24)||!take(input.meshes[i].triangle_count,24)||!take(input.meshes[i].id.size,1))return false;return true;
}
SolverRunOptions FromDocument(const SolverRunOptions& original,const ProjectStorageDocument& inputs) {
    SolverRunOptions result=original;const auto& doc=inputs.document;const auto& profile=doc.runProfile();
    result.parameterSnapshot=doc.parameterSnapshot();result.bathymetryPath=doc.execution().bathymetryFile;result.canonicalConfigPath=profile.canonicalConfigPath;result.modelDraft=doc.modelDraft();result.gauges=doc.gauges();result.requestedProfileJson=profile.toJson();result.sourceLifetime=inputs.sourceLifetime;
    result.modelId = doc.currentModelId();
    result.modelName = doc.currentModel().name;
    if(result.canonicalConfigPath.isEmpty()&&!doc.modelDraft().domainPreparation.isEmpty()) {const auto j=doc.modelDraft().domainPreparation.value("raster_import");if(j.isObject()){RasterImportOptions options;if(RasterImportOptions::fromJson(j.toObject(),options))result.rasterImport=options;}}
    return result;
}
[[maybe_unused]] bool PrepareNumeric(const SolverRunOptions& options,const QString& directory,QJsonObject& provider,QJsonObject& effectiveOutput,quint32& abi,QString* error,const LoadControl& control) {
    const quint64 maximum=qMin(options.maximumMemoryBytes,SolverInputSnapshot::DefaultMaximumBytes);
    auto input=PreparedSolverInput::prepare(options.parameterSnapshot,options.bathymetryPath,options.canonicalConfigPath,error,control,maximum,options.canonicalConfigPath.isEmpty()?options.rasterImport:RasterImportOptions{});if(!input)return false;
    quint64 bytes=0;if(!CountPayload(input->abi(),maximum,bytes)||bytes>=maximum)return Fail(error,QStringLiteral("Queued numerical input exceeds its aggregate payload budget."));
    RunProfile profile;if(!RunProfile::fromJson(options.requestedProfileJson,&profile,error))return false;
    auto ports=PreparedSolverPorts::prepare(*input,options.gauges,profile,error,control,maximum-bytes);if(!ports)return false;
    auto v2=ports->abi();quint64 portBytes=sizeof(v2)+v2.gauges.point_count*(sizeof(nsktsh_solver_gauge_point_v2)+sizeof(QByteArray));for(quint64 i=0;i<v2.gauges.point_count;++i)portBytes+=v2.gauges.points[i].id.size;
    if(portBytes>maximum-bytes)return Fail(error,QStringLiteral("Queued output ports exceed their aggregate payload budget."));bytes+=portBytes;
    std::shared_ptr<PreparedBuildingGeometry> buildings;nsktsh_solver_input_v3 v3{};v3.abi_version=3;v3.struct_size=sizeof(v3);v3.structures.struct_size=sizeof(v3.structures);
    if(options.modelDraft&&!options.modelDraft->buildings.isEmpty()) {buildings=PreparedBuildingGeometry::prepare(*options.modelDraft,*input,error,control,maximum-bytes);if(!buildings)return false;v3.structures=buildings->abi();v3.structures.sample_interval_steps=v2.base.snapshot_interval_steps;}
    const auto inspection=SolverHostProtocol::inspect(options.libraryPath,error,5000,options.hostExecutablePath,control.cancelled);if(!inspection)return false;
    if((!options.requiredSolverId.isEmpty()&&inspection->id!=options.requiredSolverId)||(!options.requiredSolverVersion.isEmpty()&&inspection->version!=options.requiredSolverVersion))return Fail(error,QStringLiteral("Queued provider identity/version differs from the selected profile."));
    if((buildings&&inspection->abiVersion<3)||(ports->requiresV2()&&inspection->abiVersion<2))return Fail(error,QStringLiteral("The queued model requires a newer solver ABI."));
    SolverCapabilityDescriptor descriptor{inspection->abiVersion,inspection->capabilities,inspection->gaugeEvaluationMethod,inspection->nativeBasisMask,inspection->rasterQuantityMask};v3.base=v2;
    const bool valid=inspection->abiVersion==3?SolverLibrary::validateCapabilities(v3,descriptor,error):inspection->abiVersion==2?SolverLibrary::validateCapabilities(v2,descriptor,error):SolverLibrary::validateCapabilities(v2.base,descriptor,error);if(!valid)return false;
    if(inspection->abiVersion>=2&&v2.native_output.quantity_mask){v2.native_output.basis_mask&=descriptor.nativeBasisMask;v2.native_output.allow_dynamic_mesh=v2.native_output.allow_dynamic_mesh&&(descriptor.capabilities&NSKTSH_SOLVER_CAP_DYNAMIC_MESH)?1U:0U;}
    effectiveOutput=ports->effectiveOutput();
    if(inspection->abiVersion>=2&&v2.native_output.quantity_mask){auto native=effectiveOutput.value("native_request").toObject();native.insert("basis_mask",QString::number(v2.native_output.basis_mask));native.insert("allow_dynamic_mesh",v2.native_output.allow_dynamic_mesh!=0);effectiveOutput.insert("native_request",native);}
    v3.base=v2;abi=inspection->abiVersion;
    provider={{"id",inspection->id},{"version",inspection->version},{"abi_version",static_cast<int>(abi)},{"capabilities",QString::number(inspection->capabilities)},{"gauge_evaluation_method",static_cast<int>(inspection->gaugeEvaluationMethod)},{"native_basis_mask",QString::number(inspection->nativeBasisMask)},{"raster_quantity_mask",QString::number(inspection->rasterQuantityMask)}};
    const QJsonObject coordinates{{"georeferenced",input->isGeoreferenced()},{"horizontal_crs",input->horizontalCrs()},{"vertical_datum",input->verticalDatum()},{"horizontal_units","m"},{"vertical_units","m"}};
    return abi==3?SolverInputSnapshot::writeV3(directory,v3,coordinates,error,control,maximum):abi==2?SolverInputSnapshot::writeV2(directory,v2,coordinates,error,control,maximum):SolverInputSnapshot::write(directory,v2.base,coordinates,error,control,maximum);
}
}

SolverQueuedRunRecord SolverRunQueue::readSummary(const QString& directory) { return SolverRunQueueIndex::readSummary(directory); }
QList<SolverQueuedRunRecord> SolverRunQueue::scan(const QString& root) { return SolverRunQueueIndex::scan(root); }
bool SolverRunQueue::prepare(const SolverRunOptions& options,SolverQueuedRunRecord& output,QString* error,const LoadControl& control) {
#ifndef Q_OS_WIN
    Q_UNUSED(options);Q_UNUSED(output);Q_UNUSED(control);
    return Fail(error,QStringLiteral("Pinned-provider DLL queue is currently supported on Windows only. Immediate solver runs remain available."));
#else
    if(error)error->clear();QString admission;const auto workspace=SolverRunJob::workspaceIntent(options,admission);
    const QString directory=File(options.applicationDataDirectory,"solver-queue/"+options.runId);
    if(!admission.isEmpty()||!Safe(options.applicationDataDirectory,true)||!Id(options.runId)||!Safe(directory,true)||!workspace.validate(error)||!options.queuedPreparedInputDirectory.isEmpty()||!options.maximumMemoryBytes||!options.maximumStagingBytes||options.hardTimeoutSeconds<1||options.hardTimeoutSeconds>604800||options.cancellationGraceMilliseconds<100||options.cancellationGraceMilliseconds>10000||(!options.canonicalConfigPath.isEmpty()&&options.snapshotIntervalOverride))return Fail(error,admission.isEmpty()?QStringLiteral("Queue request or resource policy is invalid."):admission);
    if(QFileInfo::exists(directory)||QFileInfo::exists(File(options.applicationDataDirectory,"dispatcher-attempts/"+options.runId))||QFileInfo::exists(File(options.applicationDataDirectory,"solver-jobs/"+options.runId))||QFileInfo::exists(File(options.applicationDataDirectory,"requests/"+options.runId))||QFileInfo::exists(File(options.applicationDataDirectory,"runs/"+options.runId))||scan(options.applicationDataDirectory).size()>=MaximumEntries||!Directory(File(options.applicationDataDirectory,"solver-queue"))||!QDir().mkdir(directory))return Fail(error,QStringLiteral("Queue run identity already exists or queue storage is unavailable."));
    const auto owner=RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()),QCoreApplication::applicationFilePath(),error);if(!owner)return false;
    const QByteArray encoded=workspace.encode(error);if(encoded.isEmpty())return false;
    const QJsonObject request{{"format","nsktsh-solver-queue"},{"schema_version",1},{"run_id",options.runId},{"created_at_utc",Now()},{"creator",Owner(*owner)},{"workspace",QJsonDocument::fromJson(encoded).object()},{"repeated_from",options.repeatedFrom},{"host_executable",options.hostExecutablePath},{"cancellation_grace_ms",options.cancellationGraceMilliseconds}};
    if(!Publish(directory,"request.json",request,error))return false;
    const LoadControl controlled{[&]{return Stop(directory,control);},control.progress};
    QString failure;const auto execute=[&] {
        if(controlled.isCancelled())return Fail(&failure,QStringLiteral("Queued preparation cancelled."));
        const QFileInfo module(options.libraryPath);
        if(!Safe(options.libraryPath)||!module.isFile()||module.size()<=0||module.size()>512LL*1024*1024)return Fail(&failure,QStringLiteral("Queued provider is unavailable, unsafe or exceeds 512 MiB."));
        ProjectFileRevision providerBefore;if(!ProjectStorage::captureRevision(options.libraryPath,providerBefore,&failure,controlled))return false;
        const QString inputsPath=File(directory,"inputs.tsunamiproj");ProjectStoragePlan plan;ProjectFileRevision revision;ProjectStorageDocument inputs;
        if(!ProjectStorage::prepare(workspace,{},inputsPath,ProjectStorageMode::Hdf5EmbeddedInputs,plan,&failure,controlled))return false;
        quint64 plannedBytes=static_cast<quint64>(plan.workspaceBytes.size());
        for(const auto& file:plan.files){const qint64 size=file.inMemory?file.bytes.size():QFileInfo(file.sourcePath).size();if(size<0||static_cast<quint64>(size)>options.maximumStagingBytes-qMin(plannedBytes,options.maximumStagingBytes))return Fail(&failure,QStringLiteral("Owned queued source plan exceeds the staging byte budget."));plannedBytes+=static_cast<quint64>(size);}
        if(plannedBytes>=options.maximumStagingBytes||!ProjectStorage::write(plan,inputsPath,&failure,controlled,{},&revision)||revision.size<0||static_cast<quint64>(revision.size)>options.maximumStagingBytes||!ProjectStorage::read(inputsPath,inputs,&failure,controlled)||inputs.revision.sha256!=revision.sha256)return false;
        if(!Reserve(directory,qMin(options.maximumMemoryBytes,SolverInputSnapshot::DefaultMaximumBytes)))return Fail(&failure,QStringLiteral("Insufficient disk reserve for queued numerical input."));
        QJsonObject provider,effectiveOutput;quint32 abi=0;auto staged=FromDocument(options,inputs);
        if(!PrepareNumeric(staged,File(directory,"prepared-input"),provider,effectiveOutput,abi,&failure,controlled))return false;
        quint64 owned=0;if(!OwnedBytes(directory,options.maximumStagingBytes,owned,&failure,controlled)||owned>options.maximumStagingBytes-qMin(QueueMetadataReserve,options.maximumStagingBytes))return Fail(&failure,QStringLiteral("Queued input leaves insufficient staging budget for its dispatch receipts and calculation."));
        ProjectFileRevision manifest,providerAfter;if(!ProjectStorage::captureRevision(File(directory,"prepared-input/manifest.json"),manifest,&failure,controlled)||!ProjectStorage::captureRevision(options.libraryPath,providerAfter,&failure,controlled)||providerBefore.sha256!=providerAfter.sha256||providerBefore.size!=providerAfter.size)return Fail(&failure,failure.isEmpty()?QStringLiteral("Provider changed during queue preparation."):failure);
        auto lock=Decision(directory,&failure);if(!lock)return false;auto current=readSummary(directory);if(!current.valid)return Fail(&failure,current.error);if(controlled.isCancelled())return Fail(&failure,QStringLiteral("Queued preparation cancelled before ready publication."));
        auto ready=Marker(current,"queued");ready.insert("inputs_sha256",revision.sha256);ready.insert("inputs_size_bytes",QString::number(revision.size));ready.insert("prepared_manifest_sha256",manifest.sha256);ready.insert("provider_sha256",providerAfter.sha256);ready.insert("provider",provider);ready.insert("effective_output",effectiveOutput);
        return Publish(directory,"ready.json",ready,&failure);
    };
    bool prepared=false;
    try{prepared=execute();}
    catch(const std::exception& exception){failure=QStringLiteral("Queued preparation failed: %1").arg(QString::fromUtf8(exception.what()));}
    catch(...){failure=QStringLiteral("Queued preparation failed unexpectedly.");}
    if(!prepared){QString ignored;FinishFailure(directory,controlled.isCancelled()?QStringLiteral("cancelled"):QStringLiteral("failed"),failure,&ignored);return Fail(error,failure.isEmpty()?QStringLiteral("Queued preparation failed."):failure);}
    output=readSummary(directory);return output.valid&&output.state==QStringLiteral("queued");
#endif
}

bool SolverRunQueue::cancelQueued(const QString& directory,QString* error) {
    auto lock=Decision(directory,error);if(!lock)return false;const auto record=readSummary(directory);if(!record.valid)return Fail(error,record.error);
    if(record.state==QStringLiteral("cancelled"))return true;if(!record.dispatch.isEmpty()||!record.outcome.isEmpty())return Fail(error,QStringLiteral("Queue dispatch already won; pending cancellation cannot rewrite an active or terminal job."));
    return Publish(directory,"cancel.json",Marker(record,"cancelled"),error);
}

std::shared_ptr<SolverDispatcherLease> SolverRunQueue::acquireDispatcher(const QString& root,QString* error) {
    return SolverDispatcher::acquire(root,error);
}

std::shared_ptr<SolverQueueDispatch> SolverRunQueue::claimNext(const QString& root,QString* error,const LoadControl& control) {
#ifndef Q_OS_WIN
    Q_UNUSED(root);Q_UNUSED(control);Fail(error,QStringLiteral("Pinned-provider DLL queue dispatch is currently supported on Windows only."));return {};
#else
    QString claimedDirectory;
    try {
    auto lease=acquireDispatcher(root,error);if(!lease)return {};
    for(const auto& candidate:scan(root)) {
        if(control.isCancelled()){Fail(error,QStringLiteral("Queue dispatch cancelled."));return {};}
        if(!candidate.valid||candidate.state!=QStringLiteral("queued"))continue;
        auto lock=Decision(candidate.directory,error);if(!lock)return {};auto record=readSummary(candidate.directory);if(!record.valid||record.state!=QStringLiteral("queued"))continue;
        if(QFileInfo::exists(File(root,"solver-jobs/"+record.runId))||QFileInfo::exists(File(root,"requests/"+record.runId))||QFileInfo::exists(File(root,"runs/"+record.runId))) {
            auto failed=Marker(record,"failed");failed.insert("error",QStringLiteral("Queued destination is occupied by another job; no queued host was started."));
            if(!Publish(record.directory,"outcome.json",failed,error))return {};continue;
        }
        auto result=std::make_shared<SolverQueueDispatch>();result->record_=record;
        const auto owner=RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()),QCoreApplication::applicationFilePath(),error);if(!owner)return {};
        auto marker=Marker(record,"dispatched");marker.insert("ready_sha256",record.readySha256);marker.insert("owner",Owner(*owner));marker.insert("dispatcher_required",true);if(!Publish(record.directory,"dispatch.json",marker,error))return {};claimedDirectory=record.directory;lock.reset();result->record_=readSummary(record.directory);
        const auto fail=[&](const QString& text){QString ignored;FinishFailure(record.directory,control.isCancelled()?QStringLiteral("cancelled"):QStringLiteral("failed"),text,&ignored);if(!result->attempt_)AbandonBeforeAuthentication(result->record_,&ignored);Fail(error,text);return std::shared_ptr<SolverQueueDispatch>{};};
        ProjectStorageDocument intent;const auto encoded=QJsonDocument(record.request.value("workspace").toObject()).toJson(QJsonDocument::Compact);
        if(!WorkspaceDocument::decode(encoded,&intent.document,nullptr,error))return fail(error?*error:QStringLiteral("Queued workspace intent is invalid."));
        const auto& intendedProfile=intent.document.runProfile();SolverRunOptions intended;
        intended.applicationDataDirectory=root;intended.runId=record.runId;intended.libraryPath=intendedProfile.solverLibraryPath;
        intended.maximumMemoryBytes=intendedProfile.maximumMemoryBytes;intended.maximumStagingBytes=intendedProfile.maximumStagingBytes;intended.hardTimeoutSeconds=intendedProfile.hardTimeoutSeconds;
        intended.hostExecutablePath=record.request.value("host_executable").toString();intended=FromDocument(intended,intent);
        const auto origin=result->record_;result->attempt_=SolverDispatcher::create(lease,intended,
            {{"request_sha256",origin.requestSha256},{"ready_sha256",origin.readySha256}},
            [origin](QString* diagnostic){return AbandonBeforeAuthentication(origin,diagnostic);},error);
        if(!result->attempt_)return fail(error?*error:QStringLiteral("Cannot create the common run-start intent."));
        const QString inputsPath=File(record.directory,"inputs.tsunamiproj");ProjectFileRevision revision;
        if(!ProjectStorage::captureRevision(inputsPath,revision,error,control)||revision.sha256!=record.ready.value("inputs_sha256").toString()||QString::number(revision.size)!=record.ready.value("inputs_size_bytes").toString()||!ProjectStorage::read(inputsPath,result->inputs_,error,control)||result->inputs_.revision.sha256!=revision.sha256)return fail(error&& !error->isEmpty()?*error:QStringLiteral("Queued owned inputs changed before dispatch."));
        const auto& profile=result->inputs_.document.runProfile();SolverRunOptions options;options.applicationDataDirectory=root;options.runId=record.runId;options.packageDirectory=File(root,"runs/"+record.runId);options.libraryPath=profile.solverLibraryPath;options.maximumMemoryBytes=profile.maximumMemoryBytes;options.maximumStagingBytes=profile.maximumStagingBytes;options.hardTimeoutSeconds=profile.hardTimeoutSeconds;options.cancellationGraceMilliseconds=record.request.value("cancellation_grace_ms").toInt();options.hostExecutablePath=record.request.value("host_executable").toString();options.repeatedFrom=record.request.value("repeated_from").toString();if(profile.inputMode!=RunInputMode::CanonicalConfig)options.snapshotIntervalOverride=profile.snapshotIntervalSteps;options=FromDocument(options,result->inputs_);
        const auto provider=record.ready.value("provider").toObject();options.requiredSolverId=provider.value("id").toString();options.requiredSolverVersion=provider.value("version").toString();options.queuedPreparedInputDirectory=File(record.directory,"prepared-input");options.queuedPreparedManifestSha256=record.ready.value("prepared_manifest_sha256").toString();options.queuedProviderSha256=record.ready.value("provider_sha256").toString();options.queuedAbiVersion=static_cast<quint32>(provider.value("abi_version").toInt());
        quint64 ownedBytes=0;
        if(!OwnedBytes(record.directory,options.maximumStagingBytes,ownedBytes,error,control)||ownedBytes>options.maximumStagingBytes-qMin(QueueMetadataReserve,options.maximumStagingBytes))return fail(QStringLiteral("Queued owned input leaves no calculation staging budget."));
        options.maximumStagingBytes-=ownedBytes+QueueMetadataReserve;
        ProjectFileRevision library;QJsonObject numeric;if(!ProjectStorage::captureRevision(options.libraryPath,library,error,control)||library.sha256!=options.queuedProviderSha256||!SolverInputSnapshot::verify(options.queuedPreparedInputDirectory,numeric,error,control,qMin(options.maximumMemoryBytes,SolverInputSnapshot::DefaultMaximumBytes)))return fail(error&& !error->isEmpty()?*error:QStringLiteral("Queued provider or numerical payload changed before dispatch."));
        ProjectFileRevision manifest;if(!ProjectStorage::captureRevision(File(options.queuedPreparedInputDirectory,"manifest.json"),manifest,error,control)||manifest.sha256!=options.queuedPreparedManifestSha256||numeric.value("abi_version")!=QJsonValue(static_cast<int>(options.queuedAbiVersion)))return fail(QStringLiteral("Queued numerical identity or ABI differs."));
        if(control.isCancelled())return fail(QStringLiteral("Queue dispatch cancelled before host start."));
        if(!SolverRunJob::retainSourcesForDispatch(options,error))return fail(error?*error:QStringLiteral("Cannot retain the queued source locator snapshot."));
        SolverDispatcher::bindOptions(options,result->attempt_);
        const std::weak_ptr<SolverQueueDispatch> weak=result;
        options.onHostStarted=[weak](const RunnerProcessIdentity& host,QString* diagnostic){
            const auto dispatch=weak.lock();
            return dispatch?dispatch->bindHost(host,diagnostic):Fail(diagnostic,QStringLiteral("Queued dispatch coordinator expired before host startup."));
        };
        result->options_=std::move(options);return result;
    }
    if(error)error->clear();return {};
    } catch(const std::exception& exception) {
        const QString failure=QStringLiteral("Queued dispatch failed: %1").arg(QString::fromUtf8(exception.what()));
        if(!claimedDirectory.isEmpty()){QString ignored;FinishFailure(claimedDirectory,"failed",failure,&ignored);AbandonBeforeAuthentication(readSummary(claimedDirectory),&ignored);}Fail(error,failure);return {};
    } catch(...) {
        const QString failure=QStringLiteral("Queued dispatch failed unexpectedly.");
        if(!claimedDirectory.isEmpty()){QString ignored;FinishFailure(claimedDirectory,"failed",failure,&ignored);AbandonBeforeAuthentication(readSummary(claimedDirectory),&ignored);}Fail(error,failure);return {};
    }
#endif
}

bool SolverQueueDispatch::finish(QString* error) {
    if(!attempt_)return Fail(error,QStringLiteral("Queued dispatcher attempt is unavailable."));
    const auto record=record_;
    return attempt_->finish(error,[record](QString* diagnostic){
        const QString root=QFileInfo(QFileInfo(record.directory).absolutePath()).absolutePath();const auto journal=SolverRunStore::readSummary(File(root,"solver-jobs/"+record.runId));
        if(!journal.valid||journal.outcome.isEmpty())return Fail(diagnostic,QStringLiteral("Queued execution has no admitted terminal journal; explicit recovery is required."));
        if(journal.status==QStringLiteral("completed")&&!SolverRunQueueIndex::completedExecutionBound(record))return Fail(diagnostic,QStringLiteral("Completed normal job differs from the queued numerical/provider origin."));
        const QString status=journal.status==QStringLiteral("completed")?QStringLiteral("completed"):journal.status==QStringLiteral("cancelled")?QStringLiteral("cancelled"):QStringLiteral("failed");
        return FinishFailure(record.directory,status,journal.error,diagnostic);
    });
}

bool SolverQueueDispatch::cancelBeforeStart(QString* error)
{
    if(!attempt_)return Fail(error,QStringLiteral("Queued dispatcher attempt is unavailable."));
    const auto expected=record_;
    return attempt_->revokeBeforeStart(error,[expected](QString* diagnostic){
        auto lock=Decision(expected.directory,diagnostic);if(!lock)return false;
        const auto current=SolverRunQueue::readSummary(expected.directory);
        if(!current.valid||current.requestSha256!=expected.requestSha256||current.readySha256!=expected.readySha256)
            return Fail(diagnostic,QStringLiteral("Queued intent changed before safe pre-start cancellation."));
        if(!EnsureQueueStartupRevoked(current,diagnostic))return false;
        if(!current.outcome.isEmpty())return current.state==QStringLiteral("cancelled")||Fail(diagnostic,QStringLiteral("Queued dispatch already has another terminal outcome."));
        auto marker=Marker(current,"cancelled");marker.insert("error",QStringLiteral("Cancelled after claim and before host start."));
        return Publish(current.directory,"outcome.json",marker,diagnostic);
    });
}

bool SolverQueueDispatch::bindHost(const RunnerProcessIdentity& host,QString* error)
{
    if(!attempt_||!attempt_->bindHost(host,error))return false;
    auto lock=Decision(record_.directory,error);if(!lock)return false;
    const auto record=SolverRunQueue::readSummary(record_.directory);
    if(!record.valid||record.state!=QStringLiteral("dispatched")||!record.dispatcher||record.requestSha256!=record_.requestSha256||record.readySha256!=record_.readySha256)
        return Fail(error,QStringLiteral("Queued intent changed before host identity publication."));
    auto marker=Marker(record,"host_started");marker.insert("ready_sha256",record.readySha256);marker.insert("owner",Owner(host));marker.insert("dispatcher",Owner(*record.dispatcher));
    return Publish(record_.directory,"host.json",marker,error);
}

bool SolverRunQueue::recoverAbandoned(const QString& directory,QString* error) {
    const auto before=readSummary(directory);const QString root=QFileInfo(QFileInfo(directory).absolutePath()).absolutePath();
    const QString attempt=File(root,"dispatcher-attempts/"+before.runId);
    const auto attemptPresent=Presence(attempt,error);if(!attemptPresent)return false;
    if(*attemptPresent&&!SolverDispatcher::recoverAbandoned(attempt,error))return false;
    auto lock=Decision(directory,error);if(!lock)return false;const auto record=readSummary(directory);
    if(!record.valid||!record.needsRecovery)return Fail(error,QStringLiteral("Queue owner is not proven exited or entry is terminal."));
    if(!*attemptPresent){
        QJsonObject host;
        const auto hostPresent=Presence(File(directory,"host.json"),error);if(!hostPresent)return false;
        if(*hostPresent){
            if(!Read(File(directory,"host.json"),host)||!BoundMarker(host,record)||host.value("ready_sha256")!=QJsonValue(record.readySha256))return Fail(error,QStringLiteral("Legacy host lineage is malformed."));
            const auto identity=Owner(host.value("owner").toObject());const auto dispatcher=Owner(host.value("dispatcher").toObject());
            if(!identity||!dispatcher||!record.dispatcher||!SameOwner(*dispatcher,*record.dispatcher)||!ProvenDead(*identity))return Fail(error,QStringLiteral("The authenticated legacy host has not been proven exited."));
        }else{
            if(!EnsureQueueStartupRevoked(record,error))return false;
        }
    }
    if(!record.outcome.isEmpty())return true;
    auto marker=Marker(record,"interrupted");marker.insert("error",QStringLiteral("Owner exited; this attempt is preserved. Requeue its owned inputs under a new run identity."));return Publish(directory,"outcome.json",marker,error);
}

bool SolverRunQueue::restoreInputs(const QString& directory,ProjectStorageDocument& output,QString* error,const LoadControl& control)
{
    const auto record=readSummary(directory);
    if(!record.valid||record.ready.isEmpty())return Fail(error,QStringLiteral("Queued owned inputs are not admitted."));
    const QString path=File(directory,"inputs.tsunamiproj");ProjectFileRevision revision;ProjectStorageDocument candidate;
    if(!ProjectStorage::captureRevision(path,revision,error,control)||revision.sha256!=record.ready.value("inputs_sha256").toString()||
        QString::number(revision.size)!=record.ready.value("inputs_size_bytes").toString()||!ProjectStorage::read(path,candidate,error,control)||candidate.revision.sha256!=revision.sha256)
        return Fail(error,error&&!error->isEmpty()?*error:QStringLiteral("Queued owned input bundle changed."));
    output=std::move(candidate);return true;
}

bool SolverRunQueue::verifyDispatch(const SolverRunOptions& options,const RunnerProcessIdentity& parent,QString* error) {
    const QString dir=File(options.applicationDataDirectory,"solver-queue/"+options.runId);const auto record=readSummary(dir);
    const auto provider=record.ready.value("provider").toObject();
    if(!(record.valid&&record.state==QStringLiteral("dispatched")&&record.dispatcher&&SameOwner(*record.dispatcher,parent)&&ProjectStorage::sameFilePath(options.queuedPreparedInputDirectory,File(dir,"prepared-input"))&&options.queuedPreparedManifestSha256==record.ready.value("prepared_manifest_sha256").toString()&&options.queuedProviderSha256==record.ready.value("provider_sha256").toString()&&options.queuedAbiVersion==static_cast<quint32>(provider.value("abi_version").toInt())&&options.requiredSolverId==provider.value("id").toString()&&options.requiredSolverVersion==provider.value("version").toString()))
        return Fail(error,QStringLiteral("Queued host input is not bound to this live dispatcher and recorded provider/snapshot."));
    const auto current=RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()),QCoreApplication::applicationFilePath(),error);
    if(!current)return false;
    QElapsedTimer wait;wait.start();const QString receipt=File(dir,"host.json");
    while(!QFileInfo::exists(receipt)&&wait.elapsed()<1000&&RunnerProcessControl::isAlive(parent))QThread::msleep(5);
    QJsonObject host;
    if(!Read(receipt,host)||!Keys(host,{"format","schema_version","run_id","request_sha256","state","time_utc","ready_sha256","owner","dispatcher"})||
        !BoundMarker(host,record)||host.value("state")!=QJsonValue("host_started")||host.value("ready_sha256")!=QJsonValue(record.readySha256)||
        !host.value("owner").isObject()||!host.value("dispatcher").isObject())return Fail(error,QStringLiteral("Authenticated queued host-start receipt is missing or malformed."));
    const auto observed=Owner(host.value("owner").toObject());const auto dispatcher=Owner(host.value("dispatcher").toObject());
    return (observed&&dispatcher&&SameOwner(*observed,*current)&&SameOwner(*dispatcher,parent))||Fail(error,QStringLiteral("Queued host-start receipt belongs to another process creation identity."));
}
