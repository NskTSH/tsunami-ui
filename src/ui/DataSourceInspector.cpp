#include "DataSourceInspector.h"
#include "PropertyGrid.h"

#include "model/GridDataset.h"
#include "model/PreparedDomain.h"
#include "model/Project.h"
#include "model/ProjectMountLease.h"
#include "model/ProjectStorage.h"
#include "solver/PreparedBuildingGeometry.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QThread>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QMap>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include "model/QtThreadRetirementGroup.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <exception>
#include <limits>

namespace {
QString Number(double value) { return QString::number(value, 'g', 12); }
QString Text(const QJsonValue& value)
{
    if (value.isString()) return value.toString();
    if (value.isBool()) return value.toBool() ? QObject::tr("Yes") : QObject::tr("No");
    if (value.isDouble()) return Number(value.toDouble());
    if (value.isNull() || value.isUndefined()) return QObject::tr("Unknown");
    return QString::fromUtf8(QJsonDocument(value.isObject() ? value.toObject() : QJsonObject{{"value", value}}).toJson(QJsonDocument::Compact));
}
bool PathMayBeInspected(const QString& path)
{
    if (path.isEmpty()) return false;
    const auto absolute = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    for (const auto& part : absolute.split('/', Qt::SkipEmptyParts)) {
        const auto lower = part.toCaseFolded();
        if (lower == "secrets" || lower == ".env" || lower.startsWith(".env.") || lower.endsWith(".pfx") ||
            lower.endsWith(".key") || lower.endsWith(".pem")) return false;
    }
    return true;
}
bool SafeRegularFile(const QString& path)
{
    if (!PathMayBeInspected(path)) return false;
    const auto absolute = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (!QFileInfo(path).isFile()) return false;
    QString current = absolute;
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo entry(current);
        if (entry.isSymLink() || entry.isJunction()) return false;
        const auto parent = entry.absolutePath();
        if (parent == current) return true;
        current = parent;
    }
    return false;
}
bool PreparedBudget(const QString& path, QString* error, const LoadControl& control)
{
    const auto fail = [error](const QString& text) { if (error) *error = text; return false; };
    if (!SafeRegularFile(path) || QFileInfo(path).size() > 1024 * 1024)
        return fail(QObject::tr("Prepared-root manifest is unavailable or exceeds the 1 MiB inspection budget."));
    QFile file(path);
    QByteArray bytes;
    if (!file.open(QIODevice::ReadOnly) || !LoadIo::ReadDocument(file, 1024 * 1024, bytes, control, "source_inspector_manifest"))
        return fail(QObject::tr("Could not read the prepared-root manifest, or inspection was cancelled."));
    const auto document = QJsonDocument::fromJson(bytes).object();
    QVector<QJsonObject> artifacts{document.value("grid").toObject()};
    if (document.value("mesh").isObject()) artifacts.append(document.value("mesh").toObject());
    for (const auto& entry : document.value("hierarchy").toObject().value("levels").toArray()) {
        if (artifacts.size() >= 34) return fail(QObject::tr("Prepared domain exceeds the inspection artifact budget."));
        artifacts.append(entry.toObject().value("grid").toObject());
    }
    const auto directory = QFileInfo(path).absoluteDir();
    const auto prefix = QDir::fromNativeSeparators(directory.canonicalPath()) + '/';
    quint64 total = static_cast<quint64>(bytes.size());
    for (const auto& artifact : artifacts) {
        if (control.isCancelled()) return false;
        const auto relative = artifact.value("path").toString();
        const auto absolute = QDir::fromNativeSeparators(QFileInfo(directory.filePath(relative)).absoluteFilePath());
        const auto size = QFileInfo(absolute).size();
        if (relative.isEmpty() || QDir::isAbsolutePath(relative) || !absolute.startsWith(prefix, Qt::CaseInsensitive) ||
            !SafeRegularFile(absolute) || size < 0 || static_cast<quint64>(size) > DataSourceInspector::MaximumFileBytes - total)
            return fail(QObject::tr("Prepared domain has unsafe artifacts or exceeds the 64 MiB inspection budget."));
        total += static_cast<quint64>(size);
    }
    return true;
}
QString Label(const QString& key)
{
    static const QMap<QString, const char*> labels{
        {"path", QT_TRANSLATE_NOOP("QObject", "Selected terrain")}, {"availability", QT_TRANSLATE_NOOP("QObject", "File availability")},
        {"format", QT_TRANSLATE_NOOP("QObject", "Format")}, {"file_size_bytes", QT_TRANSLATE_NOOP("QObject", "File size [bytes]")},
        {"source_sha256", QT_TRANSLATE_NOOP("QObject", "Current source SHA-256")}, {"rows", QT_TRANSLATE_NOOP("QObject", "Rows")},
        {"columns", QT_TRANSLATE_NOOP("QObject", "Columns")}, {"total_cells", QT_TRANSLATE_NOOP("QObject", "Cells")},
        {"valid_cells", QT_TRANSLATE_NOOP("QObject", "Valid cells")}, {"nodata_cells", QT_TRANSLATE_NOOP("QObject", "NODATA cells")},
        {"valid_percent", QT_TRANSLATE_NOOP("QObject", "Valid coverage [%]")}, {"registration", QT_TRANSLATE_NOOP("QObject", "Registration")},
        {"xll_corner", QT_TRANSLATE_NOOP("QObject", "Lower-left X (source units)")}, {"yll_corner", QT_TRANSLATE_NOOP("QObject", "Lower-left Y (source units)")},
        {"cell_size", QT_TRANSLATE_NOOP("QObject", "Square cell size (source units)")}, {"extent", QT_TRANSLATE_NOOP("QObject", "Coverage bounds")},
        {"horizontal_units", QT_TRANSLATE_NOOP("QObject", "Horizontal coordinate units")},
        {"valid_area_m2", QT_TRANSLATE_NOOP("QObject", "Valid covered area [m²]")}, {"horizontal_crs", QT_TRANSLATE_NOOP("QObject", "Declared CRS")},
        {"vertical_datum", QT_TRANSLATE_NOOP("QObject", "Declared vertical datum")}, {"units", QT_TRANSLATE_NOOP("QObject", "Vertical units")},
        {"source_convention", QT_TRANSLATE_NOOP("QObject", "Source vertical sign")}, {"normalized_convention", QT_TRANSLATE_NOOP("QObject", "Prepared elevation sign")},
        {"orientation", QT_TRANSLATE_NOOP("QObject", "Row orientation")}, {"has_nodata", QT_TRANSLATE_NOOP("QObject", "NODATA declared")},
        {"nodata_elevation", QT_TRANSLATE_NOOP("QObject", "NODATA in elevation representation")},
        {"elevation_min", QT_TRANSLATE_NOOP("QObject", "Minimum valid elevation [m]")}, {"elevation_max", QT_TRANSLATE_NOOP("QObject", "Maximum valid elevation [m]")},
        {"binding", QT_TRANSLATE_NOOP("QObject", "Source binding")}, {"declared_source_path", QT_TRANSLATE_NOOP("QObject", "Domain source")},
        {"prepared_manifest_path", QT_TRANSLATE_NOOP("QObject", "Prepared-root manifest")}, {"loaded_matches_source", QT_TRANSLATE_NOOP("QObject", "Loaded preview matches source")},
        {"import_matches_preview", QT_TRANSLATE_NOOP("QObject", "Import settings match preview")},
        {"import_options", QT_TRANSLATE_NOOP("QObject", "Requested import settings")}, {"loaded_normalization", QT_TRANSLATE_NOOP("QObject", "Loaded preview normalization")},
        {"loaded_rows", QT_TRANSLATE_NOOP("QObject", "Loaded preview rows")}, {"loaded_columns", QT_TRANSLATE_NOOP("QObject", "Loaded preview columns")}};
    const auto source = labels.value(key, nullptr);
    return source ? QObject::tr(source) : key;
}

QString ReportValue(const QString& key, const QJsonValue& value)
{
    if (!value.isString()) return Text(value);
    const QString text = value.toString();
    if (key == QLatin1String("availability")) {
        if (text == QLatin1String("unavailable")) return DataSourceInspector::tr("unavailable");
        if (text == QLatin1String("available")) return DataSourceInspector::tr("available");
        if (text == QLatin1String("checking")) return DataSourceInspector::tr("checking");
        if (text == QLatin1String("rechecking")) return DataSourceInspector::tr("rechecking");
        if (text == QLatin1String("loading_preview")) return DataSourceInspector::tr("loading_preview");
    }
    if (key == QLatin1String("registration")) {
        if (text == QLatin1String("registered")) return DataSourceInspector::tr("registered");
        if (text == QLatin1String("unregistered (cell coordinates)")) return DataSourceInspector::tr("unregistered (cell coordinates)");
    }
    if (key == QLatin1String("orientation")) {
        if (text == QLatin1String("north_first")) return DataSourceInspector::tr("north_first");
    }
    if (key == QLatin1String("source_convention") || key == QLatin1String("normalized_convention")) {
        if (text == QLatin1String("positive_up")) return DataSourceInspector::tr("positive_up");
        if (text == QLatin1String("positive_down")) return DataSourceInspector::tr("positive_down");
    }
    if (key == QLatin1String("binding")) {
        if (text == QLatin1String("declared_source")) return DataSourceInspector::tr("declared_source");
        if (text == QLatin1String("prepared_root")) return DataSourceInspector::tr("prepared_root");
        if (text == QLatin1String("unresolved")) return DataSourceInspector::tr("unresolved");
    }
    if (key == QLatin1String("loaded_matches_source") || key == QLatin1String("import_matches_preview")) {
        if (text == QLatin1String("not_loaded")) return DataSourceInspector::tr("not_loaded");
        if (text == QLatin1String("yes")) return DataSourceInspector::tr("yes");
        if (text == QLatin1String("no")) return DataSourceInspector::tr("no");
    }
    if (key == QLatin1String("horizontal_crs") || key == QLatin1String("vertical_datum")) {
        if (text == QLatin1String("Unknown (not declared for this source)")) return DataSourceInspector::tr("Unknown (not declared for this source)");
    }
    if (key == QLatin1String("horizontal_units")) {
        if (text == QLatin1String("cell")) return DataSourceInspector::tr("cell");
    }
    return text;
}
}

struct DataSourceInspector::Request {
    QString path, displayedPath, declaredSource, manifest, crs, datum;
    RasterImportOptions expectedImport, loadedImport;
    bool loaded = false, georeferenced = false, hasNoData = false;
    int rows = 0, columns = 0;
    double x = 0, y = 0, cell = 0, nodata = 0;
    QJsonObject normalization;
    std::shared_ptr<const GridDataset::RowStorage> values;
    ProjectMountLeaseSet lifetime;
    QStringList warnings;
    QByteArray key;
    quint64 generation = 0;
};
struct DataSourceInspector::Outcome {
    QJsonObject report;
    QStringList problems;
    State state = State::Error;
    QString status;
    bool inspected = false;
    bool verifiedSource = false;
};

#include "DataSourceInspectionTask_p.inc"

DataSourceInspector::DataSourceInspector(QWidget* parent) : QWidget(parent)
{
    setObjectName("dataSourceInspector");
    auto* layout = new QVBoxLayout(this);
    auto* description = new QLabel(tr("Inspect the selected terrain before model preparation. CRS and datum are declarations; this panel does not transform coordinates."));
    description->setWordWrap(true); layout->addWidget(description);
    metadata_ = new PropertyGrid;
    metadata_->setObjectName("dataSourceMetadata");
    metadata_->setRootIsDecorated(false);
    metadata_->setSelectionMode(QAbstractItemView::SingleSelection);
    metadata_->setFocusPolicy(Qt::StrongFocus);
    layout->addWidget(metadata_, 1);
    layout->addWidget(new QLabel(tr("Problems and required actions")));
    issues_ = new QListWidget; issues_->setObjectName("dataSourceProblems");
    issues_->setWordWrap(true); issues_->setMaximumHeight(160); layout->addWidget(issues_);
    status_ = new QLabel; status_->setObjectName("dataSourceStatus"); status_->setWordWrap(true);
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse); layout->addWidget(status_);
    auto* actions = new QGridLayout;
    const auto button = [](const QString& text, const char* name) {
        auto* value = new QPushButton(text); value->setObjectName(QString::fromLatin1(name)); return value;
    };
    refresh_ = button(tr("Recheck"), "dataSourceRefresh"); cancel_ = button(tr("Cancel inspection"), "dataSourceCancel");
    preview_ = button(tr("Preview source"), "dataSourcePreview"); repair_ = button(tr("Repair source link…"), "dataSourceRepair");
    actions->addWidget(refresh_, 0, 0); actions->addWidget(cancel_, 0, 1);
    actions->addWidget(preview_, 1, 0, 1, 2);
    actions->addWidget(repair_, 2, 0, 1, 2);
    layout->addLayout(actions);
    connect(refresh_, &QPushButton::clicked, this, &DataSourceInspector::refresh);
    connect(cancel_, &QPushButton::clicked, this, &DataSourceInspector::cancelInspection);
    connect(repair_, &QPushButton::clicked, this, [this] { emit repairRequested(selectedPath_); });
    connect(preview_, &QPushButton::clicked, this, [this] { if (!selectedPath_.isEmpty()) emit previewRequested(selectedPath_, selectedImport_); });
    sourceWatcher_ = new QFileSystemWatcher(this);
    sourceChangeTimer_ = new QTimer(this); sourceChangeTimer_->setSingleShot(true); sourceChangeTimer_->setInterval(100);
    connect(sourceChangeTimer_, &QTimer::timeout, this, &DataSourceInspector::refresh);
    const auto sourceChanged = [this] {
        invalidate(); lastKey_.clear();
        if (!externalLoading_) {
            sourceChangeTimer_->start();
            report_.remove("source_sha256");
            report_.insert("availability", "rechecking");
            setState(State::Loading, tr("Source files changed; previous inspection is invalidated."));
        }
    };
    connect(sourceWatcher_, &QFileSystemWatcher::fileChanged, this, sourceChanged);
    connect(sourceWatcher_, &QFileSystemWatcher::directoryChanged, this, sourceChanged);
    setState(State::Unresolved, tr("No project source selected."));
}
DataSourceInspector::~DataSourceInspector()
{
    destroying_ = true; invalidate();
    if (inspection_) {
        inspection_->disconnect(this);
        if (inspectionGroup_ && inspectionGroup_->owns(inspection_)) inspectionGroup_->releaseAfterExit(inspection_);
        else { inspection_->cancel(); inspection_->wait(); inspection_->deleteLater(); } // unchanged safety intent
        inspection_.clear();
    }
}
Project* DataSourceInspector::project() const { return project_.data(); }
bool DataSourceInspector::isBusy() const { return inspection_ || queued_ || externalLoading_ || sourceChangeTimer_->isActive(); }
QString DataSourceInspector::statusText() const { return status_->text(); }
QString DataSourceInspector::metadataValue(const QString& key) const { return Text(report_.value(key)); }
void DataSourceInspector::invalidate()
{
    ++generation_; queued_.reset();
    if (cancellation_) cancellation_->store(true);
    // A withdrawn start has no finished signal to advance the inspection queue.
    if (inspection_ && inspectionGroup_ && !inspectionGroup_->hasStarted(inspection_)) {
        inspectionGroup_->releaseAfterExit(inspection_);
        inspection_.clear();
        inspectionGroup_.clear();
    }
    if (verifiedDisplayedSource_ || !contextKey_.isEmpty()) {
        verifiedDisplayedSource_ = false; contextKey_.clear(); emit sourceContextChanged(false, {});
    }
}
void DataSourceInspector::setProject(Project* project)
{
    sourceChangeTimer_->stop();
    invalidate(); lastKey_.clear(); externalLoading_ = false;
    if (project_) disconnect(project_, nullptr, this, nullptr);
    if (grid_) disconnect(grid_, nullptr, this, nullptr);
    project_ = project; grid_ = project ? project->gridDataset() : nullptr;
    if (project) {
        connect(project, &Project::projectChanged, this, [this] { refreshFromProject(false); });
        connect(project, &Project::modelDraftChanged, this, [this] { refreshFromProject(false); });
        connect(project, &Project::sharedDataAboutToChange, this, [this] {
            sourceChangeTimer_->stop();
            externalLoading_ = true; invalidate(); lastKey_.clear();
            report_ = {{"path", selectedPath_}, {"availability", "loading_preview"}}; problems_.clear();
            setState(State::Loading, tr("Loading source preview; previous inspection is invalidated."));
        });
        connect(project, &Project::sharedDataChanged, this, [this] { externalLoading_ = false; refreshFromProject(true); });
        connect(project, &QObject::destroyed, this, [this] { setProject(nullptr); });
        connect(grid_, &GridDataset::dataLoaded, this, [this] { refreshFromProject(false); });
    }
    refreshFromProject(true);
}
std::shared_ptr<DataSourceInspector::Request> DataSourceInspector::capture() const
{
    if (!project_) return {};
    auto request = std::make_shared<Request>();
    const auto& domain = project_->modelDraft().domainPreparation;
    request->displayedPath = project_->bathymetryPath();
    request->declaredSource = domain.value("source_path").toString();
    request->path = request->displayedPath.isEmpty() ? request->declaredSource : request->displayedPath;
    request->manifest = domain.value("prepared_manifest_path").toString();
    request->crs = domain.value("horizontal_crs").toString().trimmed();
    request->datum = domain.value("vertical_datum").toString().trimmed();
    request->expectedImport = project_->rasterImportOptionsForCapturedPath(request->path);
    request->lifetime = project_->sourceLifetime(); request->warnings = project_->loadWarnings();
    if (grid_ && grid_->isLoaded()) {
        request->loaded = true; request->loadedImport = grid_->rasterImportOptions();
        request->values = grid_->sharedData(); request->normalization = grid_->normalizationRecord();
        request->rows = grid_->rows(); request->columns = grid_->cols();
        request->georeferenced = grid_->isGeoreferenced(); request->hasNoData = grid_->hasNoData();
        request->x = grid_->xllCorner(); request->y = grid_->yllCorner(); request->cell = grid_->cellSize(); request->nodata = grid_->nodataValue();
    }
    const QJsonObject identity{{"path", request->path}, {"source", request->declaredSource}, {"manifest", request->manifest},
        {"crs", request->crs}, {"datum", request->datum}, {"import", request->expectedImport.toJson()},
        {"loaded_import", request->loadedImport.toJson()}, {"normalization", request->normalization},
        {"loaded", request->loaded}, {"rows", request->rows}, {"columns", request->columns},
        {"x", Number(request->x)}, {"y", Number(request->y)}, {"cell", Number(request->cell)},
        {"storage", QString::number(reinterpret_cast<quintptr>(request->values.get()), 16)},
        {"warnings", QJsonArray::fromStringList(request->warnings)}};
    request->key = QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
    return request;
}
void DataSourceInspector::refresh() { sourceChangeTimer_->stop(); refreshFromProject(true); }
void DataSourceInspector::refreshFromProject(bool force)
{
    if (destroying_) return;
    const auto request = capture();
    if (!request) {
        sourceChangeTimer_->stop();
        invalidate(); report_ = {}; problems_.clear(); selectedPath_.clear();
        updateWatches();
        setState(State::Unresolved, tr("No project source selected.")); return;
    }
    if (externalLoading_) return;
    if (!force && request->key == lastKey_) return;
    invalidate(); lastKey_ = request->key;
    selectedPath_ = request->path; selectedImport_ = request->expectedImport;
    updateWatches();
    problems_.clear();
    report_ = {{"path", request->path}, {"availability", "checking"}, {"declared_source_path", request->declaredSource},
        {"prepared_manifest_path", request->manifest}, {"horizontal_crs", tr("Unknown until source binding is verified")},
        {"vertical_datum", tr("Unknown until source binding is verified")}, {"import_options", request->expectedImport.toJson()}};
    if (request->loaded) {
        report_.insert("loaded_rows", request->rows); report_.insert("loaded_columns", request->columns);
        report_.insert("loaded_normalization", request->normalization);
    }
    if (request->path.isEmpty()) {
        sourceChangeTimer_->stop();
        setState(State::Unresolved, tr("Choose a terrain file or repair the project's source link.")); return;
    }
    request->generation = generation_; queued_ = request;
    setState(State::Loading, tr("Inspecting source, normalization, coverage and loaded-preview identity…"));
    startQueued();
}
void DataSourceInspector::startQueued()
{
    if (inspection_ || !queued_ || destroying_) return;
    const auto group = project_ ? project_->ioRetirementGroup() : QSharedPointer<QtThreadRetirementGroup>{};
    if (!group || !group->isAdmissionOpen()) {
        queued_.reset();
        setState(State::Error, tr("Source inspection is unavailable while this workspace closes. Finish closing or reopen the project."));
        return;
    }
    const auto request = std::move(queued_);
    cancellation_ = std::make_shared<std::atomic_bool>(false);
    const auto cancellation = cancellation_;
    auto* task = new InspectionTask(request, cancellation);
    const QPointer<InspectionTask> observedTask(task);
    QString error;
    if (!group->adoptBeforeStart(task, QtThreadRetirementGroup::Kind::Inspection,
            [observedTask] { if (observedTask) observedTask->cancel(); }, &error)) {
        task->deleteLater(); setState(State::Error, error); return;
    }
    inspection_ = task; inspectionGroup_ = group;
    const QPointer<DataSourceInspector> observed(this);
    connect(task, &QThread::finished, this, [observed, task, request, cancellation, group] {
        group->afterNativeExit(task, [observed, task, request, cancellation, group] {
            if (!observed) { group->releaseAfterExit(task); return; }
            const auto outcome = task->takeOutcome();
            if (observed->inspection_ != task) { group->releaseAfterExit(task); return; }
            observed->inspection_.clear(); observed->inspectionGroup_.clear();
            const auto current = [&] {
                return observed && !observed->destroying_ && request->generation == observed->generation_ &&
                    !cancellation->load() && !observed->externalLoading_;
            };
            if (current()) {
                observed->report_ = outcome.report; observed->problems_ = outcome.problems;
                observed->verifiedDisplayedSource_ = outcome.verifiedSource;
                observed->contextKey_ = outcome.verifiedSource ? QCryptographicHash::hash(request->key +
                    outcome.report.value("source_sha256").toString().toLatin1(), QCryptographicHash::Sha256).toHex() : QByteArray{};
                emit observed->sourceContextChanged(observed->verifiedDisplayedSource_, observed->contextKey_);
                if (current()) observed->setState(outcome.state, outcome.status);
                if (current()) emit observed->inspectionFinished(outcome.inspected, outcome.status);
            }
            group->releaseAfterExit(task);
            if (observed) { if (observed->queued_) observed->startQueued(); else observed->render(); }
        });
    });
    if (!group->requestStart(task, &error)) {
        inspection_.clear(); inspectionGroup_.clear(); group->releaseAfterExit(task);
        setState(State::Error, error);
    }
}

void DataSourceInspector::cancelInspection()
{
    sourceChangeTimer_->stop();
    invalidate(); lastKey_.clear();
    setState(State::Cancelled, tr("Inspection cancelled. Recheck or preview the source to obtain current metadata."));
}
void DataSourceInspector::updateWatches()
{
    const auto oldFiles = sourceWatcher_->files(), oldDirectories = sourceWatcher_->directories();
    if (!oldFiles.isEmpty()) sourceWatcher_->removePaths(oldFiles);
    if (!oldDirectories.isEmpty()) sourceWatcher_->removePaths(oldDirectories);
    if (selectedPath_.isEmpty() || !PathMayBeInspected(selectedPath_)) return;
    // Metadata watches do not open/parse raster payloads. The parent directory
    // also catches replacement or recreation after a missing link is repaired.
    if (QFileInfo(selectedPath_).isFile()) sourceWatcher_->addPath(selectedPath_);
    const auto directory = QFileInfo(selectedPath_).absolutePath();
    if (QFileInfo(directory).isDir()) sourceWatcher_->addPath(directory);
    if (project_) {
        const auto manifest = project_->modelDraft().domainPreparation.value("prepared_manifest_path").toString();
        if (!manifest.isEmpty() && PathMayBeInspected(manifest) && QFileInfo(manifest).isFile()) sourceWatcher_->addPath(manifest);
    }
}
void DataSourceInspector::setState(State value, const QString& text)
{
    const bool changed = state_ != value; state_ = value; status_->setText(text); render();
    if (changed) emit stateChanged(value);
}
void DataSourceInspector::render()
{
    metadata_->clear();
    for (auto item = report_.constBegin(); item != report_.constEnd(); ++item) {
        const QString label = Label(item.key());
        const QString text = ReportValue(item.key(), item.value());
        auto* row = new QTreeWidgetItem(metadata_, QStringList{label, text});
        row->setData(0, Qt::UserRole, item.key());
        row->setToolTip(0, label);
        row->setToolTip(1, text);
    }
    issues_->clear(); issues_->addItems(problems_);
    refresh_->setEnabled(project_ && !externalLoading_);
    cancel_->setEnabled(inspection_ || queued_ || sourceChangeTimer_->isActive());
    repair_->setEnabled(project_ && !externalLoading_);
    preview_->setEnabled(project_ && !selectedPath_.isEmpty() && !externalLoading_);
}

DataSourceInspector::Outcome DataSourceInspector::inspect(const Request& request, const std::shared_ptr<std::atomic_bool>& cancelled)
{
    Outcome result;
    result.report = {{"path", request.path}, {"availability", "unavailable"}, {"declared_source_path", request.declaredSource},
        {"prepared_manifest_path", request.manifest}, {"import_options", request.expectedImport.toJson()},
        {"horizontal_crs", "Unknown (not declared for this source)"}, {"vertical_datum", "Unknown (not declared for this source)"}};
    if (request.loaded) {
        result.report.insert("loaded_rows", request.rows); result.report.insert("loaded_columns", request.columns);
        result.report.insert("loaded_normalization", request.normalization);
    }
    const LoadControl control{[cancelled] { return cancelled->load(); }, {}};
    const auto error = [&](const QString& text) {
        result.problems.append(text); result.state = State::Error; result.status = text; return result;
    };
    try {
        if (control.isCancelled()) return result;
        if (!SafeRegularFile(request.path)) return error(QObject::tr("Selected terrain is missing, is not a regular readable source, or uses a forbidden/linked path. Repair the source link."));
        result.report.insert("availability", "available");
        result.report.insert("file_size_bytes", static_cast<double>(QFileInfo(request.path).size()));
        ProjectMountLeaseSet lifetime = request.lifetime;
        QString reason;
        if (!ProjectMountStore::retainPaths({request.path, request.manifest}, lifetime, &reason, control)) return error(reason);
        NormalizedRaster source;
        if (!RasterSource::read(request.path, source, &reason, request.expectedImport, control, {MaximumFileBytes, MaximumCells}))
            return error(reason + QObject::tr(" Inspection is limited to 64 MiB of source bytes and 4,000,000 cells; the loaded preview is retained."));
        result.inspected = true;
        auto& report = result.report;
        report.insert("format", source.format); report.insert("source_sha256", source.sourceSha256);
        report.insert("rows", source.rows); report.insert("columns", source.columns);
        report.insert("source_convention", source.sourceConvention); report.insert("normalized_convention", "positive_up");
        report.insert("units", "m"); report.insert("orientation", "north_first");
        report.insert("registration", source.georeferenced ? "registered" : "unregistered (cell coordinates)");
        report.insert("has_nodata", source.hasNoData);
        if (source.hasNoData) report.insert("nodata_elevation", source.noDataValue);
        const auto count = static_cast<quint64>(source.elevations.size());
        quint64 valid = 0;
        double minimum = std::numeric_limits<double>::infinity(), maximum = -minimum;
        for (std::size_t index = 0; index < source.valid.size(); ++index) {
            if ((index & 4095U) == 0 && control.isCancelled()) return result;
            if (!source.valid[index]) continue;
            ++valid; minimum = std::min(minimum, source.elevations[index]); maximum = std::max(maximum, source.elevations[index]);
        }
        report.insert("total_cells", static_cast<double>(count)); report.insert("valid_cells", static_cast<double>(valid));
        report.insert("nodata_cells", static_cast<double>(count - valid));
        report.insert("valid_percent", count ? 100.0 * static_cast<double>(valid) / static_cast<double>(count) : 0.0);
        if (valid) { report.insert("elevation_min", minimum); report.insert("elevation_max", maximum); }
        else result.problems.append(QObject::tr("The source contains no valid terrain cells."));
        if (count > valid) result.problems.append(QObject::tr("%1 NODATA cells leave gaps in terrain coverage. Select a supported crop or explicitly repair missing data before preparation.").arg(count - valid));
        if (source.georeferenced) {
            report.insert("xll_corner", source.xllCorner); report.insert("yll_corner", source.yllCorner); report.insert("cell_size", source.cellSize);
            report.insert("extent", QObject::tr("X %1 … %2; Y %3 … %4 (source units)")
                .arg(Number(source.xllCorner), Number(source.xllCorner + source.columns * source.cellSize),
                     Number(source.yllCorner), Number(source.yllCorner + source.rows * source.cellSize)));
        } else {
            report.insert("extent", QObject::tr("Columns 0 … %1; rows 0 … %2 (cell coordinates)").arg(source.columns - 1).arg(source.rows - 1));
            result.problems.append(QObject::tr("The raster is unregistered. Declare its lower-left corner and positive square cell size, then preview it again."));
        }
        QString crs, datum;
        const bool declared = !request.declaredSource.isEmpty() && ProjectStorage::sameFilePath(request.path, request.declaredSource);
        if (declared) {
            crs = request.crs; datum = request.datum; report.insert("binding", "declared_source");
        } else if (!request.manifest.isEmpty()) {
            if (!PreparedBudget(request.manifest, &reason, control)) return error(reason);
            const auto prepared = PreparedDomain::load(request.manifest, &reason, control);
            if (!prepared) return error(reason);
            if (!ProjectStorage::sameFilePath(request.path, prepared->gridPath) || source.sourceSha256 != prepared->gridSha256 ||
                source.rows != prepared->rows || source.columns != prepared->columns ||
                source.xllCorner != prepared->xllCorner || source.yllCorner != prepared->yllCorner || source.cellSize != prepared->cellSize ||
                (!request.crs.isEmpty() && request.crs != prepared->horizontalCrs) || (!request.datum.isEmpty() && request.datum != prepared->verticalDatum))
                return error(QObject::tr("Selected terrain is not the verified prepared root with matching CRS/datum. Repair its binding or preview the declared source."));
            if (source.elevations.size() != static_cast<std::size_t>(prepared->elevations.size()))
                return error(QObject::tr("Current source values disagree with the verified prepared root. Recheck its source interpretation."));
            for (std::size_t index = 0; index < source.elevations.size(); ++index) {
                if ((index & 4095U) == 0 && control.isCancelled()) return result;
                if (!source.valid[index] || std::bit_cast<quint64>(source.elevations[index]) !=
                    std::bit_cast<quint64>(prepared->elevations.at(static_cast<qsizetype>(index))))
                    return error(QObject::tr("Current source values disagree with the verified prepared root. Recheck its source interpretation."));
            }
            crs = prepared->horizontalCrs; datum = prepared->verticalDatum; report.insert("binding", "prepared_root");
        } else {
            report.insert("binding", "unresolved");
            result.problems.append(QObject::tr("The selected terrain is not bound to the declared domain source or a verified prepared root. Declare its source before assigning CRS/datum."));
        }
        if (crs.isEmpty()) result.problems.append(QObject::tr("Horizontal CRS is unknown for this source. Declare it explicitly; no reprojection is performed."));
        else report.insert("horizontal_crs", crs);
        if (datum.isEmpty()) result.problems.append(QObject::tr("Vertical datum is unknown for this source. Declare it explicitly before combining elevations."));
        else report.insert("vertical_datum", datum);
        if (source.georeferenced && PreparedBuildingGeometry::metricCrsSupported(crs)) {
            report.insert("horizontal_units", "m");
            report.insert("extent", QObject::tr("X %1 … %2 m; Y %3 … %4 m")
                .arg(Number(source.xllCorner), Number(source.xllCorner + source.columns * source.cellSize),
                     Number(source.yllCorner), Number(source.yllCorner + source.rows * source.cellSize)));
            const double area = static_cast<double>(valid) * source.cellSize * source.cellSize;
            if (std::isfinite(area)) report.insert("valid_area_m2", area);
            else result.problems.append(QObject::tr("Covered area exceeds the finite numeric range; inspect the declared registration and units."));
        } else if (source.georeferenced) {
            report.insert("horizontal_units", QObject::tr("Source units; metres not verified"));
            result.problems.append(QObject::tr("Horizontal coordinate units are not verified as metres for this CRS. Bounds remain in source units; no physical area is calculated."));
        } else report.insert("horizontal_units", "cell");
        if (!request.loaded) {
            report.insert("loaded_matches_source", "not_loaded"); report.insert("import_matches_preview", "not_loaded");
            result.problems.append(QObject::tr("This source has not been loaded into the workspace. Use Preview source to load the inspected interpretation."));
        } else {
            const bool importMatches = request.loadedImport == request.expectedImport;
            report.insert("import_matches_preview", importMatches ? "yes" : "no");
            if (!importMatches) result.problems.append(QObject::tr("Import settings changed after the loaded preview. Preview the source again before model preparation."));
            bool matches = request.values && request.rows == source.rows && request.columns == source.columns &&
                request.georeferenced == source.georeferenced && (!source.georeferenced || (request.x == source.xllCorner && request.y == source.yllCorner && request.cell == source.cellSize)) &&
                request.values->size() == static_cast<std::size_t>(source.rows);
            for (int row = 0; matches && row < source.rows; ++row) {
                if (control.isCancelled()) return result;
                const auto& values = request.values->at(static_cast<std::size_t>(row));
                if (values.size() != static_cast<std::size_t>(source.columns)) { matches = false; break; }
                for (int column = 0; column < source.columns; ++column) {
                    if ((column & 4095) == 0 && control.isCancelled()) return result;
                    const auto index = static_cast<std::size_t>(row) * source.columns + column;
                    const double value = values[static_cast<std::size_t>(column)];
                    const bool shownValid = std::isfinite(value) && (!request.hasNoData || value != request.nodata);
                    if (shownValid != (source.valid[index] != 0) || (shownValid && std::bit_cast<quint64>(value) != std::bit_cast<quint64>(-source.elevations[index]))) { matches = false; break; }
                }
            }
            report.insert("loaded_matches_source", matches ? "yes" : "no");
            if (!matches) result.problems.append(QObject::tr("Loaded terrain values, mask or registration differ from the current source. Preview the source again; the existing raster has not been replaced."));
            if (request.normalization.isEmpty()) result.problems.append(QObject::tr("The loaded preview has no normalization record. Preview the source again to establish its interpretation."));
            QString normalizationError;
            const bool normalizationMatches = RasterSource::validateNormalizationRecord(request.normalization, &normalizationError) &&
                request.normalization == source.normalizationRecord();
            if (!request.normalization.isEmpty() && !RasterSource::validateNormalizationRecord(request.normalization, &normalizationError))
                result.problems.append(QObject::tr("The loaded normalization record is invalid: %1").arg(normalizationError));
            result.verifiedSource = declared && !request.displayedPath.isEmpty() &&
                ProjectStorage::sameFilePath(request.displayedPath, request.path) && matches && importMatches && normalizationMatches;
        }
        for (const auto& warning : request.warnings) if (!warning.isEmpty()) result.problems.append(warning);
        result.state = result.problems.isEmpty() ? State::Ready : State::Problems;
        result.status = result.problems.isEmpty() ? QObject::tr("Source verified; loaded terrain, registration and import settings agree. No coordinates were transformed.")
            : QObject::tr("Source inspected; %1 issue(s) require attention before preparation.").arg(result.problems.size());
        return result;
    } catch (const std::exception& exception) { return error(QObject::tr("Source inspection failed: %1").arg(QString::fromUtf8(exception.what()))); }
    catch (...) { return error(QObject::tr("Source inspection failed without changing the project.")); }
}
