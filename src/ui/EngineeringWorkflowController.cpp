#include "EngineeringWorkflowController.h"
#include "model/BuildingLoadSeries.h"
#include "model/Project.h"
#include "model/StrictEngineeringJson.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QThread>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>
#include <exception>

namespace {
bool fail(QString* error, const QString& reason) { if (error) *error = reason; return false; }
QByteArray json(const QJsonObject& value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }
QString sha(const QByteArray& bytes) { return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
const BuildingModel* building(const ModelDraft& model, const QString& id)
{ for (const auto& value : model.buildings) if (value.id == id) return &value; return nullptr; }
EngineeringObjectPlan* plan(EngineeringDraft& draft, const QString& id)
{ for (auto& value : draft.plans) if (value.objectId == id) return &value; return nullptr; }
bool deferredModel(const QJsonObject& raw, ModelDraft& model, QString* error)
{
    // The shared pending projection defers ONLY cross-object/RF references.
    // Shape, typed fields and the unchanged combined4MiB remain admitted.
    // The complete strict model is required after this worker's rebind.
    return ModelDraft::fromAuthoringJson(raw, model, error);
}
bool publishModel(ModelDraft& model, ScenarioAuthoringWorkerValues& values, QString* error)
{ if (!model.validate(error)) return false; values.model = model.toJson(); return true; }
bool readRequest(const EngineeringPackageBytes& packet, EngineeringRequest& request, QString* error)
{
    QJsonObject object;
    return StrictEngineeringJson::parseObject(packet.manifest, EngineeringPackageBytes::MaximumManifestBytes, object, error) &&
        EngineeringRequest::fromJson(object, request, error) && request.validate(packet, error);
}
}

struct EngineeringWorkflowController::Work {
    QString operation, error, directory, bodySha256, requestSha256;
    quint64 bodyBytes = 0;
    std::shared_ptr<std::atomic_bool> cancel = std::make_shared<std::atomic_bool>(false);
    std::shared_ptr<std::atomic_bool> taskQuiescent = std::make_shared<std::atomic_bool>(false);
    std::mutex mutex; LoadProgress progress;
    bool transformed = false, exported = false;
    quint64 serial = 0;
    std::optional<StructuralModelAsset> body;
    std::shared_ptr<const EngineeringRecordedPackage> recorded;
    std::optional<EngineeringRequest> request;
    std::optional<EngineeringResult> response;
    EngineeringCompleteness completeness;
    EngineeringPackageBytes packet;
    ProjectMountLeaseSet newInputs;
};

EngineeringWorkflowController::EngineeringWorkflowController(ScenarioAuthoringCoordinator* settlement)
    : settlement_(settlement)
{
    progressTimer_.setInterval(100);
    connect(&progressTimer_, &QTimer::timeout, this, &EngineeringWorkflowController::pollProgress);
    connect(settlement, &QObject::destroyed, this, [this] {
        if (waitingSettlement_) {
            diagnostic_ = tr("Authoring coordinator disappeared before actual worker completion. Retirement remains blocked.");
            emit operationFinished(work_ ? work_->serial : 0, QStringLiteral("retirement-fault"), false, diagnostic_);
        }
    });
}
EngineeringWorkflowController::~EngineeringWorkflowController()
{
    // ApplicationRetirementCoordinator retains us until actual task completion.
    // There is deliberately no GUI wait(), pool join or detached-only fallback.
    Q_ASSERT(isStopped());
}
QSharedPointer<EngineeringWorkflowController> EngineeringWorkflowController::create(
    ScenarioAuthoringCoordinator* settlement, ApplicationRetirementCoordinator& retirement,
    const RetirementProjectToken& projectToken, QString* error)
{
    if (!settlement || settlement->thread() != QThread::currentThread()) { fail(error, EngineeringWorkflowController::tr("Engineering controller requires an owner-thread authoring coordinator.")); return {}; }
    if (retirement.projectOwner(projectToken).data() != settlement->project()) { fail(error, EngineeringWorkflowController::tr("Engineering retirement token belongs to another Project.")); return {}; }
    if (!settlement->attachRetirement(&retirement, projectToken, error)) return {};
    const QString key = QStringLiteral("engineering-workflow");
    if (const auto existing = retirement.participantOwner(projectToken, key)) {
        const auto controller = qSharedPointerDynamicCast<EngineeringWorkflowController>(existing);
        if (!controller || controller->settlement() != settlement) { fail(error, EngineeringWorkflowController::tr("Engineering retirement registration belongs to another coordinator.")); return {}; }
        return controller;
    }
    auto controller = QSharedPointer<EngineeringWorkflowController>(new EngineeringWorkflowController(settlement));
    const auto weak = controller.toWeakRef(); RetirementParticipant hooks;
    hooks.key = key; hooks.lifetimeOwner = controller;
    hooks.beginRetire = [weak] { if (const auto value = weak.toStrongRef()) value->requestStop(); };
    hooks.isStopped = [weak] { const auto value = weak.toStrongRef(); return value && value->isStopped(); };
    if (!retirement.registerParticipant(projectToken, hooks, controller->retirementToken_, error)) return {};
    controller->retirement_ = &retirement; return controller;
}
bool EngineeringWorkflowController::isBusy() const { return watcher_ || waitingSettlement_; }
bool EngineeringWorkflowController::isStopped() const { return !watcher_ && !waitingSettlement_; }
void EngineeringWorkflowController::setCacheBaseForTests(const QString& value) { if (!isBusy()) cacheBase_ = value; }
bool EngineeringWorkflowController::admit(QString* error) const
{
    if (QThread::currentThread() != thread() || !settlement_ || !settlement_->project()) return fail(error, EngineeringWorkflowController::tr("Engineering action requires its live Project owner thread."));
    if (retiring_ || !retirement_ || !retirement_->isAdmissionOpen(retirementToken_)) return fail(error, EngineeringWorkflowController::tr("Engineering admission is closed by application retirement."));
    if (serial_ == std::numeric_limits<quint64>::max()) return fail(error, EngineeringWorkflowController::tr("Engineering operation serial is exhausted."));
    return (!isBusy() && !settlement_->isBusy()) || fail(error, EngineeringWorkflowController::tr("Wait for the current authoring/engineering operation or cancel it first."));
}
LoadControl EngineeringWorkflowController::controlFor(const std::shared_ptr<Work>& work) const
{
    LoadControl control;
    control.cancelled = [token = work->cancel] { return token->load(); };
    control.progress = [work](const LoadProgress& progress) { std::lock_guard lock(work->mutex); work->progress = progress; };
    return control;
}
void EngineeringWorkflowController::pollProgress()
{ if (work_) { LoadProgress value; { std::lock_guard lock(work_->mutex); value = work_->progress; } emit progressChanged(value.phase, value.bytesCompleted, value.bytesTotal); } }
void EngineeringWorkflowController::cancelCurrent()
{ if (work_) work_->cancel->store(true); if (waitingSettlement_ && settlement_) settlement_->cancel(); }
void EngineeringWorkflowController::requestStop()
{ retiring_ = true; cancelCurrent(); if (isStopped()) emit stopped(); }
bool EngineeringWorkflowController::startRead(const QString& operation,
    std::function<bool(Work&, const LoadControl&)> execute, QString* error)
{
    if (!admit(error)) return false;
    auto work = std::make_shared<Work>(); work->operation = operation; work->serial = ++serial_; work_ = work;
    auto* watcher = new QFutureWatcher<bool>(this); watcher_ = watcher;
    const auto self = sharedFromThis(); auto control = controlFor(work);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [self, watcher, work] {
        const bool success = watcher->result();
        connect(watcher, &QObject::destroyed, self.data(), [self, work, success] {
            // This participant proves PURE task/capture quiescence, not native
            // global-pool thread/TLS exit. HDF-capable source work belongs to D's
            // dedicated native-exit retirement group, never this participant.
            if (!work->taskQuiescent->load(std::memory_order_acquire)) {
                self->diagnostic_ = EngineeringWorkflowController::tr("Engineering pure-task quiescence was not proved; retirement remains blocked.");
                emit self->operationFinished(work->serial, work->operation, false, self->diagnostic_); return;
            }
            self->watcher_ = nullptr; self->finish(work, success && !work->cancel->load(), work->error);
        });
        watcher->deleteLater();
    }, Qt::SingleShotConnection);
    progressTimer_.start(); emit operationStarted(work->serial, operation); emit busyChanged(true);
    watcher->setFuture(QtConcurrent::run([work, control = std::move(control), execute = std::move(execute), quiescent = work->taskQuiescent]() mutable {
        bool success = false;
        {
            // Move every source/lease/control-bearing capture out of the Qt
            // runnable; destroy them before reporting task quiescence. The
            // callable's remaining captures are empty or atomic-only.
            auto values = std::move(work); auto load = std::move(control); auto executeTask = std::move(execute);
            work.reset(); control = {}; execute = {};
            try { success = !load.isCancelled() && executeTask(*values, load); }
            catch (const std::exception& exception) { values->error = QString::fromUtf8(exception.what()); }
            catch (...) { values->error = EngineeringWorkflowController::tr("Engineering worker failed without publishing a result."); }
        }
        quiescent->store(true, std::memory_order_release); return success;
    }));
    return true;
}
bool EngineeringWorkflowController::startEdit(const QString& operation,
    std::function<bool(const WorkspaceDocument&, ScenarioAuthoringWorkerValues&, Work&, QString*, const LoadControl&)> execute,
    QString* error)
{
    if (!admit(error)) return false;
    auto work = std::make_shared<Work>(); work->operation = operation; work->serial = ++serial_; work_ = work; waitingSettlement_ = true;
    const auto ownControl = controlFor(work);
    const auto self = sharedFromThis();
    progressTimer_.start(); emit operationStarted(work->serial, operation); emit busyChanged(true);
    const auto result = settlement_->settle(error, [work, execute = std::move(execute), ownControl](const WorkspaceDocument& accepted,
        ScenarioAuthoringWorkerValues& values, QString* failure, const LoadControl& outer) {
        if (QCoreApplication::instance() && QThread::currentThread() == QCoreApplication::instance()->thread()) return fail(failure, EngineeringWorkflowController::tr("Source transforms must execute on a worker."));
        LoadControl control; control.cancelled = [outer, ownControl] { return outer.isCancelled() || ownControl.isCancelled(); };
        control.progress = [outer, ownControl](const LoadProgress& progress) { outer.report(progress); ownControl.report(progress); };
        try {
            const bool success = !control.isCancelled() && execute(accepted, values, *work, failure, control);
            work->transformed = success && !control.isCancelled(); return work->transformed;
        } catch (const std::exception& exception) { return fail(failure, QString::fromUtf8(exception.what())); }
        catch (...) { return fail(failure, EngineeringWorkflowController::tr("Engineering source transform failed.")); }
    }, [self, work](bool success, const QString& failure) {
        // Owner-only completion belongs to THIS Pending invocation. The global
        // settled signal is observation-only and can describe another view's
        // synchronous action; it must never finish a controller worker.
        if (self->work_ != work || !self->waitingSettlement_) return;
        self->waitingSettlement_ = false;
        self->finish(work, success && work->transformed && !work->cancel->load(), failure);
    });
    if (result == ScenarioAuthoringCoordinator::StartResult::Rejected) {
        waitingSettlement_ = false; finish(work, false, error ? *error : EngineeringWorkflowController::tr("Pending views could not settle.")); return false;
    }
    if (result == ScenarioAuthoringCoordinator::StartResult::Completed) {
        waitingSettlement_ = false; finish(work, work->transformed && !work->cancel->load(), error ? *error : QString());
    }
    return result != ScenarioAuthoringCoordinator::StartResult::Rejected;
}
void EngineeringWorkflowController::finish(const std::shared_ptr<Work>& work, bool success, const QString& error)
{
    if (work_ != work) return;
    progressTimer_.stop();
    QString diagnostic = error;
    if (!success && diagnostic.isEmpty()) diagnostic = work->cancel->load() ? tr("Engineering operation cancelled; no authoring result was published.") : tr("Engineering operation failed; local edits are retained.");
    // A completed immutable export remains a valid historical capture even if
    // a later owner CAS refuses to adopt its old draft. Never delete it.
    if (work->exported || (success && work->request)) {
        requestBytes_ = work->packet; request_ = work->request; requestDirectory_ = work->directory; requestManifestSha256_ = work->requestSha256; response_.reset(); completeness_ = {};
        if (!success && work->exported) diagnostic += tr(" Captured request was written to %1; newer project edits were not replaced.").arg(work->directory);
    }
    if (success) {
        if (work->body) { loadedModel_ = work->body; loadedModelSha256_ = work->bodySha256; loadedModelBytes_ = work->bodyBytes; }
        if (work->recorded) recorded_ = work->recorded;
        if (work->response) { response_ = work->response; completeness_ = work->completeness; }
    }
    diagnostic_ = diagnostic; work_.reset(); emit busyChanged(false); emit operationFinished(work->serial, work->operation, success, diagnostic);
    if (retiring_ && isStopped()) emit stopped();
}

bool EngineeringWorkflowController::createStructural(const QString& id, const QString& assetId,
    const StructuralModelAsset& form, QString* error)
{
    const auto cache = cacheBase_;
    return startEdit("structural-create", [id, assetId, form, cache](const WorkspaceDocument&, ScenarioAuthoringWorkerValues& values, Work& work, QString* failure, const LoadControl& control) {
        ModelDraft model; if (!deferredModel(values.model, model, failure)) return false;
        const auto* selected = building(model, id); if (!selected) return fail(failure, EngineeringWorkflowController::tr("Selected building was removed."));
        auto body = form; body.objectId = id; body.horizontalCrs = selected->horizontalCrs; body.verticalDatum = selected->verticalDatum;
        body.authoringGeometrySha256 = QString::fromLatin1(engineeringGeometrySha256(*selected, failure));
        if (!body.validate(failure) || !body.validateBasis(model.rfProfile, failure)) return false;
        const auto bytes = json(body.toJson()); EngineeringAssetLocator locator; ProjectMountLease lifetime;
        StructuralModelAssetRef reference{assetId, body.modelId, body.modelRevision, {"pending-owned-input", sha(bytes), static_cast<quint64>(bytes.size())}};
        if (!reference.validate(failure)) return false;
        if (!EngineeringAssetIo::storeInput(bytes, "structural-model.json", cache, locator, lifetime, failure, control)) return false;
        reference.asset = locator;
        auto draft = model.engineering.value_or(EngineeringDraft{}); bool replaced = false;
        for (auto& item : draft.models) if (item.assetId == assetId) { item = reference; replaced = true; break; }
        if (!replaced) draft.models.append(reference);
        if (auto* selectedPlan = plan(draft, id)) selectedPlan->modelAssetId = assetId;
        else { EngineeringObjectPlan created; created.objectId = id; created.modelAssetId = assetId; draft.plans.append(created); }
        model.engineering = std::move(draft); if (!publishModel(model, values, failure)) return false;
        work.newInputs.push_back(std::move(lifetime)); work.body = std::move(body); work.bodySha256 = sha(bytes); work.bodyBytes = static_cast<quint64>(bytes.size()); return true;
    }, error);
}
bool EngineeringWorkflowController::importStructural(const QString& id, const QString& assetId,
    const QString& path, QString* error)
{
    const auto cache = cacheBase_;
    return startEdit("structural-import", [id, assetId, path, cache](const WorkspaceDocument&, ScenarioAuthoringWorkerValues& values, Work& work, QString* failure, const LoadControl& control) {
        ModelDraft model; QByteArray bytes; StructuralModelAsset body;
        if (!deferredModel(values.model, model, failure) || !EngineeringAssetIo::readSelectedModel(path, bytes, failure, control) || !StructuralModelAsset::fromJsonBytes(bytes, body, failure)) return false;
        const auto* selected = building(model, id); if (!selected) return fail(failure, EngineeringWorkflowController::tr("Selected building was removed."));
        StructuralModelAssetRef reference{assetId, body.modelId, body.modelRevision, {path, sha(bytes), static_cast<quint64>(bytes.size())}};
        if (!reference.validateAgainst(body, *selected, sha(bytes), bytes.size(), failure) || !body.validateBasis(model.rfProfile, failure)) return false;
        ProjectMountLease lifetime;
        if (!EngineeringAssetIo::storeInput(bytes, "structural-model.json", cache, reference.asset, lifetime, failure, control)) return false;
        auto draft = model.engineering.value_or(EngineeringDraft{}); bool replaced = false;
        for (auto& item : draft.models) if (item.assetId == assetId) { item = reference; replaced = true; break; }
        if (!replaced) draft.models.append(reference);
        if (auto* selectedPlan = plan(draft, id)) selectedPlan->modelAssetId = assetId;
        else { EngineeringObjectPlan created; created.objectId = id; created.modelAssetId = assetId; draft.plans.append(created); }
        model.engineering = std::move(draft); if (!publishModel(model, values, failure)) return false;
        work.newInputs.push_back(std::move(lifetime)); work.body = std::move(body); work.bodySha256 = sha(bytes); work.bodyBytes = static_cast<quint64>(bytes.size()); return true;
    }, error);
}
bool EngineeringWorkflowController::loadStructural(const StructuralModelAssetRef& reference,
    const BuildingModel& selected, const RfDesignProfile& profile, QString* error)
{
    return startRead("structural-read", [reference, selected, profile](Work& work, const LoadControl& control) {
        QByteArray bytes; StructuralModelAsset body;
        if (!EngineeringAssetIo::readExact(reference.asset, StructuralModelAsset::MaximumBytes, bytes, &work.error, control) ||
            !StructuralModelAsset::fromJsonBytes(bytes, body, &work.error) || !reference.validateAgainst(body, selected, sha(bytes), bytes.size(), &work.error) || !body.validateBasis(profile, &work.error)) return false;
        work.body = std::move(body); work.bodySha256 = sha(bytes); work.bodyBytes = static_cast<quint64>(bytes.size()); return true;
    }, error);
}
bool EngineeringWorkflowController::openRecorded(const QString& path, const QString& expectedRunId,
    const QString& expectedManifest, ProjectMountLeaseSet lifetime, QString* error)
{
    return startRead("recorded-open", [path, expectedRunId, expectedManifest, lifetime = std::move(lifetime)](Work& work, const LoadControl& control) {
        work.recorded = EngineeringAssetIo::openRecorded(path, expectedRunId, expectedManifest, lifetime, &work.error, control); return bool(work.recorded);
    }, error);
}
bool EngineeringWorkflowController::bindRecorded(const QString& id, const QString& caseId,
    const QString& rfCaseId, const QString& actionId, const QString& basis, QString* error)
{
    if (!recorded_) return fail(error, EngineeringWorkflowController::tr("Open an admitted recorded building-load package first."));
    const auto source = recorded_; const auto cache = cacheBase_;
    return startEdit("recorded-bind", [id, caseId, rfCaseId, actionId, basis, source, cache](const WorkspaceDocument&, ScenarioAuthoringWorkerValues& values, Work& work, QString* failure, const LoadControl& control) {
        ModelDraft model; if (!deferredModel(values.model, model, failure) || !model.engineering) return fail(failure, EngineeringWorkflowController::tr("Create/import the building's structural model first."));
        auto* selectedPlan = plan(*model.engineering, id); if (!selectedPlan) return fail(failure, EngineeringWorkflowController::tr("Selected building has no engineering plan."));
        EngineeringLoadSnapshot snapshot;
        if (!EngineeringLoadSnapshot::capture(*source->series, id, source->geometryArtifactSha256, source->loadsArtifactSha256, snapshot, failure)) return false;
        const auto bytes = snapshot.encode(failure); EngineeringAssetLocator locator; ProjectMountLease lifetime;
        if (bytes.isEmpty() || !EngineeringAssetIo::storeInput(bytes, "selected-loads.bin", cache, locator, lifetime, failure, control)) return false;
        EngineeringCaseBinding binding; binding.id = caseId; binding.rfCaseId = rfCaseId; binding.kind = "recorded_object_loads";
        binding.actionId = actionId; binding.basis = basis; binding.recorded = snapshot.source; binding.loadSnapshot = locator;
        bool replaced = false; for (auto& item : selectedPlan->caseBindings) if (item.id == caseId) { item = binding; replaced = true; break; }
        if (!replaced) selectedPlan->caseBindings.append(binding);
        if (!publishModel(model, values, failure)) return false;
        work.newInputs.push_back(std::move(lifetime)); return true;
    }, error);
}
bool EngineeringWorkflowController::exportRequest(const QString& id, const QString& destination, QString* error)
{
    return startEdit("request-export", [id, destination](const WorkspaceDocument&, ScenarioAuthoringWorkerValues& values, Work& work, QString* failure, const LoadControl& control) {
        ModelDraft model; if (!deferredModel(values.model, model, failure) || !model.validate(failure) || !model.engineering) return false;
        const auto* selected = building(model, id); auto draft = *model.engineering; const auto* selectedPlan = plan(draft, id);
        if (!selected || !selectedPlan) return fail(failure, EngineeringWorkflowController::tr("Choose a building with an engineering plan."));
        EngineeringDraft one; one.plans = {*selectedPlan};
        for (const auto& item : draft.models) if (item.assetId == selectedPlan->modelAssetId) one.models.append(item);
        if (one.models.size() != 1) return fail(failure, EngineeringWorkflowController::tr("The selected structural model is missing."));
        QByteArray modelBytes; if (!EngineeringAssetIo::readExact(one.models[0].asset, StructuralModelAsset::MaximumBytes, modelBytes, failure, control)) return false;
        QMap<QString, EngineeringLoadSnapshot> snapshots;
        for (const auto& binding : selectedPlan->caseBindings) if (binding.recorded) {
            QByteArray bytes; EngineeringLoadSnapshot snapshot;
            if (!EngineeringAssetIo::readExact(*binding.loadSnapshot, EngineeringDraft::MaximumSnapshotBytes, bytes, failure, control) || !EngineeringLoadSnapshot::decode(bytes, snapshot, failure)) return false;
            snapshots.insert(binding.id, std::move(snapshot));
        }
        EngineeringRequest request; EngineeringPackageBytes packet;
        const auto requestId = QStringLiteral("engineering-") + QUuid::createUuid().toString(QUuid::Id128);
        if (!EngineeringRequest::capture(requestId, QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), *selected, model.rfProfile, one, modelBytes, snapshots, request, packet, failure)) return false;
        if (!EngineeringDirectoryPackage::writeNew(destination, packet, failure, control)) return false;
        work.directory = destination; work.requestSha256 = packet.manifestSha256(); work.packet = std::move(packet); work.request = std::move(request); work.exported = true;
        return publishModel(model, values, failure);
    }, error);
}
bool EngineeringWorkflowController::openExactRequest(const QString& directory, QString* error)
{
    return startRead("request-open", [directory](Work& work, const LoadControl& control) {
        EngineeringRequest request;
        if (!EngineeringDirectoryPackage::read(directory, work.packet, &work.error, control) || !readRequest(work.packet, request, &work.error)) return false;
        work.directory = directory; work.requestSha256 = work.packet.manifestSha256(); work.request = std::move(request); return true;
    }, error);
}
bool EngineeringWorkflowController::importResponse(const QString& directory, QString* error)
{
    if (!request_) return fail(error, EngineeringWorkflowController::tr("Export or open the exact immutable request package before importing its response."));
    const auto request = requestBytes_;
    return startRead("response-import", [directory, request](Work& work, const LoadControl& control) {
        EngineeringPackageBytes response; EngineeringResult result; EngineeringCompleteness summary;
        if (!EngineeringDirectoryPackage::read(directory, response, &work.error, control) ||
            !EngineeringResultAdmission::admit(response, request, result, summary, &work.error)) return false;
        work.response = std::move(result); work.completeness = std::move(summary); return true;
    }, error);
}
