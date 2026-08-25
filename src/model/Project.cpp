#include "Project.h"
#include "ParameterSet.h"
#include "GridDataset.h"
#include "ResultDataset.h"

#include <QFile>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QDir>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <algorithm>

namespace {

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

} // namespace

Project::Project(QObject* parent)
    : QObject(parent),
      params_(new ParameterSet(this)),
      grid_(new GridDataset(this)),
      results_(new ResultDataset(this))
{
    connect(params_, &ParameterSet::parameterChanged, this, &Project::markDirty);
}

void Project::createNew(const QString& name)
{
    clearResultDatasetCache();
    document_ = WorkspaceDocument();
    document_.setName(name.trimmed().isEmpty() ? QStringLiteral("Untitled") : name.trimmed());
    projectFilePath_.clear();
    setDirty(false);
    emit layersChanged();
    emit projectChanged();
}

bool Project::loadProject(const QString& path, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    const QByteArray bytes = file.read(WorkspaceDocument::MaximumDocumentBytes + 1);
    if (file.error() != QFile::NoError) {
        if (error) *error = file.errorString();
        return false;
    }

    WorkspaceDocument candidate;
    bool migratedLegacy = false;
    if (!WorkspaceDocument::decode(bytes, &candidate, &migratedLegacy, error)) return false;

    clearResultDatasetCache();
    document_ = std::move(candidate);
    projectFilePath_ = QFileInfo(path).absoluteFilePath();

    if (!parFilePath().isEmpty()) params_->loadFromFile(parFilePath());
    if (!bathymetryPath().isEmpty()) {
        if (bathymetryPath().endsWith(QStringLiteral(".asc"), Qt::CaseInsensitive))
            grid_->loadASC(bathymetryPath());
        else
            grid_->loadZ(bathymetryPath());
    }
    // Result packages are admitted on first visible-layer use. This keeps
    // project opening bounded by the document and input grids while preserving
    // one verified cache shared by every window.

    setDirty(migratedLegacy);
    emit layersChanged();
    emit projectChanged();
    return true;
}

bool Project::saveProject(const QString& path, QString* error)
{
    emit aboutToSave();
    const QString destination = path.trimmed().isEmpty() ? projectFilePath_ : path;
    if (destination.isEmpty()) {
        if (error) *error = QStringLiteral("project has no destination path");
        return false;
    }
    QString encodeError;
    const QByteArray bytes = document_.encode(&encodeError);
    if (bytes.isEmpty()) {
        if (error) *error = encodeError;
        return false;
    }
    QSaveFile file(destination);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    if (file.write(bytes) != bytes.size()) {
        if (error) *error = file.errorString();
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    projectFilePath_ = QFileInfo(destination).absoluteFilePath();
    setDirty(false);
    emit projectChanged();
    return true;
}

void Project::setName(const QString& value)
{
    const QString normalized = value.trimmed();
    if (normalized.isEmpty() || normalized == document_.name()) return;
    document_.setName(normalized);
    markDirty();
}

void Project::synchronizeLegacyLayer(const QString& id, const WorkspaceLayerKind kind,
                                     const QString& name, const QString& path,
                                     const QString& datasetId)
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
    document_.upsertLayer(layer);
}

void Project::setParFilePath(const QString& path)
{
    if (document_.execution().parameterFile == path) return;
    document_.execution().parameterFile = path;
    synchronizeLegacyLayer(
        QStringLiteral("parameters"), WorkspaceLayerKind::Parameters,
        QStringLiteral("Parameters"), path);
    emit layersChanged();
    markDirty();
}

void Project::setBathymetryPath(const QString& path)
{
    if (document_.execution().bathymetryFile == path) return;
    document_.execution().bathymetryFile = path;
    synchronizeLegacyLayer(
        QStringLiteral("bathymetry"), WorkspaceLayerKind::Bathymetry,
        QStringLiteral("Bathymetry"), path);
    emit layersChanged();
    markDirty();
}

void Project::setResultDirectory(const QString& path)
{
    if (document_.execution().resultDirectory == path) {
        registerCurrentResultDataset(path);
        return;
    }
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
    document_.execution().simulatorExecutable = path;
    markDirty();
}

QString Project::addView(const QString& preferredId, const QString& name)
{
    const QString id = document_.addView(preferredId, name);
    if (!id.isEmpty()) {
        markDirty();
        emit viewChanged(id);
    }
    return id;
}

bool Project::removeView(const QString& id, QString* error)
{
    if (!document_.removeView(id, error)) return false;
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
    if (!document_.moveLayerInView(viewId, layerId, destinationIndex, error)) return false;
    markDirty();
    emit viewChanged(viewId);
    return true;
}

bool Project::setLayerState(const QString& viewId,
                            const WorkspaceLayerState& state,
                            QString* error)
{
    if (!document_.setLayerState(viewId, state, error)) return false;
    markDirty();
    emit viewChanged(viewId);
    return true;
}

bool Project::upsertLayer(const WorkspaceLayerData& layer, QString* error)
{
    if (!document_.upsertLayer(layer, error)) return false;
    markDirty();
    emit layersChanged();
    return true;
}

bool Project::removeLayer(const QString& id, QString* error)
{
    if (!document_.removeLayer(id, error)) return false;
    markDirty();
    emit layersChanged();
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
                                            QString* error)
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
    const WorkspaceLayerData* existingGroup = candidate.layer(groupId);
    bool changed = existingGroup == nullptr || !layersEqual(*existingGroup, group);
    if (!candidate.upsertLayer(group, error)) return {};

    const QString primaryId = datasetIds.contains(QStringLiteral("state_eta_max"))
        ? QStringLiteral("state_eta_max")
        : (datasetIds.contains(QStringLiteral("state_eta"))
               ? QStringLiteral("state_eta") : datasetIds.front());
    QStringList addedIds;
    for (const QString& datasetId : datasetIds) {
        const QString layerId = StableLayerId(
            QStringLiteral("result-"), stableRunId + QLatin1Char('-') + datasetId);
        const bool isNew = candidate.layer(layerId) == nullptr;
        WorkspaceLayerData layer;
        layer.id = layerId;
        layer.parentId = groupId;
        layer.kind = datasetId == QStringLiteral("state_eta")
            ? WorkspaceLayerKind::TimeFrame : WorkspaceLayerKind::ResultField;
        if (datasetId == QStringLiteral("state_eta")) {
            layer.name = QStringLiteral("Water surface elevation (final frame)");
        } else if (datasetId == QStringLiteral("state_eta_max")) {
            layer.name = QStringLiteral("Maximum water surface elevation");
        } else if (datasetId == QStringLiteral("state_u")) {
            layer.name = QStringLiteral("X velocity");
        } else if (datasetId == QStringLiteral("state_v")) {
            layer.name = QStringLiteral("Y velocity");
        } else if (datasetId == QStringLiteral("state_bathymetry")) {
            layer.name = QStringLiteral("Result bathymetry depth");
        } else {
            layer.name = datasetId;
        }
        layer.sourcePath = packagePath;
        layer.datasetId = datasetId;
        const WorkspaceLayerData* existingLayer = candidate.layer(layerId);
        changed = changed || existingLayer == nullptr ||
                  !layersEqual(*existingLayer, layer);
        if (!candidate.upsertLayer(layer, error)) return {};

        if (isNew) {
            for (const WorkspaceViewState& view : candidate.views()) {
                const auto found = std::find_if(
                    view.layers.cbegin(), view.layers.cend(),
                    [&layerId](const WorkspaceLayerState& state) {
                        return state.layerId == layerId;
                    });
                if (found == view.layers.cend()) continue;
                WorkspaceLayerState state = *found;
                state.visible = datasetId == primaryId;
                if (datasetId == QStringLiteral("state_eta") ||
                    datasetId == QStringLiteral("state_u") ||
                    datasetId == QStringLiteral("state_v")) {
                    state.palette = QStringLiteral("diverging");
                } else if (datasetId == QStringLiteral("state_bathymetry")) {
                    state.palette = QStringLiteral("terrain");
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
        document_ = std::move(candidate);
        markDirty();
        emit layersChanged();
    }
    return addedIds;
}

void Project::clearResultDatasetCache()
{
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

void Project::registerCurrentResultDataset(const QString& packagePath)
{
    if (!results_ || !results_->isLoaded() || packagePath.trimmed().isEmpty()) return;
    resultDatasetCache_.insert(CanonicalDataSourcePath(packagePath), results_);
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
        if (grid_ && grid_->isLoaded()) {
            dataset->setExpectedGridDims(grid_->rows(), grid_->cols());
        }
        return dataset;
    }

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

void Project::markDirty()
{
    setDirty(true);
    emit projectChanged();
}
