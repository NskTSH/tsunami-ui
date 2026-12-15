#include "ScenarioAuthoringCoordinator.h"
#include "ScenarioEditor.h"
#include "model/Project.h"
#include "model/ProjectAssetPromotion.h"
#include "model/ScenarioConfigurationView.h"
#include "model/ScenarioDraftMerge.h"
#include "model/PreparedDomainRelation.h"
#include "model/WorkspaceScenarioJson_p.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProgressDialog>
#include <QRegularExpression>
#include <QThread>
#include <QUuid>
#include <algorithm>
#include <limits>
#include <exception>

namespace {
bool Fail(QString* error, const QString& text) { if (error) *error = text; return false; }
bool ModelShape(const QJsonObject& model, QString* error)
{
    return WorkspaceScenarioJson::Shape(model, 60, error) &&
        (QJsonDocument(model).toJson(QJsonDocument::Compact).size() <= ModelDraft::MaximumDocumentBytes ||
         Fail(error, ScenarioAuthoringCoordinator::tr("Pending model exceeds its 4 MiB document budget.")));
}
QString Clean(const QString& value) { return QDir::cleanPath(QDir::fromNativeSeparators(value)); }
bool ValidateMapTerrain(ScenarioModelEdit::Terrain terrain, const QJsonObject& accepted,
                        const QJsonObject& proposed, QString* error)
{
    using Terrain = ScenarioModelEdit::Terrain;
    if (terrain == Terrain::Independent) return true;
    const auto changed = [&accepted, &proposed](const char* key) { return accepted.value(key) != proposed.value(key); };
    if (changed("source_path") || changed("horizontal_crs") || changed("vertical_datum") || changed("raster_import") ||
        (terrain == Terrain::SourceOrPrepared && changed("prepared_manifest_path")))
        return Fail(error, QObject::tr("Pending map geometry belongs to a different terrain context. Restore its terrain settings or cancel the map edit."));
    return true;
}

bool TerrainIntent(const WorkspaceDocument& accepted,QJsonObject& envelope,QJsonObject& model,QString* error)
{
    auto config=envelope.value("configuration").toObject();
    if(config.isEmpty())return true; // Nullable legacy authoring has no scenario projection yet.
    const auto oldDomain=accepted.modelDraft().domainPreparation;
    const auto domain=model.value("domain_preparation").toObject();
    if(domain.isEmpty())return true;
    auto sources=envelope.value("sources").toObject();
    const auto previous=ScenarioAuthoringCoordinator::envelope(accepted).value("sources").toObject().value("topobathymetry").toObject();
    auto slot=sources.value("topobathymetry").toObject();
    const bool firstUnknownPath=oldDomain.isEmpty() && domain.value("source_path").toString().isEmpty();
    const bool sourceChanged=!firstUnknownPath && domain.value("source_path")!=oldDomain.value("source_path");
    const bool importChanged=domain.value("raster_import")!=oldDomain.value("raster_import");
    const bool derivedContext=VerifiedPreparedDomainRelation::hasPreparedPorts(config) ||
        !domain.value("prepared_manifest_path").toString().isEmpty() ||
        !oldDomain.value("prepared_manifest_path").toString().isEmpty();
    if(!derivedContext && (sourceChanged || importChanged)){
        const auto requestedPath=domain.value("source_path");
        if(sourceChanged || slot.value("path").toString().isEmpty()) {
            if(slot.value("path")!=previous.value("path") && !slot.value("path").toString().isEmpty() && slot.value("path")!=requestedPath)
                return Fail(error,ScenarioAuthoringCoordinator::tr("Conflicting scenario/domain source interpretation at /sources/topobathymetry/path."));
            const bool samePendingPath=slot.value("path")==requestedPath;
            slot.insert("path",requestedPath);
            if(!samePendingPath)slot.insert("expected_sha256",QString());
        }
        if(importChanged){
            const QJsonValue requested=domain.contains("raster_import")?domain.value("raster_import"):RasterImportOptions{}.toJson();
            if(slot.contains("import_options") && slot.value("import_options")!=previous.value("import_options") && slot.value("import_options")!=requested)
                return Fail(error,ScenarioAuthoringCoordinator::tr("Conflicting scenario/domain source interpretation at /sources/topobathymetry/import_options."));
            slot.insert("import_options",requested);
        }
        if(!slot.contains("import_options"))slot.insert("import_options",RasterImportOptions{}.toJson());
    }
    if(config.value("coastal_data").isObject())for(const auto* key:{"horizontal_crs","vertical_datum"}){
        if(oldDomain.isEmpty() && domain.value(key).isString() && domain.value(key).toString().isEmpty())continue;
        if(domain.value(key)==oldDomain.value(key))continue;
        const QString path=QStringLiteral("coastal_data.%1").arg(key);
        const auto current=ScenarioConfigurationView::value(config,path);
        const auto baseline=accepted.scenarioDraft()?ScenarioConfigurationView::value(accepted.scenarioDraft()->configuration,path):QJsonValue(QJsonValue::Undefined);
        const bool firstUnknown=!accepted.scenarioDraft() && current.isString() && current.toString().isEmpty();
        if(!firstUnknown && current!=baseline && current!=domain.value(key))return Fail(error,ScenarioAuthoringCoordinator::tr("Scenario/domain coordinate declarations conflict."));
        if(!ScenarioConfigurationView::setValue(config,path,domain.value(key),error))return false;
    }
    if(!slot.isEmpty())sources.insert("topobathymetry",slot);
    envelope.insert("sources",sources);envelope.insert("configuration",config);
    return true;
}
QJsonObject Slot(const WorkspaceScenarioAsset& asset)
{
    return {{"layer_id", asset.layerId}, {"path", asset.sourcePath},
        {"expected_sha256", asset.binding.sourceSha256},
        {"import_options", asset.binding.terrain ? asset.binding.terrain->metadata.importOptions.toJson()
                                               : RasterImportOptions{}.toJson()}};
}
bool SourceContextChanged(const QJsonObject& oldConfig, const QJsonObject& config, const QString& role)
{
    const QString prefix = "coastal_data." + role;
    for (const auto& path : {prefix + ".format", prefix + ".value_semantics",
             QStringLiteral("bathymetry.format"),
             QStringLiteral("coastal_data.horizontal_crs"), QStringLiteral("coastal_data.vertical_datum"),
             QStringLiteral("coastal_data.vertical_value_convention")})
        if (ScenarioConfigurationView::value(oldConfig, path) != ScenarioConfigurationView::value(config, path)) return true;
    return false;
}

// Runs ONLY on a worker. Terrain is interpreted through RasterSource; auxiliary
// assets retain their opaque quantity-specific bytes, never terrain elevation.
bool ResolveSources(const WorkspaceDocument& accepted, const QJsonObject& envelope,
                    ScenarioAuthoringWorkerValues& output, QString* error, const LoadControl& control)
{
    const auto configValue = envelope.value("configuration");
    if (!configValue.isObject() || !envelope.value("sources").isObject() ||
        !envelope.value("scenario_id").isString()) return Fail(error, ScenarioAuthoringCoordinator::tr("Malformed pending scenario envelope."));
    auto config = configValue.toObject();
    if (config.isEmpty()) { output.scenario.reset(); return true; }
    const auto invalid = ScenarioDocument::validateStructure(config);
    if (!invalid.isEmpty()) return Fail(error, invalid);
    // Not "slots": that is a Qt keyword macro and expands to nothing.
    const auto sourceSlots = envelope.value("sources").toObject();
    if (sourceSlots.size() > 3) return Fail(error, ScenarioAuthoringCoordinator::tr("Only three typed raster roles are supported."));
    const auto oldEnvelope = ScenarioAuthoringCoordinator::envelope(accepted);
    const auto oldSlots = oldEnvelope.value("sources").toObject();
    const auto oldConfig = oldEnvelope.value("configuration").toObject();
    QVector<WorkspaceScenarioRasterInput> refs;
    auto assets = accepted.scenarioAssets();
    for (auto it = sourceSlots.constBegin(); it != sourceSlots.constEnd(); ++it) {
        if (control.isCancelled()) return Fail(error, ScenarioAuthoringCoordinator::tr("Scenario preparation cancelled."));
        const auto role = it.key();
        if (!QStringList{"topobathymetry","roughness","structures"}.contains(role) || !it.value().isObject())
            return Fail(error, ScenarioAuthoringCoordinator::tr("Unknown or malformed raster source role."));
        if (!ScenarioConfigurationView::value(config, "coastal_data." + role).isObject() &&
            !(role=="topobathymetry" && config.value("bathymetry").isObject()))
            return Fail(error, ScenarioAuthoringCoordinator::tr("Remove a disabled raster's pending binding before applying."));
        const auto slot = it.value().toObject();
        const auto path = slot.value("path").toString();
        if (path.isEmpty()) continue; // Unfinished authoring is valid; Run is stricter.
        if (!WorkspaceScenarioJson::Text(path, 4096, false) || !QDir::isAbsolutePath(path))
            return Fail(error, ScenarioAuthoringCoordinator::tr("Raster source must be an absolute, bounded locator."));
        RasterImportOptions options;
        if (!slot.value("import_options").isObject() ||
            !RasterImportOptions::fromJson(slot.value("import_options").toObject(), options, error)) return false;
        if (role != "topobathymetry" && options != RasterImportOptions{})
            return Fail(error, ScenarioAuthoringCoordinator::tr("Auxiliary assets cannot have terrain normalization options."));
        const auto oldSlot = oldSlots.value(role).toObject();
        const auto layerId = oldSlot.value("layer_id").toString();
        if (!slot.value("layer_id").toString().isEmpty() && slot.value("layer_id").toString() != layerId)
            return Fail(error, ScenarioAuthoringCoordinator::tr("Pending source cannot substitute an unrelated layer identity."));
        const auto* existing = layerId.isEmpty() ? nullptr : accepted.layer(layerId);
        // First shared import should adopt the existing exact source layer,
        // rather than duplicate the legacy terrain and disable map editing.
        // This is a worker fresh binding, not an owner-side ownership alias.
        if(!existing && layerId.isEmpty())for(const auto& candidate:accepted.layers()) {
            const bool compatible=role=="topobathymetry" ? candidate.kind==WorkspaceLayerKind::Bathymetry
                : candidate.kind==WorkspaceLayerKind::InputRaster && candidate.rasterSource && candidate.rasterSource->acceptsRole(role);
            if(!compatible || candidate.sourcePath.isEmpty() || Clean(candidate.sourcePath)!=Clean(path))continue;
            if(existing)return Fail(error,ScenarioAuthoringCoordinator::tr("Several layers reference this exact source; resolve the primary input before importing."));
            existing=&candidate;
        }
        WorkspaceLayerData layer;
        if (existing) layer = *existing;
        else { layer.id = "scenario-source-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
            layer.name = role; layer.kind = role == "topobathymetry" ? WorkspaceLayerKind::Bathymetry : WorkspaceLayerKind::InputRaster; }
        const bool changed = slot != oldSlot || SourceContextChanged(oldConfig, config, role);
        if (changed || !layer.rasterSource) {
            if (!ProjectAssetPromotion::validatePath(path,false,error)) return false;
            WorkspaceSourceBinding binding;
            const auto before = QFileInfo(path).size();
            if (before <= 0) return Fail(error, ScenarioAuthoringCoordinator::tr("Raster source is missing or empty."));
            binding.encodedBytes = static_cast<quint64>(before);
            const auto declaration=ScenarioConfigurationView::value(config, "coastal_data." + role);
            const auto format = declaration.isObject() ? declaration.toObject().value("format").toString()
                : config.value("bathymetry").toObject().value("format").toString();
            if (role == "topobathymetry") {
                binding.quantity = WorkspaceInputQuantity::BedElevation;
                const auto semantics=declaration.toObject().value("value_semantics").toObject();
                if(declaration.isObject() && (semantics.value("quantity").toString()!=binding.quantityId() ||
                    semantics.value("units").toString()!=binding.units()))
                    return Fail(error,ScenarioAuthoringCoordinator::tr("Terrain requires the explicit bed-elevation quantity in metres."));
                WorkspaceTerrainSource terrain;
                const auto decoder = format == "esri_ascii_grid" ? RasterSource::Format::Asc
                    : format == "hdf5" ? RasterSource::Format::Hdf5
                    : format == "z" ? RasterSource::Format::Z : RasterSource::Format::Auto;
                if (format != "esri_ascii_grid" && format != "hdf5" && format != "z")
                    return Fail(error, ScenarioAuthoringCoordinator::tr("This UI terrain reader does not support the declared format."));
                if (!RasterSource::inspect(path, terrain.metadata, error, options, control, {}, decoder)) return false;
                binding.sourceSha256 = terrain.metadata.sourceSha256; binding.format = terrain.metadata.format;
                terrain.horizontalCrs = ScenarioConfigurationView::value(config, "coastal_data.horizontal_crs").toString();
                terrain.verticalDatum = ScenarioConfigurationView::value(config, "coastal_data.vertical_datum").toString();
                binding.terrain = std::move(terrain);
            } else {
                const auto semantics = ScenarioConfigurationView::value(config, "coastal_data." + role + ".value_semantics").toObject();
                const auto quantity = semantics.value("quantity").toString();
                binding.quantity = role == "roughness" ? WorkspaceInputQuantity::ManningCoefficient
                    : quantity == "impermeable_face_mask" ? WorkspaceInputQuantity::ImpermeableFaceMask
                    : quantity == "fluid_plan_area_porosity" ? WorkspaceInputQuantity::FluidPlanAreaPorosity
                    : WorkspaceInputQuantity::BedElevation;
                if (binding.quantity == WorkspaceInputQuantity::BedElevation)
                    return Fail(error, ScenarioAuthoringCoordinator::tr("Unsupported auxiliary scalar quantity."));
                if(semantics.value("quantity").toString()!=binding.quantityId() || semantics.value("units").toString()!=binding.units())
                    return Fail(error,ScenarioAuthoringCoordinator::tr("Auxiliary quantity/units do not match the typed input role."));
                binding.format = format;
                if (binding.encodedBytes > 16ULL * 1024 * 1024 * 1024)
                    return Fail(error, ScenarioAuthoringCoordinator::tr("Opaque input exceeds the existing 16 GiB input budget."));
                QFile file(path);
                if (!file.open(QIODevice::ReadOnly)) return Fail(error, file.errorString());
                binding.sourceSha256 = LoadIo::HashFile(file, control, "scenario_input_original_sha256");
                if (binding.sourceSha256.isEmpty() || file.size() != before || file.pos() != before)
                    return Fail(error, ScenarioAuthoringCoordinator::tr("Opaque input changed or could not be read completely."));
            }
            const auto expected = slot.value("expected_sha256").toString();
            if ((!expected.isEmpty() && expected != binding.sourceSha256) || QFileInfo(path).size() != before ||
                !ProjectAssetPromotion::validatePath(path,false,error))
                return Fail(error, ScenarioAuthoringCoordinator::tr("Original source identity differs from the pending expected bytes."));
            if (!binding.validate(error)) return false;
            layer.sourcePath = Clean(path); layer.rasterSource = binding;
            output.sourceUpdates.append(layer);
        }
        refs.append({role, layer.id});
        bool replaced = false;
        for (auto& asset : assets) if (asset.layerId == layer.id) {
            asset = {layer.id, layer.sourcePath, *layer.rasterSource}; replaced = true; break;
        }
        if (!replaced) assets.append({layer.id, layer.sourcePath, *layer.rasterSource});
    }
    WorkspaceScenarioDraft draft;
    if (!WorkspaceScenarioDraft::adoptCanonical(envelope.value("scenario_id").toString(), config, refs, assets, draft, error)) return false;
    output.scenario = std::move(draft);
    // An execution root may be a cropped/refined derived grid. The original
    // authoring source and its import interpretation remain distinct lineage.
    const auto domainState=output.model.value("domain_preparation").toObject();
    if(!domainState.isEmpty() && !VerifiedPreparedDomainRelation::hasPreparedPorts(config) &&
        domainState.value("prepared_manifest_path").toString().isEmpty() &&
        accepted.modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty())for(const auto& ref:output.scenario->rasterInputs)
        if(ref.role=="topobathymetry")for(const auto& asset:assets)if(asset.layerId==ref.layerId){
            auto domain=output.model.value("domain_preparation").toObject();
            domain.insert("source_path",asset.sourcePath);
            if(asset.binding.terrain){
                const auto& terrain=*asset.binding.terrain;
                domain.insert("horizontal_crs",terrain.horizontalCrs);domain.insert("vertical_datum",terrain.verticalDatum);
                if(domain.contains("raster_import") || terrain.metadata.importOptions!=RasterImportOptions{})
                    domain.insert("raster_import",terrain.metadata.importOptions.toJson());
            }
            output.model.insert("domain_preparation",domain);break;
        }
    return true;
}
}

struct ScenarioAuthoringCoordinator::ModelParticipant {
    QPointer<QObject> lifetime; CaptureModel capture; ModelGeneration generation; AcceptModel accept;
};
struct ScenarioAuthoringCoordinator::Pending {
    std::shared_ptr<const ProjectAuthoringCapture> capture;
    QJsonObject envelope, model;
    QVector<QPair<QPointer<ScenarioEditor>,quint64>> views;
    QVector<QPair<std::shared_ptr<ModelParticipant>,quint64>> models;
    quint64 epoch = 0;
    ScenarioModelEdit::Terrain terrain = ScenarioModelEdit::Terrain::Independent;
};
struct ScenarioAuthoringCoordinator::WorkerResult {
    std::shared_ptr<const ProjectScenarioCandidate> candidate;
    QString error;
};
struct ScenarioAuthoringCoordinator::WorkerThread final : QThread {
    WorkerResult result;
    std::function<WorkerResult()> work;
    void run() override {
        auto captured=std::move(work);
        try { result=captured(); }
        catch(const std::exception& error) { result.error=QString::fromUtf8(error.what()); }
        catch(...) { result.error=ScenarioAuthoringCoordinator::tr("Scenario worker failed without publishing a candidate."); }
        captured={}; // Release immutable captures on this native worker before TLS teardown.
    }
};
ScenarioAuthoringCoordinator::ScenarioAuthoringCoordinator(Project* project) : QObject(project), project_(project)
{
    setObjectName("scenarioAuthoringCoordinator");
    connect(project, &Project::projectChanged, this, [this] { if (!publishing_) refreshViews(); });
    connect(project, &Project::prepareModelSwitch, this, [this](bool* allowed, QString* error) {
        if (allowed && *allowed) *allowed = settleAndWait(nullptr, error);
    }, Qt::DirectConnection);
    connect(project, &Project::currentModelChanged, this, [this] {
        noteViewEdit();
        acceptViews();
    });
}
ScenarioAuthoringCoordinator::~ScenarioAuthoringCoordinator() { cancel(); }
bool ScenarioAuthoringCoordinator::attachRetirement(ApplicationRetirementCoordinator* owner,
    const RetirementProjectToken& project, QString* error)
{
    if (retirement_) return retirement_==owner && workerOwner_ && workerOwner_->projectOwner()==project_;
    if (!owner || owner->thread()!=thread()) return Fail(error,ScenarioAuthoringCoordinator::tr("An explicit owner-thread retirement registry is required."));
    QSharedPointer<QtThreadRetirementGroup> group;
    if(!QtThreadRetirementGroup::attach(*owner,project,group,error) || group->projectOwner()!=project_)
        return Fail(error,error && !error->isEmpty()?*error:ScenarioAuthoringCoordinator::tr("The native worker owner belongs to another Project."));
    workerOwner_=std::move(group);retirement_=owner;projectToken_=project;return true;
}
ScenarioAuthoringCoordinator* ScenarioAuthoringCoordinator::forProject(Project* project)
{
    if (!project || project->thread() != QThread::currentThread()) return nullptr;
    const auto existing = project->findChild<ScenarioAuthoringCoordinator*>(QStringLiteral("scenarioAuthoringCoordinator"), Qt::FindDirectChildrenOnly);
    return existing ? existing : new ScenarioAuthoringCoordinator(project);
}
QJsonObject ScenarioAuthoringCoordinator::envelope(const WorkspaceDocument& document)
{
    QJsonObject sources;
    if (document.scenarioDraft()) for (const auto& ref : document.scenarioDraft()->rasterInputs)
        for (const auto& asset : document.scenarioAssets()) if (asset.layerId == ref.layerId) sources.insert(ref.role, Slot(asset));
    return {{"scenario_id", document.scenarioDraft() ? document.scenarioDraft()->scenarioId : QString{}},
        {"configuration", document.scenarioDraft() ? document.scenarioDraft()->configuration : QJsonObject{}}, {"sources", sources}};
}
void ScenarioAuthoringCoordinator::attach(ScenarioEditor* editor)
{
    for (const auto& view : views_) if (view == editor) return;
    views_.append(editor); noteViewEdit();
}
void ScenarioAuthoringCoordinator::detach(ScenarioEditor* editor)
{
    for (qsizetype i = views_.size(); i > 0; --i) if (!views_[i-1] || views_[i-1] == editor) views_.removeAt(i-1);
    noteViewEdit();
}
bool ScenarioAuthoringCoordinator::registerModelView(QObject* lifetime, CaptureModel capture, ModelGeneration generation, AcceptModel accept, QString* error)
{
    if (!lifetime || lifetime->thread() != thread() || !capture || !generation || !accept)
        return Fail(error, ScenarioAuthoringCoordinator::tr("A model participant requires owner-thread lifetime and capture/generation/accept callbacks."));
    for (const auto& entry : models_) if (entry->lifetime == lifetime) return Fail(error, ScenarioAuthoringCoordinator::tr("Model participant already registered."));
    models_.append(std::make_shared<ModelParticipant>(ModelParticipant{lifetime,std::move(capture),std::move(generation),std::move(accept)}));
    connect(lifetime,&QObject::destroyed,this,[this,lifetime]{unregisterModelView(lifetime);});
    noteViewEdit(); return true;
}
void ScenarioAuthoringCoordinator::unregisterModelView(QObject* lifetime)
{
    for (qsizetype i = models_.size(); i > 0; --i) if (!models_[i-1]->lifetime || models_[i-1]->lifetime == lifetime) models_.removeAt(i-1);
    noteViewEdit();
}
void ScenarioAuthoringCoordinator::noteViewEdit()
{
    if (viewEpoch_ != std::numeric_limits<quint64>::max()) ++viewEpoch_;
}
bool ScenarioAuthoringCoordinator::collect(Pending& out, QString* error, bool allowTransientModel) const
{
    if (!project_ || thread() != QThread::currentThread()) return Fail(error, ScenarioAuthoringCoordinator::tr("Scenario capture requires the Project owner thread."));
    out.capture = project_->captureScenarioEdit(error); if (!out.capture) return false;
    QVector<ScenarioDraftEdit> edits, modelEdits;
    const auto capturedViews=views_;
    const auto capturedModels=models_;
    for (const auto& view : capturedViews) if (view) {
        QJsonObject base, proposed;
        if (!view->capturePending(base, proposed, error)) return false;
        out.views.append({view,view->editGeneration()});
        if (base != proposed) edits.append({base,proposed});
    }
    for (const auto& participant : capturedModels) if (participant->lifetime) {
        ScenarioModelEdit edit;
        if (!participant->capture(edit,error)) return false;
        if(edit.generation==std::numeric_limits<quint64>::max())return Fail(error,ScenarioAuthoringCoordinator::tr("Model edit generation is exhausted."));
        if (!WorkspaceScenarioJson::Shape(edit.base.domainPreparation,60,error) ||
            !WorkspaceScenarioJson::Shape(edit.proposed.domainPreparation,60,error)) return false;
        const auto base = edit.base.toAuthoringJson(error), proposed = edit.proposed.toAuthoringJson(error);
        if(base.isEmpty() || proposed.isEmpty())return false;
        if (!ModelShape(base,error) || !ModelShape(proposed,error)) return false;
        if (base != proposed) {
            modelEdits.append({base,proposed});
            out.terrain = std::max(out.terrain, edit.terrain);
        }
        out.models.append({participant,edit.generation});
    }
    QStringList conflicts;
    if (!ScenarioDraftMerge::merge(envelope(out.capture->document()), edits, out.envelope, &conflicts, error) ||
        !ScenarioDraftMerge::merge(out.capture->document().modelDraft().toJson(), modelEdits, out.model,
                                  &conflicts, error, ScenarioDraftMerge::Scope::ModelDraft)) {
        if (error && !conflicts.isEmpty()) *error += "\n" + conflicts.join("\n");
        return false;
    }
    const auto config = out.envelope.value("configuration").toObject();
    if (!config.isEmpty()) { const auto invalid=ScenarioDocument::validateStructure(config); if (!invalid.isEmpty()) return Fail(error,invalid); }
    if (!ModelShape(out.model,error)) return false;
    if(!TerrainIntent(out.capture->document(),out.envelope,out.model,error))return false;
    const auto& acceptedDomain = out.capture->document().modelDraft().domainPreparation;
    const auto source = acceptedDomain.value("source_path").toString();
    if (out.terrain == ScenarioModelEdit::Terrain::SourceOrPrepared &&
        !source.isEmpty() && Clean(source) == Clean(project_->bathymetryPath())) {
        out.terrain = ScenarioModelEdit::Terrain::Source;
    }
    if (!ValidateMapTerrain(out.terrain, acceptedDomain,
                            out.model.value("domain_preparation").toObject(), error)) return false;
    ModelDraft typed;
    if(!ModelDraft::fromAuthoringJson(out.model,typed,error))return false;
    if (!allowTransientModel && !typed.validate(error)) return false;
    if(capturedViews!=views_ || capturedModels!=models_)
        return Fail(error,ScenarioAuthoringCoordinator::tr("The pending view set changed during capture; retry without publishing."));
    out.epoch = viewEpoch_;
    return true;
}
bool ScenarioAuthoringCoordinator::validatePending(QString* error) const { Pending pending; return collect(pending,error); }
bool ScenarioAuthoringCoordinator::sameViews(const Pending& pending) const
{
    if (pending.epoch != viewEpoch_ || viewEpoch_ == std::numeric_limits<quint64>::max()) return false;
    for (const auto& pair : pending.views) if (!pair.first || pair.first->editGeneration() != pair.second) return false;
    for (const auto& pair : pending.models) if (!pair.first->lifetime || pair.first->generation() != pair.second) return false;
    return true;
}
void ScenarioAuthoringCoordinator::refreshViews()
{
    if (!project_) return;
    const auto views=views_;const auto models=models_;
    for (const auto& view : views) if (view) view->adoptSharedAccepted(project_->document());
    for (const auto& entry : models) if (entry->lifetime) {
        ScenarioModelEdit edit; QString ignored;
        if (entry->capture(edit,&ignored)) {
            const auto base=edit.base.toAuthoringJson(&ignored),proposed=edit.proposed.toAuthoringJson(&ignored);
            if(!base.isEmpty() && !proposed.isEmpty() && base==proposed)entry->accept(project_->modelDraft());
        }
    }
}
void ScenarioAuthoringCoordinator::acceptViews(const Pending* captured)
{
    if (!project_) return;
    const auto views=views_;const auto models=models_;
    for (const auto& view : views) if (view) {
        bool unchanged=!captured;
        if(captured)for(const auto& pair:captured->views)if(pair.first==view)unchanged=pair.second==view->editGeneration();
        if(unchanged)view->adoptSharedAccepted(project_->document(),true);
    }
    for (const auto& entry : models) if (entry->lifetime) {
        bool unchanged=!captured;
        if(captured)for(const auto& pair:captured->models)if(pair.first==entry)unchanged=pair.second==entry->generation();
        if(unchanged)entry->accept(project_->modelDraft());
    }
}
bool ScenarioAuthoringCoordinator::isBusy() const { return finishing_ || publishing_ || bool(cancellation_); }
bool ScenarioAuthoringCoordinator::hasScenarioIntent() const
{
    if(!project_ || thread()!=QThread::currentThread())return false;
    if(project_->document().scenarioDraft())return true;
    for(const auto& view:views_)if(view && view->document().isLoaded())return true;
    return false;
}
Project* ScenarioAuthoringCoordinator::project() const { return project_; }
void ScenarioAuthoringCoordinator::cancel() { if (cancellation_) cancellation_->store(true); }
ScenarioAuthoringCoordinator::StartResult ScenarioAuthoringCoordinator::settle(QString* error, WorkerTransform transform, AsyncCompletion completed)
{
    if (isBusy()) { Fail(error,ScenarioAuthoringCoordinator::tr("Scenario settlement is already running.")); return StartResult::Rejected; }
    Pending pending;
    if (!collect(pending,error,bool(transform))) return StartResult::Rejected;
    if(project_->authoringRevision()!=pending.capture->revision() || !sameViews(pending)) {
        Fail(error,ScenarioAuthoringCoordinator::tr("Project or views changed during pending capture; no edit was published."));return StartResult::Rejected;
    }
    // Reuse only B's private source-retention proof. Equal locators alone do
    // not manufacture proof after cold-open. A failed pure fastpath falls back
    // to the single worker, with no partial publication or GUI filesystem I/O.
    const auto currentEnvelope = envelope(pending.capture->document());
    const bool unchanged=pending.envelope==currentEnvelope && pending.model==pending.capture->document().modelDraft().toJson();
    if (workerOwner_ && !workerOwner_->isAdmissionOpen()) {
        if (!transform && unchanged) { acceptViews(); if(error)error->clear(); emit settled(true,{}); return StartResult::Completed; }
        Fail(error,ScenarioAuthoringCoordinator::tr("Project authoring is retiring; no edits or source operation can be admitted."));
        return StartResult::Rejected;
    }
    if (!transform && !pending.capture->document().scenarioDraft() && unchanged) {
        acceptViews(); if(error)error->clear(); emit settled(true,{}); return StartResult::Completed;
    }
    bool sameSources = pending.envelope.value("sources") == currentEnvelope.value("sources");
    const auto currentSlots = currentEnvelope.value("sources").toObject();
    for (auto it = currentSlots.constBegin(); it != currentSlots.constEnd(); ++it)
        sameSources = sameSources && !SourceContextChanged(currentEnvelope.value("configuration").toObject(),
            pending.envelope.value("configuration").toObject(),it.key());
    if (!transform && sameSources) {
        auto scenario = pending.capture->document().scenarioDraft();
        const auto config = pending.envelope.value("configuration").toObject();
        if (!config.isEmpty()) {
            if (!scenario) scenario = WorkspaceScenarioDraft{};
            scenario->scenarioId = pending.envelope.value("scenario_id").toString(); scenario->configuration=config;
        } else scenario.reset();
        ModelDraft model; QString fastError;
        if (ModelDraft::fromJson(pending.model,model,&fastError) &&
            (!scenario || scenario->validate(&fastError)) && sameViews(pending)) {
            publishing_=true;
            const bool accepted=project_->applyScenarioValues(scenario,model,&fastError);
            publishing_=false;
            if (accepted) { acceptViews(&pending); if(error)error->clear(); emit settled(true,{}); return StartResult::Completed; }
        }
    }
    if (!retirement_ || !workerOwner_ || !workerOwner_->isAdmissionOpen()) {
        Fail(error,ScenarioAuthoringCoordinator::tr("Source preparation needs an explicit active application retirement owner; no worker was started."));
        return StartResult::Rejected;
    }
    if(operation_==std::numeric_limits<quint64>::max()) { Fail(error,ScenarioAuthoringCoordinator::tr("Scenario operation generation is exhausted."));return StartResult::Rejected; }
    cancellation_=std::make_shared<std::atomic_bool>(false);
    const auto flag=cancellation_; const auto operation=++operation_;
    const auto owner=workerOwner_;
    const auto retainedProject=retirement_->projectOwner(projectToken_);
    if(retainedProject.data()!=project_) {
        cancellation_.reset();Fail(error,ScenarioAuthoringCoordinator::tr("The authoring worker registry lost its exact Project owner."));return StartResult::Rejected;
    }
    auto* worker=new WorkerThread;
    const auto authoringCapture=pending.capture;
    const auto scenarioValues=pending.envelope;
    const auto modelValues=pending.model;
    const auto terrain=pending.terrain;
    worker->work=[authoringCapture,scenarioValues,modelValues,terrain,flag,transform=std::move(transform)] {
        WorkerResult result; LoadControl control; control.cancelled=[flag]{return flag->load();};
        ScenarioAuthoringWorkerValues values; values.model=modelValues;
        if (!ResolveSources(authoringCapture->document(),scenarioValues,values,&result.error,control)) return result;
        if (transform && !transform(authoringCapture->document(),values,&result.error,control)) return result;
        ModelDraft model;
        if (control.isCancelled() || !ModelShape(values.model,&result.error) ||
            !ModelDraft::fromJson(values.model,model,&result.error) ||
            (values.scenario && !values.scenario->validate(&result.error))) return result;
        result.candidate=ProjectScenarioAdmission::prepare(authoringCapture,values.scenario,values.sourceUpdates,model,&result.error,control);
        if (result.candidate && !ValidateMapTerrain(terrain, authoringCapture->document().modelDraft().domainPreparation,
                                                   result.candidate->document().modelDraft().domainPreparation, &result.error))
            result.candidate.reset();
        return result;
    };
    if(!owner->adoptBeforeStart(worker,QtThreadRetirementGroup::Kind::Authoring,[flag]{flag->store(true);},error)) {
        delete worker; cancellation_.reset(); return StartResult::Rejected;
    }
    struct Completion { bool accepted=false,seen=false;QString problem; };
    const auto completion=std::make_shared<Completion>();
    const QPointer<ScenarioAuthoringCoordinator> self(this);
    // Register after startIssued, before any owner publication. The group waits
    // for BOTH delivered QThread::finished and the exact native thread handle.
    connect(worker,&QThread::started,owner.data(),[self,worker,owner,pending,operation,flag,completion] {
        QString error;
        if(!owner->afterNativeExit(worker,[self,worker,owner,pending,operation,flag,completion] {
            completion->seen=true;completion->problem=worker->result.error;
            if(self && operation==self->operation_) {
                if(flag->load())completion->problem=ScenarioAuthoringCoordinator::tr("Scenario settlement cancelled; pending edits were retained.");
                else if(!self->project_ || !self->sameViews(pending))completion->problem=ScenarioAuthoringCoordinator::tr("Pending views changed while preparing sources; no draft was published.");
                else if(worker->result.candidate){
                    self->publishing_=true;
                    completion->accepted=self->project_->applyScenarioEdit(worker->result.candidate,&completion->problem);
                    self->publishing_=false;
                    if(completion->accepted)self->acceptViews(&pending);
                }
            }
            owner->releaseAfterExit(worker);
        },&error)) { completion->problem=error;flag->store(true);owner->releaseAfterExit(worker); }
    },Qt::QueuedConnection);
    connect(worker,&QObject::destroyed,this,[this,operation,completion,retainedProject,completed=std::move(completed)] {
        (void)retainedProject; // Keep the owner alive through terminal callback reentrancy.
        if(operation!=operation_)return;
        if(!completion->seen && completion->problem.isEmpty())completion->problem=ScenarioAuthoringCoordinator::tr("Queued scenario preparation was cancelled before native admission.");
        cancellation_.reset();finishing_=true;
        if(completed)completed(completion->accepted,completion->problem);
        emit settled(completion->accepted,completion->problem); // Observation only; never an operation capability.
        finishing_=false;emit busyChanged(false); // Reopen admission last; no old terminal follows.
    });
    emit busyChanged(true);
    if(!owner->requestStart(worker,&completion->problem)) { flag->store(true);owner->releaseAfterExit(worker); }
    return StartResult::Pending;
}
bool ScenarioAuthoringCoordinator::settleAndWait(QWidget* parent, QString* error, WorkerTransform transform)
{
    QEventLoop loop; QProgressDialog progress(tr("Preparing shared project scenario..."),tr("Cancel"),0,0,parent);
    progress.setWindowModality(Qt::WindowModal); progress.setMinimumDuration(150);
    bool success=false; QString problem;
    const auto cancelled=connect(&progress,&QProgressDialog::canceled,this,&ScenarioAuthoringCoordinator::cancel);
    const auto started=settle(error,std::move(transform),[&](bool ok,const QString& value){success=ok;problem=value;loop.quit();});
    if (started==StartResult::Pending) { progress.setMinimumDuration(0);progress.show();loop.exec(); }
    disconnect(cancelled);
    if (started==StartResult::Completed) return true;
    if (started==StartResult::Rejected) return false;
    if (error) *error=problem;
    return success;
}
bool ScenarioAuthoringCoordinator::importCanonical(const QString& path, QWidget* parent, QString* error)
{
    if (!QDir::isAbsolutePath(path) || !WorkspaceScenarioJson::Text(path,4096,false))
        return Fail(error,ScenarioAuthoringCoordinator::tr("Import requires an explicit absolute RunConfig locator."));
    Pending pending;
    if (!collect(pending,error) || pending.envelope != envelope(pending.capture->document()))
        return Fail(error, error && !error->isEmpty() ? *error :
            ScenarioAuthoringCoordinator::tr("Apply or discard all pending scenario views before explicitly replacing the scenario by import."));
    return settleAndWait(parent,error,[path](const WorkspaceDocument& accepted,ScenarioAuthoringWorkerValues& values,QString* problem,const LoadControl& control) {
        if (control.isCancelled()) return Fail(problem,ScenarioAuthoringCoordinator::tr("Import cancelled."));
        ScenarioDocument imported;
        if (!imported.load(path,problem)) return false;
        values.temporaryLifetime = imported.sourceLifetime();
        auto configuration=ScenarioDocument::resolveInputPaths(imported.configuration(),QFileInfo(path).absolutePath());
        QJsonObject sources;
        const auto inputs=configuration.value("inputs").toArray();
        for (const auto* role : {"topobathymetry","roughness","structures"}) {
            QString locator,sha;
            for (const auto& value : inputs) if (value.toObject().value("role").toString()==QLatin1String(role) ||
                (QLatin1String(role)==QLatin1String("topobathymetry") && value.toObject().value("role").toString()==QLatin1String("bathymetry"))) {
                const auto input=value.toObject();
                if (!locator.isEmpty() && (locator != input.value("path").toString() || sha != input.value("sha256").toString()))
                    return Fail(problem,ScenarioAuthoringCoordinator::tr("Imported raster aliases disagree."));
                locator=input.value("path").toString();sha=input.value("sha256").toString();
            }
            const auto alias=ScenarioConfigurationView::value(configuration,QStringLiteral("coastal_data.%1.asset").arg(role)).toObject();
            if (!alias.value("path").toString().isEmpty()) {
                if (!locator.isEmpty() && (locator != alias.value("path").toString() || sha != alias.value("sha256").toString()))
                    return Fail(problem,ScenarioAuthoringCoordinator::tr("Imported raster aliases disagree."));
                locator=alias.value("path").toString();sha=alias.value("sha256").toString();
            }
            if (!locator.isEmpty()) sources.insert(role,QJsonObject{{"path",locator},{"expected_sha256",sha},{"import_options",RasterImportOptions{}.toJson()}});
        }
        values.sourceUpdates.clear();
        return ResolveSources(accepted,{{"scenario_id",accepted.scenarioDraft()?accepted.scenarioDraft()->scenarioId:
            "scenario-"+QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"configuration",configuration},{"sources",sources}},values,problem,control);
    });
}
