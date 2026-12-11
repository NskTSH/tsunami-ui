#include "DomainMapController.h"
#include <QDir>
#include "DomainMapTools.h"
#include "DomainBuilderWidget.h"
#include "DomainHierarchyEditor.h"
#include "DataSourceInspector.h"
#include "GridViewerWidget.h"
#include "model/DomainPreparationSpec.h"
#include "model/GridDataset.h"
#include "model/ModelDraft.h"
#include "model/Project.h"
#include "model/ProjectStorage.h"
#include "solver/PreparedBuildingGeometry.h"

#include <QJsonArray>
#include <QMap>
#include <QScopedValueRollback>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <limits>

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
QRect RootCrop(const QJsonObject& state, const GridDataset* grid)
{
    if (!state.value("crop_enabled").toBool()) return {0, 0, grid->cols(), grid->rows()};
    const int column = state.value("crop_column").toInt(), row = state.value("crop_row").toInt();
    const int columns = state.value("crop_columns").toInt(), rows = state.value("crop_rows").toInt();
    // Imported authoring fields are individually int-bounded. QRect stores
    // inclusive integer edges, so reject their overflowing sum before Qt can
    // construct it. An empty current template remains repairable by Draw.
    if (column < 0 || row < 0 || columns <= 0 || rows <= 0 ||
        static_cast<qint64>(column) + columns > std::numeric_limits<int>::max() ||
        static_cast<qint64>(row) + rows > std::numeric_limits<int>::max()) return {};
    return {column, row, columns, rows};
}
QRectF SceneRect(const DomainMapTools::Region& region)
{
    return {region.parentSceneRect.x() + region.cells.x() * region.parentCellSize,
        region.parentSceneRect.y() + region.cells.y() * region.parentCellSize,
        region.cells.width() * region.parentCellSize, region.cells.height() * region.parentCellSize};
}
QVector<DomainMapTools::Region> Regions(const QJsonObject& state, const GridDataset* grid)
{
    const QRect crop = RootCrop(state, grid);
    const int refinement = state.value("refinement_ratio").toInt(1);
    QVector<DomainMapTools::Region> regions{{QStringLiteral("root"), {}, crop,
        QRectF(0, 0, grid->cols(), grid->rows()), 1.0, grid->rows(), grid->cols()}};
    struct Parent { QRectF scene; double cell; qint64 rows, columns; };
    QMap<QString, Parent> parents{{QStringLiteral("root"), {QRectF(crop), 1.0 / refinement,
        static_cast<qint64>(crop.height()) * refinement, static_cast<qint64>(crop.width()) * refinement}}};
    for (const auto& value : state.value("definition").toObject().value("levels").toArray()) {
        const auto level = value.toObject();
        const auto parent = parents.constFind(level.value("parent").toString());
        if (parent == parents.cend() || parent->rows > std::numeric_limits<int>::max() || parent->columns > std::numeric_limits<int>::max()) continue;
        DomainMapTools::Region region{level.value("id").toString(), level.value("parent").toString(),
            QRect(level.value("column").toInt(), level.value("row").toInt(), level.value("columns").toInt(), level.value("rows").toInt()),
            parent->scene, parent->cell, static_cast<int>(parent->rows), static_cast<int>(parent->columns)};
        regions.append(region);
        const int ratio = level.value("ratio").toInt(2);
        parents.insert(region.id, {SceneRect(region), region.parentCellSize / ratio,
            static_cast<qint64>(region.cells.height()) * ratio, static_cast<qint64>(region.cells.width()) * ratio});
    }
    return regions;
}
}

DomainMapController::DomainMapController(Project* project, DomainBuilderWidget* builder, GridViewerWidget* viewer,
    DataSourceInspector* inspector, QObject* parent)
    : QObject(parent), project_(project), builder_(builder), viewer_(viewer), inspector_(inspector), tools_(viewer->domainMapTools())
{
    setObjectName(QStringLiteral("domainMapController"));
    connect(project, &Project::modelDraftChanged, this, &DomainMapController::refreshContext);
    connect(project, &Project::projectChanged, this, &DomainMapController::refreshContext);
    connect(project->gridDataset(), &GridDataset::dataLoaded, this, &DomainMapController::refreshContext);
    connect(viewer, &GridViewerWidget::terrainContextChanged, this, &DomainMapController::refreshContext);
    connect(viewer, &GridViewerWidget::prepareDomainInteractionChange, this, [this](bool* allowed) {
        QString error;
        if (!commitPendingEdits(&error)) { *allowed = false; reject(error); }
    });
    connect(inspector, &DataSourceInspector::sourceContextChanged, this, [this] { refreshContext(); });
    connect(inspector, &DataSourceInspector::inspectionFinished, this, [this] { refreshContext(); });
    auto* hierarchy = builder->hierarchyEditor();
    connect(hierarchy, &DomainHierarchyEditor::selectionChangeRequested, this, [this](const QString& id, bool* allowed) {
        if (hasPendingEdits()) *allowed = tools_->setSelectedId(id);
    });
    connect(hierarchy, &DomainHierarchyEditor::selectionChanged, this, &DomainMapController::selectMapRegion);
    connect(tools_, &DomainMapTools::selectionChanged, this, &DomainMapController::mapRegionSelected);
    connect(tools_, &DomainMapTools::toolStateChanged, this, [this, previousMode = tools_->mode()]() mutable {
        const auto mode = tools_->mode();
        if (mode == previousMode) return;
        previousMode = mode;
        if (mode != DomainMapTools::Mode::Navigate) mapRegionSelected(tools_->selectedId());
    });
    connect(tools_, &DomainMapTools::interactionChanged, this, [this](bool pending) {
        if (pending && project_) {
            originalDraft_ = project_->modelDraft().domainPreparation;
            QString reason; if (!context(originalContext_, &reason)) originalContext_.clear();
        } else { originalDraft_ = {}; originalContext_.clear(); }
        emit pendingEditsChanged(pending);
        if (!pending && !publishing_ && !destroying_) QTimer::singleShot(0, this, &DomainMapController::refreshContext);
    });
    connect(tools_, &DomainMapTools::regionChangeRequested, this, &DomainMapController::publish);
    connect(tools_, &DomainMapTools::validationFailed, this, &DomainMapController::reject);
    connect(tools_,&DomainMapTools::proposalEdited,this,[this] {
        if(authoringGeneration_!=std::numeric_limits<quint64>::max())++authoringGeneration_;
        emit pendingEditsChanged(hasPendingEdits());
    });
    refreshContext();
}
DomainMapController::~DomainMapController() { destroying_ = true; cancelBackgroundWork(); }
bool DomainMapController::hasPendingEdits() const { return tools_ && tools_->hasPendingInteraction(); }
void DomainMapController::reject(const QString& text)
{ mutationError_ = text; status_ = text; if (tools_) tools_->setDiagnostic(text); emit statusChanged(text); }
void DomainMapController::discardPendingEdits() { if (tools_) tools_->cancelInteraction(); mutationError_.clear(); }
void DomainMapController::cancelBackgroundWork()
{
    ready_ = false;
    if (tools_) tools_->setContext(nullptr, {}, false, hasPendingEdits());
}
bool DomainMapController::context(QByteArray& key, QString* error) const
{
    if (!project_ || !viewer_ || !inspector_ || inspector_->project() != project_ || !viewer_->terrainEditingPresentation())
        return Fail(error, tr("ROI editing requires the visible source terrain without results or overlays."));
    const auto* grid = project_->gridDataset();
    const auto& domain = project_->modelDraft().domainPreparation;
    if (!grid->isLoaded() || !grid->isGeoreferenced() || !std::isfinite(grid->cellSize()) || grid->cellSize() <= 0 ||
        grid->rows() <= 0 || grid->cols() <= 0 || grid->rows() > static_cast<int>(DataSourceInspector::MaximumCells) / grid->cols())
        return Fail(error, tr("ROI editing requires a bounded registered source raster."));
    if (!(QDir::cleanPath(QDir::fromNativeSeparators(project_->bathymetryPath()))==QDir::cleanPath(QDir::fromNativeSeparators(domain.value("source_path").toString()))) ||
        !inspector_->verifiedDisplayedSource() || inspector_->contextKey().isEmpty())
        return Fail(error, tr("Preview and verify the declared source raster. Prepared grids are not editable source geometry."));
    if (!PreparedBuildingGeometry::metricCrsSupported(domain.value("horizontal_crs").toString()) || domain.value("vertical_datum").toString().trimmed().isEmpty())
        return Fail(error, tr("ROI editing requires an explicit supported metric CRS and vertical datum; no reprojection is performed."));
    if (grid->rasterImportOptions() != AuthoringImport(*project_,project_->bathymetryPath()))
        return Fail(error, tr("Source interpretation changed; reload and verify the displayed preview."));
    key = inspector_->contextKey();
    return true;
}
void DomainMapController::refreshContext()
{
    if (destroying_ || !tools_) return;
    QByteArray key; QString reason;
    ready_ = context(key, &reason) && (!hasPendingEdits() || key == originalContext_);
    QVector<DomainMapTools::Region> regions;
    if (project_ && project_->gridDataset()->isLoaded()) regions = Regions(project_->modelDraft().domainPreparation, project_->gridDataset());
    tools_->setContext(ready_ ? project_->gridDataset() : nullptr, regions, ready_, hasPendingEdits());
    if (!synchronizingSelection_) mapSelection_ = tools_->selectedId();
    status_ = ready_ ? tr("Source-cell ROI authoring. Root crop uses source cells; each child uses its parent's refined cells.")
        : !reason.isEmpty() ? reason : tr("The pending ROI belongs to another source context. Restore it or Cancel.");
    if (!ready_ || !hasPendingEdits()) tools_->setDiagnostic(status_);
    emit statusChanged(status_);
    if (builder_ && !hasPendingEdits()) selectMapRegion(builder_->hierarchyEditor()->selectedId());
}

void DomainMapController::selectMapRegion(const QString& id)
{
    if (synchronizingSelection_ || !ready_ || !tools_ || !project_ || !builder_ ||
        id == tools_->selectedId()) return;
    // Local hierarchy drafts can contain regions that are not on the source map yet.
    const auto regions = Regions(project_->modelDraft().domainPreparation, project_->gridDataset());
    if (std::none_of(regions.cbegin(), regions.cend(), [&id](const auto& region) { return region.id == id; })) return;

    const QScopedValueRollback<bool> selecting(synchronizingSelection_, true);
    if (tools_->setSelectedId(id)) mapSelection_ = id;
    else builder_->hierarchyEditor()->setSelectedId(tools_->selectedId());
}

void DomainMapController::mapRegionSelected(const QString& id)
{
    if (synchronizingSelection_ || !builder_) return;
    const QScopedValueRollback<bool> selecting(synchronizingSelection_, true);
    if (!builder_->hierarchyEditor()->setSelectedId(id)) {
        tools_->setSelectedId(mapSelection_);
        reject(tr("Resolve the hierarchy edits before changing the region."));
        return;
    }
    mapSelection_ = id;
    emit showHierarchyRequested();
}
bool DomainMapController::candidate(const QString& id, const QRect& rect, QJsonObject& state, QString* error) const
{
    if (!project_) return Fail(error, tr("The project was closed."));
    state = project_->modelDraft().domainPreparation;
    if (rect.x() < 0 || rect.y() < 0 || rect.width() <= 0 || rect.height() <= 0)
        return Fail(error, tr("ROI requires a nonnegative origin and positive cell dimensions."));
    if (id == QLatin1String("root")) {
        state.insert("crop_enabled", true); state.insert("crop_column", rect.x()); state.insert("crop_row", rect.y());
        state.insert("crop_columns", rect.width()); state.insert("crop_rows", rect.height());
    } else {
        auto definition = state.value("definition").toObject(); auto levels = definition.value("levels").toArray(); bool found = false;
        for (qsizetype i = 0; i < levels.size(); ++i) {
            auto level = levels.at(i).toObject(); if (level.value("id").toString() != id) continue;
            level.insert("column", rect.x()); level.insert("row", rect.y()); level.insert("columns", rect.width()); level.insert("rows", rect.height()); levels[i] = level; found = true; break;
        }
        if (!found) return Fail(error, tr("The selected child no longer exists; Cancel and select the current region."));
        definition.insert("levels", levels); state.insert("definition", definition); state.insert("definition_enabled", true);
    }
    state.insert("prepared_manifest_path", QString());
    if (!ModelDraft::validateDomainPreparation(state, error)) return false;
    const auto* grid = project_->gridDataset(); const auto crop = RootCrop(state, grid);
    const qint64 right = static_cast<qint64>(crop.x()) + crop.width(), bottom = static_cast<qint64>(crop.y()) + crop.height();
    const qint64 refinement = state.value("refinement_ratio").toInt(1);
    const qint64 rows = static_cast<qint64>(crop.height()) * refinement, columns = static_cast<qint64>(crop.width()) * refinement;
    if (crop.x() < 0 || crop.y() < 0 || right > grid->cols() || bottom > grid->rows() || rows <= 0 || columns <= 0 ||
        rows > 1000000 || columns > 1000000 || rows > 1000000 / columns)
        return Fail(error, tr("Root crop/refinement exceeds the source extent or 1,000,000-cell geometry budget."));
    if (!DomainPreparationSpec::validateDefinition(state.value("definition").toObject(), static_cast<int>(rows), static_cast<int>(columns), error)) return false;
    for (int row = crop.y(); row < bottom; ++row) for (int column = crop.x(); column < right; ++column)
        if (!grid->isValidCell(row, column) || !std::isfinite(grid->value(row, column)))
            return Fail(error, tr("The selected crop includes NODATA or nonfinite terrain. Correct the ROI; masked cells outside it are allowed."));
    return true;
}
void DomainMapController::publish(const QString& id, const QRect& expected, const QRect& proposed)
{
    if(sharedCommit_){QString error;if(!sharedCommit_(&error))reject(error);return;}
    mutationError_.clear(); QString error; bool allowed = true;
    bool expectedMatches = false;
    if (project_ && hasPendingEdits()) for (const auto& region : Regions(originalDraft_, project_->gridDataset()))
        if (region.id == id && region.cells == expected) expectedMatches = true;
    if (!expectedMatches) { reject(tr("The pending ROI's original region binding is invalid. Cancel and select it again.")); return; }
    emit prepareModelMutation(&allowed, &error);
    if (!allowed || !builder_ || !builder_->commitPendingDraft(&error)) { reject(error.isEmpty() ? tr("Resolve pending model forms before applying the ROI.") : error); return; }
    QByteArray key;
    if (!context(key, &error) || key != originalContext_ || project_->modelDraft().domainPreparation != originalDraft_) {
        reject(error.isEmpty() ? tr("Another window changed the domain or source. The ROI is retained; Cancel and retry against the new draft.") : error); return;
    }
    QJsonObject next;
    if (!candidate(id, proposed, next, &error)) { reject(error); return; }
    const QScopedValueRollback<bool> publishing(publishing_, true);
    if (!project_->setDomainPreparationDraft(next, &error)) { reject(error); return; }
    tools_->cancelInteraction(); mutationError_.clear(); refreshContext();
}
bool DomainMapController::commitPendingEdits(QString* error)
{
    if (error) error->clear();
    if (!hasPendingEdits()) return true;
    if(sharedCommit_)return sharedCommit_(error);
    mutationError_.clear();
    if (!tools_->finishInteraction(error) || hasPendingEdits())
        return Fail(error, !mutationError_.isEmpty() ? mutationError_ : error && !error->isEmpty() ? *error : tr("Finish or cancel the pending ROI."));
    return true;
}


bool DomainMapController::capturePendingModel(ModelDraft& base,ModelDraft& proposed,QString* error) const
{
    if(!project_)return Fail(error,tr("The project was closed."));
    base=proposed=project_->modelDraft();
    if(!hasPendingEdits())return true;
    QByteArray key;
    if(!tools_ || !context(key,error) || key!=originalContext_ ||
       project_->modelDraft().domainPreparation!=originalDraft_)
        return Fail(error,tr("The pending ROI belongs to a changed source or domain; its geometry is retained."));
    DomainMapTools::Region original; QRect rect;
    if(!tools_->capturePendingRegion(original,rect,error))return false;
    bool found=false;
    for(const auto& region:Regions(originalDraft_,project_->gridDataset()))
        if(region.id==original.id && region.cells==original.cells)found=true;
    if(!found)return Fail(error,tr("The pending ROI has a different original region."));
    QJsonObject state;
    if(!candidate(original.id,rect,state,error))return false;
    base.domainPreparation=originalDraft_; proposed.domainPreparation=state;
    return true;
}
void DomainMapController::acceptSharedModel(const ModelDraft&)
{
    const QScopedValueRollback<bool> publishing(publishing_,true);
    if(tools_)tools_->cancelInteraction();
    mutationError_.clear(); refreshContext();
}
