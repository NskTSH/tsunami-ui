#include "assistant/WorkspaceAssistantHost.h"

#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/ProjectNode.h"
#include "ui/ColorSchemeCatalog.h"
#include "ui/GridViewerWidget.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QUuid>

#include <cmath>

using namespace assistant;

namespace {

constexpr int MaximumCells = 32;

QJsonObject Property(const QString& type, const QString& description, QJsonObject extra = {})
{
    extra.insert(QStringLiteral("type"), type);
    extra.insert(QStringLiteral("description"), description);
    return extra;
}

QJsonObject Schema(const QJsonObject& properties = {}, const QStringList& required = {})
{
    return {{"type", "object"}, {"properties", properties}, {"required", QJsonArray::fromStringList(required)},
            {"additionalProperties", false}};
}

QString Json(const QJsonValue& value)
{
    if (value.isObject()) return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
    if (value.isArray()) return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
    return value.toVariant().toString();
}

ToolResult Ok(const QJsonValue& value) { return {{}, true, Json(value)}; }
ToolResult Error(const QString& message) { return {{}, false, message}; }

bool HasColourScale(const WorkspaceLayerKind kind)
{
    return kind == WorkspaceLayerKind::Bathymetry || kind == WorkspaceLayerKind::ResultField ||
           kind == WorkspaceLayerKind::TimeFrame;
}

bool IsResult(const WorkspaceLayerKind kind)
{
    return kind == WorkspaceLayerKind::ResultField || kind == WorkspaceLayerKind::TimeFrame;
}

QString RangeText(const WorkspaceLayerState& state)
{
    if (!state.rangeMinimum || !state.rangeMaximum) return QObject::tr("automatic range");
    return QStringLiteral("%1 .. %2").arg(*state.rangeMinimum, 0, 'g', 6).arg(*state.rangeMaximum, 0, 'g', 6);
}

} // namespace

WorkspaceAssistantHost::WorkspaceAssistantHost(Project* project, QString viewId, GridViewerWidget* viewer,
                                               Commands commands, QObject* parent)
    : QObject(parent), project_(project), viewId_(std::move(viewId)), viewer_(viewer),
      commands_(std::move(commands)), unsavedKey_(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    registerTools();
}

void WorkspaceAssistantHost::setTarget(const QString& viewId, GridViewerWidget* viewer)
{
    viewId_ = viewId;
    viewer_ = viewer;
}

QString WorkspaceAssistantHost::addFolderReference(const QString& path)
{
    const QString ref = QStringLiteral("folder-%1").arg(folders_.size() + 1);
    folders_.insert(ref, QDir::cleanPath(path));
    return ref;
}

QString WorkspaceAssistantHost::projectKey() const
{
    const QString path = project_ ? project_->projectFilePath() : QString();
    return path.isEmpty() ? QStringLiteral("unsaved:") + unsavedKey_ : QDir::cleanPath(path);
}

QString WorkspaceAssistantHost::systemPrompt() const
{
    QString prompt = tr(
        "You are the assistant of TsunamiSimUI, an application for tsunami modelling: terrain (bathymetry), "
        "calculation parameters and result packages of calculations shown as layers of a map. "
        "Use the tools to look at the open project before answering; never invent values, layer ids or files. "
        "Tools that change the project need the user's approval: before calling one, say in one sentence "
        "what you will change. Depths and heights are in metres and times in seconds unless a tool says "
        "otherwise. Answer briefly, in the language of the user.");
    if (project_) prompt += tr("\nOpen project: %1.").arg(project_->name().isEmpty() ? tr("untitled") : project_->name());
    if (!folders_.isEmpty()) {
        prompt += tr("\nFolders the user attached (use their reference):");
        for (auto it = folders_.cbegin(); it != folders_.cend(); ++it)
            prompt += QStringLiteral("\n- %1: %2").arg(it.key(), QFileInfo(it.value()).fileName());
    }
    return prompt;
}

QJsonObject WorkspaceAssistantHost::layerJson(const QString& layerId) const
{
    const WorkspaceLayerData* layer = project_ ? project_->document().layer(layerId) : nullptr;
    const WorkspaceViewState* view = project_ ? project_->view(viewId_) : nullptr;
    if (!layer || !view) return {};
    QJsonObject result{{"id", layer->id}, {"name", layer->name}, {"kind", WorkspaceLayerKindToString(layer->kind)}};
    if (!layer->sourcePath.isEmpty()) result.insert("source", QFileInfo(layer->sourcePath).fileName());
    if (!layer->datasetId.isEmpty()) result.insert("dataset", layer->datasetId);
    for (const WorkspaceLayerState& state : view->layers) {
        if (state.layerId != layerId) continue;
        result.insert("visible", state.visible);
        result.insert("opacity", state.opacity);
        if (HasColourScale(layer->kind)) {
            result.insert("palette", ColorSchemeCatalog::instance().nameOfReference(state.palette).isEmpty()
                                         ? QStringLiteral("(own scheme)")
                                         : ColorSchemeCatalog::instance().nameOfReference(state.palette));
            if (state.rangeMinimum && state.rangeMaximum)
                result.insert("range", QJsonArray{*state.rangeMinimum, *state.rangeMaximum});
            else
                result.insert("range", QStringLiteral("automatic"));
        }
    }
    if (viewer_ && viewer_->activeResultLayerId() == layerId) result.insert("selected_result", true);
    return result;
}

void WorkspaceAssistantHost::registerTools()
{
    const auto add = [this](ToolSpec spec, std::function<ToolResult(const QJsonObject&)> execute,
                            std::function<ToolPreview(const QJsonObject&)> preview = {}) {
        if (spec.effect == ToolEffect::Change) {
            // The approval card names the map; the change is applied to that map.
            const QString name = spec.name;
            const auto key = [name](const QJsonObject& arguments) {
                return name + QLatin1Char('\x1f') + QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
            };
            auto shown = std::move(preview);
            preview = [this, key, shown](const QJsonObject& arguments) {
                pinned_.insert(key(arguments), {viewId_, viewer_});
                ToolPreview result = shown ? shown(arguments) : ToolPreview{};
                const WorkspaceViewState* view = project_ ? project_->view(viewId_) : nullptr;
                if (result.ok && view)
                    result.summary = tr("%1 Map: %2.").arg(result.summary, ProjectNode::DisplayName(*view, true)).trimmed();
                return result;
            };
            auto run = std::move(execute);
            execute = [this, key, run](const QJsonObject& arguments) {
                const auto pin = pinned_.take(key(arguments));
                if (pin.viewId.isEmpty()) return run(arguments);
                if (!project_ || !project_->view(pin.viewId))
                    return Error(tr("The map this change was approved for is closed."));
                const QString activeView = viewId_;
                const QPointer<GridViewerWidget> activeViewer = viewer_;
                viewId_ = pin.viewId;
                viewer_ = pin.viewer;
                const auto restore = qScopeGuard([&] { viewId_ = activeView; viewer_ = activeViewer; });
                return run(arguments);
            };
        }
        QString error;
        const bool added = tools_.add({std::move(spec), std::move(preview), std::move(execute)}, &error);
        Q_ASSERT_X(added, "WorkspaceAssistantHost", qPrintable(error));
    };
    const auto stateOf = [this](const QString& layerId) -> std::optional<WorkspaceLayerState> {
        const WorkspaceViewState* view = project_ ? project_->view(viewId_) : nullptr;
        if (!view) return std::nullopt;
        for (const WorkspaceLayerState& state : view->layers)
            if (state.layerId == layerId) return state;
        return std::nullopt;
    };

    add({QStringLiteral("describe_workspace"),
         tr("Summary of the open project: terrain, parameters, layers and the selected result."), Schema()},
        [this](const QJsonObject&) {
            if (!project_) return Error(tr("The window has no project."));
            QJsonObject terrain{{"path", QFileInfo(project_->bathymetryPath()).fileName()}};
            if (const GridDataset* grid = project_->gridDataset(); grid && grid->isLoaded()) {
                terrain.insert("rows", grid->rows());
                terrain.insert("columns", grid->cols());
                terrain.insert("value_range_m", QJsonArray{grid->minValue(), grid->maxValue()});
                terrain.insert("georeferenced", grid->isGeoreferenced());
                if (grid->isGeoreferenced())
                    terrain.insert("lower_left_and_cell", QJsonArray{grid->xllCorner(), grid->yllCorner(), grid->cellSize()});
            } else {
                terrain.insert("loaded", false);
            }
            QJsonObject result{{"project", project_->name()},
                               {"saved_to", QFileInfo(project_->projectFilePath()).fileName()},
                               {"unsaved_changes", project_->isDirty()},
                               {"terrain", terrain},
                               {"parameters_file", QFileInfo(project_->parFilePath()).fileName()},
                               {"parameters_available", project_->parametersAvailable()},
                               {"layers", static_cast<int>(project_->layers().size())}};
            if (viewer_ && !viewer_->activeResultLayerId().isEmpty())
                result.insert("selected_result", QJsonObject{{"layer_id", viewer_->activeResultLayerId()},
                                                             {"description", viewer_->activeResultDescription()}});
            return Ok(result);
        });

    add({QStringLiteral("list_layers"), tr("The layers of the map with visibility, palette and range."), Schema()},
        [this](const QJsonObject&) {
            if (!project_) return Error(tr("The window has no project."));
            QJsonArray layers;
            const WorkspaceViewState* view = project_->view(viewId_);
            if (view)
                for (const WorkspaceLayerState& state : view->layers) layers.append(layerJson(state.layerId));
            return Ok(QJsonObject{{"layers", layers}});
        });

    add({QStringLiteral("read_layer_values"),
         tr("Values of a layer at grid cells (row 0 is the northern row, column 0 the western column). "
            "Terrain values are in metres as loaded (positive values are water depth). A result layer must "
            "be the selected result."),
         Schema({{"layer_id", Property("string", tr("Layer id from list_layers"))},
                 {"cells", Property("array", tr("Up to 32 cells as objects {\"row\": int, \"col\": int}"),
                                    {{"maxItems", MaximumCells}})}},
                {"layer_id", "cells"})},
        [this](const QJsonObject& arguments) {
            if (!project_) return Error(tr("The window has no project."));
            const QString id = arguments.value("layer_id").toString();
            const WorkspaceLayerData* layer = project_->document().layer(id);
            if (!layer) return Error(tr("There is no layer '%1'; call list_layers.").arg(id));
            const QJsonArray cells = arguments.value("cells").toArray();
            if (cells.isEmpty()) return Error(tr("Give at least one cell."));
            std::shared_ptr<FrameData> frame;
            if (IsResult(layer->kind)) {
                if (!viewer_ || viewer_->activeResultLayerId() != id || !(frame = viewer_->activeFrame()))
                    return Error(tr("Layer '%1' is not the selected result; call select_layer first.").arg(layer->name));
            } else if (layer->kind != WorkspaceLayerKind::Bathymetry) {
                return Error(tr("Layer '%1' has no cell values.").arg(layer->name));
            }
            const GridDataset* grid = project_->gridDataset();
            if (!frame && (!grid || !grid->isLoaded())) return Error(tr("The terrain is not loaded."));
            QJsonArray values;
            for (const QJsonValue& value : cells) {
                const QJsonObject cell = value.toObject();
                if (!cell.value("row").isDouble() || !cell.value("col").isDouble())
                    return Error(tr("Each cell needs integer 'row' and 'col'."));
                const int row = cell.value("row").toInt(-1), column = cell.value("col").toInt(-1);
                QJsonObject entry{{"row", row}, {"col", column}};
                const int rows = frame ? frame->rows : grid->rows(), columns = frame ? frame->cols : grid->cols();
                if (row < 0 || column < 0 || row >= rows || column >= columns) {
                    entry.insert("error", tr("outside the %1 x %2 grid").arg(rows).arg(columns));
                } else if (frame) {
                    const double v = frame->value(row, column);
                    if (std::isfinite(v)) entry.insert("value", v); else entry.insert("no_data", true);
                } else if (!grid->isValidCell(row, column)) {
                    entry.insert("no_data", true);
                } else {
                    entry.insert("value_m", grid->value(row, column));
                }
                values.append(entry);
            }
            QJsonObject result{{"layer", layer->name}, {"values", values}};
            if (frame) result.insert("result", viewer_->activeResultDescription());
            return Ok(result);
        });

    add({QStringLiteral("read_parameters"), tr("The calculation parameters of the project (time step, steps, grid, sources)."), Schema()},
        [this](const QJsonObject&) {
            if (!project_ || !project_->parameterSet()) return Error(tr("The window has no project."));
            if (!project_->parametersAvailable()) return Error(tr("The project's parameter file is missing; repair the inputs first."));
            QJsonObject snapshot = project_->parameterSet()->toSnapshot();
            snapshot.insert("parameters_file", QFileInfo(project_->parFilePath()).fileName());
            return Ok(snapshot);
        });

    add({QStringLiteral("list_palettes"), tr("Names of the colour palettes that can be applied to a layer."), Schema()},
        [](const QJsonObject&) {
            return Ok(QJsonObject{{"palettes", QJsonArray::fromStringList(ColorSchemeCatalog::instance().names())}});
        });

    add({QStringLiteral("select_layer"),
         tr("Make a result layer the selected result: the legend, cursor probe and analysis follow it."),
         Schema({{"layer_id", Property("string", tr("Result layer id from list_layers"))}}, {"layer_id"}),
         ToolEffect::Change},
        [this](const QJsonObject& arguments) {
            const QString id = arguments.value("layer_id").toString();
            QString error;
            if (!viewer_ || !viewer_->selectWorkspaceResult(id, {}, &error))
                return Error(error.isEmpty() ? tr("The layer cannot be selected.") : error);
            return Ok(QJsonObject{{"selected", id}, {"note", tr("The frame loads in the background; read values after it is shown.")}});
        },
        [this](const QJsonObject& arguments) {
            const QString id = arguments.value("layer_id").toString();
            const WorkspaceLayerData* layer = project_ ? project_->document().layer(id) : nullptr;
            if (!layer) return ToolPreview{false, {}, tr("There is no layer '%1'.").arg(id)};
            if (!IsResult(layer->kind)) return ToolPreview{false, {}, tr("'%1' is not a result layer.").arg(layer->name)};
            return ToolPreview{true, tr("Select the result «%1» for the legend, probe and analysis.").arg(layer->name), {}};
        });

    const auto paletteChange = [this, stateOf](const QJsonObject& arguments, WorkspaceLayerState* changed,
                                               QString* summary) -> QString {
        const QString id = arguments.value("layer_id").toString();
        const WorkspaceLayerData* layer = project_ ? project_->document().layer(id) : nullptr;
        if (!layer) return tr("There is no layer '%1'; call list_layers.").arg(id);
        if (!HasColourScale(layer->kind)) return tr("'%1' has no colour scale.").arg(layer->name);
        const auto state = stateOf(id);
        if (!state) return tr("The layer is not in this view.");
        WorkspaceLayerState next = *state;
        auto& catalog = ColorSchemeCatalog::instance();
        if (arguments.contains("palette")) {
            const QString name = arguments.value("palette").toString();
            if (!catalog.exists(name)) return tr("There is no palette '%1'; call list_palettes.").arg(name);
            next.palette = catalog.referenceOf(name);
        }
        const bool automatic = arguments.value("automatic").toBool(false);
        const bool hasMinimum = arguments.contains("minimum"), hasMaximum = arguments.contains("maximum");
        if (automatic && (hasMinimum || hasMaximum)) return tr("Give either automatic or minimum and maximum.");
        if (hasMinimum != hasMaximum) return tr("Give both minimum and maximum.");
        if (automatic) {
            next.rangeMinimum.reset();
            next.rangeMaximum.reset();
        } else if (hasMinimum) {
            const double low = arguments.value("minimum").toDouble(), high = arguments.value("maximum").toDouble();
            if (!std::isfinite(low) || !std::isfinite(high) || !(low < high)) return tr("The minimum must be below the maximum.");
            next.rangeMinimum = low;
            next.rangeMaximum = high;
        }
        if (next.palette == state->palette && next.rangeMinimum == state->rangeMinimum && next.rangeMaximum == state->rangeMaximum)
            return tr("Nothing would change.");
        const auto paletteName = [&catalog](const QString& reference) {
            const QString name = catalog.nameOfReference(reference);
            return name.isEmpty() ? tr("own scheme") : name;
        };
        QStringList parts;
        if (next.palette != state->palette)
            parts << tr("palette %1 → %2").arg(paletteName(state->palette), paletteName(next.palette));
        if (next.rangeMinimum != state->rangeMinimum || next.rangeMaximum != state->rangeMaximum)
            parts << tr("range %1 → %2").arg(RangeText(*state), RangeText(next));
        *summary = tr("Layer «%1»: %2.").arg(layer->name, parts.join(QStringLiteral(", ")));
        *changed = next;
        return {};
    };
    add({QStringLiteral("set_palette_range"),
         tr("Change the palette and/or the colour range of a layer (one Undo step)."),
         Schema({{"layer_id", Property("string", tr("Layer id from list_layers"))},
                 {"palette", Property("string", tr("Palette name from list_palettes"))},
                 {"automatic", Property("boolean", tr("true: range follows the data"))},
                 {"minimum", Property("number", tr("Lower end of the range"))},
                 {"maximum", Property("number", tr("Upper end of the range"))}},
                {"layer_id"}),
         ToolEffect::Change},
        [this, paletteChange](const QJsonObject& arguments) {
            WorkspaceLayerState changed;
            QString summary;
            if (const QString error = paletteChange(arguments, &changed, &summary); !error.isEmpty()) return Error(error);
            QString error;
            if (!project_->setLayerState(viewId_, changed, &error)) return Error(error);
            return Ok(QJsonObject{{"applied", summary}, {"undo", tr("Edit > Undo reverts it.")}});
        },
        [paletteChange](const QJsonObject& arguments) {
            WorkspaceLayerState changed;
            QString summary;
            const QString error = paletteChange(arguments, &changed, &summary);
            return error.isEmpty() ? ToolPreview{true, summary, {}} : ToolPreview{false, {}, error};
        });

    add({QStringLiteral("open_result_package"),
         tr("Open a calculation result package from a folder the user attached; its fields become layers."),
         Schema({{"ref", Property("string", tr("Reference of an attached folder"))}}, {"ref"}),
         ToolEffect::Change},
        [this](const QJsonObject& arguments) {
            const QString path = folders_.value(arguments.value("ref").toString());
            if (path.isEmpty() || !commands_.openResultPackage) return Error(tr("Unknown folder reference."));
            commands_.openResultPackage(path, viewId_);   // the map the change was approved for
            return Ok(QJsonObject{{"started", QFileInfo(path).fileName()},
                                  {"note", tr("Loading runs in the background; call list_layers after it finishes.")}});
        },
        [this](const QJsonObject& arguments) {
            const QString path = folders_.value(arguments.value("ref").toString());
            if (path.isEmpty()) return ToolPreview{false, {}, tr("Unknown folder reference; ask the user to attach the folder.")};
            return ToolPreview{true, tr("Open the result package «%1» and add its fields as layers.")
                                         .arg(QFileInfo(path).fileName()), {}};
        });
}
