#include "ProjectScenarioAdmission.h"

#include "ProjectStorage.h"
#include "PreparedDomainRelation.h"
#include "WorkspaceScenarioJson_p.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <iterator>
#include <utility>

namespace {
bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}
QJsonObject Geometry(QJsonObject domain)
{
    // Same geometry-authoring projection as DomainBuilderWidget::geometryDraft.
    domain.remove(QStringLiteral("runup"));
    domain.remove(QStringLiteral("prepared_manifest_path"));
    return domain;
}
QByteArray TerrainIdentity(const WorkspaceDocument& document)
{
    if (!document.scenarioDraft()) return {};
    for (const auto& input : document.scenarioDraft()->rasterInputs) {
        if (input.role != QStringLiteral("topobathymetry")) continue;
        const auto* layer = document.layer(input.layerId);
        if (!layer || !layer->rasterSource) return {};
        return QJsonDocument(QJsonObject{{"layer_id", layer->id}, {"locator", layer->sourcePath},
            {"binding", QString::fromLatin1(layer->rasterSource->fingerprint())}}).toJson(QJsonDocument::Compact);
    }
    return {};
}
bool RemovePreparedPorts(WorkspaceScenarioDraft& scenario)
{
    auto inputs = scenario.configuration.value(QStringLiteral("inputs")).toArray();
    bool removed = false;
    for (qsizetype index = inputs.size(); index > 0; --index) {
        const auto role = inputs[index - 1].toObject().value(QStringLiteral("role")).toString();
        if (role == QStringLiteral("prepared_domain") || role == QStringLiteral("prepared_mesh") ||
            role.startsWith(QStringLiteral("prepared_grid_"))) { inputs.removeAt(index - 1); removed = true; }
    }
    scenario.configuration.insert(QStringLiteral("inputs"), inputs);
    return removed;
}
bool SourceBindings(const WorkspaceDocument& document, QJsonObject& output, QString* error)
{
    QJsonObject result;
    for (const auto& layer : document.layers()) if (layer.rasterSource)
        result.insert(layer.id, QJsonObject{{"locator", QDir::cleanPath(QDir::fromNativeSeparators(layer.sourcePath))},
            {"binding", QString::fromLatin1(layer.rasterSource->fingerprint())}});
    if (document.modelDraft().engineering) {
        auto inspected = *document.modelDraft().engineering;
        QJsonArray references;
        if (!inspected.visitAssetReferences([&](QString& path, EngineeringAssetRole role,
                const QString& hash, quint64 bytes) {
                references.append(QJsonObject{{"locator", QDir::cleanPath(QDir::fromNativeSeparators(path))},
                    {"role", role == EngineeringAssetRole::StructuralModelInput ? "structural_model" : "recorded_load_snapshot"},
                    {"sha256", hash}, {"encoded_bytes", QString::number(bytes)}});
                return true;
            }, error)) return false;
        // '$' cannot collide with admitted layer IDs. Runtime proof only.
        result.insert(QStringLiteral("$engineering"), references);
    }
    output = std::move(result); return true;
}
QJsonObject SourceInterpretation(const WorkspaceDocument& document)
{
    QJsonObject result;
    const auto& domain = document.modelDraft().domainPreparation;
    for (const auto* key : {"source_path", "raster_import", "horizontal_crs", "vertical_datum"})
        if (domain.contains(QLatin1String(key))) result.insert(QLatin1String(key), domain.value(QLatin1String(key)));
    return result;
}
QJsonValue RasterReferences(const WorkspaceDocument& document)
{
    return document.scenarioDraft() ? document.scenarioDraft()->toJson().value("raster_inputs") : QJsonValue(QJsonValue::Null);
}
bool MapSubset(const QJsonObject& current, const QJsonObject& proof)
{
    for (auto it = current.constBegin(); it != current.constEnd(); ++it)
        if (!proof.contains(it.key()) || proof.value(it.key()) != it.value()) return false;
    return true;
}
}

QByteArray ProjectScenarioAdmission::fingerprint(const WorkspaceDocument& document, QString* error)
{
    const auto bytes = document.encode(error);
    if (bytes.isEmpty()) return {};
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}
QByteArray ProjectScenarioAdmission::terrainIdentity(const WorkspaceDocument& document) { return TerrainIdentity(document); }

bool ProjectScenarioAdmission::locators(const WorkspaceDocument& document, QStringList& output, QString* error)
{
    QStringList paths;
    const auto add = [&](const QString& path) {
        if (!WorkspaceScenarioJson::Text(path, 4096)) return false;
        if (!path.isEmpty() && !QDir::isAbsolutePath(path)) return false;
        if (!path.isEmpty()) paths.append(QDir::cleanPath(QDir::fromNativeSeparators(path)));
        return true;
    };
    const auto jsonPath = [&](const QJsonValue& value) {
        return value.isUndefined() || (value.isString() && add(value.toString()));
    };
    const auto& execution = document.execution();
    if (!add(execution.parameterFile) || !add(execution.bathymetryFile) || !add(execution.resultDirectory))
        return Fail(error, QStringLiteral("Workspace data locators must be bounded text."));
    for (const auto& layer : document.layers()) if (!add(layer.sourcePath)) return Fail(error, QStringLiteral("Layer locator is invalid."));
    for (const auto& model : document.models()) {
        if (model.id != document.currentModelId() && !add(model.bathymetryPath)) return false;
        if (!model.scenario && !add(model.runProfile.canonicalConfigPath)) return false;
        for (const auto& layer : document.layers()) if (!add(layer.sourcePath)) return Fail(error, QStringLiteral("Layer locator is invalid."));
        const auto& domain = model.draft.domainPreparation;
        if (!jsonPath(domain.value("source_path")) || !jsonPath(domain.value("prepared_manifest_path")))
            return Fail(error, QStringLiteral("Domain locator is invalid."));
        if (model.scenario) {
            const auto& configuration = model.scenario->configuration;
            for (const auto& input : configuration.value("inputs").toArray())
                if (!jsonPath(input.toObject().value("path"))) return Fail(error, QStringLiteral("Registered scenario input path is invalid."));
            const auto coastal = configuration.value("coastal_data").toObject();
            const auto reports = coastal.value("vertical_datum_transformations");
            if (!reports.isUndefined() && !reports.isArray()) return Fail(error, QStringLiteral("Registered datum reports must be an array."));
            for (const auto& report : reports.toArray()) {
                if (!report.isObject()) return Fail(error, QStringLiteral("Registered datum transformation must be an object."));
                const auto declaration = report.toObject();
                if (!declaration.contains("report")) continue; // Unfinished authoring has no locator yet.
                if (!declaration.value("report").isObject() || !jsonPath(declaration.value("report").toObject().value("path")))
                    return Fail(error, QStringLiteral("Registered datum report locator is invalid."));
            }
        }
        if (model.draft.engineering) {
            auto inspected = *model.draft.engineering;
            if (!inspected.visitAssetReferences([&](QString& path, EngineeringAssetRole, const QString&, quint64) {
                    return add(path);
                }, error)) return false;
        }
    }
    if (paths.size() > 20000) return Fail(error, QStringLiteral("Captured sources exceed the existing20000-entry ownership bound."));
    std::sort(paths.begin(), paths.end()); paths.removeDuplicates();
    output = std::move(paths);
    return true;
}

std::shared_ptr<ProjectScenarioCandidate> ProjectScenarioAdmission::build(
    const std::shared_ptr<const ProjectAuthoringCapture>& capture,
    const std::optional<WorkspaceScenarioDraft>& proposedScenario,
    const QVector<WorkspaceLayerData>& sourceUpdates, const ModelDraft& requestedModel,
    QString* error, const std::shared_ptr<const VerifiedPreparedDomainRelation>& replacement)
{
    if (error) error->clear();
    const auto reject = [&](const QString& message) -> std::shared_ptr<ProjectScenarioCandidate> { Fail(error, message); return {}; };
    if (!capture || !capture->revision_ || capture->instanceId_.isEmpty() || capture->fingerprint_.isEmpty())
        return reject(QStringLiteral("A scenario transaction requires a private Project owner capture."));
    if (fingerprint(capture->document_, error) != capture->fingerprint_)
        return reject(QStringLiteral("Immutable Project authoring capture changed after owner publication."));
    auto candidate = capture->document_;
    // This setter has the foundation pre-writer structural/4MiB validation.
    if (!candidate.setModelDraft(requestedModel, error)) return {};
    auto scenario = proposedScenario;
    if (scenario && !scenario->validate(error)) return {};
    if (!candidate.applyScenarioInputs(scenario, sourceUpdates, error)) return {};
    const auto oldScenario=capture->document_.scenarioDraft();
    const auto oldPorts=oldScenario?VerifiedPreparedDomainRelation::preparedPorts(oldScenario->configuration):QJsonArray{};
    const auto incomingPorts=scenario?VerifiedPreparedDomainRelation::preparedPorts(scenario->configuration):QJsonArray{};
    const bool explicitPreparedReplacement=!incomingPorts.isEmpty() && incomingPorts!=oldPorts;
    if(explicitPreparedReplacement && !replacement)
        return reject(QStringLiteral("New/replaced prepared inputs require private worker closure admission."));
    if(replacement) {
        QJsonObject canonical;
        if(!scenario || !scenario->materialize(candidate.scenarioAssets(),canonical,error) || !replacement->matchesConfiguration(canonical) ||
            !replacement->matchesAuthoringCapture(requestedModel.domainPreparation))
            return reject(QStringLiteral("Private prepared relation does not belong to this exact candidate configuration/root binding."));
        bool rootFound=false;
        for(const auto& ref:scenario->rasterInputs)if(ref.role=="topobathymetry") {
            const auto* current=candidate.layer(ref.layerId);
            if(!current || !current->rasterSource || !current->rasterSource->terrain)
                return reject(QStringLiteral("Prepared candidate has no typed terrain metadata."));
            auto layer=*current;auto& terrain=*layer.rasterSource->terrain;
            const auto& actual=replacement->domain();const auto& metadata=terrain.metadata;
            if(layer.rasterSource->sourceSha256!=actual.gridSha256 || metadata.rows!=actual.rows || metadata.columns!=actual.columns ||
                !metadata.georeferenced || metadata.sourceConvention!="positive_up" || metadata.cellSize!=actual.cellSize ||
                metadata.xllCorner!=actual.xllCorner || metadata.yllCorner!=actual.yllCorner ||
                (!terrain.horizontalCrs.isEmpty() && terrain.horizontalCrs!=actual.horizontalCrs) ||
                (!terrain.verticalDatum.isEmpty() && terrain.verticalDatum!=actual.verticalDatum))
                return reject(QStringLiteral("Prepared root binding/normalization/declared context differs from its verified closure."));
            terrain.horizontalCrs=actual.horizontalCrs;terrain.verticalDatum=actual.verticalDatum;
            if(!candidate.applyScenarioInputs(scenario,{layer},error))return {};
            rootFound=true;
        }
        if(!rootFound)return reject(QStringLiteral("Prepared candidate requires one actual executable root terrain."));
        // matchesAuthoring was admitted on the worker before this pure build;
        // the caller cannot construct a relation or alter its immutable config.
    }
    const bool terrainChanged = TerrainIdentity(candidate) != TerrainIdentity(capture->document_);
    const bool geometryChanged = Geometry(candidate.modelDraft().domainPreparation) != Geometry(capture->document_.modelDraft().domainPreparation);
    const bool removedPrepared=!oldPorts.isEmpty() && incomingPorts.isEmpty();
    const bool invalidate = !replacement && (terrainChanged || geometryChanged || removedPrepared);
    bool evidenceInvalidated = false;
    if (replacement && !candidate.modelDraft().domainPreparation.isEmpty()) {
        auto model=candidate.modelDraft();
        model.domainPreparation.insert(QStringLiteral("prepared_manifest_path"),replacement->domain().manifestPath);
        if(!candidate.setModelDraft(model,error))return {};
    } else if (invalidate) {
        auto model = candidate.modelDraft();
        const bool previousDerived=!oldPorts.isEmpty() ||
            !capture->document_.modelDraft().domainPreparation.value(QStringLiteral("prepared_manifest_path")).toString().isEmpty();
        if (!model.domainPreparation.isEmpty()) {
            evidenceInvalidated = !model.domainPreparation.value(QStringLiteral("prepared_manifest_path")).toString().isEmpty();
            model.domainPreparation.insert(QStringLiteral("prepared_manifest_path"), QString());
        }
        if (!candidate.setModelDraft(model, error)) return {};
        // The raw source raster itself stays the terrain; only a terrain derived
        // by the invalidated preparation is withdrawn.
        const QString rawSource = model.domainPreparation.value(QStringLiteral("source_path")).toString();
        const auto derived = [&rawSource](const QString& path) {
            return rawSource.isEmpty() || !ProjectStorage::sameFilePath(path, rawSource);
        };
        if (scenario) {
            evidenceInvalidated = RemovePreparedPorts(*scenario) || evidenceInvalidated;
            if(previousDerived) {
                // Keep the old layer only as a view asset. Without a primary
                // executable terrain, materialize/Check/Run must reject until
                // rebuild: never reinterpret old derived A as raw input B.
                auto& refs=scenario->rasterInputs;
                refs.erase(std::remove_if(refs.begin(),refs.end(),[&candidate,&derived](const WorkspaceScenarioRasterInput& input) {
                    const auto* layer = candidate.layer(input.layerId);
                    return input.role=="topobathymetry" && (!layer || derived(layer->sourcePath));
                }),refs.end());
                if (derived(candidate.execution().bathymetryFile)) candidate.execution().bathymetryFile.clear();
            }
            if (!candidate.setScenarioDraft(scenario,error)) return {};
        } else if(previousDerived && derived(candidate.execution().bathymetryFile)) candidate.execution().bathymetryFile.clear();
    }
    if (candidate.scenarioDraft()) {
        auto profile = candidate.runProfile();
        profile.canonicalConfigPath.clear(); // Import/export origin lives outside Undo in the runtime ledger.
        profile.inputMode = RunInputMode::CanonicalConfig;
        if (!candidate.setRunProfile(profile, error)) return {};
        QString primary;
        for (const auto& input : candidate.scenarioDraft()->rasterInputs)
            if (input.role == QStringLiteral("topobathymetry")) primary = candidate.layer(input.layerId)->sourcePath;
        candidate.execution().bathymetryFile = primary;
    }
    const auto digest = fingerprint(candidate, error); if (digest.isEmpty()) return {};
    QStringList paths; if (!locators(candidate, paths, error)) return {};
    auto result = std::shared_ptr<ProjectScenarioCandidate>(new ProjectScenarioCandidate);
    result->instanceId_ = capture->instanceId_; result->revision_ = capture->revision_;
    result->sourceProjectPath_ = capture->sourceProjectPath_; result->baseFingerprint_ = capture->fingerprint_;
    result->document_ = std::move(candidate); result->candidateFingerprint_ = digest; result->locators_ = std::move(paths);
    result->terrainChanged_ = terrainChanged; result->preparationInvalidated_ = evidenceInvalidated;
    return result;
}

std::shared_ptr<const ProjectScenarioCandidate> ProjectScenarioAdmission::prepare(
    const std::shared_ptr<const ProjectAuthoringCapture>& capture,
    const std::optional<WorkspaceScenarioDraft>& scenario,
    const QVector<WorkspaceLayerData>& sourceUpdates, const ModelDraft& model,
    QString* error, const LoadControl& control)
{
    if (error) error->clear();
    if (!capture || QThread::currentThreadId() == capture->ownerThreadId_) {
        Fail(error, QStringLiteral("Scenario source retention requires a private capture and a worker, never the Project owner thread.")); return {};
    }
    if (control.isCancelled()) { Fail(error, QStringLiteral("Scenario authoring preparation cancelled.")); return {}; }
    std::shared_ptr<const VerifiedPreparedDomainRelation> replacement;
    const auto oldScenario=capture->document_.scenarioDraft();
    const auto oldPorts=oldScenario?VerifiedPreparedDomainRelation::preparedPorts(oldScenario->configuration):QJsonArray{};
    const auto nextPorts=scenario?VerifiedPreparedDomainRelation::preparedPorts(scenario->configuration):QJsonArray{};
    const bool explicitReplacement=!nextPorts.isEmpty() && nextPorts!=oldPorts;
    const auto builderManifest=model.domainPreparation.value(QStringLiteral("prepared_manifest_path")).toString();
    auto projection=capture->document_;
    if(!projection.setModelDraft(model,error) || !projection.applyScenarioInputs(scenario,sourceUpdates,error))return {};
    const auto incomingTerrain=TerrainIdentity(projection);
    // V1 coastal profiles deliberately have no prepared_* execution ports.
    // A rebuilt typed builder artifact can still replace the primary root,
    // including after a stale edit left an existing unfinished scenario. The
    // nonempty string/identity delta merely selects the worker check; only the
    // actual verified relation below can preserve any executable evidence.
    const bool builderReplacement=scenario && nextPorts.isEmpty() && !builderManifest.isEmpty() &&
        !incomingTerrain.isEmpty() && (!oldScenario || incomingTerrain!=TerrainIdentity(capture->document_));
    if(explicitReplacement || builderReplacement) {
        QJsonObject canonical;
        if(!scenario->materialize(projection.scenarioAssets(),canonical,error))return {};
        replacement=VerifiedPreparedDomainRelation::load(canonical,error,control,builderManifest);
        if(!replacement)return {};
        replacement=replacement->bindAuthoring(model.domainPreparation,error,control);
        if(!replacement)return {};
    }
    auto result = build(capture, scenario, sourceUpdates, model, error, replacement); if (!result) return {};
    ProjectMountLeaseSet acquired;
    // Existing ordinary external locators remain EXPECTED metadata. This
    // validates managed-root lifetime, never fresh numeric/source contents.
    if (!ProjectStorage::retainDocumentSources(result->document_, capture->sourceProjectPath_, acquired, error, control)) return {};
    auto proof = std::shared_ptr<ProjectRetainedScenarioSources>(new ProjectRetainedScenarioSources);
    proof->instanceId_ = capture->instanceId_; proof->sourceProjectPath_ = capture->sourceProjectPath_;
    proof->locators_ = result->locators_; proof->leases_ = std::move(acquired);
    for (const auto& lease : proof->leases_) proof->roots_.append(QDir::cleanPath(QDir::fromNativeSeparators(lease->rootDirectory())));
    for (const auto& path : proof->locators_) {
        if (control.isCancelled()) { Fail(error, QStringLiteral("Scenario authoring preparation cancelled.")); return {}; }
        QString managed;
        if (!ProjectMountStore::managedRoot(path, managed, error)) return {};
        const int index = managed.isEmpty() ? -1 : static_cast<int>(proof->roots_.indexOf(QDir::cleanPath(QDir::fromNativeSeparators(managed))));
        if (!managed.isEmpty() && index < 0) { Fail(error, QStringLiteral("Registered source has no matching retained managed-root ownership.")); return {}; }
        proof->locatorRootIndices_.append(index);
    }
    if (!SourceBindings(result->document_, proof->sourceBindings_, error)) return {};
    proof->sourceInterpretation_ = SourceInterpretation(result->document_);
    proof->rasterReferences_ = RasterReferences(result->document_);
    result->retainedSources_ = std::move(proof);
    return result;
}

std::shared_ptr<const ProjectScenarioCandidate> ProjectScenarioAdmission::valuesOnly(
    const std::shared_ptr<const ProjectAuthoringCapture>& capture,
    const std::optional<WorkspaceScenarioDraft>& scenario, const ModelDraft& model,
    const std::shared_ptr<const ProjectRetainedScenarioSources>& retained, QString* error)
{
    const auto reject = [&](const QString& message) -> std::shared_ptr<const ProjectScenarioCandidate> { Fail(error, message); return {}; };
    if (!capture || !retained || retained->instanceId_ != capture->instanceId_ || retained->sourceProjectPath_ != capture->sourceProjectPath_)
        return reject(QStringLiteral("Shared sources need an initial asynchronous retention capture before value-only editing."));
    auto result = build(capture, scenario, {}, model, error); if (!result) return {};
    QJsonObject currentBindings, nextBindings;
    if (!SourceBindings(capture->document_, currentBindings, error) || !SourceBindings(result->document_, nextBindings, error)) return {};
    // Dropping a raster reference (an invalidated derived preparation releases
    // its terrain role) admits no new source; adding or replacing one does.
    const auto onlyRemoved = [](const QJsonValue& next, const QJsonValue& current) {
        if (next == current) return true;
        if (!next.isArray() || !current.isArray()) return false;
        const auto kept = current.toArray();
        for (const auto& reference : next.toArray()) if (!kept.contains(reference)) return false;
        return true;
    };
    if (!MapSubset(currentBindings, retained->sourceBindings_) || nextBindings != currentBindings ||
        SourceInterpretation(capture->document_) != retained->sourceInterpretation_ ||
        SourceInterpretation(result->document_) != SourceInterpretation(capture->document_) ||
        RasterReferences(capture->document_) != retained->rasterReferences_ ||
        !onlyRemoved(RasterReferences(result->document_), RasterReferences(capture->document_)))
        return reject(QStringLiteral("Source binding/reference/interpretation changes require the worker retention path."));
    if (retained->locatorRootIndices_.size() != retained->locators_.size() || retained->roots_.size() != static_cast<qsizetype>(retained->leases_.size()))
        return reject(QStringLiteral("Private retained-source mapping is incomplete."));
    auto proof = std::shared_ptr<ProjectRetainedScenarioSources>(new ProjectRetainedScenarioSources);
    proof->instanceId_ = retained->instanceId_; proof->sourceProjectPath_ = retained->sourceProjectPath_;
    QVector<int> remap(retained->roots_.size(), -1);
    for (const auto& path : result->locators_) {
        // EXACT normalized strings only; no case folding, canonicalFilePath,
        // prefix-based ownership inference, registry query or filesystem I/O.
        const auto old = std::lower_bound(retained->locators_.cbegin(), retained->locators_.cend(), path);
        if (old == retained->locators_.cend() || *old != path) return reject(QStringLiteral("New locator requires worker source retention."));
        const qsizetype position = std::distance(retained->locators_.cbegin(), old);
        const int previousRoot = retained->locatorRootIndices_[position]; int newRoot = -1;
        if (previousRoot < -1) return reject(QStringLiteral("Private retained root index is invalid."));
        if (previousRoot >= 0) {
            if (previousRoot >= remap.size()) return reject(QStringLiteral("Private retained root index is invalid."));
            if (remap[previousRoot] < 0) {
                remap[previousRoot] = static_cast<int>(proof->roots_.size());
                proof->roots_.append(retained->roots_[previousRoot]); proof->leases_.push_back(retained->leases_[static_cast<std::size_t>(previousRoot)]);
            }
            newRoot = remap[previousRoot];
        }
        proof->locators_.append(path); proof->locatorRootIndices_.append(newRoot);
    }
    if (!SourceBindings(result->document_, proof->sourceBindings_, error)) return {};
    proof->sourceInterpretation_ = SourceInterpretation(result->document_);
    proof->rasterReferences_ = RasterReferences(result->document_);
    result->retainedSources_ = std::move(proof);
    return result;
}
