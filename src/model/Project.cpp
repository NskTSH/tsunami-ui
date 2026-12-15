#include "Project.h"
#include "WorkspaceScenarioJson_p.h"
#include "ProjectNode.h"
#include "QtThreadRetirementGroup.h"
#include "ParameterSet.h"
#include "GridDataset.h"
#include "ResultDataset.h"
#include "io/AsyncPackageLoader.h"

#include <QFile>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QDir>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTimer>
#include <QScopedValueRollback>
#include <QThread>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace {

RasterImportOptions ImportOptions(const WorkspaceDocument& document, const QString& path)
{
    RasterImportOptions options;
    const auto& domain = document.modelDraft().domainPreparation;
    const auto source = domain.value(QStringLiteral("source_path")).toString();
    if (!path.isEmpty() && !source.isEmpty() && ProjectStorage::sameFilePath(path, source) &&
        domain.contains(QStringLiteral("raster_import")))
        RasterImportOptions::fromJson(domain.value(QStringLiteral("raster_import")).toObject(), options);
    return options;
}

QString SafeLayerId(const QString& prefix, const QString& value)
{
    QString result = value;
    result.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")), QStringLiteral("-"));
    result = result.left(96);
    while (result.startsWith('-')) result.remove(0, 1);
    if (result.isEmpty()) result = QStringLiteral("unnamed");
    return prefix + result;
}

QString StableLayerId(const QString& prefix, const QString& value)
{
    QString slug = value;
    slug.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")),
                 QStringLiteral("-"));
    while (slug.startsWith('-')) slug.remove(0, 1);
    if (slug.isEmpty()) slug = QStringLiteral("unnamed");
    const QString digest = QString::fromLatin1(
        QCryptographicHash::hash(value.toUtf8(), QCryptographicHash::Sha256)
            .toHex().left(12));
    const qsizetype maximumSlug = std::max<qsizetype>(
        1, 128 - prefix.size() - digest.size() - 1);
    return prefix + slug.left(maximumSlug) + QLatin1Char('-') + digest;
}

QString CanonicalDataSourcePath(const QString& path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return QDir::cleanPath(
        canonical.isEmpty() ? info.absoluteFilePath() : canonical);
}

QString FrameRequestKey(const QString& canonicalPath, const QString& datasetId)
{
    return canonicalPath + QChar(0) + datasetId;
}

void ApplyObjectLoadTarget(WorkspaceLayerData& layer, const WorkspaceDocument& document,
                           const QString& targetId, const ProjectObjectType type)
{
    if (const auto* existing = document.layer(layer.id)) layer.parentId = existing->parentId;
    if (targetId.isNull()) return;
    // The destination may have been deleted while a worker was reading.
    layer.parentId = document.layer(targetId) && ProjectNode::ContainerType(document, targetId) == type
        ? targetId : QString{};
}

bool RetainProjectSources(const QStringList& paths, ProjectMountLeaseSet& retained, QString* error = nullptr)
{
    ProjectMountLeaseSet acquired;
    QStringList requested;
    for (const auto& path : paths) if (!path.isEmpty()) requested.append(path);
    if (!ProjectMountStore::retainPaths(requested, acquired, error)) return false;
    for (auto& lease : acquired) {
        if (std::none_of(retained.begin(), retained.end(), [&](const auto& existing) {
                return existing->rootDirectory() == lease->rootDirectory();
            })) retained.push_back(std::move(lease));
    }
    return true;
}

} // namespace

Project::Project(QObject* parent)
    : QObject(parent),
      params_(new ParameterSet(this)),
      grid_(new GridDataset(this)),
      results_(new ResultDataset(this))
{
    authoringInstanceId_ = QUuid::createUuid().toString(QUuid::Id128);
    connect(params_, &ParameterSet::parameterChanged, this, [this]() {
        if (restoringHistory_) return;
        const auto snapshot = params_->toSnapshot();
        if (snapshot == document_.parameterSnapshot()) return;
        const WorkspaceDocument previous = document_;
        // Invalid programmatic edits remain visible/dirty and are rejected by
        // Save; only valid snapshots enter the document's undo history.
        if (document_.setParameterSnapshot(snapshot)) recordUndo(previous);
        markDirty();
    });
}

Project::~Project()
{
    // The worker owns staged models, but completion refers to this document.
    // Join before QObject starts destroying the live child models.
    cancelAllResultPackages();
}

void Project::createNew(const QString& name)
{
    advanceAuthoringRevision();
    invalidateRasterSources();
    restoringHistory_ = true;
    const auto presentation = deferLayerPresentation();
    beginSharedDataChange();
    clearResultDatasetCache();
    document_ = WorkspaceDocument();
    document_.setName(name.trimmed().isEmpty() ? QStringLiteral("Untitled") : name.trimmed());
    projectFilePath_.clear();
    sourceRevision_ = {};
    storageMode_ = ProjectStorageMode::ExternalLinks;
    embeddedAssetDirectory_.clear();
    sourceLifetime_.clear();
    scenarioRetainedSources_.reset();
    parametersAvailable_ = true;
    parameterLoadWarning_.clear();
    bathymetryLoadWarning_.clear();
    params_->applySnapshot(document_.parameterSnapshot());
    grid_->clear();
    restoringHistory_ = false;
    clearHistory();
    setDirty(false);
    emit layersChanged();
    emit projectChanged();
    finishSharedDataChange();
    emit modelDraftChanged();
}

bool Project::loadProject(const QString& path, QString* error, const bool deferBathymetry)
{
    if (error) error->clear();
    ProjectStorageDocument storage;
    if (!ProjectStorage::read(path, storage, error)) return false;
    return adoptProjectStorage(path, std::move(storage), error, deferBathymetry);
}

bool Project::adoptProjectStorage(const QString& path, ProjectStorageDocument storage,
                                 QString* error, const bool deferBathymetry)
{
    if (error) error->clear();
    if (QThread::currentThread() != thread()) {
        if (error) *error = QStringLiteral("Project publication requires its owner thread.");
        return false;
    }
    WorkspaceDocument candidate = std::move(storage.document);
    if (!candidate.validate(error)) return false;
    const auto execution = candidate.execution();

    ParameterSet candidateParameters;
    QString parameterWarning;
    bool parametersAvailable = true;
    if (candidate.hasParameterSnapshot()) {
        if (!candidateParameters.applySnapshot(candidate.parameterSnapshot(), error)) return false;
    } else if (!execution.parameterFile.isEmpty()) {
        QString inputError;
        if (!candidateParameters.loadFromFile(execution.parameterFile, &inputError)) {
            parametersAvailable = false;
            parameterWarning = tr("Parameters could not be loaded from %1: %2. "
                                  "Repair the parameter file before saving or running this project.")
                .arg(execution.parameterFile, inputError);
        }
    }
    if (parametersAvailable &&
        !candidate.setParameterSnapshot(candidateParameters.toSnapshot(), error)) return false;

    GridDataset candidateGrid;
    QString bathymetryWarning;
    if (!execution.bathymetryFile.isEmpty() && !deferBathymetry) {
        QString inputError;
        const bool loaded = candidateGrid.loadFile(execution.bathymetryFile, &inputError, {},
            ImportOptions(candidate, execution.bathymetryFile));
        if (!loaded) {
            bathymetryWarning = tr("Bathymetry could not be loaded from %1: %2. Select a replacement file.")
                .arg(execution.bathymetryFile, inputError);
        }
    } else if (!execution.bathymetryFile.isEmpty()) {
        bathymetryWarning = tr("Bathymetry has not finished loading: %1.")
            .arg(execution.bathymetryFile);
    }

    advanceAuthoringRevision();
    // Publish together only after the document and parameter snapshot are valid.
    // Missing external inputs remain explicit repairable dependencies, not stale data.
    invalidateRasterSources();
    restoringHistory_ = true;
    const auto presentation = deferLayerPresentation();
    beginSharedDataChange();
    clearResultDatasetCache();
    document_ = std::move(candidate);
    projectFilePath_ = QFileInfo(path).absoluteFilePath();
    sourceRevision_ = std::move(storage.revision);
    storageMode_ = storage.mode;
    embeddedAssetDirectory_ = std::move(storage.assetDirectory);
    sourceLifetime_ = std::move(storage.sourceLifetime);
    scenarioRetainedSources_.reset();
    parametersAvailable_ = parametersAvailable;
    parameterLoadWarning_ = parameterWarning;
    bathymetryLoadWarning_ = bathymetryWarning;
    params_->applySnapshot(candidateParameters.toSnapshot());
    if (candidateGrid.isLoaded()) grid_->applyParsedData(candidateGrid.takeParsedData());
    else grid_->clear();
    restoringHistory_ = false;
    clearHistory();
    // Result packages are admitted on first visible-layer use. This keeps
    // project opening bounded by the document and input grids while preserving
    // one verified cache shared by every window.

    setDirty(storage.migratedLegacy);
    emit layersChanged();
    emit projectChanged();
    finishSharedDataChange();
    emit modelDraftChanged();
    return true;
}

bool Project::saveProject(const QString& path, QString* error)
{
    return saveProject(path, storageMode_, error);
}

bool Project::adoptProjectDraft(ProjectStorageDocument storage, QString* error,
                                const bool deferBathymetry)
{
    if (!adoptProjectStorage({}, std::move(storage), error, deferBathymetry)) return false;
    advanceAuthoringRevision();
    projectFilePath_.clear();
    sourceRevision_ = {};
    setDirty(true);
    emit projectChanged();
    return true;
}

bool Project::captureProjectSave(WorkspaceDocument& snapshot, QString* error, bool* cancelled)
{
    if (error) error->clear();
    if (cancelled) *cancelled = false;
    if (QThread::currentThread() != thread()) {
        if (error) *error = QStringLiteral("Project save capture requires its owner thread.");
        return false;
    }
    if (!parametersAvailable_) {
        if (error) *error = parameterLoadWarning_;
        return false;
    }
    bool allowed = true;
    emit prepareProjectSave(&allowed);
    if (!allowed) {
        if (cancelled) *cancelled = true;
        if (error) *error = QStringLiteral("Project saving cancelled before snapshot capture.");
        return false;
    }
    if (!parametersAvailable_) {
        if (error) *error = parameterLoadWarning_;
        return false;
    }
    emit aboutToSave();
    WorkspaceDocument candidate = document_;
    if (!candidate.setParameterSnapshot(params_->toSnapshot(), error) || !candidate.validate(error)) return false;
    snapshot = std::move(candidate);
    return true;
}

bool Project::saveProject(const QString& path, const ProjectStorageMode mode,
                         QString* error, const LoadControl& control)
{
    WorkspaceDocument snapshot;
    if (!captureProjectSave(snapshot, error)) return false;
    const QString destination = path.trimmed().isEmpty() ? projectFilePath_ : path;
    if (destination.isEmpty()) {
        if (error) *error = QStringLiteral("project has no destination path");
        return false;
    }
    ProjectStoragePlan plan;
    const bool sameDestination = ProjectStorage::sameFilePath(destination, projectFilePath_);
    if (sameDestination && !sourceRevision_.isValid()) {
        if (error) *error = QStringLiteral("Project source revision is unavailable. Reopen it or choose another filename.");
        return false;
    }
    const ProjectFileRevision expected = sameDestination ? sourceRevision_ : ProjectFileRevision{};
    ProjectFileRevision written;
    if (!ProjectStorage::prepare(snapshot, projectFilePath_, destination, mode, plan, error, control) ||
        !ProjectStorage::write(plan, destination, error, control, expected, &written)) return false;
    return publishProjectSave(snapshot, destination, mode, error, written, &plan.publishedDocument);
}

bool Project::publishProjectSave(const WorkspaceDocument& snapshot, const QString& destination,
                                const ProjectStorageMode mode, QString* error,
                                const ProjectFileRevision& writtenRevision,
                                const WorkspaceDocument* publishedDocument)
{
    if (error) error->clear();
    if (QThread::currentThread() != thread()) {
        if (error) *error = QStringLiteral("Project save publication requires its owner thread.");
        return false;
    }
    const QFileInfo saved(destination);
    if (!saved.isFile() || saved.isSymLink()) {
        if (error) *error = QStringLiteral("Saved project is no longer available.");
        return false;
    }
    ProjectFileRevision revision = writtenRevision;
    if (!revision.isValid()) {
        if (error) *error = QStringLiteral("Publishing a project save requires the exact revision returned by its writer.");
        return false;
    }
    if (!ProjectStorage::sameFilePath(revision.path, destination)) {
        if (error) *error = QStringLiteral("Saved project revision belongs to another destination.");
        return false;
    }
    // Worker I/O may overlap a queued completion or an edit in another view.
    // Publish the destination without discarding edits newer than the snapshot.
    WorkspaceDocument current = document_;
    const bool same = current.setParameterSnapshot(params_->toSnapshot()) &&
        current.encode() == snapshot.encode();
    if (publishedDocument && !publishedDocument->validate(error)) return false;
    if (same) {
        const auto& replacement = publishedDocument ? *publishedDocument : snapshot;
        const auto encoded = replacement.encode(error);
        if (encoded.isEmpty()) return false;
        if (document_.encode() != encoded) advanceAuthoringRevision();
        document_ = replacement;
    }
    // Save As changes relative-locator context even if JSON values are equal.
    // Disk revision itself is not authoring state and never enters Undo.
    if (projectFilePath_ != QFileInfo(destination).absoluteFilePath()) advanceAuthoringRevision();
    projectFilePath_ = QFileInfo(destination).absoluteFilePath();
    sourceRevision_ = std::move(revision);
    storageMode_ = mode;
    setDirty(!same);
    emit projectChanged();
    emit modelDraftChanged();
    return true;
}

QStringList Project::loadWarnings() const
{
    QStringList warnings;
    if (!parameterLoadWarning_.isEmpty()) warnings.push_back(parameterLoadWarning_);
    if (!bathymetryLoadWarning_.isEmpty()) warnings.push_back(bathymetryLoadWarning_);
    return warnings;
}

void Project::setName(const QString& value)
{
    const QString normalized = value.trimmed();
    if (normalized.isEmpty() || normalized == document_.name()) return;
    const WorkspaceDocument previous = document_;
    document_.setName(normalized);
    recordUndo(previous);
    markDirty();
}

void Project::synchronizeLegacyLayer(const QString& id, const WorkspaceLayerKind kind,
                                     const QString& name, const QString& path,
                                     const QString& datasetId, const QString& objectTarget)
{
    if (path.isEmpty()) {
        if (document_.layer(id)) document_.removeLayer(id);
        return;
    }
    WorkspaceLayerData layer;
    layer.id = id;
    layer.kind = kind;
    layer.name = name;
    layer.sourcePath = path;
    layer.datasetId = datasetId;
    ApplyObjectLoadTarget(layer, document_, objectTarget, ProjectNode::ObjectType(layer, document_));
    document_.upsertLayer(layer);
}

void Project::setParFilePath(const QString& path)
{
    QString sourceError;
    if (!RetainProjectSources({path}, sourceLifetime_, &sourceError)) {
        parameterLoadWarning_ = sourceError;
        emit projectChanged();
        return;
    }
    const bool repaired = !parametersAvailable_ || !parameterLoadWarning_.isEmpty();
    parametersAvailable_ = true;
    parameterLoadWarning_.clear();
    if (document_.execution().parameterFile == path && !repaired) {
        if (!objectLoadTarget_.isNull())
            moveObjects({QStringLiteral("parameters")}, objectLoadTarget_);
        return;
    }
    clearHistory();
    document_.execution().parameterFile = path;
    synchronizeLegacyLayer(
        QStringLiteral("parameters"), WorkspaceLayerKind::Parameters,
        QStringLiteral("Parameters"), path, {}, objectLoadTarget_);
    emit layersChanged();
    markDirty();
}

void Project::setBathymetryPath(const QString& path)
{
    if (document_.scenarioDraft()) {
        bathymetryLoadWarning_ = tr("Shared scenario sources require a retained compound authoring transaction.");
        emit projectChanged();
        return;
    }
    QString sourceError;
    if (!RetainProjectSources({path}, sourceLifetime_, &sourceError)) {
        bathymetryLoadWarning_ = sourceError;
        emit projectChanged();
        return;
    }
    const bool repaired = !bathymetryLoadWarning_.isEmpty();
    bathymetryLoadWarning_.clear();
    if (document_.execution().bathymetryFile == path) {
        if (repaired) emit projectChanged();
        return;
    }
    invalidateRasterSources();
    clearHistory();
    document_.execution().bathymetryFile = path;
    synchronizeLegacyLayer(
        QStringLiteral("bathymetry"), WorkspaceLayerKind::Bathymetry,
        QStringLiteral("Bathymetry"), path);
    emit layersChanged();
    markDirty();
}

Project::GridPublicationToken Project::commitGridParameterPath(const QString& path,
    const GridPublicationToken& token, QString* error)
{
    const auto reject = [error] { if (error) *error = tr("Parameter publication was superseded by another project operation."); return GridPublicationToken{}; };
    if (error) error->clear();
    if (!isCurrentGridPublication(token)) return reject();
    auto retained = sourceLifetime_;
    if (!RetainProjectSources({path}, retained, error)) return {};
    if (!isCurrentGridPublication(token)) return reject();
    const bool repaired = !parametersAvailable_ || !parameterLoadWarning_.isEmpty();
    if (document_.execution().parameterFile == path && !repaired) return token;
    if (token.authoringRevision_ == std::numeric_limits<quint64>::max()) return reject();
    auto expected = token;
    clearHistory();
    if (!isCurrentGridPublication(token)) return reject();
    sourceLifetime_ = std::move(retained);
    parametersAvailable_ = true; parameterLoadWarning_.clear();
    document_.execution().parameterFile = path;
    synchronizeLegacyLayer(QStringLiteral("parameters"), WorkspaceLayerKind::Parameters,
        QStringLiteral("Parameters"), path);
    emit layersChanged();
    if (!isCurrentGridPublication(token)) return reject();
    advanceAuthoringRevision();
    ++expected.authoringRevision_;
    setDirty(true);
    if (!isCurrentGridPublication(expected)) return reject();
    emit projectChanged();
    return isCurrentGridPublication(expected) ? expected : GridPublicationToken{};
}

Project::GridPublicationToken Project::commitGridSourcePath(const QString& path,
    const GridPublicationToken& token, QString* error)
{
    const auto reject = [error](const QString& reason) {
        if (error) *error = reason;
        return GridPublicationToken{};
    };
    if (error) error->clear();
    if (!isCurrentGridPublication(token) || document_.scenarioDraft() ||
        token.authoringRevision_ == std::numeric_limits<quint64>::max())
        return reject(tr("Terrain publication was superseded or needs a shared authoring transaction."));
    // Preserve the existing legacy retention boundary. This is not a claim
    // that its owner-thread metadata I/O has been removed by retirement.
    auto retained = sourceLifetime_;
    if (!RetainProjectSources({path}, retained, error)) return {};
    if (!isCurrentGridPublication(token)) return reject(tr("Terrain publication changed during source retention."));
    auto expected = token;
    const QString objectTarget = gridObjectTargetGeneration_ == token.gridGeneration_
        ? std::exchange(gridObjectTarget_, QString{}) : QString{};
    const bool changed = document_.execution().bathymetryFile != path;
    const bool repaired = !bathymetryLoadWarning_.isEmpty();
    if (changed) {
        if (expected.gridGeneration_ == std::numeric_limits<quint64>::max() ||
            (expected.runtime_ && expected.sourceGeneration_ == std::numeric_limits<quint64>::max()))
            return reject(tr("The terrain publication counter is exhausted. Reopen the project."));
        ++expected.gridGeneration_;
        if (expected.runtime_) ++expected.sourceGeneration_;
        invalidateRasterSources();
        if (!isCurrentGridPublication(expected)) return reject(tr("Terrain publication was superseded during its expected source transition."));
        clearHistory();
        if (!isCurrentGridPublication(expected)) return reject(tr("Terrain publication was superseded by a history receiver."));
    }
    sourceLifetime_ = std::move(retained);
    bathymetryLoadWarning_.clear();
    if (!changed) {
        if (!objectTarget.isNull()) moveObjects({QStringLiteral("bathymetry")}, objectTarget);
        if (repaired) emit projectChanged();
        return isCurrentGridPublication(expected) ? expected : GridPublicationToken{};
    }
    document_.execution().bathymetryFile = path;
    synchronizeLegacyLayer(QStringLiteral("bathymetry"), WorkspaceLayerKind::Bathymetry,
        QStringLiteral("Bathymetry"), path, {}, objectTarget);
    emit layersChanged();
    if (!isCurrentGridPublication(expected)) return reject(tr("Terrain publication was superseded by a layer receiver."));
    advanceAuthoringRevision();
    ++expected.authoringRevision_;
    setDirty(true);
    if (!isCurrentGridPublication(expected)) return reject(tr("Terrain publication was superseded by a dirty-state receiver."));
    emit projectChanged();
    return isCurrentGridPublication(expected) ? expected : GridPublicationToken{};
}

quint64 Project::beginGridLoad()
{
    invalidateRasterSources();
    gridObjectTarget_ = objectLoadTarget_;
    gridObjectTargetGeneration_ = gridLoadGeneration_;
    return gridLoadGenerationExhausted_ ? 0 : gridLoadGeneration_;
}

void Project::setResultDirectory(const QString& path)
{
    QString sourceError;
    if (!RetainProjectSources({path}, sourceLifetime_, &sourceError)) {
        resultPackageErrors_.insert(CanonicalDataSourcePath(path), sourceError);
        emit resultPackageFinished(path, false, sourceError);
        return;
    }
    if (document_.execution().resultDirectory == path) {
        registerCurrentResultDataset(path);
        return;
    }
    clearHistory();
    document_.execution().resultDirectory = path;
    synchronizeLegacyLayer(
        QStringLiteral("result-current"), WorkspaceLayerKind::ResultField,
        QStringLiteral("Current result"), path, QStringLiteral("state_eta_max"));
    registerCurrentResultDataset(path);
    emit layersChanged();
    markDirty();
}

void Project::setSimulatorPath(const QString& path)
{
    if (document_.execution().simulatorExecutable == path) return;
    clearHistory();
    document_.execution().simulatorExecutable = path;
    markDirty();
}

QString Project::addView(const QString& preferredId, const QString& name)
{
    // An undoable edit: the window follows its view back and forth, and the
    // edits made before stay undoable.
    const WorkspaceDocument previous = document_;
    const QString id = document_.addView(preferredId, name);
    if (!id.isEmpty()) {
        recordUndo(previous);
        markDirty();
        emit viewChanged(id);
    }
    return id;
}

bool Project::removeView(const QString& id, QString* error)
{
    const WorkspaceDocument previous = document_;
    if (!document_.removeView(id, error)) return false;
    recordUndo(previous);
    markDirty();
    emit viewChanged(id);
    return true;
}

bool Project::setViewLayout(const QString& id, const QByteArray& geometry,
                            const QByteArray& windowState,
                            const WorkspaceCameraState& camera, QString* error)
{
    const WorkspaceViewState* current = document_.view(id);
    if (current && current->geometry == geometry && current->windowState == windowState &&
        current->camera.centerX == camera.centerX &&
        current->camera.centerY == camera.centerY && current->camera.zoom == camera.zoom &&
        current->camera.synchronized == camera.synchronized &&
        current->camera.synchronizationGroup == camera.synchronizationGroup) {
        return true;
    }
    if (!document_.setViewLayout(id, geometry, windowState, camera, error)) return false;
    markDirty();
    emit viewChanged(id);
    return true;
}

bool Project::moveLayerInView(const QString& viewId, const QString& layerId,
                              const int destinationIndex, QString* error)
{
    const WorkspaceDocument previous = document_;
    if (!document_.moveLayerInView(viewId, layerId, destinationIndex, error)) return false;
    recordUndo(previous);
    markDirty();
    emit viewChanged(viewId);
    return true;
}

bool Project::setLayerOrderInView(const QString& viewId, const QStringList& order, QString* error)
{
    const WorkspaceDocument previous = document_;
    if (!document_.setLayerOrderInView(viewId, order, error)) return false;
    const auto* before = previous.view(viewId);
    const auto* after = document_.view(viewId);
    bool same = before && after && before->layers.size() == after->layers.size();
    for (qsizetype index = 0; same && index < after->layers.size(); ++index)
        same = before->layers.at(index).layerId == after->layers.at(index).layerId;
    if (same) return true;
    recordUndo(previous);
    markDirty();
    emit viewChanged(viewId);
    return true;
}

bool Project::showObjectsInView(const QString& viewId, const QStringList& ids, const bool visible,
                                const ShowObjects& options, QString* error)
{
    const WorkspaceViewState* view = document_.view(viewId);
    if (!view) {
        if (error) *error = QStringLiteral("Unknown map window %1.").arg(viewId);
        return false;
    }
    const auto isResult = [](const WorkspaceLayerData* layer) {
        return layer && (layer->kind == WorkspaceLayerKind::ResultField || layer->kind == WorkspaceLayerKind::TimeFrame);
    };
    const auto shownNow = [view](const QString& id) {
        return std::any_of(view->layers.cbegin(), view->layers.cend(),
            [&id](const WorkspaceLayerState& state) { return state.layerId == id && state.visible; });
    };
    // A folder stands for its objects, while a package stands for its fields.
    QStringList targets;
    std::function<QStringList(const WorkspaceLayerData&, bool)> collect =
        [&](const WorkspaceLayerData& layer, const bool insideFolder) -> QStringList {
        if (layer.kind != WorkspaceLayerKind::Group) {
            QStringList parts{layer.id};
            if (insideFolder && layer.kind == WorkspaceLayerKind::Bathymetry &&
                document_.layer(WorkspaceDocument::ShorelineLayerId))
                parts.append(WorkspaceDocument::ShorelineLayerId);
            if (insideFolder && layer.kind == WorkspaceLayerKind::Parameters)
                for (const auto& derived : {WorkspaceDocument::SourcesLayerId, WorkspaceDocument::ComputationMaskLayerId,
                                            WorkspaceDocument::ComputationalGridLayerId})
                    if (document_.layer(derived)) parts.append(derived);
            return parts;
        }
        QStringList parts;
        const bool folder = layer.isObjectFolder();
        for (const WorkspaceLayerData& child : document_.layers())
            if (child.parentId == layer.id) parts.append(collect(child, folder || insideFolder));
        // A result package switched on shows its first field when none is shown.
        if (visible && !folder && !parts.isEmpty() &&
            std::all_of(parts.cbegin(), parts.cend(), [&](const QString& part) { return isResult(document_.layer(part)); }) &&
            std::none_of(parts.cbegin(), parts.cend(), shownNow))
            return {parts.front()};
        return parts;
    };
    for (const QString& id : ids)
        if (const auto* layer = document_.layer(id)) targets.append(collect(*layer, false));
    targets.removeDuplicates();
    if (targets.isEmpty()) return true;
    // A map shows one computational mesh: showing a part of one hides the parts of the others.
    const auto overlayKey = [this](const QString& id) {
        const auto* layer = document_.layer(id);
        return layer && layer->kind == WorkspaceLayerKind::MapOverlay && MapOverlayRole::IsHybrid(layer->datasetId)
            ? QFileInfo(layer->sourcePath).absoluteFilePath() : QString{};
    };
    QString shownOverlay;
    if (visible) {
        for (const QString& id : std::as_const(targets)) {
            const QString key = overlayKey(id);
            if (key.isEmpty()) continue;
            if (shownOverlay.isEmpty() || shownNow(id)) shownOverlay = key;
            if (shownNow(id)) break;
        }
        targets.removeIf([&](const QString& id) {
            const QString key = overlayKey(id);
            return !key.isEmpty() && key != shownOverlay;
        });
    }
    WorkspaceDocument candidate = document_;
    QStringList changedViews{viewId};
    for (const WorkspaceLayerState& state : view->layers) {
        bool wanted = state.visible;
        if (targets.contains(state.layerId)) wanted = visible;
        else if (!shownOverlay.isEmpty() && state.visible) {
            const QString key = overlayKey(state.layerId);
            if (!key.isEmpty() && key != shownOverlay) wanted = false;
        }
        if (wanted == state.visible) continue;
        WorkspaceLayerState value = state;
        value.visible = wanted;
        if (!candidate.setLayerState(viewId, value, error)) return false;
        const auto* source = candidate.view(viewId);
        if (source && source->resultSelection.layerId == state.layerId &&
            !applyLegendSynchronization(candidate, viewId, changedViews, error)) return false;
    }
    // Drawn right above (or below) the anchor, in the order given.
    if (visible && !options.anchorLayerId.isEmpty() && !targets.contains(options.anchorLayerId)) {
        QStringList order;
        for (const WorkspaceLayerState& state : candidate.view(viewId)->layers)
            if (!targets.contains(state.layerId)) order.push_back(state.layerId);
        const qsizetype anchor = order.indexOf(options.anchorLayerId);
        if (anchor >= 0) {
            qsizetype at = options.aboveAnchor ? anchor + 1 : anchor;
            for (const WorkspaceLayerState& state : view->layers)
                if (targets.contains(state.layerId)) order.insert(at++, state.layerId);
            if (!candidate.setLayerOrderInView(viewId, order, error)) return false;
        }
    }
    if (visible && options.selectResult) {
        for (const QString& id : std::as_const(targets)) {
            const WorkspaceLayerData* layer = document_.layer(id);
            if (!isResult(layer)) continue;
            WorkspaceResultSelection selection;
            selection.layerId = layer->id;
            selection.datasetId = layer->datasetId;
            if (!candidate.setResultSelection(viewId, selection, error) ||
                !applyResultTimeSynchronization(candidate, viewId, changedViews, error) ||
                !applyLegendSynchronization(candidate, viewId, changedViews, error)) return false;
            break;
        }
    }
    changedViews.removeDuplicates();
    publishViewEdit(std::move(candidate), changedViews);
    return true;
}

int Project::applyCommonScale(const QString& viewId, const QString& layerId, QString* error,
                              std::pair<double, double>* range)
{
    const auto fail = [error](const QString& message) {
        if (error) *error = message;
        return 0;
    };
    const WorkspaceViewState* sourceView = document_.view(viewId);
    const WorkspaceLayerData* sourceLayer = document_.layer(layerId);
    if (!sourceView || !sourceLayer) return fail(tr("The layer or the map window does not exist."));
    // The frame a view shows of a field: its selected frame, or the field itself.
    const auto shownId = [](const WorkspaceViewState& view, const WorkspaceLayerData& layer) {
        return view.resultSelection.layerId == layer.id && !view.resultSelection.datasetId.isEmpty()
            ? view.resultSelection.datasetId : layer.datasetId;
    };
    const auto metadataOf = [this, &shownId](const WorkspaceViewState& view, const WorkspaceLayerData& layer) {
        ResultDataset* dataset = cachedResultDatasetForPath(layer.sourcePath);
        return dataset ? dataset->datasetMetadata(shownId(view, layer)) : std::nullopt;
    };
    const auto source = metadataOf(*sourceView, *sourceLayer);
    if (!source) return fail(tr("The field is not loaded yet."));
    const auto sourceState = std::find_if(sourceView->layers.cbegin(), sourceView->layers.cend(),
        [&layerId](const WorkspaceLayerState& state) { return state.layerId == layerId; });
    if (sourceState == sourceView->layers.cend()) return fail(tr("The layer is not in this map window."));

    struct Target { QString viewId; WorkspaceLayerState state; };
    QVector<Target> targets;
    double low = std::numeric_limits<double>::infinity();
    double high = -std::numeric_limits<double>::infinity();
    for (const WorkspaceViewState& view : document_.views()) {
        for (const WorkspaceLayerState& state : view.layers) {
            const WorkspaceLayerData* layer = document_.layer(state.layerId);
            const bool shownField = layer && (state.visible || (view.id == viewId && layer->id == layerId)) &&
                (layer->kind == WorkspaceLayerKind::ResultField || layer->kind == WorkspaceLayerKind::TimeFrame);
            if (!shownField) continue;
            const auto metadata = metadataOf(view, *layer);
            if (!metadata || metadata->datasetType != source->datasetType || metadata->units != source->units) continue;
            if (const auto frame = cachedResultFrame(layer->sourcePath, shownId(view, *layer))) {
                if (std::isfinite(frame->minVal)) low = std::min(low, frame->minVal);
                if (std::isfinite(frame->maxVal)) high = std::max(high, frame->maxVal);
            }
            targets.push_back({view.id, state});
        }
    }
    if (targets.size() < 2) return fail(tr("No other map window shows this quantity."));
    if (!(low < high)) return fail(tr("The fields of this quantity are not loaded yet."));
    WorkspaceDocument candidate = document_;
    QStringList changedViews;
    for (Target& target : targets) {
        target.state.palette = sourceState->palette;
        target.state.rangeMinimum = low;
        target.state.rangeMaximum = high;
        if (!candidate.setLayerState(target.viewId, target.state, error)) return 0;
        changedViews.append(target.viewId);
    }
    changedViews.removeDuplicates();
    publishViewEdit(std::move(candidate), changedViews);
    if (range) *range = {low, high};
    return static_cast<int>(targets.size());
}

bool Project::setLayerState(const QString& viewId,
                            const WorkspaceLayerState& state,
                            QString* error)
{
    WorkspaceDocument candidate = document_;
    if (!candidate.setLayerState(viewId, state, error)) return false;
    QStringList changedViews{viewId};
    const auto* source = candidate.view(viewId);
    if (source && source->resultSelection.layerId == state.layerId &&
        !applyLegendSynchronization(candidate, viewId, changedViews, error)) return false;
    publishViewEdit(std::move(candidate), changedViews);
    return true;
}

bool Project::setLayerStates(const QString& viewId, const QVector<WorkspaceLayerState>& states, QString* error)
{
    WorkspaceDocument candidate = document_;
    QStringList changedViews{viewId};
    for (const WorkspaceLayerState& state : states) {
        if (!candidate.setLayerState(viewId, state, error)) return false;
        const auto* source = candidate.view(viewId);
        if (source && source->resultSelection.layerId == state.layerId &&
            !applyLegendSynchronization(candidate, viewId, changedViews, error)) return false;
    }
    if (states.isEmpty()) return true;
    changedViews.removeDuplicates();
    publishViewEdit(std::move(candidate), changedViews);
    return true;
}

bool Project::setResultSelection(
    const QString& viewId, const WorkspaceResultSelection& selection, QString* error)
{
    const WorkspaceViewState* current = document_.view(viewId);
    if (current && current->resultSelection.layerId == selection.layerId &&
        current->resultSelection.datasetId == selection.datasetId) return true;
    WorkspaceDocument candidate = document_;
    if (!candidate.setResultSelection(viewId, selection, error)) return false;
    QStringList changedViews{viewId};
    if (!applyResultTimeSynchronization(candidate, viewId, changedViews, error) ||
        !applyLegendSynchronization(candidate, viewId, changedViews, error)) return false;
    publishViewEdit(std::move(candidate), changedViews);
    return true;
}

bool Project::setRunProfile(const RunProfile& profile, QString* error)
{
    if (profile.toJson() == document_.runProfile().toJson()) return true;
    if (document_.scenarioDraft() && (profile.inputMode != RunInputMode::CanonicalConfig || !profile.canonicalConfigPath.isEmpty())) {
        if (error) *error = QStringLiteral("A shared scenario cannot select a competing external canonical configuration.");
        return false;
    }
    if (!profile.canonicalConfigPath.isEmpty() && !RetainProjectSources({profile.canonicalConfigPath}, sourceLifetime_, error)) return false;
    const WorkspaceDocument previous = document_;
    if (!document_.setRunProfile(profile, error)) return false;
    recordUndo(previous);
    markDirty();
    return true;
}

RasterImportOptions Project::rasterImportOptionsForPath(const QString& path) const
{
    return ImportOptions(document_, path);
}

bool Project::takeModelTerrainLoadRequest()
{
    return std::exchange(modelTerrainLoadPending_, false);
}

void Project::publishCurrentModelChange(bool terrainChanged)
{
    // A previous model's source proof can retain leases, but cannot authorize
    // value-only edits to a different source interpretation.
    scenarioRetainedSources_.reset();
    if (terrainChanged) {
        beginSharedDataChange();
        invalidateRasterSources();
        grid_->clear();
        bathymetryLoadWarning_.clear();
        finishSharedDataChange();
    }
    emit modelDraftChanged();
    emit projectChanged();
    emit layersChanged();
    modelTerrainLoadPending_ = !grid_->isLoaded() && !bathymetryPath().isEmpty();
    const QString id = currentModelId();
    emit currentModelChanged(id, terrainChanged);
}

bool Project::setCurrentModel(const QString& id, QString* error)
{
    if (id == currentModelId()) return true;
    if (switchingModel_) {
        if (error) *error = tr("Wait for the current model switch to finish.");
        return false;
    }
    const QScopedValueRollback<bool> switching(switchingModel_, true);
    if (!document_.model(id)) {
        if (error) *error = tr("The model no longer exists.");
        return false;
    }
    bool allowed = true;
    emit prepareModelSwitch(&allowed, error);
    if (!allowed) return false;
    const auto oldTerrain = ProjectScenarioAdmission::terrainIdentity(document_);
    const auto oldPath = bathymetryPath();
    const auto oldOptions = rasterImportOptionsForCapturedPath(oldPath);
    if (!document_.setCurrentModel(id)) return false;
    // Navigation does not add a history step or mark the project dirty.
    // In-flight authoring and raster work must still lose their publication rights.
    advanceAuthoringRevision();
    publishCurrentModelChange(oldTerrain != ProjectScenarioAdmission::terrainIdentity(document_) ||
        oldPath != bathymetryPath() || oldOptions != rasterImportOptionsForCapturedPath(bathymetryPath()));
    return true;
}

QString Project::addModel(const QString& parentId, QString* error)
{
    if (!parentId.isEmpty() && ProjectNode::ContainerType(document_, parentId) != ProjectObjectType::Model) {
        if (error) *error = tr("Choose a folder in Models.");
        return {};
    }
    WorkspaceModel model;
    model.id = QStringLiteral("workspace-model-") + QUuid::createUuid().toString(QUuid::Id128);
    if (document_.layer(parentId)) model.parentId = parentId;
    if (const auto* bathymetry = document_.layer(QStringLiteral("bathymetry")))
        model.bathymetryPath = bathymetry->sourcePath;
    else if (!document_.scenarioDraft())
        model.bathymetryPath = bathymetryPath();
    do {
        model.name = QStringLiteral("Model %1").arg(++model.defaultNumber);
    } while (std::any_of(models().cbegin(), models().cend(), [&](const WorkspaceModel& value) {
        return value.name.compare(model.name, Qt::CaseInsensitive) == 0 ||
            ProjectNode::DisplayModelName(value).compare(ProjectNode::DisplayModelName(model), Qt::CaseInsensitive) == 0;
    }));
    auto updated = models();
    updated.append(model);
    WorkspaceDocument candidate = document_;
    if (!candidate.replaceModels(std::move(updated), error)) return {};
    publishObjectTreeEdit(std::move(candidate));
    return model.id;
}

QString Project::copyModel(const QString& id, QString* error)
{
    if (id == currentModelId()) {
        bool allowed = true;
        emit prepareModelSwitch(&allowed, error);
        if (!allowed) return {};
    }
    const auto* source = document_.model(id);
    if (!source) {
        if (error) *error = tr("The model no longer exists.");
        return {};
    }
    auto copy = *source;
    if (id == currentModelId()) copy.bathymetryPath = bathymetryPath();
    copy.id = QStringLiteral("workspace-model-") + QUuid::createUuid().toString(QUuid::Id128);
    copy.defaultNumber = 0;
    const QString base = tr("%1 (copy)").arg(ProjectNode::DisplayModelName(*source).left(200));
    copy.name = base;
    int ordinal = 1;
    while (std::any_of(models().cbegin(), models().cend(), [&](const WorkspaceModel& value) {
        return ProjectNode::DisplayModelName(value).compare(copy.name, Qt::CaseInsensitive) == 0;
    })) copy.name = QStringLiteral("%1 %2").arg(base).arg(++ordinal);
    auto updated = models();
    updated.append(copy);
    WorkspaceDocument candidate = document_;
    if (!candidate.replaceModels(std::move(updated), error)) return {};
    publishObjectTreeEdit(std::move(candidate));
    return copy.id;
}

bool Project::renameModel(const QString& id, const QString& name, QString* error)
{
    const auto* current = document_.model(id);
    const auto title = name.trimmed();
    if (!current || !WorkspaceScenarioJson::Text(title, 256, false)) {
        if (error) *error = tr("Enter a model name of 1 to 256 characters.");
        return false;
    }
    if (title == ProjectNode::DisplayModelName(*current)) return true;
    const auto updated = [&](const WorkspaceModel& value) { return value.id == id; };
    if (std::any_of(models().cbegin(), models().cend(), [&](const WorkspaceModel& value) {
        return !updated(value) && (value.name.compare(title, Qt::CaseInsensitive) == 0 ||
            ProjectNode::DisplayModelName(value).compare(title, Qt::CaseInsensitive) == 0);
    })) {
        if (error) *error = tr("A model with that name already exists.");
        return false;
    }
    auto values = models();
    auto found = std::find_if(values.begin(), values.end(), updated);
    found->name = title;
    found->defaultNumber = 0;
    WorkspaceDocument candidate = document_;
    if (!candidate.replaceModels(std::move(values), error)) return false;
    publishObjectTreeEdit(std::move(candidate));
    return true;
}

bool Project::removeModel(const QString& id, QString* error)
{
    if (models().size() == 1) {
        if (error) *error = tr("The project must keep at least one model.");
        return false;
    }
    if (!document_.model(id)) {
        if (error) *error = tr("The model no longer exists.");
        return false;
    }
    const bool removesCurrent = id == currentModelId();
    if (removesCurrent) {
        bool allowed = true;
        emit prepareModelSwitch(&allowed, error);
        if (!allowed) return false;
    }
    auto updated = models();
    updated.removeIf([&](const WorkspaceModel& model) { return model.id == id; });
    WorkspaceDocument candidate = document_;
    if (!candidate.replaceModels(std::move(updated), error)) return false;
    const auto oldPath = bathymetryPath();
    const auto oldOptions = rasterImportOptionsForCapturedPath(oldPath);
    const auto oldTerrain = ProjectScenarioAdmission::terrainIdentity(document_);
    const auto previous = document_;
    document_ = std::move(candidate);
    recordUndo(previous);
    advanceAuthoringRevision();
    setDirty(true);
    if (removesCurrent) {
        publishCurrentModelChange(oldTerrain != ProjectScenarioAdmission::terrainIdentity(document_) ||
            oldPath != bathymetryPath() || oldOptions != rasterImportOptionsForCapturedPath(bathymetryPath()));
    } else {
        emit projectChanged();
        emit layersChanged();
    }
    return true;
}

bool Project::setModelDraft(const ModelDraft& draft, QString* error)
{
    if (error) error->clear();
    if (QThread::currentThread() != thread()) {
        if (error) *error = QStringLiteral("Model draft changes require the project owner thread.");
        return false;
    }
    if (document_.scenarioDraft() || document_.modelDraft().engineering || draft.engineering) {
        auto checked = document_;
        if (!checked.setModelDraft(draft, error)) return false;
        if (checked.modelDraft() == document_.modelDraft()) return true;
        return applyScenarioValues(document_.scenarioDraft(), draft, error);
    }
    if (!draft.validate(error)) return false;
    if (draft == document_.modelDraft()) return true;
    if (!RetainProjectSources({draft.domainPreparation.value(QStringLiteral("source_path")).toString(),
            draft.domainPreparation.value(QStringLiteral("prepared_manifest_path")).toString()}, sourceLifetime_, error))
        return false;
    const WorkspaceDocument previous = document_;
    auto candidate = document_;
    if (!candidate.setModelDraft(draft, error) ||
        (candidate.hasParameterSnapshot() && candidate.encode(error).isEmpty())) return false;
    document_ = std::move(candidate);
    recordUndo(previous);
    markDirty();
    emit modelDraftChanged();
    return true;
}

bool Project::setDomainPreparationDraft(const QJsonObject& state, QString* error)
{
    auto draft = document_.modelDraft();
    draft.domainPreparation = state;
    return setModelDraft(draft, error);
}

bool Project::setGauges(const QList<GaugeDefinition>& points, QString* error)
{
    if (document_.gauges() == points) return true;
    const WorkspaceDocument previous = document_;
    if (!document_.setGauges(points, error)) return false;
    recordUndo(previous);
    markDirty();
    emit layersChanged();
    return true;
}

bool Project::setAnnotations(const QList<WorkspaceAnnotation>& items, QString* error)
{
    if (document_.annotations() == items) return true;
    const WorkspaceDocument previous = document_;
    if (!document_.setAnnotations(items, error)) return false;
    recordUndo(previous);
    markDirty();
    emit layersChanged();
    return true;
}

bool Project::setAnalysisRecipe(const QString& viewId, const WorkspaceAnalysisRecipe& recipe,
                                QString* error)
{
    if (error) error->clear();
    if (QThread::currentThread() != thread()) {
        if (error) *error = QStringLiteral("Analysis changes require the project owner thread.");
        return false;
    }
    const auto* current = document_.view(viewId);
    if (current && current->analysisRecipe && *current->analysisRecipe == recipe) return true;
    const WorkspaceDocument previous = document_;
    if (!document_.setAnalysisRecipe(viewId, recipe, error)) return false;
    recordUndo(previous);
    markDirty();
    emit viewChanged(viewId);
    return true;
}

bool Project::setNativeAnalysisRecipe(const QString& viewId, const WorkspaceNativeAnalysisRecipe& recipe, QString* error)
{
    if (error) error->clear();
    if (QThread::currentThread() != thread()) {
        if (error) *error = QStringLiteral("Native analysis changes require the project owner thread.");
        return false;
    }
    const auto* current = document_.view(viewId);
    if (current && current->nativeAnalysisRecipe && *current->nativeAnalysisRecipe == recipe) return true;
    const WorkspaceDocument previous = document_;
    if (!document_.setNativeAnalysisRecipe(viewId, recipe, error)) return false;
    recordUndo(previous); markDirty(); emit viewChanged(viewId); return true;
}

bool Project::setPlaybackSettings(const QString& viewId, const WorkspacePlaybackSettings& settings, QString* error)
{
    if (error) error->clear();
    if (QThread::currentThread() != thread()) {
        if (error) *error = QStringLiteral("Playback changes require the project owner thread.");
        return false;
    }
    const auto* current = document_.view(viewId);
    if (current && current->playback == settings) return true;
    const WorkspaceDocument previous = document_;
    if (!document_.setPlaybackSettings(viewId, settings, error)) return false;
    recordUndo(previous);
    markDirty();
    emit viewChanged(viewId);
    return true;
}

bool Project::setProfilePolyline(const QString& viewId, const QList<QPointF>& points,
                                  QString* error)
{
    const auto* current = document_.view(viewId);
    if (current && current->profilePolyline == points) return true;
    const WorkspaceDocument previous = document_;
    if (!document_.setProfilePolyline(viewId, points, error)) return false;
    recordUndo(previous);
    markDirty();
    emit viewChanged(viewId);
    return true;
}

bool Project::setViewCamera(const QString& viewId, const WorkspaceCameraState& camera,
                             QString* error)
{
    const auto* source = document_.view(viewId);
    if (!source) {
        if (error) *error = tr("Workspace view does not exist.");
        return false;
    }
    WorkspaceDocument candidate = document_;
    if (!candidate.setViewLayout(viewId, source->geometry, source->windowState, camera, error))
        return false;
    QStringList changedViews{viewId};
    if (camera.synchronized && !camera.synchronizationGroup.isEmpty()) {
        for (const auto& target : document_.views()) {
            if (target.id == viewId || !target.camera.synchronized ||
                target.camera.synchronizationGroup != camera.synchronizationGroup) continue;
            auto synchronized = target.camera;
            synchronized.centerX = camera.centerX;
            synchronized.centerY = camera.centerY;
            synchronized.zoom = camera.zoom;
            if (!candidate.setViewLayout(target.id, target.geometry, target.windowState,
                                           synchronized, error)) return false;
            changedViews.append(target.id);
        }
    }
    if (!applyResultTimeSynchronization(candidate, viewId, changedViews, error) ||
        !applyLegendSynchronization(candidate, viewId, changedViews, error)) return false;
    // Moving the map step by step (dragging, wheel zoom) is one Undo step until
    // anything else is edited: navigation never pushes real edits out of the history.
    const bool continues = !cameraEditView_.isEmpty() && cameraEditView_ == viewId && canUndo();
    if (publishViewEdit(std::move(candidate), changedViews, !continues, false)) cameraEditView_ = viewId;
    return true;
}

bool Project::synchronizeResultTime(const QString& viewId, QString* error)
{
    if (error) error->clear();
    if (synchronizingViews_ || restoringHistory_) return true;
    WorkspaceDocument candidate = document_;
    QStringList changedViews;
    if (!applyResultTimeSynchronization(candidate, viewId, changedViews, error)) return false;
    publishViewEdit(std::move(candidate), changedViews);
    return true;
}

bool Project::applyResultTimeSynchronization(
    WorkspaceDocument& candidate, const QString& viewId,
    QStringList& changedViews, QString* error)
{
    const auto* selectedView = candidate.view(viewId);
    if (!selectedView) {
        if (error) *error = tr("Workspace view does not exist.");
        return false;
    }
    const WorkspaceViewState source = *selectedView;
    if (!source.camera.synchronized || source.camera.synchronizationGroup.isEmpty()) return true;
    const auto* sourceLayer = candidate.layer(source.resultSelection.layerId);
    ResultDataset* sourceDataset = sourceLayer
        ? cachedResultDatasetForPath(sourceLayer->sourcePath) : nullptr;
    const QString sourceId = source.resultSelection.datasetId.isEmpty() && sourceLayer
        ? sourceLayer->datasetId : source.resultSelection.datasetId;
    const auto metadata = sourceDataset ? sourceDataset->datasetMetadata(sourceId) : std::nullopt;
    if (!metadata || !std::isfinite(metadata->timeSeconds) ||
        sourceDataset->seriesDatasetIds(sourceId).size() < 2) return true;

    const auto targetViews = candidate.views();
    for (const auto& target : targetViews) {
        if (target.id == viewId || !target.camera.synchronized ||
            target.camera.synchronizationGroup != source.camera.synchronizationGroup) continue;
        const auto* layer = candidate.layer(target.resultSelection.layerId);
        ResultDataset* dataset = layer ? cachedResultDatasetForPath(layer->sourcePath) : nullptr;
        if (!dataset) continue;
        const QString currentId = target.resultSelection.datasetId.isEmpty()
            ? layer->datasetId : target.resultSelection.datasetId;
        const QStringList series = dataset->seriesDatasetIds(currentId);
        if (series.size() < 2) continue;
        double distance = std::numeric_limits<double>::infinity();
        QString nearest;
        for (const auto& id : series) {
            const auto frame = dataset->datasetMetadata(id);
            if (!frame || !std::isfinite(frame->timeSeconds)) continue;
            const double delta = std::abs(frame->timeSeconds - metadata->timeSeconds);
            if (delta < distance) {
                distance = delta;
                nearest = id;
            }
        }
        if (nearest.isEmpty() || nearest == currentId) continue;
        if (!candidate.setResultSelection(target.id,
                {target.resultSelection.layerId, nearest}, error)) return false;
        changedViews.append(target.id);
    }
    return true;
}

bool Project::synchronizeLegend(const QString& viewId, QString* error)
{
    if (error) error->clear();
    if (synchronizingViews_ || restoringHistory_) return true;
    WorkspaceDocument candidate = document_;
    QStringList changedViews;
    if (!applyLegendSynchronization(candidate, viewId, changedViews, error)) return false;
    publishViewEdit(std::move(candidate), changedViews);
    return true;
}

bool Project::applyLegendSynchronization(
    WorkspaceDocument& candidate, const QString& viewId,
    QStringList& changedViews, QString* error)
{
    const auto* selectedView = candidate.view(viewId);
    if (!selectedView) {
        if (error) *error = tr("Workspace view does not exist.");
        return false;
    }
    const WorkspaceViewState source = *selectedView;
    if (!source.camera.synchronized || source.camera.synchronizationGroup.isEmpty()) return true;
    const auto* sourceLayer = candidate.layer(source.resultSelection.layerId);
    ResultDataset* sourceDataset = sourceLayer
        ? cachedResultDatasetForPath(sourceLayer->sourcePath) : nullptr;
    const QString sourceId = source.resultSelection.datasetId.isEmpty() && sourceLayer
        ? sourceLayer->datasetId : source.resultSelection.datasetId;
    const auto metadata = sourceDataset ? sourceDataset->datasetMetadata(sourceId) : std::nullopt;
    if (!metadata || metadata->units.isEmpty() || metadata->units == QStringLiteral("unknown"))
        return true;
    const auto sourceState = std::find_if(source.layers.cbegin(), source.layers.cend(),
        [&source](const auto& state) { return state.layerId == source.resultSelection.layerId; });
    if (sourceState == source.layers.cend()) return true;

    const auto targetViews = candidate.views();
    for (const auto& target : targetViews) {
        if (target.id == viewId || !target.camera.synchronized ||
            target.camera.synchronizationGroup != source.camera.synchronizationGroup) continue;
        const auto* layer = candidate.layer(target.resultSelection.layerId);
        ResultDataset* dataset = layer ? cachedResultDatasetForPath(layer->sourcePath) : nullptr;
        const QString id = target.resultSelection.datasetId.isEmpty() && layer
            ? layer->datasetId : target.resultSelection.datasetId;
        const auto targetMetadata = dataset ? dataset->datasetMetadata(id) : std::nullopt;
        if (!targetMetadata || targetMetadata->units != metadata->units) continue;
        const auto found = std::find_if(target.layers.cbegin(), target.layers.cend(),
            [&target](const auto& state) { return state.layerId == target.resultSelection.layerId; });
        if (found == target.layers.cend()) continue;
        auto state = *found;
        if (state.palette == sourceState->palette && state.rangeMinimum == sourceState->rangeMinimum &&
            state.rangeMaximum == sourceState->rangeMaximum) continue;
        state.palette = sourceState->palette;
        state.rangeMinimum = sourceState->rangeMinimum;
        state.rangeMaximum = sourceState->rangeMaximum;
        if (!candidate.setLayerState(target.id, state, error)) return false;
        changedViews.append(target.id);
    }
    return true;
}

bool Project::publishViewEdit(WorkspaceDocument candidate, const QStringList& changedViews, const bool record,
                              const bool authoring)
{
    if (candidate.encode() == document_.encode()) return false;
    // The source edit and all group propagation form one history operation.
    // Guard the entire notification phase so view callbacks cannot publish an
    // intermediate synchronization edit or clear redo while restoring history.
    const QScopedValueRollback<bool> synchronizing(synchronizingViews_, true);
    const WorkspaceDocument previous = document_;
    document_ = std::move(candidate);
    if (record) recordUndo(previous);
    if (authoring) {
        markDirty();
    } else {
        setDirty(true);
        emit projectChanged();
    }
    QSet<QString> emitted;
    for (const auto& id : changedViews) {
        if (emitted.contains(id)) continue;
        emitted.insert(id);
        emit viewChanged(id);
    }
    return true;
}

std::shared_ptr<const ProjectAuthoringCapture> Project::captureScenarioEdit(QString* error) const
{
    if (error) error->clear();
    const auto reject = [&](const QString& message) -> std::shared_ptr<const ProjectAuthoringCapture> { if (error) *error = message; return {}; };
    if (QThread::currentThread() != thread()) return reject(QStringLiteral("Scenario capture requires the Project owner thread."));
    if (authoringRevisionExhausted_ || !parametersAvailable_) return reject(QStringLiteral("Project revision or parameter state does not admit a scenario capture."));
    auto snapshot = document_;
    if (!snapshot.setParameterSnapshot(params_->toSnapshot(), error)) return {};
    const auto digest = ProjectScenarioAdmission::fingerprint(snapshot, error); if (digest.isEmpty()) return {};
    auto capture = std::shared_ptr<ProjectAuthoringCapture>(new ProjectAuthoringCapture);
    capture->instanceId_ = authoringInstanceId_; capture->revision_ = authoringRevision_;
    capture->ownerThreadId_ = QThread::currentThreadId(); capture->sourceProjectPath_ = projectFilePath_;
    capture->document_ = std::move(snapshot); capture->fingerprint_ = digest;
    capture->sourceLifetime_ = sourceLifetime_; // Copy only: no registry/filesystem operation.
    capture->retainedSources_ = scenarioRetainedSources_;
    return capture;
}

bool Project::applyScenarioEdit(const std::shared_ptr<const ProjectScenarioCandidate>& candidate, QString* error)
{
    if (error) error->clear();
    const auto reject = [&](const QString& message) { if (error) *error = message; return false; };
    if (QThread::currentThread() != thread()) return reject(QStringLiteral("Scenario publication requires the Project owner thread."));
    if (!candidate || !candidate->retainedSources_ || authoringRevisionExhausted_ || authoringRevision_ == std::numeric_limits<quint64>::max() ||
        candidate->instanceId_ != authoringInstanceId_ || candidate->revision_ != authoringRevision_ ||
        candidate->sourceProjectPath_ != projectFilePath_)
        return reject(QStringLiteral("Scenario worker result belongs to another Project or an obsolete authoring revision/context."));
    auto current = document_;
    if (!current.setParameterSnapshot(params_->toSnapshot(), error)) return false;
    if (ProjectScenarioAdmission::fingerprint(current, error) != candidate->baseFingerprint_)
        return reject(QStringLiteral("Accepted Project values changed after scenario capture."));
    if (ProjectScenarioAdmission::fingerprint(candidate->document_, error) != candidate->candidateFingerprint_)
        return reject(QStringLiteral("Immutable scenario candidate is invalid or changed."));
    QStringList locators;
    if (!ProjectScenarioAdmission::locators(candidate->document_, locators, error) || locators != candidate->locators_)
        return reject(QStringLiteral("Retained source proof belongs to another exact locator set."));
    if (candidate->retainedSources_->instanceId_ != authoringInstanceId_ || candidate->retainedSources_->sourceProjectPath_ != projectFilePath_ ||
        candidate->retainedSources_->locators_ != locators)
        return reject(QStringLiteral("Private managed-root ownership belongs to another Project/context/locator set."));
    if (candidate->candidateFingerprint_ == candidate->baseFingerprint_) {
        // Initial cold-open retention may seed runtime ownership without an
        // authored edit, extra Undo, dirty flag or fabricated validation badge.
        scenarioRetainedSources_ = candidate->retainedSources_;
        sourceLifetime_ = scenarioRetainedSources_->leases_;
        return true;
    }

    // Publish every value/ownership/history/revision before the first signal.
    // Never call public setters, retainPaths, file readers or ParameterSet
    // applySnapshot here; scenario-only commits preserve pending parameter UI.
    undoHistory_.append(current); undoSourceHistory_.append(sourceLifetime_); undoScenarioProofHistory_.append(scenarioRetainedSources_);
    while (undoHistory_.size() > 32) { undoHistory_.removeFirst(); undoSourceHistory_.removeFirst(); undoScenarioProofHistory_.removeFirst(); }
    redoHistory_.clear(); redoSourceHistory_.clear(); redoScenarioProofHistory_.clear();
    document_ = candidate->document_; scenarioRetainedSources_ = candidate->retainedSources_; sourceLifetime_ = scenarioRetainedSources_->leases_;
    advanceAuthoringRevision();
    if (candidate->terrainChanged_) {
        invalidateRasterSources();
        bathymetryLoadWarning_ = document_.execution().bathymetryFile.isEmpty() ? QString() : tr("Terrain authoring changed; asynchronous source admission is required.");
    }
    const bool dirtyChangedValue = !dirty_; dirty_ = true;
    emit historyChanged();
    if (dirtyChangedValue) emit dirtyChanged(true);
    emit modelDraftChanged(); emit layersChanged(); emit projectChanged();
    emit scenarioAuthoringCommitted(candidate->terrainChanged_, candidate->preparationInvalidated_);
    return true;
}

bool Project::applyScenarioValues(const std::optional<WorkspaceScenarioDraft>& scenario, const ModelDraft& model, QString* error)
{
    const auto capture = captureScenarioEdit(error); if (!capture) return false;
    const auto candidate = ProjectScenarioAdmission::valuesOnly(capture, scenario, model, capture->retainedSources_, error);
    return candidate && applyScenarioEdit(candidate, error);
}

void Project::recordUndo(const WorkspaceDocument& previous)
{
    // Any recorded edit ends a run of camera moves (setViewCamera marks it again).
    cameraEditView_.clear();
    if (restoringHistory_ || previous.encode() == document_.encode()) return;
    undoHistory_.append(previous); undoSourceHistory_.append(sourceLifetime_); undoScenarioProofHistory_.append(scenarioRetainedSources_);
    while (undoHistory_.size() > 32) { undoHistory_.removeFirst(); undoSourceHistory_.removeFirst(); undoScenarioProofHistory_.removeFirst(); }
    redoHistory_.clear(); redoSourceHistory_.clear(); redoScenarioProofHistory_.clear();
    emit historyChanged();
}

void Project::clearHistory()
{
    cameraEditView_.clear();
    const bool changed = canUndo() || canRedo();
    undoHistory_.clear(); redoHistory_.clear();
    undoSourceHistory_.clear(); redoSourceHistory_.clear();
    undoScenarioProofHistory_.clear(); redoScenarioProofHistory_.clear();
    if (changed) emit historyChanged();
}

void Project::restoreHistoryDocument(WorkspaceDocument restored)
{
    // History never rewinds file/model lifecycle or window ownership. Layout
    // geometry remains current; explicitly edited cameras are part of history.
    const QString previousModel = currentModelId();
    if (restored.model(previousModel)) restored.setCurrentModel(previousModel);
    const bool modelChanged = restored.currentModelId() != previousModel;
    const bool scenarioHistory = restored.scenarioDraft().has_value() || document_.scenarioDraft().has_value();
    const bool terrainChanged = ProjectScenarioAdmission::terrainIdentity(restored) != ProjectScenarioAdmission::terrainIdentity(document_) ||
        (modelChanged && restored.execution().bathymetryFile != bathymetryPath());
    const QString restoredBathymetry = restored.execution().bathymetryFile;
    restored.execution() = document_.execution();
    if (restored.scenarioDraft()) {
        restored.execution().bathymetryFile.clear();
        for (const auto& input : restored.scenarioDraft()->rasterInputs)
            if (input.role == QStringLiteral("topobathymetry"))
                restored.execution().bathymetryFile = restored.layer(input.layerId)->sourcePath;
    } else if (document_.scenarioDraft() || modelChanged) {
        // Undo of the first shared-scenario adoption restores the captured
        // legacy terrain alias. Ordinary legacy-only Undo keeps its old rule.
        restored.execution().bathymetryFile = restoredBathymetry;
    }
    const auto views = restored.views();
    for (const auto& saved : views) {
        if (const auto* current = document_.view(saved.id))
            restored.setViewLayout(saved.id, current->geometry, current->windowState, saved.camera);
    }
    const QScopedValueRollback<bool> restoring(restoringHistory_, true);
    const QScopedValueRollback<bool> synchronizing(synchronizingViews_, true);
    document_ = std::move(restored);
    if (terrainChanged) {
        invalidateRasterSources();
        bathymetryLoadWarning_ = document_.execution().bathymetryFile.isEmpty() ? QString() : tr("Terrain history changed; asynchronous source admission is required.");
    }
    if (parametersAvailable_ && document_.hasParameterSnapshot() && params_->toSnapshot() != document_.parameterSnapshot())
        params_->applySnapshot(document_.parameterSnapshot());
    markDirty();
    if (modelChanged) publishCurrentModelChange(terrainChanged);
    else {
        emit modelDraftChanged();
        emit layersChanged();
    }
    const auto restoredViews = document_.views();
    for (const auto& view : restoredViews) emit viewChanged(view.id);
    emit historyChanged();
    if (scenarioHistory) emit scenarioAuthoringCommitted(terrainChanged, false);
}

bool Project::undo()
{
    if (!canUndo() || undoSourceHistory_.size() != undoHistory_.size() || undoScenarioProofHistory_.size() != undoHistory_.size()) return false;
    if (!undoHistory_.constLast().model(currentModelId())) {
        bool allowed = true;
        emit prepareModelSwitch(&allowed, nullptr);
        if (!allowed || !canUndo()) return false;
    }
    cameraEditView_.clear();
    redoHistory_.append(document_); redoSourceHistory_.append(sourceLifetime_); redoScenarioProofHistory_.append(scenarioRetainedSources_);
    sourceLifetime_ = undoSourceHistory_.takeLast();
    scenarioRetainedSources_ = undoScenarioProofHistory_.takeLast();
    restoreHistoryDocument(undoHistory_.takeLast());
    return true;
}

bool Project::redo()
{
    if (!canRedo() || redoSourceHistory_.size() != redoHistory_.size() || redoScenarioProofHistory_.size() != redoHistory_.size()) return false;
    if (!redoHistory_.constLast().model(currentModelId())) {
        bool allowed = true;
        emit prepareModelSwitch(&allowed, nullptr);
        if (!allowed || !canRedo()) return false;
    }
    cameraEditView_.clear();
    undoHistory_.append(document_); undoSourceHistory_.append(sourceLifetime_); undoScenarioProofHistory_.append(scenarioRetainedSources_);
    sourceLifetime_ = redoSourceHistory_.takeLast();
    scenarioRetainedSources_ = redoScenarioProofHistory_.takeLast();
    restoreHistoryDocument(redoHistory_.takeLast());
    return true;
}

bool Project::upsertLayer(const WorkspaceLayerData& layer, QString* error)
{
    const auto* existing = document_.layer(layer.id);
    const bool usedByScenario = std::any_of(models().cbegin(), models().cend(), [&](const WorkspaceModel& model) {
        return model.scenario && (model.id == currentModelId() ||
            std::any_of(model.scenario->rasterInputs.cbegin(), model.scenario->rasterInputs.cend(),
                [&](const WorkspaceScenarioRasterInput& input) { return input.layerId == layer.id; }));
    });
    const bool sharedTypedSource = usedByScenario && (layer.rasterSource || (existing && existing->rasterSource));
    if (sharedTypedSource && (!existing || existing->kind != layer.kind || existing->sourcePath != layer.sourcePath || existing->rasterSource != layer.rasterSource)) {
        if (error) *error = QStringLiteral("Shared source replacements require the retained compound authoring transaction.");
        return false;
    }
    if (!sharedTypedSource && layer.kind != WorkspaceLayerKind::Group && layer.kind != WorkspaceLayerKind::Annotation &&
        !(layer.kind == WorkspaceLayerKind::MapOverlay && layer.sourcePath.isEmpty()) &&
        !RetainProjectSources({layer.sourcePath}, sourceLifetime_, error)) return false;
    const WorkspaceDocument previous = document_;
    if (!document_.upsertLayer(layer, error)) return false;
    recordUndo(previous);
    markDirty();
    emit layersChanged();
    return true;
}

bool Project::removeLayer(const QString& id, QString* error)
{
    const auto* layer = document_.layer(id);
    if (layer && layer->isObjectFolder()) return deleteObjectFolder(id, error);
    const WorkspaceDocument previous = document_;
    if (!document_.removeLayer(id, error)) return false;
    recordUndo(previous);
    markDirty();
    emit layersChanged();
    return true;
}

void Project::publishObjectTreeEdit(WorkspaceDocument candidate)
{
    const WorkspaceDocument previous = document_;
    document_ = std::move(candidate);
    recordUndo(previous);
    // Folder organisation does not change sources or cancel a running read.
    setDirty(true);
    emit projectChanged();
    emit layersChanged();
}

QString Project::createObjectFolder(const QString& parentId, const QString& name, QString* error)
{
    const auto type = ProjectNode::ContainerType(document_, parentId);
    if (type == ProjectObjectType::None || name.trimmed().isEmpty()) {
        if (error) *error = tr("Choose a data type and enter a folder name.");
        return {};
    }
    WorkspaceLayerData folder;
    folder.id = QStringLiteral("object-folder-") + QUuid::createUuid().toString(QUuid::Id128);
    folder.kind = WorkspaceLayerKind::Group;
    folder.name = name.trimmed();
    folder.datasetId = ProjectNode::FolderDatasetId(type);
    if (document_.layer(parentId)) folder.parentId = parentId;
    WorkspaceDocument candidate = document_;
    if (!candidate.upsertLayer(folder, error)) return {};
    publishObjectTreeEdit(std::move(candidate));
    return folder.id;
}

bool Project::renameObjectFolder(const QString& id, const QString& name, QString* error)
{
    const auto* folder = document_.layer(id);
    const QString title = name.trimmed();
    if (!folder || !folder->isObjectFolder() || title.isEmpty()) {
        if (error) *error = tr("Enter a name for an existing folder.");
        return false;
    }
    if (folder->name == title) return true;
    WorkspaceLayerData renamed = *folder;
    renamed.name = title;
    WorkspaceDocument candidate = document_;
    if (!candidate.upsertLayer(renamed, error)) return false;
    publishObjectTreeEdit(std::move(candidate));
    return true;
}

bool Project::deleteObjectFolder(const QString& id, QString* error)
{
    const auto* folder = document_.layer(id);
    if (!folder || !folder->isObjectFolder()) {
        if (error) *error = tr("The folder no longer exists.");
        return false;
    }
    WorkspaceDocument candidate = document_;
    for (auto child : document_.layers()) {
        if (child.parentId != id) continue;
        child.parentId = folder->parentId;
        if (!candidate.upsertLayer(child, error)) return false;
    }
    if (ProjectNode::FolderType(*folder) == ProjectObjectType::Model) {
        auto updated = document_.models();
        for (auto& model : updated)
            if (model.parentId == id) model.parentId = folder->parentId;
        if (!candidate.replaceModels(std::move(updated), error)) return false;
    }
    if (!candidate.removeLayer(id, error)) return false;
    publishObjectTreeEdit(std::move(candidate));
    return true;
}

bool Project::moveObjects(const QStringList& ids, const QString& targetId, QString* error)
{
    const auto type = ProjectNode::ContainerType(document_, targetId);
    const QString parentId = document_.layer(targetId) ? targetId : QString{};
    WorkspaceDocument candidate = document_;
    auto modelValues = models();
    bool changed = false, modelsMoved = false;
    for (const QString& id : ids) {
        if (type == ProjectObjectType::Model) {
            const auto model = std::find_if(modelValues.begin(), modelValues.end(),
                [&](const WorkspaceModel& value) { return value.id == id; });
            if (model != modelValues.end()) {
                if (model->parentId != parentId) {
                    model->parentId = parentId;
                    modelsMoved = changed = true;
                }
                continue;
            }
        }
        const auto* layer = document_.layer(id);
        if (!layer || type == ProjectObjectType::None ||
            ProjectNode::ObjectType(*layer, document_) != type || !ProjectNode::CanMove(*layer, document_)) {
            if (error) *error = tr("Objects can only be moved between folders of their own data type.");
            return false;
        }
        if (layer->parentId == parentId) continue;
        WorkspaceLayerData moved = *layer;
        moved.parentId = parentId;
        if (!candidate.upsertLayer(moved, error)) return false;
        changed = true;
    }
    if (modelsMoved && !candidate.replaceModels(std::move(modelValues), error)) return false;
    if (changed) publishObjectTreeEdit(std::move(candidate));
    return true;
}

QString Project::addResultLayer(const QString& runId, const QString& packagePath,
                                const QString& datasetId)
{
    const QString identity = datasetId == QStringLiteral("state_eta_max")
        ? runId : runId + QLatin1Char('-') + datasetId;
    const QString id = SafeLayerId(QStringLiteral("result-"), identity);
    WorkspaceLayerData layer;
    layer.id = id;
    layer.kind = WorkspaceLayerKind::ResultField;
    layer.name = runId.isEmpty() ? QStringLiteral("Result") : runId;
    layer.sourcePath = packagePath;
    layer.datasetId = datasetId;
    ApplyObjectLoadTarget(layer, document_, {}, ProjectObjectType::Results);
    if (!upsertLayer(layer)) return {};
    if (id != QStringLiteral("result-current") &&
        document_.layer(QStringLiteral("result-current"))) {
        document_.removeLayer(QStringLiteral("result-current"));
        emit layersChanged();
    }
    return id;
}

QStringList Project::addResultPackageLayers(const QString& runId,
                                            const QString& packagePath,
                                            QString* error,
                                            const QString& targetViewId,
                                            const QString& objectTarget)
{
    ResultDataset* dataset = resultDatasetForPath(packagePath, error);
    if (!dataset) return {};
    const QStringList datasetIds = dataset->datasetIds();
    if (datasetIds.isEmpty()) {
        if (error) *error = QStringLiteral("result package has no raster datasets");
        return {};
    }

    const QString stableRunId = runId.trimmed().isEmpty()
        ? (dataset->runId().isEmpty() ? QFileInfo(packagePath).fileName()
                                     : dataset->runId())
        : runId;
    WorkspaceDocument candidate = document_;
    const QString groupId = StableLayerId(
        QStringLiteral("result-group-"), stableRunId);
    const auto layersEqual = [](const WorkspaceLayerData& left,
                                const WorkspaceLayerData& right) {
        return left.id == right.id &&
               left.parentId == right.parentId &&
               left.kind == right.kind &&
               left.name == right.name &&
               left.sourcePath == right.sourcePath &&
               left.datasetId == right.datasetId;
    };
    WorkspaceLayerData group;
    group.id = groupId;
    group.kind = WorkspaceLayerKind::Group;
    group.name = stableRunId;
    ApplyObjectLoadTarget(group, candidate, objectTarget, ProjectObjectType::Results);
    const WorkspaceLayerData* existingGroup = candidate.layer(groupId);
    bool changed = existingGroup == nullptr || !layersEqual(*existingGroup, group);
    if (!candidate.upsertLayer(group, error)) return {};

    QString primaryId = datasetIds.front();
    int primaryPriority = std::numeric_limits<int>::max();
    double primaryTime = -std::numeric_limits<double>::infinity();
    for (const auto& id : datasetIds) {
        const auto metadata = dataset->datasetMetadata(id);
        if (!metadata) continue;
        const int priority = metadata->presentationPriority();
        if (priority < primaryPriority ||
            (priority == primaryPriority && metadata->timeSeconds > primaryTime)) {
            primaryId = id;
            primaryPriority = priority;
            primaryTime = metadata->timeSeconds;
        }
    }
    QStringList addedIds;
    for (const QString& datasetId : datasetIds) {
        const QString layerId = StableLayerId(
            QStringLiteral("result-"), stableRunId + QLatin1Char('-') + datasetId);
        const bool isNew = candidate.layer(layerId) == nullptr;
        WorkspaceLayerData layer;
        layer.id = layerId;
        layer.parentId = groupId;
        const auto metadata = dataset->datasetMetadata(datasetId);
        const QString type = metadata ? metadata->datasetType : QString();
        const bool bathymetry = type == QStringLiteral("bathymetry_depth");
        const bool timed = metadata && !metadata->isStatic();
        layer.kind = timed ? WorkspaceLayerKind::TimeFrame : WorkspaceLayerKind::ResultField;
        layer.name = metadata ? metadata->displayName() : datasetId;
        if (metadata && !metadata->units.isEmpty()) layer.name += QStringLiteral(" [%1]").arg(metadata->units);
        if (timed && std::isfinite(metadata->timeSeconds))
            layer.name += QStringLiteral(" (t = %1 s)").arg(metadata->timeSeconds, 0, 'g', 12);
        layer.sourcePath = packagePath;
        layer.datasetId = datasetId;
        const WorkspaceLayerData* existingLayer = candidate.layer(layerId);
        changed = changed || existingLayer == nullptr ||
                  !layersEqual(*existingLayer, layer);
        if (!candidate.upsertLayer(layer, error)) return {};

        if (isNew) {
            const auto affectedViews = candidate.views();
            for (const WorkspaceViewState& view : affectedViews) {
                const auto found = std::find_if(
                    view.layers.cbegin(), view.layers.cend(),
                    [&layerId](const WorkspaceLayerState& state) {
                        return state.layerId == layerId;
                    });
                if (found == view.layers.cend()) continue;
                WorkspaceLayerState state = *found;
                // Shown in the map it was opened from; the other maps keep what they
                // show. When that map was closed meanwhile, the package only joins the tree.
                const bool shownHere = targetViewId.isEmpty() || view.id == targetViewId;
                state.visible = datasetId == primaryId && shownHere;
                // The field shown first carries its legend over the map.
                if (datasetId == primaryId) state.style.insert(WorkspaceLayerStyle::Legend, true);
                if (type == QStringLiteral("water_surface_elevation") ||
                    type == QStringLiteral("velocity_u") ||
                    type == QStringLiteral("velocity_v")) {
                    state.palette = QStringLiteral("diverging");
                } else if (bathymetry) {
                    state.palette = QStringLiteral("terrain");
                } else if (metadata && metadata->isMask()) {
                    state.palette = QStringLiteral("hot");
                    state.rangeMinimum = 0.0;
                    state.rangeMaximum = 1.0;
                } else if (type == QStringLiteral("maximum_water_surface_elevation") ||
                           type == QStringLiteral("segment_maximum_water_surface_elevation")) {
                    // The project's own maximum-height colours («наши цвета»).
                    state.palette = QStringLiteral("water_cmap");
                }
                if (!candidate.setLayerState(view.id, state, error)) return {};
            }
        }
        addedIds.push_back(layerId);
    }
    if (candidate.layer(QStringLiteral("result-current"))) {
        if (!candidate.removeLayer(QStringLiteral("result-current"), error)) return {};
        changed = true;
    }
    if (changed) {
        const WorkspaceDocument previous = document_;
        document_ = std::move(candidate);
        recordUndo(previous);
        markDirty();
        emit layersChanged();
    }
    return addedIds;
}

QString Project::addMapOverlayLayers(const QString& overlayPath, const QString& name, QString* error)
{
    const QString path = QFileInfo(overlayPath).absoluteFilePath();
    if (path.isEmpty()) {
        if (error) *error = tr("The computational mesh description has no path.");
        return {};
    }
    auto retained = sourceLifetime_;
    if (!RetainProjectSources({path}, retained, error)) return {};
    WorkspaceDocument candidate = document_;
    WorkspaceLayerData group;
    group.id = StableLayerId(QStringLiteral("mcdg-group-"), path);
    group.kind = WorkspaceLayerKind::Group;
    group.name = (name.trimmed().isEmpty() ? QFileInfo(path).completeBaseName() : name.trimmed()).left(256);
    ApplyObjectLoadTarget(group, candidate, objectLoadTarget_, ProjectObjectType::Hybrid);
    if (!candidate.upsertLayer(group, error)) return {};
    const struct { const QString& role; const char* name; } parts[] = {
        {MapOverlayRole::HybridLines, QT_TR_NOOP("Subdomain boundaries")},
        {MapOverlayRole::HybridField, QT_TR_NOOP("Field on the unstructured mesh")},
        {MapOverlayRole::HybridMesh, QT_TR_NOOP("Unstructured mesh")},
        {MapOverlayRole::HybridGrid, QT_TR_NOOP("Structured grid")},
    };
    for (const auto& part : parts) {
        WorkspaceLayerData layer;
        layer.id = StableLayerId(QStringLiteral("mcdg-"), path + QLatin1Char('-') + part.role);
        layer.parentId = group.id;
        layer.kind = WorkspaceLayerKind::MapOverlay;
        // Stored in English: the window shows the part by its role in the user's language.
        layer.name = QString::fromLatin1(part.name);
        layer.sourcePath = path;
        layer.datasetId = part.role;
        if (!candidate.upsertLayer(layer, error)) return {};
    }
    // A map shows one computational mesh: the parts of the others are hidden.
    for (const WorkspaceViewState& view : document_.views()) {
        for (WorkspaceLayerState state : view.layers) {
            const WorkspaceLayerData* other = candidate.layer(state.layerId);
            if (!state.visible || !other || other->kind != WorkspaceLayerKind::MapOverlay ||
                !MapOverlayRole::IsHybrid(other->datasetId) || other->sourcePath == path) continue;
            state.visible = false;
            if (!candidate.setLayerState(view.id, state, error)) return {};
        }
    }
    sourceLifetime_ = std::move(retained);
    const WorkspaceDocument previous = document_;
    document_ = std::move(candidate);
    recordUndo(previous);
    markDirty();
    emit layersChanged();
    return group.id;
}

void Project::clearResultDatasetCache()
{
    cancelAllResultPackages();
    resultPackageErrors_.clear();
    const auto cached = resultDatasetCache_.values();
    resultDatasetCache_.clear();
    QSet<ResultDataset*> deleted;
    for (const QPointer<ResultDataset>& dataset : cached) {
        if (dataset && dataset != results_ && !deleted.contains(dataset.data())) {
            deleted.insert(dataset.data());
            delete dataset.data();
        }
    }
    if (results_) results_->clear();
}

void Project::cancelAllResultPackages()
{
    ++resultPackageEpoch_;
    const auto frames = pendingResultFrames_;
    pendingResultFrames_.clear();
    resultFrameHandoffs_.clear();
    resultFrameErrors_.clear();
    for (const auto& item : frames) {
        item.loader->disconnect(this);
        item.loader->cancel();
    }
    const auto pending = pendingResultPackages_;
    pendingResultPackages_.clear();
    for (const auto& item : pending) {
        item.loader->disconnect(this);
        item.loader->cancel();
    }
    if (ioRetirementGroup_) {
        ioRetirementGroup_->retireKind(QtThreadRetirementGroup::Kind::Package);
        ioRetirementGroup_->retireKind(QtThreadRetirementGroup::Kind::Frame);
    } else {
        // Preserve standalone/unguarded legacy safety fallback. New runtime
        // admission requires installRuntimeOwners before creating any loader.
        for (const auto& item : pending) delete item.loader;
        for (const auto& item : frames) delete item.loader;
    }
}

ResultDataset* Project::cachedResultDatasetForPath(
    const QString& packagePath, QString* error) const
{
    if (error) error->clear();
    if (packagePath.trimmed().isEmpty()) {
        if (error) *error = QStringLiteral("result layer source path is empty");
        return nullptr;
    }
    const QString key = CanonicalDataSourcePath(packagePath);
    const auto cached = resultDatasetCache_.constFind(key);
    if (cached != resultDatasetCache_.cend() && cached.value() &&
        cached.value()->isLoaded() &&
        CanonicalDataSourcePath(cached.value()->directory()) == key) {
        cached.value()->setExpectedGridDims(
            grid_ && grid_->isLoaded() ? grid_->rows() : 0,
            grid_ && grid_->isLoaded() ? grid_->cols() : 0);
        return cached.value().data();
    }
    if (error) *error = resultPackageErrors_.value(key);
    return nullptr;
}

bool Project::resultPackageLoading(const QString& packagePath) const
{
    return !packagePath.trimmed().isEmpty() &&
        pendingResultPackages_.contains(CanonicalDataSourcePath(packagePath));
}

QString Project::resultPackageError(const QString& packagePath) const
{
    return resultPackageErrors_.value(CanonicalDataSourcePath(packagePath));
}

void Project::clearResultPackageError(const QString& packagePath)
{
    resultPackageErrors_.remove(CanonicalDataSourcePath(packagePath));
}

void Project::cancelResultPackage(const QString& packagePath)
{
    const QString key = CanonicalDataSourcePath(packagePath);
    const auto pending = pendingResultPackages_.find(key);
    if (pending == pendingResultPackages_.end()) return;
    pending->loader->cancel();
    if (!pending->started || (ioRetirementGroup_ && !ioRetirementGroup_->hasStarted(pending->loader))) {
        if (ioRetirementGroup_) ioRetirementGroup_->releaseAfterExit(pending->loader); else pending->loader->deleteLater();
        pendingResultPackages_.erase(pending);
        const QString error = tr("Result package loading was cancelled.");
        resultPackageErrors_.insert(key, error);
        const quint64 epoch = resultPackageEpoch_;
        QTimer::singleShot(0, this, [this, key, error, epoch]() {
            if (epoch == resultPackageEpoch_) emit resultPackageFinished(key, false, error);
        });
        startPendingResultLoads();
    }
}

void Project::finishResultPackagePublication(const QString& path, bool success, const QString& error, quint64 epoch)
{
    if (epoch != resultPackageEpoch_) return;
    {
        const auto presentation = deferLayerPresentation();
        emit resultPackageFinished(path, success, error);
    }
    if (success && epoch == resultPackageEpoch_) emit resultPackagePublished(path);
}

bool Project::requestResultPackage(const QString& packagePath,
                                    const QString& expectedRunId,
                                    const bool addLayers, QString* error,
                                    const QString& expectedManifestSha256,
                                    const QString& targetViewId)
{
    if (error) error->clear();
    if (!ioRetirementGroup_ || !ioRetirementGroup_->isAdmissionOpen()) {
        if (error) *error = tr("Install the Project runtime owner before asynchronous loading; closing Projects refuse new I/O.");
        return false;
    }
    if (packagePath.trimmed().isEmpty()) {
        if (error) *error = QStringLiteral("result layer source path is empty");
        return false;
    }
    const QString key = CanonicalDataSourcePath(packagePath);
    const auto reject = [error](const QString& reason) {
        if (error) *error = reason;
        return false;
    };
    if (!expectedManifestSha256.isEmpty() &&
        !QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(expectedManifestSha256).hasMatch())
        return reject(tr("Expected result manifest checksum is invalid."));
    if (ResultDataset* cached = cachedResultDatasetForPath(key)) {
        if (!expectedRunId.isEmpty() && cached->runId() != expectedRunId)
            return reject(tr("Result package run id does not match the requested run."));
        if (!expectedManifestSha256.isEmpty() && cached->manifestSha256() != expectedManifestSha256)
            return reject(tr("Cached result package differs from the recorded solver result."));
        if (addLayers) {
            const auto presentation = deferLayerPresentation();
            if (addResultPackageLayers(cached->runId(), key, error, targetViewId, objectLoadTarget_).isEmpty()) return false;
        }
        const quint64 epoch = resultPackageEpoch_;
        QTimer::singleShot(0, this, [this, key, epoch]() {
            finishResultPackagePublication(key, true, {}, epoch);
        });
        return true;
    }
    auto existing = pendingResultPackages_.find(key);
    if (existing != pendingResultPackages_.end()) {
        if (!expectedManifestSha256.isEmpty() && existing->expectedManifestSha256 != expectedManifestSha256)
            return reject(tr("This package is already loading without the required solver-result checksum or for another manifest."));
        if (!expectedRunId.isEmpty() && !existing->expectedRunId.isEmpty() &&
            expectedRunId != existing->expectedRunId)
            return reject(tr("This package is already loading for a different run id."));
        if (!expectedRunId.isEmpty()) existing->expectedRunId = expectedRunId;
        existing->addLayers = existing->addLayers || addLayers;
        // Requested again from another map: shown where it was asked for first.
        if (existing->targetViewId.isEmpty()) existing->targetViewId = targetViewId;
        if (addLayers && !objectLoadTarget_.isNull()) existing->objectTarget = objectLoadTarget_;
        return true;
    }
    const QString previousError = resultPackageErrors_.value(key);
    if (!previousError.isEmpty()) return reject(previousError);

    auto* loader = new AsyncPackageLoader(key, expectedRunId,
        grid_ && grid_->isLoaded() ? grid_->rows() : 0,
        grid_ && grid_->isLoaded() ? grid_->cols() : 0, nullptr, expectedManifestSha256);
    if (!ioRetirementGroup_->adoptBeforeStart(loader, QtThreadRetirementGroup::Kind::Package,
            [loader] { loader->cancel(); }, error)) { loader->deleteLater(); return false; }
    const quint64 epoch = resultPackageEpoch_;
    pendingResultPackages_.insert(key, {loader, expectedRunId, addLayers, epoch, false, expectedManifestSha256, targetViewId, objectLoadTarget_});
    connect(loader, &AsyncPackageLoader::loadProgress, this,
        [this, key, epoch](const QString& phase, const quint64 bytesCompleted,
                         const quint64 bytesTotal, const quint64 datasetsCompleted,
                         const quint64 datasetsTotal) {
            if (epoch == resultPackageEpoch_ && pendingResultPackages_.contains(key))
                emit resultPackageProgress(key, phase, bytesCompleted, bytesTotal,
                                           datasetsCompleted, datasetsTotal);
        });
    connect(loader, &AsyncPackageLoader::loadFinished, this,
        [this, key, loader, epoch, io = ioRetirementGroup_](bool success, const QString& loadError) {
            io->afterNativeExit(loader, [this, key, loader, epoch, io, success, loadError]() mutable {
                const auto found = pendingResultPackages_.find(key);
                if (epoch != resultPackageEpoch_ || found == pendingResultPackages_.end() ||
                    found->loader != loader) {
                    io->releaseAfterExit(loader);
                    return;
                }
                const PendingResultPackage pending = found.value();
                pendingResultPackages_.erase(found);
                QString error = loadError;
                if (success && !pending.expectedRunId.isEmpty() &&
                    loader->admittedRunId() != pending.expectedRunId) {
                    success = false;
                    error = tr("Result package run id does not match the requested run.");
                }
                if (success && !cachedResultDatasetForPath(key)) {
                    auto* admitted = new ResultDataset(this);
                    success = loader->adoptInto(*admitted, &error);
                    if (epoch != resultPackageEpoch_) { admitted->deleteLater(); io->releaseAfterExit(loader); return; }
                    if (success) {
                        if (grid_ && grid_->isLoaded())
                            admitted->setExpectedGridDims(grid_->rows(), grid_->cols());
                        resultDatasetCache_.insert(key, admitted);
                    } else {
                        delete admitted;
                    }
                }
                if (success) {
                    ResultDataset* admitted = cachedResultDatasetForPath(key);
                    if (!admitted || (!pending.expectedRunId.isEmpty() && admitted->runId() != pending.expectedRunId) ||
                        (!pending.expectedManifestSha256.isEmpty() && admitted->manifestSha256() != pending.expectedManifestSha256)) {
                        success = false;
                        error = tr("Admitted result package differs from the requested run or recorded solver manifest.");
                    }
                }
                if (success && pending.addLayers) {
                    const auto presentation = deferLayerPresentation();
                    ResultDataset* admitted = cachedResultDatasetForPath(key);
                    success = admitted && !addResultPackageLayers(
                        admitted->runId(), key, &error, pending.targetViewId, pending.objectTarget).isEmpty();
                }
                if (epoch != resultPackageEpoch_) { io->releaseAfterExit(loader); return; }
                if (!success) {
                    if (error.isEmpty()) error = tr("Result package loading failed.");
                    resultPackageErrors_.insert(key, error);
                } else {
                    resultPackageErrors_.remove(key);
                }
                io->releaseAfterExit(loader);
                startPendingResultLoads();
                finishResultPackagePublication(key, success, error, epoch);
            });
        });
    startPendingResultLoads();
    return true;
}

std::shared_ptr<FrameData> Project::cachedResultFrame(
    const QString& packagePath, const QString& datasetId) const
{
    const QString path = CanonicalDataSourcePath(packagePath);
    ResultDataset* dataset = cachedResultDatasetForPath(path);
    if (!dataset) return nullptr;
    if (auto cached = dataset->cachedFrame(datasetId)) return cached;
    const auto request = dataset->frameReadRequest(datasetId);
    const auto found = resultFrameHandoffs_.constFind(FrameRequestKey(path, datasetId));
    // A frame larger than the cache byte budget is handed directly to current
    // views. Keep only a weak reference here so hidden frames consume no memory.
    if (request && found != resultFrameHandoffs_.cend() && found->dataset == dataset &&
        found->generation == request->generation) return found->frame.lock();
    return nullptr;
}

bool Project::resultFrameLoading(const QString& packagePath, const QString& datasetId) const
{
    return pendingResultFrames_.contains(
        FrameRequestKey(CanonicalDataSourcePath(packagePath), datasetId));
}

QString Project::resultFrameError(const QString& packagePath, const QString& datasetId) const
{
    const QString path = CanonicalDataSourcePath(packagePath);
    ResultDataset* dataset = cachedResultDatasetForPath(path);
    if (!dataset) return {};
    const auto request = dataset->frameReadRequest(datasetId);
    const auto found = resultFrameErrors_.constFind(FrameRequestKey(path, datasetId));
    return request && found != resultFrameErrors_.cend() && found->dataset == dataset &&
        found->generation == request->generation ? found->error : QString();
}

void Project::clearResultFrameError(const QString& packagePath, const QString& datasetId)
{
    resultFrameErrors_.remove(FrameRequestKey(CanonicalDataSourcePath(packagePath), datasetId));
}

void Project::cancelResultFrame(const QString& packagePath, const QString& datasetId)
{
    const QString path = CanonicalDataSourcePath(packagePath);
    const QString key = FrameRequestKey(path, datasetId);
    const auto found = pendingResultFrames_.find(key);
    if (found == pendingResultFrames_.end()) return;
    found->loader->cancel();
    if (!found->started || (ioRetirementGroup_ && !ioRetirementGroup_->hasStarted(found->loader))) {
        const QString error = tr("Result frame loading was cancelled.");
        resultFrameErrors_.insert(key, {found->dataset, found->generation, error});
        if (ioRetirementGroup_) ioRetirementGroup_->releaseAfterExit(found->loader); else found->loader->deleteLater();
        pendingResultFrames_.erase(found);
        const quint64 epoch = resultPackageEpoch_;
        QTimer::singleShot(0, this, [this, path, datasetId, error, epoch]() {
            if (epoch == resultPackageEpoch_) emit resultFrameFinished(path, datasetId, false, error);
        });
        startPendingResultLoads();
    }
}

void Project::startPendingResultLoads()
{
    if (!ioRetirementGroup_ || !ioRetirementGroup_->isAdmissionOpen()) return;
    // The group counts old retiring native threads too. Its queue preserves
    // one package / two total result readers until actual TLS-tail exit.
    for (auto& pending : pendingResultPackages_) if (!pending.started)
        pending.started = ioRetirementGroup_->requestStart(pending.loader);
    for (auto& pending : pendingResultFrames_) if (!pending.started)
        pending.started = ioRetirementGroup_->requestStart(pending.loader);
}

bool Project::requestResultFrame(const QString& packagePath, const QString& datasetId,
                                 QString* error)
{
    if (error) error->clear();
    if (!ioRetirementGroup_ || !ioRetirementGroup_->isAdmissionOpen()) {
        if (error) *error = tr("Install the Project runtime owner before asynchronous loading; closing Projects refuse new I/O.");
        return false;
    }
    const QString path = CanonicalDataSourcePath(packagePath);
    ResultDataset* dataset = cachedResultDatasetForPath(path);
    if (!dataset) {
        if (error) *error = tr("The result package must finish loading before its frames are requested.");
        return false;
    }
    const auto request = dataset->frameReadRequest(datasetId);
    if (!request) {
        if (error) *error = tr("The requested frame is not indexed in this result package.");
        return false;
    }
    if (cachedResultFrame(path, datasetId)) return true;
    const QString key = FrameRequestKey(path, datasetId);
    if (pendingResultFrames_.contains(key)) return true;
    const QString previousError = resultFrameError(path, datasetId);
    if (!previousError.isEmpty()) {
        if (error) *error = previousError;
        return false;
    }
    auto* loader = new AsyncResultFrameLoader(*request, nullptr);
    if (!ioRetirementGroup_->adoptBeforeStart(loader, QtThreadRetirementGroup::Kind::Frame,
            [loader] { loader->cancel(); }, error)) { loader->deleteLater(); return false; }
    const quint64 epoch = resultPackageEpoch_;
    pendingResultFrames_.insert(key, {loader, dataset, request->generation, false});
    connect(loader, &AsyncResultFrameLoader::loadProgress, this,
        [this, path, datasetId, key, epoch](const QString& phase,
                                          const quint64 done, const quint64 total) {
            if (epoch == resultPackageEpoch_ && pendingResultFrames_.contains(key))
                emit resultFrameProgress(path, datasetId, phase, done, total);
        });
    connect(loader, &AsyncResultFrameLoader::loadFinished, this,
        [this, path, datasetId, key, loader, epoch, io = ioRetirementGroup_](bool success, const QString& loadError) {
            io->afterNativeExit(loader, [this, path, datasetId, key, loader, epoch, io, success, loadError]() mutable {
                const auto found = pendingResultFrames_.find(key);
                if (epoch != resultPackageEpoch_ || found == pendingResultFrames_.end() ||
                    found->loader != loader) {
                    io->releaseAfterExit(loader);
                    return;
                }
                const PendingResultFrame pending = found.value();
                pendingResultFrames_.erase(found);
                QString error = loadError;
                ResultDataset* current = cachedResultDatasetForPath(path);
                if (success && (current == nullptr || current != pending.dataset)) {
                    success = false;
                    error = tr("The result package changed while its frame was loading.");
                }
                if (success) success = loader->publishInto(*current, &error);
                if (epoch != resultPackageEpoch_) { io->releaseAfterExit(loader); return; }
                const std::shared_ptr<FrameData> completedFrame = success
                    ? loader->loadedFrame() : nullptr;
                if (success) {
                    resultFrameErrors_.remove(key);
                    resultFrameHandoffs_.insert(key,
                        {current, pending.generation, completedFrame});
                } else {
                    if (error.isEmpty()) error = tr("Result frame loading failed.");
                    resultFrameErrors_.insert(key, {pending.dataset, pending.generation, error});
                }
                // A direct renderer callback obtains an oversized frame through
                // cachedResultFrame while this stack frame holds the strong owner.
                io->releaseAfterExit(loader);
                startPendingResultLoads();
                if (epoch == resultPackageEpoch_) emit resultFrameFinished(path, datasetId, success, error);
            });
        });
    startPendingResultLoads();
    return true;
}

void Project::registerCurrentResultDataset(const QString& packagePath)
{
    if (!results_ || !results_->isLoaded() || packagePath.trimmed().isEmpty()) return;
    const QString key = CanonicalDataSourcePath(packagePath);
    if (CanonicalDataSourcePath(results_->directory()) != key) return;
    resultDatasetCache_.insert(key, results_);
}

ResultDataset* Project::resultDatasetForPath(const QString& packagePath,
                                             QString* error)
{
    if (packagePath.trimmed().isEmpty()) {
        if (error) *error = QStringLiteral("result layer source path is empty");
        return nullptr;
    }
    const QString key = CanonicalDataSourcePath(packagePath);
    const auto cached = resultDatasetCache_.constFind(key);
    if (cached != resultDatasetCache_.cend() && !cached.value().isNull()) {
        ResultDataset* dataset = cached.value().data();
        if (dataset->isLoaded() && CanonicalDataSourcePath(dataset->directory()) == key) {
            if (grid_ && grid_->isLoaded()) {
                dataset->setExpectedGridDims(grid_->rows(), grid_->cols());
            }
            return dataset;
        }
    }
    // The legacy current-results object can be reloaded with another run.
    // A cache alias must never make that run appear under its previous path.
    resultDatasetCache_.remove(key);

    ResultDataset* candidate = nullptr;
    const QString currentKey = resultDirectory().trimmed().isEmpty()
        ? QString() : CanonicalDataSourcePath(resultDirectory());
    if (key == currentKey && !results_->isLoaded()) {
        candidate = results_;
    } else if (results_->isLoaded() &&
               CanonicalDataSourcePath(results_->directory()) == key) {
        candidate = results_;
    } else {
        candidate = new ResultDataset(this);
    }
    if (grid_ && grid_->isLoaded()) {
        candidate->setExpectedGridDims(grid_->rows(), grid_->cols());
    }
    QString loadError;
    if (!candidate->isLoaded() &&
        !candidate->loadRunPackage(key, {}, &loadError)) {
        if (candidate != results_) delete candidate;
        if (error) *error = loadError;
        return nullptr;
    }
    resultDatasetCache_.insert(key, candidate);
    return candidate;
}

void Project::setDirty(const bool dirty)
{
    if (dirty_ == dirty) return;
    dirty_ = dirty;
    emit dirtyChanged(dirty_);
}

void Project::advanceAuthoringRevision()
{
    if (authoringRevision_ == std::numeric_limits<quint64>::max()) authoringRevisionExhausted_ = true;
    else ++authoringRevision_;
}

void Project::markDirty()
{
    advanceAuthoringRevision();
    setDirty(true);
    emit projectChanged();
}
