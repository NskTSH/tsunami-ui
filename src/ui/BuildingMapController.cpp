#include "BuildingMapController.h"
#include <limits>
#include <QDir>
#include "BuildingEditor.h"
#include "BuildingMapTools.h"
#include "GridViewerWidget.h"
#include "model/PreparedDomain.h"
#include "model/Project.h"
#include "model/ProjectStorage.h"
#include "solver/PreparedBuildingGeometry.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopedValueRollback>
#include <QTimer>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>
#include <bit>
#include <cmath>
#include <exception>

namespace {
RasterImportOptions AuthoringImport(const Project& project,const QString& displayed)
{
    RasterImportOptions options;const auto& domain=project.modelDraft().domainPreparation;
    const auto source=domain.value("source_path").toString();
    if(!source.isEmpty() && QDir::cleanPath(QDir::fromNativeSeparators(source))==QDir::cleanPath(QDir::fromNativeSeparators(displayed)) && domain.value("raster_import").isObject())
        RasterImportOptions::fromJson(domain.value("raster_import").toObject(),options);
    return options;
}
bool Fail(QString* error, const QString& text) { if (error) *error = text; return false; }
const BuildingModel* Find(const ModelDraft& draft, const QString& id)
{ for (const auto& building : draft.buildings) if (building.id == id) return &building; return nullptr; }

bool SafeReadFile(const QString& path)
{
    const auto absolute = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (path.isEmpty() || !QFileInfo(path).isFile()) return false;
    for (const auto& part : absolute.split('/', Qt::SkipEmptyParts)) {
        const auto lower = part.toCaseFolded();
        if (lower == "secrets" || lower == ".env" || lower.startsWith(".env.") ||
            lower.endsWith(".pfx") || lower.endsWith(".key") || lower.endsWith(".pem")) return false;
    }
    QString current = absolute;
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        const auto parent = info.absolutePath();
        if (parent == current) return true;
        current = parent;
    }
    return false;
}

bool PreparedPreviewBudget(const QString& path, QString* error, const LoadControl& control)
{
    constexpr qint64 maximum = 64LL * 1024 * 1024;
    if (!SafeReadFile(path) || QFileInfo(path).size() > 1024 * 1024)
        return Fail(error, QObject::tr("Prepared terrain preview requires a bounded regular manifest."));
    QFile file(path);
    QByteArray bytes;
    if (!file.open(QIODevice::ReadOnly) || !LoadIo::ReadDocument(file, 1024 * 1024, bytes, control, QStringLiteral("building_context")))
        return Fail(error, QObject::tr("Prepared terrain manifest could not be read or verification was cancelled."));
    const auto manifest = QJsonDocument::fromJson(bytes).object();
    QVector<QJsonObject> artifacts{manifest.value("grid").toObject()};
    if (manifest.value("mesh").isObject()) artifacts.append(manifest.value("mesh").toObject());
    for (const auto& value : manifest.value("hierarchy").toObject().value("levels").toArray()) {
        if (artifacts.size() >= 34) return Fail(error, QObject::tr("Prepared terrain exceeds the preview artifact budget."));
        artifacts.append(value.toObject().value("grid").toObject());
    }
    const auto directory = QFileInfo(path).absoluteDir();
    const auto prefix = QDir::fromNativeSeparators(directory.canonicalPath()) + '/';
#ifdef Q_OS_WIN
    constexpr auto caseSensitivity = Qt::CaseInsensitive;
#else
    constexpr auto caseSensitivity = Qt::CaseSensitive;
#endif
    qint64 total = bytes.size();
    for (const auto& artifact : artifacts) {
        const auto relative = artifact.value("path").toString();
        const auto absolute = QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(directory.filePath(relative)).absoluteFilePath()));
        const QFileInfo info(absolute);
        if (relative.isEmpty() || QDir::isAbsolutePath(relative) || !absolute.startsWith(prefix, caseSensitivity) ||
            !SafeReadFile(absolute) || info.size() < 0 || info.size() > maximum - total)
            return Fail(error, QObject::tr("Prepared terrain exceeds the 64 MiB preview input budget or has unsafe artifacts."));
        total += info.size();
    }
    return true;
}
}

BuildingMapController::BuildingMapController(Project* project, BuildingEditor* editor, GridViewerWidget* viewer, QObject* parent)
    : QObject(parent), project_(project), editor_(editor), viewer_(viewer), tools_(viewer->buildingMapTools())
{
    setObjectName(QStringLiteral("buildingMapController"));
    debounce_ = new QTimer(this); debounce_->setSingleShot(true); debounce_->setInterval(150);
    connect(debounce_, &QTimer::timeout, this, &BuildingMapController::startPreview);
    connect(project, &Project::modelDraftChanged, this, &BuildingMapController::refreshContext);
    connect(project, &Project::projectChanged, this, &BuildingMapController::refreshContext);
    connect(project->gridDataset(), &GridDataset::dataLoaded, this, [this] { verifiedKey_.clear(); refreshContext(); });
    connect(viewer, &GridViewerWidget::terrainContextChanged, this, &BuildingMapController::refreshContext);
    connect(viewer, &GridViewerWidget::prepareBuildingInteractionChange, this, [this](bool* allowed) {
        QString error;
        if (!commitPendingEdits(&error)) { *allowed = false; reject(error); }
    });
    connect(editor, &BuildingEditor::buildingSelectionChanged, this, [this](const QString& id) {
        if (!publishing_ && !hasPendingEdits()) tools_->setSelectedId(id);
    });
    connect(tools_, &BuildingMapTools::buildingSelected, this, [this](const QString& id) {
        QString error;
        if (!editor_ || !editor_->selectBuilding(id, &error)) {
            if (editor_) tools_->setSelectedId(editor_->selectedBuildingId());
            reject(error);
        }
    });
    connect(tools_, &BuildingMapTools::footprintCreated, this, &BuildingMapController::createFootprint);
    connect(tools_, &BuildingMapTools::buildingGeometryChanged, this, &BuildingMapController::changeGeometry);
    connect(tools_, &BuildingMapTools::removeRequested, this, &BuildingMapController::removeBuilding);
    connect(tools_, &BuildingMapTools::interactionChanged, this, [this](bool pending) {
        if (pending && interactionKey_.isEmpty()) interactionKey_ = verifiedKey_;
        if (pending && pendingBuildingId_.isEmpty()) pendingBuildingId_="building-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!pending) pendingBuildingId_.clear();
        if (!pending) interactionKey_.clear();
        emit pendingEditsChanged(pending);
        if (!pending && !publishing_ && !destroying_) { completedKey_.clear(); QTimer::singleShot(0, this, &BuildingMapController::refreshContext); }
    });
    connect(tools_, &BuildingMapTools::validationFailed, this, &BuildingMapController::reject);
    connect(this, &BuildingMapController::statusChanged, viewer, &GridViewerWidget::setBuildingMapStatus);
    tools_->setSelectedId(editor->selectedBuildingId());
    connect(tools_,&BuildingMapTools::interactionDiscarded,this,[this] {
        if(publishing_)return;
        const bool command=commandProposed_.has_value();
        commandBase_.reset();commandProposed_.reset();mutationError_.clear();
        if(command){
            if(authoringGeneration_!=std::numeric_limits<quint64>::max())++authoringGeneration_;
            emit pendingEditsChanged(hasPendingEdits());
        }
    });
    connect(tools_,&BuildingMapTools::proposalEdited,this,[this] {
        if(authoringGeneration_!=std::numeric_limits<quint64>::max())++authoringGeneration_;
        emit pendingEditsChanged(hasPendingEdits());
    });
    refreshContext();
}

BuildingMapController::~BuildingMapController()
{
    destroying_ = true;
    cancelBackgroundWork();
    for (auto& future : jobs_) future.waitForFinished();
}

void BuildingMapController::setStatus(const QString& text)
{ status_ = text; emit statusChanged(text); }
void BuildingMapController::reject(const QString& text)
{ mutationError_ = text; setStatus(text); }
bool BuildingMapController::hasPendingEdits() const { return commandProposed_.has_value() || (tools_ && tools_->hasPendingInteraction()); }
bool BuildingMapController::isPreviewBusy() const { return debounce_->isActive() || !jobs_.isEmpty(); }
void BuildingMapController::cancelPreview()
{
    ++generation_;
    if (cancellation_) cancellation_->store(true);
    debounce_->stop();
    if (tools_) tools_->setPreparedPreview({});
}
void BuildingMapController::cancelBackgroundWork() { cancelPreview(); }
void BuildingMapController::discardPendingEdits()
{ if(authoringGeneration_!=std::numeric_limits<quint64>::max())++authoringGeneration_; commandBase_.reset(); commandProposed_.reset(); if (tools_) tools_->cancelInteraction(); mutationError_.clear(); }

bool BuildingMapController::capture(Request& request, QString* error) const
{
    if (!project_ || !viewer_ || !viewer_->terrainEditingPresentation())
        return Fail(error, tr("Buildings are editable only on visible terrain without result layers or overlays."));
    const auto* grid = project_->gridDataset();
    if (!grid->isLoaded() || !grid->isGeoreferenced() || !std::isfinite(grid->cellSize()) || grid->cellSize() <= 0 ||
        grid->rows() <= 0 || grid->cols() <= 0 || grid->rows() > 1000000 / grid->cols())
        return Fail(error, tr("Building map requires registered terrain of at most 1,000,000 cells."));
    const auto& domain = project_->modelDraft().domainPreparation;
    request.displayedPath = project_->bathymetryPath();
    request.sourcePath = domain.value("source_path").toString();
    request.manifestPath = domain.value("prepared_manifest_path").toString();
    request.crs = domain.value("horizontal_crs").toString().trimmed();
    request.datum = domain.value("vertical_datum").toString().trimmed();
    request.import = grid->rasterImportOptions();
    if (request.displayedPath.isEmpty() || grid->normalizationRecord().isEmpty() ||
        request.import != AuthoringImport(*project_,request.displayedPath))
        return Fail(error, tr("The displayed terrain source or import settings are unresolved. Preview the source raster again."));
    const bool source = !request.sourcePath.isEmpty() && (QDir::cleanPath(QDir::fromNativeSeparators(request.displayedPath))==QDir::cleanPath(QDir::fromNativeSeparators(request.sourcePath)));
    if (!source && request.manifestPath.isEmpty())
        return Fail(error, tr("Declare the displayed source and its metric CRS/datum in Domain Builder, or open its verified prepared root."));
    if (source && (!PreparedBuildingGeometry::metricCrsSupported(request.crs) || request.datum.isEmpty()))
        return Fail(error, tr("Declare the displayed source's supported Cartesian metric CRS and vertical datum in Domain Builder."));
    request.rows = grid->sharedData(); request.rowCount = grid->rows(); request.columns = grid->cols();
    request.x = grid->xllCorner(); request.y = grid->yllCorner(); request.cell = grid->cellSize();
    request.hasNoData = grid->hasNoData(); request.nodata = grid->nodataValue();
    request.draft = project_->modelDraft(); request.fingerprint = request.draft.fingerprint();
    const QJsonObject identity{{"displayed", request.displayedPath}, {"source", request.sourcePath}, {"manifest", request.manifestPath},
        {"crs", request.crs}, {"datum", request.datum}, {"import", request.import.toJson()}, {"normalization", grid->normalizationRecord()},
        {"rows", request.rowCount}, {"columns", request.columns}, {"x", QString::number(request.x, 'g', 17)},
        {"y", QString::number(request.y, 'g', 17)}, {"cell", QString::number(request.cell, 'g', 17)},
        {"storage", QString::number(reinterpret_cast<quintptr>(request.rows.get()), 16)}};
    request.key = QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
    request.verified = request.key == verifiedKey_;
    if (request.verified) { request.crs = verifiedCrs_; request.datum = verifiedDatum_; }
    request.lifetime=project_->sourceLifetime();
    return true;
}

void BuildingMapController::refreshContext()
{
    if (destroying_) return;
    Request request;
    QString error;
    if (!capture(request, &error)) {
        cancelPreview(); verifiedKey_.clear(); completedKey_.clear(); contextReady_ = false;
        if (tools_) { tools_->setContext(nullptr, {}, {}, false, hasPendingEdits()); tools_->setBuildings(project_ ? project_->modelDraft().buildings : QVector<BuildingModel>{}); }
        if (hasPendingEdits()) error += tr(" Pending map geometry is retained; restore its terrain context or Cancel it.");
        setStatus(error); return;
    }
    if (pending_.key == request.key && pending_.fingerprint == request.fingerprint &&
        (debounce_->isActive() || !jobs_.isEmpty() || (completedKey_ == request.key && completedFingerprint_ == request.fingerprint))) return;
    cancelPreview();
    pending_ = std::move(request);
    contextReady_ = pending_.verified && (!hasPendingEdits() || interactionKey_ == pending_.key);
    tools_->setBuildings(project_->modelDraft().buildings);
    if (!hasPendingEdits() && editor_) tools_->setSelectedId(editor_->selectedBuildingId());
    if (contextReady_) tools_->setContext(project_->gridDataset(), pending_.crs, pending_.datum, true, hasPendingEdits());
    else tools_->setContext(nullptr, {}, {}, false, hasPendingEdits());
    setStatus(contextReady_ ? tr("Displayed terrain preview: checking the changed building mapping…") : tr("Verifying displayed terrain source, registration and CRS/datum…"));
    debounce_->start();
}

BuildingMapController::Outcome BuildingMapController::compute(const Request& request, const std::shared_ptr<std::atomic_bool>& cancelled)
try
{
    Outcome outcome;
    const LoadControl control{[cancelled] { return cancelled->load(); }, {}};
    if (control.isCancelled()) return outcome;
    const auto count = static_cast<std::size_t>(request.rowCount) * static_cast<std::size_t>(request.columns);
    std::vector<double> depth(count);
    std::vector<uint8_t> valid(count);
    if (!request.rows || request.rows->size() != static_cast<std::size_t>(request.rowCount)) { outcome.error = tr("Displayed terrain rows changed or are inconsistent."); return outcome; }
    for (int row = 0; row < request.rowCount; ++row) {
        if (control.isCancelled()) return outcome;
        const auto& values = request.rows->at(static_cast<std::size_t>(row));
        if (values.size() != static_cast<std::size_t>(request.columns)) { outcome.error = tr("Displayed terrain is not rectangular."); return outcome; }
        for (int column = 0; column < request.columns; ++column) {
            const auto index = static_cast<std::size_t>(row) * request.columns + column;
            const double value = values[static_cast<std::size_t>(column)];
            if (!std::isfinite(value)) { outcome.error = tr("Displayed terrain contains nonfinite data."); return outcome; }
            depth[index] = value; valid[index] = static_cast<uint8_t>(!request.hasNoData || value != request.nodata);
        }
    }
    outcome.crs = request.crs; outcome.datum = request.datum;
    if (!request.verified) {
        if (!request.sourcePath.isEmpty() && (QDir::cleanPath(QDir::fromNativeSeparators(request.displayedPath))==QDir::cleanPath(QDir::fromNativeSeparators(request.sourcePath)))) {
            NormalizedRaster source;
            if (!RasterSource::read(request.displayedPath, source, &outcome.error, request.import, control, {64ULL * 1024 * 1024, 1000000})) return outcome;
            if (!source.georeferenced || source.rows != request.rowCount || source.columns != request.columns ||
                source.xllCorner != request.x || source.yllCorner != request.y || source.cellSize != request.cell || source.valid.size() != count)
                { outcome.error = tr("Displayed terrain registration differs from the declared source."); return outcome; }
            for (std::size_t index = 0; index < count; ++index) {
                if ((index & 4095U) == 0 && control.isCancelled()) return outcome;
                if (source.valid[index] != valid[index] || (valid[index] && std::bit_cast<quint64>(-source.elevations[index]) != std::bit_cast<quint64>(depth[index])))
                    { outcome.error = tr("Displayed terrain differs from the declared source or its interpretation. Reload source preview."); return outcome; }
            }
        } else {
            if (!PreparedPreviewBudget(request.manifestPath, &outcome.error, control)) return outcome;
            const auto domain = PreparedDomain::load(request.manifestPath, &outcome.error, control);
            if (!domain) return outcome;
            if (!ProjectStorage::sameFilePath(request.displayedPath, domain->gridPath) || domain->rows != request.rowCount ||
                domain->columns != request.columns || domain->xllCorner != request.x || domain->yllCorner != request.y || domain->cellSize != request.cell ||
                (!request.crs.isEmpty() && request.crs != domain->horizontalCrs) || (!request.datum.isEmpty() && request.datum != domain->verticalDatum))
                { outcome.error = tr("Displayed terrain is not the verified prepared root with matching CRS/datum."); return outcome; }
            for (std::size_t index = 0; index < count; ++index) {
                if ((index & 4095U) == 0 && control.isCancelled()) return outcome;
                if (!valid[index] || std::bit_cast<quint64>(-domain->elevations.at(static_cast<qsizetype>(index))) != std::bit_cast<quint64>(depth[index]))
                    { outcome.error = tr("Displayed terrain values differ from the verified prepared root."); return outcome; }
            }
            outcome.crs = domain->horizontalCrs; outcome.datum = domain->verticalDatum;
        }
    }
    if (!PreparedBuildingGeometry::metricCrsSupported(outcome.crs) || outcome.datum.isEmpty()) { outcome.error = tr("The verified terrain lacks a supported metric CRS/datum."); return outcome; }
    outcome.admitted = true;
    if (request.draft.buildings.isEmpty() || control.isCancelled()) return outcome;
    const QByteArray id("displayed-terrain");
    nsktsh_solver_grid_v1 root{};
    root.struct_size = static_cast<uint32_t>(sizeof(root)); root.id = {id.constData(), static_cast<uint64_t>(id.size())}; root.parent_index = -1;
    root.rows = static_cast<uint64_t>(request.rowCount); root.columns = static_cast<uint64_t>(request.columns); root.value_count = count;
    root.xll_corner = request.x; root.yll_corner = request.y; root.spacing_x = root.spacing_y = request.cell;
    root.depth = depth.data(); root.valid = valid.data();
    outcome.geometry = PreparedBuildingGeometry::prepareRoot(request.draft, root, outcome.crs, outcome.datum, true, &outcome.error, control);
    if (outcome.geometry && outcome.geometry->rootBindingSha256() != SolverStructuresRootBindingSha256(root, outcome.crs, outcome.datum, &outcome.error, control)) {
        outcome.geometry.reset(); outcome.error = tr("Mapped preview root identity disagrees with the displayed terrain.");
    }
    return outcome;
}
catch (const std::exception& exception)
{
    Outcome outcome;
    outcome.error = BuildingMapController::tr("Building terrain preview failed: %1").arg(QString::fromUtf8(exception.what()));
    return outcome;
}
catch (...)
{
    Outcome outcome;
    outcome.error = BuildingMapController::tr("Building terrain preview failed unexpectedly.");
    return outcome;
}

void BuildingMapController::startPreview()
{
    if (destroying_) return;
    if (jobs_.size() >= 2) { debounce_->start(); return; }
    Request current;
    QString error;
    if (!capture(current, &error) || current.key != pending_.key || current.fingerprint != pending_.fingerprint) { refreshContext(); return; }
    const auto request = pending_;
    const auto generation = generation_;
    cancellation_ = std::make_shared<std::atomic_bool>(false);
    auto* watcher = new QFutureWatcher<Outcome>(this);
    connect(watcher, &QFutureWatcher<Outcome>::finished, this, [this, watcher, request, generation] {
        const auto outcome = watcher->result(); watcher->deleteLater(); jobs_.remove(generation);
        if (destroying_ || generation != generation_) return;
        Request current;
        QString error;
        if (!capture(current, &error) || current.key != request.key || current.fingerprint != request.fingerprint) { refreshContext(); return; }
        completedKey_ = request.key; completedFingerprint_ = request.fingerprint;
        contextReady_ = outcome.admitted && (!hasPendingEdits() || interactionKey_ == request.key);
        if (!outcome.admitted) {
            verifiedKey_.clear(); tools_->setContext(nullptr, {}, {}, false, hasPendingEdits()); setStatus(outcome.error);
        } else {
            verifiedKey_ = request.key; verifiedCrs_ = outcome.crs; verifiedDatum_ = outcome.datum;
            tools_->setContext(contextReady_ ? project_->gridDataset() : nullptr, outcome.crs, outcome.datum, contextReady_, hasPendingEdits());
            tools_->setBuildings(project_->modelDraft().buildings);
            tools_->setPreparedPreview(contextReady_ ? outcome.geometry : nullptr);
            setStatus(!contextReady_ ? tr("Pending map geometry belongs to another terrain context. It is retained; restore that context or Cancel the edit.") : outcome.error.isEmpty() ? tr("Displayed terrain preview (%1; %2). Source contours and mapped rigid cells apply to this grid; Run checks the final solver root.").arg(outcome.crs, outcome.datum)
                                             : tr("Displayed terrain preview needs attention: %1").arg(outcome.error));
        }
        emit previewFinished(outcome.admitted && outcome.error.isEmpty(), status_);
    });
    const auto future = QtConcurrent::run([request, cancellation = cancellation_] { return compute(request, cancellation); });
    jobs_.insert(generation, future); watcher->setFuture(future);
}

bool BuildingMapController::prepareMutation(QString* error)
{
    bool allowed = true;
    emit prepareModelMutation(&allowed, error);
    if (!allowed || !editor_ || !editor_->commitPendingEdits(error)) return false;
    Request current;
    if (!capture(current, error) || !contextReady_ || current.key != verifiedKey_ ||
        (hasPendingEdits() && interactionKey_ != current.key))
        return Fail(error, tr("The terrain context changed. Verify its source preview before editing buildings."));
    return true;
}

void BuildingMapController::createFootprint(QVector<QPointF> footprint, QString crs, QString datum, double base)
{
    if(sharedCommit_ && project_){
        QString error;
        if(!tools_ || !tools_->hasPendingInteraction())reject(tr("There is no live polygon to apply."));
        else if(!sharedCommit_(&error))reject(error);
        return;
    }
    mutationError_.clear(); QString error;
    if (!prepareMutation(&error) || crs != verifiedCrs_ || datum != verifiedDatum_) { reject(error.isEmpty() ? tr("The drawing's CRS/datum changed.") : error); return; }
    BuildingModel building;
    building.id = QStringLiteral("building-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    building.name = tr("Building %1").arg(project_->modelDraft().buildings.size() + 1);
    building.horizontalCrs = crs; building.verticalDatum = datum; building.footprint = std::move(footprint); building.baseElevation = base;
    building.geometrySource = QStringLiteral("displayed terrain preview; inspect rasterized geometry before calculation");
    const QScopedValueRollback<bool> publishing(publishing_, true);
    if (!editor_->addBuilding(building, &error)) { reject(error); return; }
    tools_->cancelInteraction(); tools_->setSelectedId(building.id); refreshContext();
}

void BuildingMapController::changeGeometry(QString id, BuildingModel original, BuildingModel proposed)
{
    if(sharedCommit_ && project_){
        QString error;
        if(!tools_ || !tools_->hasPendingInteraction())reject(tr("There is no live building geometry to apply."));
        else if(!sharedCommit_(&error))reject(error);
        return;
    }
    mutationError_.clear(); QString error;
    if (!prepareMutation(&error)) { reject(error); return; }
    const auto* current = Find(project_->modelDraft(), id);
    if (!current || *current != original) { reject(tr("Another window or pending form changed this building. Cancel the map edit before retrying.")); return; }
    const QScopedValueRollback<bool> publishing(publishing_, true);
    if (!editor_->updateBuilding(id, proposed, &error)) { reject(error); return; }
    tools_->cancelInteraction(); refreshContext();
}

void BuildingMapController::removeBuilding(QString id, BuildingModel original)
{
    if(sharedCommit_ && project_){
        auto before=project_->modelDraft(),after=before; qsizetype found=-1;
        for(qsizetype i=0;i<after.buildings.size();++i)if(after.buildings[i].id==id && after.buildings[i]==original){found=i;break;}
        QString error;
        if(found<0)reject(tr("Another view changed this building; deletion was not admitted."));
        else{after.buildings.removeAt(found);if(!stageCommand(before,after,&error))reject(error);}
        return;
    }
    mutationError_.clear(); QString error;
    if (!prepareMutation(&error)) { reject(error); return; }
    const auto* current = Find(project_->modelDraft(), id);
    if (!current || *current != original) { reject(tr("The selected building changed. Refresh selection before deleting it.")); return; }
    if (!editor_->removeBuilding(id, &error)) { reject(error); return; }
    tools_->cancelInteraction(); refreshContext();
}

bool BuildingMapController::commitPendingEdits(QString* error)
{
    if (error) error->clear();
    if (!hasPendingEdits()) return true;
    if(sharedCommit_)return sharedCommit_(error);
    mutationError_.clear();
    const bool finished = tools_->mode() == BuildingMapTools::Mode::Draw ? tools_->finishPolygon(error) : tools_->finishDrag(error);
    if (!finished || hasPendingEdits()) return Fail(error, !mutationError_.isEmpty() ? mutationError_ : error && !error->isEmpty() ? *error : tr("Finish or cancel the pending building geometry before continuing."));
    return true;
}


bool BuildingMapController::stageCommand(const ModelDraft& base,const ModelDraft& proposed,QString* error)
{
    if(commandProposed_)return Fail(error,tr("Resolve the earlier pending building map command first."));
    commandBase_=base;commandProposed_=proposed;
    if(authoringGeneration_!=std::numeric_limits<quint64>::max())++authoringGeneration_;
    emit pendingEditsChanged(true);
    return sharedCommit_ && sharedCommit_(error);
}
bool BuildingMapController::capturePendingModel(ModelDraft& base,ModelDraft& proposed,QString* error) const
{
    if(!project_)return Fail(error,tr("The project was closed."));
    base=proposed=project_->modelDraft();
    if(commandBase_ && commandProposed_){
        // A failed earlier command remains an optimistic proposal, not a new
        // accepted baseline. The common merge decides any concurrent conflict.
        base=*commandBase_;proposed=*commandProposed_;return true;
    }
    if(!hasPendingEdits())return true;
    Request current;
    if(!tools_ || !capture(current,error) || !contextReady_ || current.key!=verifiedKey_ || interactionKey_!=current.key)
        return Fail(error,tr("The pending building geometry belongs to a changed terrain context."));
    BuildingModel building;
    if(!tools_->capturePendingBuilding(building,error))return false;
    const auto original=tools_->originalBuilding();
    if(original){
        bool found=false;
        for(auto& item:proposed.buildings)if(item.id==original->id){
            if(item!=*original)return Fail(error,tr("The pending building changed in another view."));
            item=building;found=true;break;
        }
        if(!found)return Fail(error,tr("The pending building was removed in another view."));
    }else{
        if(pendingBuildingId_.isEmpty())return Fail(error,tr("Draw a new polygon against the current source context."));
        building.id=pendingBuildingId_;building.name=tr("Building %1").arg(proposed.buildings.size()+1);
        building.geometrySource="displayed terrain preview; inspect rasterized geometry before calculation";
        proposed.buildings.append(building);
    }
    return true;
}
void BuildingMapController::acceptSharedModel(const ModelDraft& accepted)
{
    const QScopedValueRollback<bool> publishing(publishing_,true);
    const auto drawn=tools_ && tools_->mode()==BuildingMapTools::Mode::Draw ? pendingBuildingId_ : QString{};
    commandBase_.reset();commandProposed_.reset();
    if(tools_)tools_->cancelInteraction();
    if(!drawn.isEmpty() && Find(accepted,drawn) && editor_ && !editor_->hasPendingEdits()) {
        QString ignored;editor_->selectBuilding(drawn,&ignored);
    }
    if(tools_ && editor_)tools_->setSelectedId(editor_->selectedBuildingId());
    mutationError_.clear(); refreshContext();
}
