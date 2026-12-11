#include "AnalysisPanel.h"
#include "BuildingLoadPanel.h"
#include "NativeAnalysisPanel.h"
#include "model/Project.h"
#include "model/ProjectNode.h"
#include "model/ProjectAssetPromotion.h"
#include "model/TerminalRunManifest.h"
#include "model/PreparedResultGeometry.h"
#include "model/SolverGridProvenance.h"

#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGraphicsScene>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QImageReader>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QSet>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace {
constexpr auto MetricProfileDistanceBasis = QT_TRANSLATE_NOOP("AnalysisPanel", "Verified metric Cartesian root sample centres; no CRS transform");
constexpr auto RasterProfileDistanceBasis = QT_TRANSLATE_NOOP("AnalysisPanel", "Grid sample coordinates; physical registration or metric CRS is unverified");

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

QImage RasterImage(const FrameData& frame, double minimum, double maximum,
    const std::vector<std::uint8_t>* valid = nullptr)
{
    // Export has an explicit 4096-pixel edge bound; nearest display sampling
    // does not alter the values used for profiles/comparisons/CSV.
    const QSize size = QSize(frame.cols, frame.rows).scaled(4096, 4096, Qt::KeepAspectRatio);
    const QSize output(std::max(1, std::min(frame.cols, size.width())),
                       std::max(1, std::min(frame.rows, size.height())));
    QImage image(output, QImage::Format_RGB32);
    if (image.isNull()) return {};
    const double range = maximum > minimum ? maximum - minimum : 1.0;
    for (int r = 0; r < output.height(); ++r) {
        auto* row = reinterpret_cast<QRgb*>(image.scanLine(r));
        const int sourceRow = static_cast<int>(static_cast<qint64>(r) * frame.rows / output.height());
        for (int c = 0; c < output.width(); ++c) {
            const int sourceColumn = static_cast<int>(static_cast<qint64>(c) * frame.cols / output.width());
            if (valid && valid->size() == frame.values.size() &&
                !(*valid)[static_cast<std::size_t>(sourceRow) * static_cast<std::size_t>(frame.cols) + static_cast<std::size_t>(sourceColumn)]) {
                row[c] = QColor(210, 210, 210).rgb(); continue;
            }
            const double value = frame.value(sourceRow, sourceColumn);
            const double normalized = std::clamp((value - minimum) / range, 0.0, 1.0);
            row[c] = QColor::fromHsvF(static_cast<float>((1.0 - normalized) * 0.67), 0.8f, 0.95f).rgb();
        }
    }
    return image;
}

QImage RasterWithLegend(const FrameData& frame, double minimum, double maximum, const QString& units)
{
    QImage raster = RasterImage(frame, minimum, maximum);
    if (raster.isNull()) return {};
    const QSize mapSize = raster.size().scaled(1100, 650, Qt::KeepAspectRatio);
    QImage image(1200, 750, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.drawImage(QRect(QPoint(20, 20), mapSize), raster);
    for (int x = 0; x < 700; ++x) {
        painter.setPen(QColor::fromHsvF(static_cast<float>((1.0 - static_cast<double>(x) / 699.0) * 0.67), 0.8f, 0.95f));
        painter.drawLine(x + 20, 685, x + 20, 705);
    }
    painter.setPen(Qt::black);
    painter.drawText(20, 730, QStringLiteral("%1 %2").arg(minimum, 0, 'g', 8).arg(units));
    painter.drawText(650, 730, QStringLiteral("%1 %2").arg(maximum, 0, 'g', 8).arg(units));
    return image;
}

QString GridIdentity(const QString& directory, const QString& runId,
                     const TerminalResultDataset& selected, const QString& expectedManifestSha256,
                     const LoadControl& control,
                     QString* error)
{
    const QString manifestPath = QDir(directory).filePath(QStringLiteral("run_manifest.json"));
    QFile beforeFile(manifestPath);
    if (!beforeFile.open(QIODevice::ReadOnly)) {
        Fail(error, AnalysisPanel::tr("Cannot read bounded grid provenance from run manifest."));
        return {};
    }
    const qint64 beforeSize = beforeFile.size();
    QByteArray before;
    if (beforeSize < 0 || beforeSize > TerminalRunManifest::MaximumDocumentBytes ||
        !LoadIo::ReadDocument(beforeFile, TerminalRunManifest::MaximumDocumentBytes, before, control,
                              QStringLiteral("comparison_manifest_read")) || before.size() != beforeSize) {
        Fail(error, control.isCancelled() ? AnalysisPanel::tr("Comparison admission cancelled.")
                                         : AnalysisPanel::tr("Cannot read bounded grid provenance from run manifest."));
        return {};
    }
    beforeFile.close();
    const auto manifest = TerminalRunManifest::load(directory, runId, ManifestVerification::VerifyArtifacts, control);
    if (!manifest.isValid() || !manifest.succeeded()) {
        Fail(error, manifest.error().isEmpty() ? AnalysisPanel::tr("Comparison package is not completed.") : manifest.error());
        return {};
    }
    if (expectedManifestSha256.isEmpty() || manifest.manifestSha256() != expectedManifestSha256 ||
        QString::fromLatin1(QCryptographicHash::hash(before, QCryptographicHash::Sha256).toHex()) != expectedManifestSha256) {
        Fail(error, AnalysisPanel::tr("Comparison package differs from the selected admitted result."));
        return {};
    }
    QFile afterFile(manifestPath);
    QByteArray after;
    if (!afterFile.open(QIODevice::ReadOnly) || afterFile.size() != beforeSize ||
        !LoadIo::ReadDocument(afterFile, TerminalRunManifest::MaximumDocumentBytes, after, control,
                              QStringLiteral("comparison_manifest_recheck")) ||
        after.size() != beforeSize || after != before) {
        Fail(error, control.isCancelled() ? AnalysisPanel::tr("Comparison admission cancelled.")
                                         : AnalysisPanel::tr("Run manifest changed during comparison admission."));
        return {};
    }
    const auto index = TerminalResultIndex::load(manifest, control);
    if (!index.isValid()) { Fail(error, index.error()); return {}; }
    QString bathymetryHash;
    bool selectedMatches = false;
    for (const auto& metadata : index.datasets()) {
        if (metadata.id == selected.id && metadata.sha256 == selected.sha256 &&
            metadata.datasetType == selected.datasetType && metadata.rows == selected.rows &&
            metadata.columns == selected.columns && metadata.timeSeconds == selected.timeSeconds &&
            metadata.orientation == selected.orientation && metadata.units == selected.units &&
            metadata.horizontalCrs == selected.horizontalCrs && metadata.verticalDatum == selected.verticalDatum)
            selectedMatches = true;
        if (metadata.datasetType == QStringLiteral("bathymetry_depth") &&
            metadata.rows == selected.rows && metadata.columns == selected.columns &&
            metadata.orientation == selected.orientation && metadata.dtype == selected.dtype) {
            if (!bathymetryHash.isEmpty() && bathymetryHash != metadata.sha256) {
                Fail(error, AnalysisPanel::tr("Package has ambiguous bathymetry rasters."));
                return {};
            }
            bathymetryHash = metadata.sha256;
        }
    }
    SolverGridProvenance provenance;
    if (!SolverGridProvenance::load(manifest, provenance, error, control)) return {};
    if (provenance.isValid()) {
        if (!selectedMatches || selected.rows != provenance.columns() || selected.columns != provenance.rows() ||
            selected.orientation != QStringLiteral("x_rows_y_columns") || selected.dtype != QStringLiteral("float64") ||
            selected.horizontalCrs != provenance.horizontalCrs() || selected.verticalDatum != provenance.verticalDatum()) {
            Fail(error, AnalysisPanel::tr("Selected result registration differs from its host root-grid provenance."));
            return {};
        }
        return provenance.gridIdentity();
    }
    const auto effective = QJsonDocument::fromJson(before).object().value(QStringLiteral("effective_config")).toObject();
    const auto grid = effective.value(QStringLiteral("grid")).toObject();
    const QString coordinates = effective.value(QStringLiteral("domain")).toObject()
        .value(QStringLiteral("coordinate_system")).toString();
    const QString bathymetryRole = effective.value(QStringLiteral("bathymetry")).toObject()
        .value(QStringLiteral("asset_role")).toString(QStringLiteral("bathymetry"));
    QString inputHash;
    for (const auto& value : effective.value(QStringLiteral("inputs")).toArray()) {
        const auto asset = value.toObject();
        if (asset.value(QStringLiteral("role")).toString() == bathymetryRole)
            inputHash = asset.value(QStringLiteral("sha256")).toString();
    }
    const QString coastalHash = effective.value(QStringLiteral("coastal_data")).toObject()
        .value(QStringLiteral("topobathymetry")).toObject().value(QStringLiteral("asset")).toObject()
        .value(QStringLiteral("sha256")).toString();
    if (!coastalHash.isEmpty()) inputHash = coastalHash;
    const bool hasInputHash = QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(inputHash).hasMatch();
    if (!selectedMatches || bathymetryHash.isEmpty() || grid.isEmpty() || coordinates.isEmpty() || !hasInputHash) {
        Fail(error, AnalysisPanel::tr("Exact-grid comparison requires verified bathymetry output, its recorded input hash and explicit grid/coordinate configuration; enable bathymetry output for both runs."));
        return {};
    }
    const QJsonObject identity{{QStringLiteral("bathymetry_sha256"), bathymetryHash},
        // Equal depth matrices can originate at different ASC/GeoTIFF origins.
        // The admitted input hash binds georeferencing as well as depth values.
        {QStringLiteral("input_bathymetry_sha256"), inputHash},
        {QStringLiteral("grid"), grid}, {QStringLiteral("coordinates"), coordinates},
        {QStringLiteral("dtype"), selected.dtype}, {QStringLiteral("orientation"), selected.orientation}};
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                                       QCryptographicHash::Sha256).toHex());
}
}

struct AnalysisPanel::Source {
    struct Mask {
        std::optional<ResultDataset::FrameReadRequest> request;
        std::shared_ptr<const FrameData> frame;
    };

    QString directory;
    QString runId;
    QString manifestSha256;
    TerminalResultDataset metadata;
    std::shared_ptr<const FrameData> frame;
    std::optional<ResultDataset::FrameReadRequest> request;
    ProjectMountLeaseSet sourceLifetime;
    std::shared_ptr<const SolverGridProvenance> provenance;
    std::array<Mask, 2> masks;
    bool projectOwned = false;

    bool readSupport(const LoadControl& control, QString* error)
    {
        for (auto& mask : masks) {
            if (mask.frame || !mask.request) continue;
            mask.frame = ResultDataset::readFrame(*mask.request, control);
            if (!mask.frame)
                return Fail(error, AnalysisPanel::tr("The %1 support mask could not be read.")
                    .arg(mask.request->datasetId));
        }
        return true;
    }

    ProfileGridGeometry geometryFor(const FrameData& raster) const
    {
        ProfileGridGeometry geometry;
        if (provenance) {
            if (const auto physical = ResultComparison::metricProfileGeometry(raster, *provenance)) {
                geometry = *physical;
            } else if (provenance->rows() == static_cast<quint64>(raster.rows) &&
                       provenance->columns() == static_cast<quint64>(raster.cols)) {
                geometry.validMask = provenance->validMask();
            }
        }
        if (metadata.requiresInundationMask())
            geometry.inundationSupport = InundationSupport{masks[0].frame, masks[1].frame};
        return geometry;
    }
};

struct AnalysisPanel::JobResult {
    QString error;
    std::optional<ResultComparisonOutput> comparison;
    std::shared_ptr<const FrameData> a;
    std::shared_ptr<const FrameData> b;
    AnalysisContext context;
    ProfileGridGeometry geometry;
    ProfileGridGeometry referenceGeometry;
    QString directory;
};

AnalysisPanel::AnalysisPanel(Project* project, const QString& viewId, QWidget* parent)
    : QWidget(parent), project_(project), viewId_(viewId),
      canceled_(std::make_shared<std::atomic_bool>(false))
{
    setMinimumWidth(0);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* layout = new QVBoxLayout(this);
    auto* diagnosticsTitle = new QLabel(tr("Run diagnostics"));
    layout->addWidget(diagnosticsTitle);
    runDiagnostics_ = new QTreeWidget;
    runDiagnostics_->setObjectName(QStringLiteral("analysisRunDiagnostics"));
    runDiagnostics_->setHeaderLabels({tr("Measurement"), tr("Value")});
    runDiagnostics_->setRootIsDecorated(false);
    runDiagnostics_->setAlternatingRowColors(true);
    runDiagnostics_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    runDiagnostics_->setMaximumHeight(230);
    runDiagnostics_->setColumnWidth(0, 175);
    runDiagnostics_->setMinimumWidth(0);
    runDiagnostics_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(runDiagnostics_);
    buildingLoads_ = new BuildingLoadPanel(this);
    // Embedded plot labels must not contribute their source-pixmap width to
    // the dock's minimum size. The load panel already scales its plot images.
    for (auto* label : buildingLoads_->findChildren<QLabel*>()) {
        label->setMinimumWidth(0);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }
    for (auto* combo : buildingLoads_->findChildren<QComboBox*>()) {
        combo->setMinimumContentsLength(12);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumWidth(0);
        combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    layout->addWidget(buildingLoads_);
    nativeAnalysis_ = new NativeAnalysisPanel(this);
    nativeAnalysis_->setBeforeCalculate([this](QString* error) { return commitPendingNativeRecipe(error); });
    connect(nativeAnalysis_, &NativeAnalysisPanel::recipeEdited, this, [this] { if (!restoringRecipe_) nativeRecipeDirty_ = true; });
    connect(nativeAnalysis_, &NativeAnalysisPanel::useActiveSourceRequested, this, [this] {
        nativeSourceOverride_ = true; refreshNativeSource();
    });
    layout->addWidget(nativeAnalysis_);
    updateRunDiagnostics();
    auto* sources = new QGridLayout;
    sourceA_ = new QComboBox;
    sourceA_->setObjectName(QStringLiteral("analysisSourceA"));
    sourceB_ = new QComboBox;
    sourceB_->setObjectName(QStringLiteral("analysisSourceB"));
    for (auto* combo : {sourceA_, sourceB_}) {
        combo->setMinimumContentsLength(12);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumWidth(0);
        combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        // A result field from the object tree can be dropped here.
        combo->setAcceptDrops(true);
        combo->installEventFilter(this);
        combo->setToolTip(tr("Choose a result, or drag a result field here from the object tree"));
    }
    sources->addWidget(new QLabel(tr("A:")), 0, 0);
    sources->addWidget(sourceA_, 0, 1);
    sources->addWidget(new QLabel(tr("B:")), 1, 0);
    sources->addWidget(sourceB_, 1, 1);
    sources->setColumnStretch(1, 1);
    layout->addLayout(sources);
    auto* actions = new QGridLayout;
    compare_ = new QPushButton(tr("Compare A - B"));
    compare_->setObjectName(QStringLiteral("analysisCompareButton"));
    profile_ = new QPushButton(tr("Sample profile"));
    cancel_ = new QPushButton(tr("Cancel analysis/export"));
    cancel_->setEnabled(false);
    actions->addWidget(compare_, 0, 0);
    actions->addWidget(profile_, 0, 1);
    actions->addWidget(cancel_, 1, 0, 1, 2);
    actions->setColumnStretch(0, 1); actions->setColumnStretch(1, 1);
    layout->addLayout(actions);
    auto* profileHelp = new QLabel(tr("Polyline: column,row sample coordinates. Verified metric roots give distances in metres; other contexts explicitly use cells."));
    profileHelp->setWordWrap(true);
    profileHelp->setMinimumWidth(0);
    profileHelp->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(profileHelp);
    vertices_ = new QPlainTextEdit;
    vertices_->setObjectName(QStringLiteral("analysisPolyline"));
    vertices_->setMaximumHeight(85);
    vertices_->setPlaceholderText(QStringLiteral("0,0\n10,10"));
    layout->addWidget(vertices_);
    auto* options = new QGridLayout;
    interpolation_ = new QComboBox;
    interpolation_->setObjectName(QStringLiteral("analysisInterpolation"));
    interpolation_->addItems({tr("Nearest sample"), tr("Bilinear")});
    samples_ = new QSpinBox;
    samples_->setObjectName(QStringLiteral("analysisSampleCount"));
    samples_->setRange(2, 100000);
    samples_->setValue(200);
    interpolation_->setMinimumContentsLength(12);
    interpolation_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    interpolation_->setMinimumWidth(0);
    interpolation_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    options->addWidget(new QLabel(tr("Interpolation:")), 0, 0);
    options->addWidget(interpolation_, 0, 1);
    options->addWidget(new QLabel(tr("Samples:")), 1, 0);
    options->addWidget(samples_, 1, 1);
    auto* reloadRecipe = new QPushButton(tr("Reload recipe")); reloadRecipe->setObjectName("analysisReloadRecipeButton");
    auto* resetRecipe = new QPushButton(tr("Reset recipe")); resetRecipe->setObjectName("analysisResetRecipeButton");
    options->addWidget(reloadRecipe, 2, 0); options->addWidget(resetRecipe, 2, 1);
    options->setColumnStretch(1, 1);
    connect(reloadRecipe, &QPushButton::clicked, this, &AnalysisPanel::restoreRecipe);
    connect(resetRecipe, &QPushButton::clicked, this, &AnalysisPanel::resetRecipe);
    layout->addLayout(options);
    preview_ = new QLabel;
    preview_->setObjectName(QStringLiteral("analysisPreview"));
    preview_->setMinimumHeight(140);
    preview_->setMaximumHeight(230);
    preview_->setMinimumWidth(0);
    preview_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    preview_->setAlignment(Qt::AlignCenter);
    layout->addWidget(preview_);
    auto* exports = new QGridLayout;
    exports->setColumnStretch(0, 1); exports->setColumnStretch(1, 1);
    const auto button = [&](const QString& text, const std::function<void()>& action) {
        auto* value = new QPushButton(text);
        value->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        const int index = static_cast<int>(exportButtons_.size());
        exports->addWidget(value, index / 2, index % 2);
        exportButtons_.append(value);
        connect(value, &QPushButton::clicked, this, action);
    };
    button(tr("Export graph"), [this] { exportGraph(); });
    button(tr("Export comparison report"), [this] {
        if (!norms_) { status_->setText(tr("Calculate a comparison first.")); return; }
        const auto path = QFileDialog::getSaveFileName(this, tr("Export comparison metrics and provenance"), {}, tr("JSON report (*.json)"));
        if (path.isEmpty()) return;
        QString error;
        status_->setText(exportComparisonReport(path, &error) ? tr("Comparison report saved with norms, units, support mask and source provenance.") : error);
    });
    button(tr("Export active map"), [this] { exportMap(); });
    button(tr("PNG sequence"), [this] { exportAnimation(false); });
    button(tr("Video (FFmpeg)"), [this] { exportAnimation(true); });
    layout->addLayout(exports);
    status_ = new QLabel(tr("Select a result. Comparisons require an identical verified grid and physical time."));
    status_->setObjectName(QStringLiteral("analysisStatus"));
    status_->setWordWrap(true);
    status_->setMinimumWidth(0);
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(status_);
    // What the user opens the panel for comes first: sources A/B, profile,
    // comparison and export; the run diagnostics, building loads and native
    // fields follow below them.
    for (QWidget* secondary : {static_cast<QWidget*>(diagnosticsTitle), static_cast<QWidget*>(runDiagnostics_),
                               static_cast<QWidget*>(buildingLoads_), static_cast<QWidget*>(nativeAnalysis_)}) {
        layout->removeWidget(secondary);
        layout->addWidget(secondary);
    }
    layout->addStretch();
    comparisonWatcher_ = new QFutureWatcher<JobResult>(this);
    animationWatcher_ = new QFutureWatcher<JobResult>(this);
    connect(comparisonWatcher_, &QFutureWatcher<JobResult>::finished, this, &AnalysisPanel::finishComparison);
    connect(animationWatcher_, &QFutureWatcher<JobResult>::finished, this, &AnalysisPanel::finishAnimation);
    connect(compare_, &QPushButton::clicked, this, &AnalysisPanel::compareSelected);
    connect(profile_, &QPushButton::clicked, this, [this] {
        QString error;
        if (!calculateProfile(&error)) status_->setText(error);
    });
    connect(cancel_, &QPushButton::clicked, this, &AnalysisPanel::cancelWork);
    connect(sourceA_, &QComboBox::currentIndexChanged, this, [this] {
        ++activeGeneration_;
        if (busy_) cancelWork();
        difference_.reset(); referenceFrame_.reset(); profileFrame_.reset(); curves_.clear(); updatePreview();
        norms_.reset(); recipeEdited(true);
    });
    connect(sourceB_, &QComboBox::currentIndexChanged, this, [this] {
        ++activeGeneration_;
        if (busy_) cancelWork();
        difference_.reset(); referenceFrame_.reset(); curves_.clear(); updatePreview();
        norms_.reset(); recipeEdited(true);
    });
    connect(vertices_, &QPlainTextEdit::textChanged, this, [this] { recipeEdited(false); });
    connect(samples_, &QSpinBox::valueChanged, this, [this] { recipeEdited(true); });
    connect(interpolation_, &QComboBox::currentIndexChanged, this, [this] { recipeEdited(true); });
    if (project_) {
        connect(project_, &Project::layersChanged, this, &AnalysisPanel::refreshSources);
        connect(project_, &Project::layersChanged, this, &AnalysisPanel::refreshNativeSource);
        connect(project_, &Project::resultPackageFinished, this, [this] { refreshSources(); refreshNativeSource(); });
        connect(project_, &Project::viewChanged, this, [this](const QString& id) {
            if (id != viewId_ || restoringRecipe_) return;
            const auto* view = project_->view(viewId_);
            if (!view || (view->analysisRecipe == loadedRecipe_ && view->profilePolyline == loadedPolyline_ && view->nativeAnalysisRecipe == loadedNativeRecipe_)) return;
            if (recipeDirty_ || nativeRecipeDirty_) { status_->setText(tr("The shared analysis recipe changed. Pending text is retained; Reload recipe discards it.")); return; }
            restoreRecipe();
        });
    }
    refreshSources();
    restoreRecipe();
}

AnalysisPanel::~AnalysisPanel()
{
    canceled_->store(true);
    if (encoder_ && encoder_->state() != QProcess::NotRunning) {
        encoder_->kill();
        encoder_->waitForFinished(3000);
    }
    comparisonWatcher_->waitForFinished();
    animationWatcher_->waitForFinished();
    if (!videoTemporaryPath_.isEmpty()) QFile::remove(videoTemporaryPath_);
    if (!encoderConcatPath_.isEmpty()) QFile::remove(encoderConcatPath_);
}

bool AnalysisPanel::setViewId(const QString& viewId, QString* error)
{
    if (error) error->clear();
    if (viewId == viewId_) return true;
    if (!commitPendingRecipe(error)) return false;
    // "Active map result" stays live for each map across tab switches; the
    // saved recipe keeps the exact source only for an explicit Reload.
    const QString active = QStringLiteral("@active");
    followsActive_.insert(viewId_, {sourceA_->currentData().toString() == active,
                                    sourceB_->currentData().toString() == active});
    viewId_ = viewId;
    ++activeGeneration_;
    if (busy_) cancelWork();
    difference_.reset(); referenceFrame_.reset(); profileFrame_.reset(); curves_.clear(); norms_.reset();
    restoreRecipe();
    if (const auto follows = followsActive_.constFind(viewId); follows != followsActive_.cend()) {
        const QSignalBlocker a(sourceA_), b(sourceB_);
        if (follows->first && sourceA_->findData(active) >= 0) sourceA_->setCurrentIndex(sourceA_->findData(active));
        if (follows->second && sourceB_->findData(active) >= 0) sourceB_->setCurrentIndex(sourceB_->findData(active));
    }
    updatePreview();
    return true;
}

void AnalysisPanel::setActiveResult(ResultDataset* dataset, const QString& datasetId,
                                    const std::shared_ptr<FrameData>& frame,
                                    QGraphicsScene* scene, const QImage&)
{
    const bool changed = activeDataset_ != dataset || activeDatasetId_ != datasetId || activeFrame_ != frame;
    activeDataset_ = dataset;
    activeDatasetId_ = datasetId;
    activeFrame_ = frame;
    activeScene_ = scene;
    buildingLoads_->setSeries(dataset ? dataset->buildingLoads() : nullptr);
    refreshNativeSource();
    updateRunDiagnostics();
    if (changed) {
        ++activeGeneration_;
        if (busy_) cancelWork();
        difference_.reset(); referenceFrame_.reset(); profileFrame_.reset(); curves_.clear(); norms_.reset();
        updatePreview();
    }
    refreshSources();
}

void AnalysisPanel::updateRunDiagnostics()
{
    runDiagnostics_->clear();
    const auto fitRows = [this] {
        const int rowHeight = std::max(runDiagnostics_->fontMetrics().height() + 4,
            runDiagnostics_->sizeHintForRow(0));
        const int contentHeight = runDiagnostics_->header()->sizeHint().height() +
            2 * runDiagnostics_->frameWidth() + std::max(1, runDiagnostics_->topLevelItemCount()) * rowHeight;
        runDiagnostics_->setFixedHeight(std::clamp(contentHeight, 40, 230));
    };
    const auto add = [this](const QString& label, const QString& value) {
        auto* item = new QTreeWidgetItem(runDiagnostics_, QStringList{label, value});
        item->setToolTip(1, value);
    };
    if (!activeDataset_ || activeDataset_->runId().isEmpty()) {
        add(tr("Availability"), tr("Select a verified run package."));
        fitRows();
        return;
    }
    add(tr("Run"), activeDataset_->runId());
    const auto diagnostics = activeDataset_->runDiagnostics();
    if (!diagnostics.available()) {
        add(tr("Availability"), diagnostics.unavailableReason.isEmpty()
            ? tr("Not published") : diagnostics.unavailableReason);
        fitRows();
        return;
    }
    const auto number = [&](const char* key, const QString& label, const QString& units = {}) {
        const auto value = diagnostics.number(QLatin1String(key));
        add(label, value ? QString::number(*value, 'g', 12) + units : tr("Not reported"));
    };
    const auto text = [&](const char* key, const QString& label) {
        const QString value = diagnostics.text(QLatin1String(key));
        if (!value.isEmpty()) add(label, value);
    };
    text("solver", tr("Solver"));
    text("basis", tr("Basis"));
    text("time_integrator", tr("Time integrator"));
    text("time_stepping", tr("Time stepping"));
    number("time_seconds", tr("Final physical time"), tr(" s"));
    const bool hierarchy = diagnostics.artifactId == QStringLiteral("hierarchy_diagnostics");
    number(hierarchy ? "completed_steps" : "accepted_steps", tr("Output steps"));
    number(hierarchy ? "internal_steps" : "accepted_internal_steps", tr("Internal steps"));
    number("max_cfl_observed", tr("Measured maximum CFL"));
    text("cfl_observation_model", tr("CFL definition"));
    text("cfl_definition", tr("CFL definition"));
    if (hierarchy) {
        number("level_count", tr("Grids"));
        number("active_leaf_count", tr("Active leaf cells"));
        number("total_grid_updates", tr("Grid updates"));
        for (const auto& entry : diagnostics.values.value(QStringLiteral("per_level_steps")).toArray()) {
            const auto level = entry.toObject();
            add(tr("Updates: %1").arg(level.value(QStringLiteral("level_id")).toString()),
                QString::number(level.value(QStringLiteral("steps")).toDouble(), 'g', 16));
        }
        number("maximum_interface_flux_residual_m3", tr("Interface mass residual"), tr(" m³"));
    } else if (diagnostics.number(QStringLiteral("initial_elements"))) {
        number("initial_elements", tr("Initial triangles"));
        number("maximum_elements", tr("Maximum triangles"));
        number("final_elements", tr("Final triangles"));
        number("mesh_epochs", tr("Mesh epochs"));
        number("refined_parents", tr("Refined parents"));
        number("coarsened_parents", tr("Coarsened parents"));
        number("rejected_trial_steps", tr("Rejected trial steps"));
        number("maximum_regrid_volume_delta_m3", tr("Maximum regrid volume jump"), tr(" m³"));
    } else {
        number("elements", tr("Triangles"));
    }
    number("initial_volume_m3", tr("Initial water volume"), tr(" m³"));
    number("final_volume_m3", tr("Final water volume"), tr(" m³"));
    if (hierarchy) number("volume_delta_m3", tr("Volume change"), tr(" m³"));
    else number("maximum_relative_volume_error", tr("Maximum relative volume error"));
    // A completed computation is not evidence of scientific qualification.
    add(tr("Scientific qualification"), tr("Not established by run completion"));
    if (activeFrame_) {
        const auto geometry = activeDataset_->preparedGeometryForTimestep(
            static_cast<quint64>(activeFrame_->timestep));
        if (geometry && geometry->triangleCount() > 0)
            add(tr("Triangles at selected frame"), QString::number(geometry->triangleCount()));
    }
    fitRows();
}

void AnalysisPanel::setProfilePolyline(const QVector<QPointF>& points)
{
    if (recipeDirty_ && !restoringRecipe_) return;
    const QSignalBlocker blocker(vertices_);
    QStringList lines;
    for (const auto& point : points) lines.append(QStringLiteral("%1,%2").arg(point.x(), 0, 'g', 17).arg(point.y(), 0, 'g', 17));
    vertices_->setPlainText(lines.join(QLatin1Char('\n')));
}

QVector<QPointF> AnalysisPanel::profilePolyline() const
{
    QVector<QPointF> result;
    const auto lines = vertices_->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    if (lines.size() > 4096) return {};
    for (const auto& line : lines) {
        const auto values = line.trimmed().split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
        bool xOk = false;
        bool yOk = false;
        if (values.size() != 2) return {};
        const double x = values.at(0).toDouble(&xOk);
        const double y = values.at(1).toDouble(&yOk);
        if (!xOk || !yOk || !std::isfinite(x) || !std::isfinite(y)) return {};
        result.append(QPointF(x, y));
    }
    return result;
}

QString AnalysisPanel::statusText() const { return status_->text(); }
bool AnalysisPanel::isBusy() const { return busy_ || nativeAnalysis_->isBusy(); }

void AnalysisPanel::recipeEdited(bool commit)
{
    if (restoringRecipe_) return;
    recipeDirty_ = true;
    curves_.clear(); updatePreview();
    if (commit) { QString error; if (!commitPendingRecipe(&error)) status_->setText(error); }
}

bool AnalysisPanel::captureRecipe(WorkspaceAnalysisRecipe& recipe, QString* error) const
{
    recipe = {};
    recipe.sampleCount = samples_->value(); recipe.interpolation = interpolation_->currentIndex() == 0 ? "nearest" : "bilinear";
    recipe.profilePolyline = profilePolyline();
    if (!samples_->hasAcceptableInput() || (!vertices_->toPlainText().trimmed().isEmpty() && recipe.profilePolyline.isEmpty()))
        return Fail(error, tr("Complete the analysis sample count and polyline coordinates before saving the recipe."));
    const auto captureSource = [this](QComboBox* combo) {
        WorkspaceResultSelection source;
        const auto key = combo->currentData().toString();
        if (key == "@active") {
            if (project_ && activeDataset_) for (const auto& layer : project_->layers()) {
                if ((layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame) &&
                    ProjectStorage::sameFilePath(layer.sourcePath, activeDataset_->directory())) {
                    source = {layer.id, activeDatasetId_};
                    if (layer.datasetId == activeDatasetId_) break;
                }
            }
        } else if (key.startsWith("@frame:")) {
            const auto parts = key.mid(7).split(QChar(0x1f));
            if (parts.size() == 2) source = {parts.at(0), parts.at(1)};
        } else if (!key.isEmpty()) {
            source.layerId = key;
            if (project_) if (const auto* layer = project_->document().layer(key)) source.datasetId = layer->datasetId;
        }
        return source;
    };
    recipe.sourceA = captureSource(sourceA_);
    recipe.referenceEnabled = !sourceB_->currentData().toString().isEmpty();
    if (recipe.referenceEnabled) recipe.sourceB = captureSource(sourceB_);
    return recipe.validate(error);
}

bool AnalysisPanel::commitPendingRecipe(QString* error)
{
    if (error) error->clear();
    if (!commitPendingNativeRecipe(error)) return false;
    if (!recipeDirty_ || restoringRecipe_) return true;
    WorkspaceAnalysisRecipe recipe;
    if (!captureRecipe(recipe, error)) return false;
    const bool followsActiveA = sourceA_->currentData().toString() == QStringLiteral("@active");
    const bool followsActiveB = sourceB_->currentData().toString() == QStringLiteral("@active");
    if (project_) {
        const auto* view = project_->view(viewId_);
        if (!view || view->analysisRecipe != loadedRecipe_ || view->profilePolyline != loadedPolyline_)
            return Fail(error, tr("The shared analysis recipe changed. Pending edits are retained; Reload recipe before committing."));
        const QScopedValueRollback<bool> publishing(restoringRecipe_, true);
        if (!project_->setAnalysisRecipe(viewId_, recipe, error)) return false;
    }
    loadedRecipe_ = recipe; loadedPolyline_ = recipe.profilePolyline; recipeDirty_ = false;
    if (project_) {
        const QSignalBlocker a(sourceA_), b(sourceB_);
        // Persistence records the exact source used for this calculation.
        // Committing it must preserve the live "Active map result" mode;
        // explicit Reload/Open restores the saved identities as fixed sources.
        if (!followsActiveA) applyRecipeSource(sourceA_, recipe.sourceA, true, false);
        if (!followsActiveB) applyRecipeSource(sourceB_, recipe.sourceB, recipe.referenceEnabled, true);
    }
    return true;
}

void AnalysisPanel::refreshNativeSource()
{
    ResultDataset* source = activeDataset_;
    if (loadedNativeRecipe_ && !nativeSourceOverride_ && !loadedNativeRecipe_->source.layerId.isEmpty()) {
        source = nullptr;
        const auto* layer = project_ ? project_->document().layer(loadedNativeRecipe_->source.layerId) : nullptr;
        if (layer) {
            source = project_->cachedResultDatasetForPath(layer->sourcePath);
            if (!source && activeDataset_ && ProjectStorage::sameFilePath(layer->sourcePath, activeDataset_->directory())) source = activeDataset_;
            if (source && (source->runId() != loadedNativeRecipe_->runId || source->manifestSha256() != loadedNativeRecipe_->manifestSha256)) source = nullptr;
        }
    }
    nativeAnalysis_->setSource(source);
}

bool AnalysisPanel::commitPendingNativeRecipe(QString* error)
{
    if (restoringRecipe_ || !nativeRecipeDirty_) return true;
    WorkspaceNativeAnalysisRecipe recipe = loadedNativeRecipe_.value_or(WorkspaceNativeAnalysisRecipe{});
    recipe.query = nativeAnalysis_->recipe(error); if (recipe.query.isEmpty()) return false;
    if (auto* source = nativeAnalysis_->sourceDataset()) {
        if (loadedNativeRecipe_ && !loadedNativeRecipe_->runId.isEmpty() && !nativeSourceOverride_ &&
            (source->runId() != loadedNativeRecipe_->runId || source->manifestSha256() != loadedNativeRecipe_->manifestSha256))
            return Fail(error, tr("The native result differs from the saved recipe. Use active result explicitly to bind a replacement."));
        recipe.runId = source->runId(); recipe.manifestSha256 = source->manifestSha256(); recipe.source = {};
        if (project_) for (const auto& layer : project_->layers()) {
            if ((layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame) &&
                ProjectStorage::sameFilePath(layer.sourcePath, source->directory())) {
                recipe.source = {layer.id, layer.datasetId};
                if (source == activeDataset_ && layer.datasetId == activeDatasetId_) break;
            }
        }
        if (project_ && recipe.source.layerId.isEmpty()) return Fail(error, tr("Add the native run as a project result layer before saving its analysis recipe."));
    } else if (nativeSourceOverride_) { recipe.source = {}; recipe.runId.clear(); recipe.manifestSha256.clear(); }
    if (!recipe.validate(error)) return false;
    if (project_) {
        const auto* view = project_->view(viewId_);
        if (!view || view->nativeAnalysisRecipe != loadedNativeRecipe_)
            return Fail(error, tr("The shared native recipe changed. Pending inputs are retained; Reload recipe before committing."));
        const QScopedValueRollback<bool> publishing(restoringRecipe_, true);
        if (!project_->setNativeAnalysisRecipe(viewId_, recipe, error)) return false;
    }
    loadedNativeRecipe_ = recipe; nativeRecipeDirty_ = false; nativeSourceOverride_ = false;
    return true;
}

void AnalysisPanel::applyRecipeSource(QComboBox* combo, const WorkspaceResultSelection& source, bool enabled, bool reference)
{
    QString key;
    if (enabled) key = source.layerId.isEmpty() ? QStringLiteral("@active") : source.datasetId.isEmpty()
        ? source.layerId : QStringLiteral("@frame:") + source.layerId + QChar(0x1f) + source.datasetId;
    int index = combo->findData(key);
    if (index < 0) {
        const auto* layer = project_ ? project_->document().layer(source.layerId) : nullptr;
        combo->addItem(layer ? tr("Saved: %1 | %2").arg(layer->name, source.datasetId)
                             : tr("Unavailable saved source: %1 | %2").arg(source.layerId, source.datasetId), key);
        index = combo->count() - 1;
    }
    combo->setCurrentIndex(index);
    Q_UNUSED(reference)
}

void AnalysisPanel::restoreRecipe()
{
    if (nativeAnalysis_->isBusy()) nativeAnalysis_->cancel();
    if (busy_) { cancelWork(); ++activeGeneration_; }
    if (!project_) { recipeDirty_ = false; return; }
    const auto* view = project_->view(viewId_);
    if (!view) { status_->setText(tr("The analysis view no longer exists.")); return; }
    const QScopedValueRollback<bool> restoring(restoringRecipe_, true);
    const QSignalBlocker a(sourceA_), b(sourceB_), count(samples_), interpolation(interpolation_), vertices(vertices_);
    loadedRecipe_ = view->analysisRecipe; loadedPolyline_ = view->profilePolyline;
    loadedNativeRecipe_ = view->nativeAnalysisRecipe; nativeRecipeDirty_ = false; nativeSourceOverride_ = false;
    refreshNativeSource();
    QString nativeError;
    nativeAnalysis_->restoreRecipe(loadedNativeRecipe_ ? loadedNativeRecipe_->query : WorkspaceNativeAnalysisRecipe::defaultQuery(), &nativeError);
    WorkspaceAnalysisRecipe recipe = loadedRecipe_.value_or(WorkspaceAnalysisRecipe{});
    if (!loadedRecipe_) recipe.profilePolyline = view->profilePolyline;
    recipeDirty_ = false;
    applyRecipeSource(sourceA_, recipe.sourceA, true, false);
    applyRecipeSource(sourceB_, recipe.sourceB, recipe.referenceEnabled, true);
    samples_->setValue(recipe.sampleCount); interpolation_->setCurrentIndex(recipe.interpolation == "nearest" ? 0 : 1);
    setProfilePolyline(recipe.profilePolyline);
    difference_.reset(); referenceFrame_.reset(); profileFrame_.reset(); curves_.clear(); norms_.reset(); ++activeGeneration_; updatePreview();
    bool missing = false;
    for (const auto& source : {recipe.sourceA, recipe.sourceB}) {
        if (source.layerId.isEmpty()) continue;
        const auto* layer = project_->document().layer(source.layerId);
        auto* dataset = layer ? project_->cachedResultDatasetForPath(layer->sourcePath) : nullptr;
        if (!layer || !dataset || (!source.datasetId.isEmpty() && !dataset->datasetMetadata(source.datasetId))) missing = true;
    }
    status_->setText(missing ? tr("Saved analysis recipe restored without calculation. A source is removed, missing or not admitted; select a replacement or explicitly open its results.")
                            : tr("Analysis recipe restored. Calculate Profile or Compare explicitly; no result loading or solver execution was started."));
}

void AnalysisPanel::resetRecipe()
{
    if (busy_) return;
    {
        const QScopedValueRollback<bool> restoring(restoringRecipe_, true);
        sourceA_->setCurrentIndex(sourceA_->findData("@active")); sourceB_->setCurrentIndex(sourceB_->findData(QString()));
        vertices_->clear(); samples_->setValue(200); interpolation_->setCurrentIndex(0);
    }
    {
        const QScopedValueRollback<bool> restoring(restoringRecipe_, true);
        nativeSourceOverride_ = true; refreshNativeSource();
        QString error; nativeAnalysis_->restoreRecipe(WorkspaceNativeAnalysisRecipe::defaultQuery(), &error);
    }
    nativeRecipeDirty_ = true;
    recipeDirty_ = true;
    QString error;
    if (!commitPendingRecipe(&error)) status_->setText(error);
    difference_.reset(); referenceFrame_.reset(); profileFrame_.reset(); curves_.clear(); norms_.reset(); updatePreview();
}

bool AnalysisPanel::eventFilter(QObject* watched, QEvent* event)
{
    auto* combo = qobject_cast<QComboBox*>(watched);
    if ((combo != sourceA_ && combo != sourceB_) || !project_ ||
        (event->type() != QEvent::DragEnter && event->type() != QEvent::DragMove && event->type() != QEvent::Drop))
        return QWidget::eventFilter(watched, event);
    auto* drop = static_cast<QDropEvent*>(event);
    // Expected objects: one result field (or frame) the combo lists.
    int index = -1;
    if (combo->isEnabled())
        for (const QString& id : ProjectNodeMime::Decode(drop->mimeData(), *project_)) {
            const WorkspaceLayerData* layer = project_->document().layer(id);
            if (!layer || (layer->kind != WorkspaceLayerKind::ResultField && layer->kind != WorkspaceLayerKind::TimeFrame))
                continue;
            index = combo->findData(id);
            if (index >= 0) break;
        }
    if (index < 0) {
        drop->ignore();
        return true;
    }
    drop->setDropAction(Qt::CopyAction);
    drop->accept();
    if (event->type() == QEvent::Drop) combo->setCurrentIndex(index);
    return true;
}

void AnalysisPanel::refreshSources()
{
    const QString selectedA = sourceA_->currentData().toString();
    const QString selectedB = sourceB_->currentData().toString();
    const QSignalBlocker blockA(sourceA_);
    const QSignalBlocker blockB(sourceB_);
    sourceA_->clear();
    sourceB_->clear();
    sourceA_->addItem(tr("Active map result"), QStringLiteral("@active"));
    sourceB_->addItem(tr("Choose reference"), QString());
    sourceB_->addItem(tr("Active map result (A-A check)"), QStringLiteral("@active"));
    if (project_) {
        QSet<QString> listedFrames;
        for (const auto& layer : project_->layers()) {
            if (layer.kind != WorkspaceLayerKind::ResultField && layer.kind != WorkspaceLayerKind::TimeFrame) continue;
            sourceA_->addItem(layer.name, layer.id);
            sourceB_->addItem(layer.name, layer.id);
            auto* dataset = project_->cachedResultDatasetForPath(layer.sourcePath);
            if (!dataset) continue;
            for (const auto& id : dataset->seriesDatasetIds(layer.datasetId)) {
                const QString identity = layer.sourcePath + QChar(0x1f) + id;
                if (id == layer.datasetId || listedFrames.contains(identity)) continue;
                const auto metadata = dataset->datasetMetadata(id);
                if (!metadata) continue;
                listedFrames.insert(identity);
                const QString key = QStringLiteral("@frame:") + layer.id + QChar(0x1f) + id;
                const QString label = tr("%1 | t=%2 s | %3").arg(layer.name).arg(metadata->timeSeconds, 0, 'g', 10).arg(id);
                sourceA_->addItem(label, key);
                sourceB_->addItem(label, key);
            }
        }
    }
    for (auto* combo : {sourceA_, sourceB_}) {
        const QString selected = combo == sourceA_ ? selectedA : selectedB;
        if (!selected.isEmpty() && combo->findData(selected) < 0)
            combo->addItem(tr("Saved source (may be unavailable): %1").arg(selected), selected);
    }
    const int a = sourceA_->findData(selectedA);
    const int b = sourceB_->findData(selectedB);
    sourceA_->setCurrentIndex(a >= 0 ? a : 0);
    sourceB_->setCurrentIndex(b >= 0 ? b : 0);
    bool removed = false;
    if (project_) for (const auto& key : {selectedA, selectedB}) {
        if (key.isEmpty() || key == "@active") continue;
        const auto id = key.startsWith("@frame:") ? key.mid(7).section(QChar(0x1f), 0, 0) : key;
        if (!project_->document().layer(id)) removed = true;
    }
    if (removed) {
        ++activeGeneration_; if (busy_) cancelWork();
        difference_.reset(); referenceFrame_.reset(); profileFrame_.reset(); curves_.clear(); norms_.reset(); updatePreview();
        status_->setText(tr("A saved analysis source was removed. Its identity and recipe are retained; select a replacement explicitly."));
    }
    if ((!selectedA.isEmpty() && selectedA != sourceA_->currentData().toString()) ||
        (!selectedB.isEmpty() && selectedB != sourceB_->currentData().toString())) {
        ++activeGeneration_;
        if (busy_) cancelWork();
        difference_.reset(); referenceFrame_.reset(); profileFrame_.reset(); curves_.clear(); updatePreview();
    }
}

std::optional<AnalysisPanel::Source> AnalysisPanel::sourceForCombo(QComboBox* combo, QString* error)
{
    ResultDataset* dataset = nullptr;
    QString id;
    const QString selected = combo->currentData().toString();
    if (selected == QStringLiteral("@active")) {
        dataset = activeDataset_;
        id = activeDatasetId_;
    } else if (project_) {
        QString layerId = selected;
        QString selectedDatasetId;
        if (selected.startsWith(QStringLiteral("@frame:"))) {
            const auto parts = selected.mid(7).split(QChar(0x1f));
            if (parts.size() == 2) { layerId = parts.at(0); selectedDatasetId = parts.at(1); }
        }
        const auto* layer = project_->document().layer(layerId);
        if (layer) {
            dataset = project_->cachedResultDatasetForPath(layer->sourcePath, error);
            if (!dataset) {
                project_->requestResultPackage(layer->sourcePath);
                Fail(error, tr("Package admission requested. Wait until loading completes, then repeat analysis."));
                return std::nullopt;
            }
            id = selectedDatasetId.isEmpty() ? layer->datasetId : selectedDatasetId;
        }
    }
    if (!dataset) { Fail(error, tr("Choose an admitted result for A and B.")); return std::nullopt; }
    const auto metadata = dataset->datasetMetadata(id);
    if (!metadata) { Fail(error, tr("Selected result metadata is unavailable.")); return std::nullopt; }
    Source source;
    source.directory = dataset->directory();
    source.runId = dataset->runId();
    source.manifestSha256 = dataset->manifestSha256();
    source.metadata = *metadata;
    source.frame = selected == QStringLiteral("@active") ? activeFrame_ : dataset->cachedFrame(id);
    source.request = dataset->frameReadRequest(id);
    source.sourceLifetime = dataset->sourceLifetime();
    source.provenance = dataset->gridProvenance();
    if (source.provenance && (source.metadata.horizontalCrs != source.provenance->horizontalCrs() ||
        source.metadata.verticalDatum != source.provenance->verticalDatum())) source.provenance.reset();
    if (source.sourceLifetime.empty() &&
        !ProjectMountStore::retainPaths({source.directory}, source.sourceLifetime, error)) return std::nullopt;
    if (!source.frame && !source.request) { Fail(error, tr("Selected result frame is unavailable.")); return std::nullopt; }
    if (metadata->requiresInundationMask()) {
        const auto maskIds = ResultComparison::inundationMaskIds(*dataset, *metadata, error);
        if (!maskIds) return std::nullopt;
        source.projectOwned = project_ && project_->cachedResultDatasetForPath(source.directory) == dataset;
        for (std::size_t i = 0; i < maskIds->size(); ++i) {
            const auto& maskId = (*maskIds)[i];
            auto& mask = source.masks[i];
            mask.frame = source.projectOwned ? project_->cachedResultFrame(source.directory, maskId)
                                           : dataset->cachedFrame(maskId);
            mask.request = dataset->frameReadRequest(maskId);
            if (!mask.frame && !mask.request) {
                Fail(error, tr("The %1 support mask frame is unavailable.").arg(maskId));
                return std::nullopt;
            }
        }
    }
    return source;
}

bool AnalysisPanel::selectComparisonLayers(const QString& layerA, const QString& layerB)
{
    const int a = sourceA_->findData(layerA.isEmpty() ? QStringLiteral("@active") : layerA);
    const int b = sourceB_->findData(layerB.isEmpty() ? QStringLiteral("@active") : layerB);
    if (a < 0 || b < 0) return false;
    sourceA_->setCurrentIndex(a);
    sourceB_->setCurrentIndex(b);
    return true;
}

void AnalysisPanel::compareSelected()
{
    if (busy_) return;
    QString error;
    recipeDirty_ = true;
    if (!commitPendingRecipe(&error)) { status_->setText(error); emit comparisonFinished(false, error); return; }
    const auto a = sourceForCombo(sourceA_, &error);
    const auto b = a ? sourceForCombo(sourceB_, &error) : std::nullopt;
    if (!b) { status_->setText(error); emit comparisonFinished(false, error); return; }
    canceled_ = std::make_shared<std::atomic_bool>(false);
    const auto cancel = canceled_;
    jobGeneration_ = activeGeneration_;
    setBusy(true);
    status_->setText(tr("Verifying both result packages and comparing exact grids..."));
    comparisonWatcher_->setFuture(QtConcurrent::run([a = *a, b = *b, cancel]() mutable {
        JobResult result;
        LoadControl control;
        control.cancelled = [cancel] { return cancel->load(); };
        const QString gridA = GridIdentity(a.directory, a.runId, a.metadata, a.manifestSha256, control, &result.error);
        if (gridA.isEmpty()) return result;
        const QString gridB = GridIdentity(b.directory, b.runId, b.metadata, b.manifestSha256, control, &result.error);
        if (gridB.isEmpty()) return result;
        result.a = a.frame ? a.frame : ResultDataset::readFrame(*a.request, control);
        result.b = b.frame ? b.frame : ResultDataset::readFrame(*b.request, control);
        if (cancel->load()) { result.error = AnalysisPanel::tr("Analysis canceled."); return result; }
        if (!result.a || !result.b) {
            result.error = AnalysisPanel::tr("A selected result frame could not be read.");
            return result;
        }
        if (!a.readSupport(control, &result.error) || !b.readSupport(control, &result.error)) return result;
        result.geometry = a.geometryFor(*result.a);
        result.referenceGeometry = b.geometryFor(*result.b);
        const auto input = [](const Source& source, const std::shared_ptr<const FrameData>& frame,
                              const QString& grid, const ProfileGridGeometry& geometry) {
            ResultComparisonInput value{source.runId, source.metadata, frame, grid};
            value.manifestSha256 = source.manifestSha256;
            value.validMask = geometry.validMask;
            if (geometry.inundationSupport) value.inundationSupport = *geometry.inundationSupport;
            if (geometry.coordinateUnits == QStringLiteral("m")) {
                value.cellArea = std::abs(geometry.columnStep * geometry.rowStep);
                value.areaUnits = QStringLiteral("m2");
            }
            return value;
        };
        result.comparison = ResultComparison::subtract(input(a, result.a, gridA, result.geometry),
            input(b, result.b, gridB, result.referenceGeometry), &result.error);
        return result;
    }));
}

void AnalysisPanel::finishComparison()
{
    JobResult result = comparisonWatcher_->result();
    setBusy(false);
    if (canceled_->load() || jobGeneration_ != activeGeneration_) {
        status_->setText(tr("Analysis canceled; active selection changed or cancellation was requested."));
        emit comparisonFinished(false, status_->text());
        return;
    }
    if (!result.comparison) {
        difference_.reset(); referenceFrame_.reset(); profileFrame_.reset(); curves_.clear(); norms_.reset(); updatePreview();
        status_->setText(result.error);
        emit comparisonFinished(false, result.error);
        return;
    }
    difference_ = std::make_shared<FrameData>(std::move(result.comparison->frame));
    differenceMask_ = std::move(result.comparison->validMask);
    profileFrame_ = result.a;
    referenceFrame_ = result.b;
    graphContext_ = result.comparison->context; norms_ = result.comparison->norms; profileGeometry_ = result.geometry;
    referenceProfileGeometry_ = result.referenceGeometry;
    graphContext_.distanceUnits = result.geometry.coordinateUnits;
    graphContext_.distanceBasis = result.geometry.coordinateUnits == "m" ? QString::fromLatin1(MetricProfileDistanceBasis)
        : QString::fromLatin1(RasterProfileDistanceBasis);
    graphContext_.profileGridGeometry = {{"origin_x", result.geometry.origin.x()}, {"origin_y", result.geometry.origin.y()},
        {"column_step", result.geometry.columnStep}, {"row_step", result.geometry.rowStep},
        {"coordinate_units", result.geometry.coordinateUnits}, {"rows", difference_->rows}, {"columns", difference_->cols}};
    if (loadedRecipe_) graphContext_.recipe = loadedRecipe_->toJson();
    referenceRunId_ = graphContext_.referenceRunId;
    status_->setText(tr("A-B range [%1, %2] %3. L1=%4 [%5]; L2=%6 [%7]; RMS=%8 [%3]. Valid cells=%9, support=%10 %11. Exact grid/time; no resampling. Gray cells are excluded, not zero differences.")
        .arg(difference_->minVal, 0, 'g', 10).arg(difference_->maxVal, 0, 'g', 10).arg(graphContext_.units)
        .arg(norms_->l1, 0, 'g', 10).arg(graphContext_.comparisonNorms.value("l1_units").toString())
        .arg(norms_->l2, 0, 'g', 10).arg(graphContext_.comparisonNorms.value("l2_units").toString())
        .arg(norms_->rms, 0, 'g', 10).arg(norms_->validSamples).arg(norms_->supportArea, 0, 'g', 10).arg(norms_->areaUnits));
    updatePreview();
    emit comparisonFinished(true, {});
}

bool AnalysisPanel::calculateProfile(QString* error)
{
    if (busy_) return Fail(error, tr("Wait for the current analysis/export."));
    recipeDirty_ = true;
    if (!commitPendingRecipe(error)) return false;
    auto frame = profileFrame_;
    ProfileGridGeometry geometry = profileGeometry_;
    AnalysisContext context = graphContext_;
    if (!frame) {
        auto source = sourceForCombo(sourceA_, error);
        if (!source) return false;
        frame = source->frame;
        if (!frame) return Fail(error, tr("Display the selected frame on the map before sampling its profile."));
        if (project_) {
            const auto* cached = project_->cachedResultDatasetForPath(source->directory);
            if (cached && cached->manifestSha256() == source->manifestSha256) {
                bool loading = false;
                for (auto& mask : source->masks) {
                    if (mask.frame || !mask.request) continue;
                    if (!project_->requestResultFrame(source->directory, mask.request->datasetId, error)) return false;
                    loading = true;
                }
                if (loading) return Fail(error, tr("Loading inundation support masks. Repeat the profile after loading completes."));
            }
        }
        if (!source->readSupport({}, error)) return false;
        context = AnalysisContext::fromDataset(source->runId, source->metadata);
        context.sourceManifestSha256 = source->manifestSha256;
        geometry = source->geometryFor(*frame);
    }
    const QVector<QPointF> vertices = profilePolyline();
    const auto method = interpolation_->currentIndex() == 0 ? ProfileInterpolation::Nearest : ProfileInterpolation::Bilinear;
    QVector<QPointF> physicalVertices;
    for (const auto& point : vertices) physicalVertices.append({geometry.origin.x() + point.x() * geometry.columnStep,
        geometry.origin.y() + point.y() * geometry.rowStep});
    const auto samples = ResultComparison::samplePolyline(*frame, geometry, physicalVertices, samples_->value(), method, error);
    if (!samples) return false;
    QVector<AnalysisCurve> curves;
    AnalysisCurve primary;
    primary.name = QStringLiteral("A: ") + context.runId;
    for (const auto& sample : *samples) primary.points.append(QPointF(sample.distance, sample.value));
    curves.append(primary);
    if (referenceFrame_) {
        const auto reference = ResultComparison::samplePolyline(*referenceFrame_, referenceProfileGeometry_,
            physicalVertices, samples_->value(), method, error);
        if (!reference) return false;
        AnalysisCurve secondary;
        secondary.name = QStringLiteral("B: ") + referenceRunId_;
        secondary.color = QColor(190, 50, 20);
        for (const auto& sample : *reference) secondary.points.append(QPointF(sample.distance, sample.value));
        curves.append(secondary);
    }
    curves_ = std::move(curves);
    graphContext_ = std::move(context);
    graphContext_.distanceUnits = geometry.coordinateUnits;
    graphContext_.distanceBasis = geometry.coordinateUnits == "m" ? QString::fromLatin1(MetricProfileDistanceBasis)
        : QString::fromLatin1(RasterProfileDistanceBasis);
    graphContext_.profileGridGeometry = {{"origin_x", geometry.origin.x()}, {"origin_y", geometry.origin.y()},
        {"column_step", geometry.columnStep}, {"row_step", geometry.rowStep}, {"coordinate_units", geometry.coordinateUnits},
        {"rows", frame->rows}, {"columns", frame->cols}};
    graphContext_.operation = (method == ProfileInterpolation::Nearest ? QStringLiteral("Polyline nearest") : QStringLiteral("Polyline bilinear")) +
        QStringLiteral("; distance in ") + geometry.coordinateUnits;
    if (loadedRecipe_) graphContext_.recipe = loadedRecipe_->toJson();
    emit profilePolylineChanged(vertices);
    const QString distanceBasis = tr(geometry.coordinateUnits == "m"
        ? MetricProfileDistanceBasis : RasterProfileDistanceBasis);
    auto captionContext = graphContext_;
    captionContext.operation = (method == ProfileInterpolation::Nearest
        ? tr("Polyline nearest; distance in %1") : tr("Polyline bilinear; distance in %1"))
        .arg(geometry.coordinateUnits);
    status_->setText(tr("Profile: %1 samples, %2 curve(s); distance in %3. %4. %5")
        .arg(samples->size()).arg(curves_.size()).arg(geometry.coordinateUnits, distanceBasis, captionContext.caption()));
    updatePreview();
    return true;
}

void AnalysisPanel::updatePreview()
{
    const QSize target(std::max(1, preview_->contentsRect().width()), 230);
    if (!difference_) differenceMask_.clear();
    if (!profileFrame_) profileGeometry_ = {};
    if (!referenceFrame_) referenceProfileGeometry_ = {};
    if (!curves_.isEmpty()) {
        QImage image(720, 230, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        double lo = curves_.first().points.first().y();
        double hi = lo;
        const double length = curves_.first().points.last().x();
        for (const auto& curve : curves_) for (const auto& p : curve.points) { lo = std::min(lo, p.y()); hi = std::max(hi, p.y()); }
        for (const auto& curve : curves_) {
            painter.setPen(QPen(curve.color, 2));
            QPolygonF line;
            for (const auto& p : curve.points) line.append(QPointF(20 + p.x() / std::max(1e-15, length) * 680,
                205 - (p.y() - lo) / (hi > lo ? hi - lo : 1.0) * 180));
            painter.drawPolyline(line);
        }
        painter.end();
        preview_->setPixmap(QPixmap::fromImage(image).scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    } else if (difference_) {
        const double bound = std::max(std::abs(difference_->minVal), std::abs(difference_->maxVal));
        preview_->setPixmap(QPixmap::fromImage(RasterImage(*difference_, -bound, bound, &differenceMask_)).scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    } else {
        preview_->setPixmap({});
        preview_->setText(tr("Derived field and profile preview"));
    }
}

void AnalysisPanel::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (preview_) updatePreview();
}

void AnalysisPanel::setBusy(bool busy)
{
    busy_ = busy;
    sourceA_->setEnabled(!busy); sourceB_->setEnabled(!busy);
    compare_->setEnabled(!busy); profile_->setEnabled(!busy);
    vertices_->setEnabled(!busy); interpolation_->setEnabled(!busy); samples_->setEnabled(!busy);
    for (auto* button : exportButtons_) button->setEnabled(!busy);
    cancel_->setEnabled(busy);
}

void AnalysisPanel::cancelWork()
{
    nativeAnalysis_->cancel();
    canceled_->store(true);
    if (encoder_ && encoder_->state() != QProcess::NotRunning) encoder_->kill();
}

bool AnalysisPanel::exportComparisonReport(const QString& path, QString* error) const
{
    if (!norms_) return Fail(error, tr("Calculate a comparison first."));
    return AnalysisExport::writeComparisonReport(path, graphContext_, error);
}

void AnalysisPanel::exportGraph()
{
    if (curves_.isEmpty()) { status_->setText(tr("Sample a profile first.")); return; }
    const auto curves = curves_;
    const auto context = graphContext_;
    const QString path = QFileDialog::getSaveFileName(this, tr("Export visible profile curves"), {},
        tr("CSV (*.csv);;PNG (*.png);;SVG (*.svg);;PDF (*.pdf)"));
    if (path.isEmpty()) return;
    const QString suffix = QFileInfo(path).suffix().toLower();
    QString error;
    bool success = false;
    if (suffix == QStringLiteral("csv")) success = AnalysisExport::writeGraphCsv(path, curves, QStringLiteral("Distance"), context.distanceUnits, context, &error);
    else if (suffix == QStringLiteral("png")) success = AnalysisExport::writeGraphPng(path, curves, tr("Distance"), context.distanceUnits, context, &error);
    else if (suffix == QStringLiteral("svg")) success = AnalysisExport::writeGraphSvg(path, curves, tr("Distance"), context.distanceUnits, context, &error);
    else if (suffix == QStringLiteral("pdf")) success = AnalysisExport::writeGraphPdf(path, curves, tr("Distance"), context.distanceUnits, context, &error);
    else error = tr("Choose a .csv, .png, .svg or .pdf filename.");
    status_->setText(success ? tr("Exported %1").arg(path) : error);
}

void AnalysisPanel::exportMap()
{
    if (!activeScene_ || !activeDataset_) { status_->setText(tr("Display a result map first.")); return; }
    // The map shows the selected frame only once it is decoded and drawn: until
    // then the scene lacks it (and its masks), and an export would not match the metadata.
    if (!activeFrame_) { status_->setText(tr("The selected frame is still loading or could not be read; export it once it is shown.")); return; }
    const auto metadata = activeDataset_->datasetMetadata(activeDatasetId_);
    if (!metadata) { status_->setText(tr("Active map metadata is unavailable.")); return; }
    const auto scene = activeScene_;
    const auto dataset = activeDataset_;
    const auto sourceGeneration = activeGeneration_;
    const auto context = AnalysisContext::fromDataset(dataset->runId(), *metadata);
    const QString path = QFileDialog::getSaveFileName(this, tr("Export active map"), {}, tr("PNG (*.png);;SVG (*.svg);;PDF (*.pdf)"));
    if (path.isEmpty()) return;
    if (!scene || !dataset || scene != activeScene_ || dataset != activeDataset_ || sourceGeneration != activeGeneration_ ||
        !activeFrame_) {
        status_->setText(tr("Active result changed while choosing the export destination."));
        return;
    }
    QString error;
    const QString suffix = QFileInfo(path).suffix().toLower();
    bool success = false;
    if (suffix == QStringLiteral("png")) success = AnalysisExport::writeMapPng(path, *scene, scene->sceneRect(), QSize(1600, 1100), {}, context, &error);
    else if (suffix == QStringLiteral("svg")) success = AnalysisExport::writeMapSvg(path, *scene, scene->sceneRect(), {}, context, &error);
    else if (suffix == QStringLiteral("pdf")) success = AnalysisExport::writeMapPdf(path, *scene, scene->sceneRect(), {}, context, &error);
    else error = tr("Choose a .png, .svg or .pdf filename.");
    status_->setText(success ? tr("Exported %1").arg(path) : error);
}

void AnalysisPanel::exportAnimation(bool video)
{
    if (busy_ || !activeDataset_ || !activeFrame_) return;
    const QString runId = activeDataset_->runId();
    const quint64 sourceGeneration = activeGeneration_;
    const double minimum = activeFrame_->minVal;
    const double maximum = activeFrame_->maxVal;
    const auto metadata = activeDataset_->datasetMetadata(activeDatasetId_);
    if (!metadata) return;
    const QStringList ids = activeDataset_->seriesDatasetIds(activeDatasetId_);
    if (ids.size() < 2) { status_->setText(tr("Select an indexed time series with at least two physical times.")); return; }
    QVector<AnimationExportFrame> frames;
    QHash<QString, ResultDataset::FrameReadRequest> requests;
    for (const auto& id : ids) {
        const auto item = activeDataset_->datasetMetadata(id);
        const auto request = activeDataset_->frameReadRequest(id);
        if (!item || !request) { status_->setText(tr("A series frame is unavailable.")); return; }
        frames.append({id, item->timeSeconds});
        requests.insert(id, *request);
    }
    QString directory;
    QString videoDestination;
    QString encoderPath;
    std::unique_ptr<QTemporaryDir> videoDirectory;
    QString error;
    if (video) {
        encoderPath = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
        if (encoderPath.isEmpty()) encoderPath = QFileDialog::getOpenFileName(this, tr("Select an installed FFmpeg executable"));
        if (encoderPath.isEmpty()) return;
        videoDestination = QFileDialog::getSaveFileName(this, tr("New MP4 filename"), {}, tr("MP4 (*.mp4)"));
        if (videoDestination.isEmpty()) return;
        if (!AnalysisExport::validateDestination(videoDestination, &error)) { status_->setText(error); return; }
        if (QFileInfo::exists(videoDestination)) { status_->setText(tr("Choose a new video filename; an existing video is preserved.")); return; }
        videoDirectory = std::make_unique<QTemporaryDir>();
        if (!videoDirectory->isValid()) { status_->setText(videoDirectory->errorString()); return; }
        directory = QDir(videoDirectory->path()).filePath(QStringLiteral("sequence"));
    } else {
        const QString parent = QFileDialog::getExistingDirectory(this, tr("Choose parent directory for new PNG sequence"));
        if (parent.isEmpty()) return;
        directory = QDir(parent).filePath(QStringLiteral("sequence-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    }
    if (busy_) return;
    if (sourceGeneration != activeGeneration_) { status_->setText(tr("Active result changed while choosing the export destination.")); return; }
    videoDestination_ = std::move(videoDestination);
    encoderPath_ = std::move(encoderPath);
    videoDirectory_ = std::move(videoDirectory);
    canceled_ = std::make_shared<std::atomic_bool>(false);
    const auto cancel = canceled_;
    auto context = AnalysisContext::fromDataset(runId, *metadata);
    context.operation = QStringLiteral("Indexed raster sequence; fixed active-frame range [%1,%2]; nearest preview capped at 4096 pixels; video holds last frame for previous interval")
        .arg(minimum, 0, 'g', 17).arg(maximum, 0, 'g', 17);
    jobGeneration_ = activeGeneration_;
    setBusy(true);
    status_->setText(tr("Exporting indexed frames with physical times; cancellation remains available."));
    animationWatcher_->setFuture(QtConcurrent::run([directory, frames, requests = std::move(requests), context, minimum, maximum, cancel] {
        JobResult result;
        LoadControl control;
        control.cancelled = [cancel] { return cancel->load(); };
        const bool success = AnalysisExport::writeAnimationSequence(directory, frames, context,
            [&](const AnimationExportFrame& frame, QImage* image, QString* error) {
                const auto data = ResultDataset::readFrame(requests.value(frame.datasetId), control);
                if (!data) return Fail(error, AnalysisPanel::tr("Frame changed, exceeded limits, or export was canceled."));
                *image = RasterWithLegend(*data, minimum, maximum, context.units);
                return !image->isNull();
            }, [cancel] { return cancel->load(); }, &result.error);
        if (success) result.directory = directory;
        return result;
    }));
}

void AnalysisPanel::finishAnimation()
{
    const JobResult result = animationWatcher_->result();
    if (result.directory.isEmpty()) { setBusy(false); status_->setText(result.error); videoDirectory_.reset(); return; }
    if (videoDestination_.isEmpty()) {
        setBusy(false);
        status_->setText(tr("PNG sequence and physical-time manifest exported: %1").arg(result.directory));
        return;
    }
    QString error;
    if (canceled_->load() || !startVideoEncoder(result.directory, videoDestination_, encoderPath_, &error)) {
        setBusy(false); status_->setText(canceled_->load() ? tr("Video export canceled.") : error); videoDirectory_.reset();
    }
}

bool AnalysisPanel::startVideoEncoder(const QString& sequenceDirectory, const QString& destination,
                                      const QString& executable, QString* error)
{
    if (!AnalysisExport::validateDestination(destination, error) ||
        !ProjectAssetPromotion::validatePath(QFileInfo(sequenceDirectory).absoluteFilePath(), true, error)) return false;
    ProjectMountLeaseSet lifetime;
    if (!ProjectMountStore::retainPaths({sequenceDirectory, executable}, lifetime, error)) return false;
    if (encoder_ || QFileInfo::exists(destination) || !QFileInfo(executable).isFile() ||
        !QFileInfo(destination).absoluteDir().exists())
        return Fail(error, tr("Choose an installed encoder and a new video filename in an existing directory."));
    QFile manifest(QDir(sequenceDirectory).filePath(QStringLiteral("manifest.json")));
    if (!manifest.open(QIODevice::ReadOnly) || manifest.size() > 4 * 1024 * 1024) return Fail(error, tr("Sequence manifest is unreadable or exceeds 4 MiB."));
    const auto document = QJsonDocument::fromJson(manifest.readAll()).object();
    const auto frames = document.value(QStringLiteral("frames")).toArray();
    if (document.value(QStringLiteral("schema_version")).toDouble() != 1.0 ||
        document.value(QStringLiteral("type")).toString() != QStringLiteral("png_sequence") ||
        frames.size() < 2 || frames.size() > 10000) return Fail(error, tr("Video needs 2..10000 PNG sequence frames."));
    QByteArray concat("ffconcat version 1.0\n");
    double previousTime = -1.0;
    for (qsizetype i = 0; i < frames.size(); ++i) {
        const auto frame = frames.at(i).toObject();
        const QString name = frame.value(QStringLiteral("file")).toString();
        if (!QRegularExpression(QStringLiteral("^frame_[0-9]+\\.png$")).match(name).hasMatch()) return Fail(error, tr("Invalid sequence filename."));
        const QFileInfo imageFile(QDir(sequenceDirectory).filePath(name));
        QImageReader imageReader(imageFile.absoluteFilePath(), "PNG");
        const QSize imageSize = imageReader.size();
        if (!imageFile.isFile() || imageFile.isSymLink() || imageSize.width() <= 0 || imageSize.height() <= 0 ||
            static_cast<qint64>(imageSize.width()) * imageSize.height() > 64000000)
            return Fail(error, tr("Video frame is missing, unsafe or exceeds 64 million pixels."));
        const QJsonValue timeValue = frame.value(QStringLiteral("time_seconds"));
        const double time = timeValue.toDouble();
        if (!timeValue.isDouble() || !std::isfinite(time) || time < 0.0 || time <= previousTime)
            return Fail(error, tr("Video frames require strictly increasing nonnegative physical times."));
        previousTime = time;
        const double duration = i + 1 < frames.size()
            ? frames.at(i + 1).toObject().value(QStringLiteral("time_seconds")).toDouble() - time
            : time - frames.at(i - 1).toObject().value(QStringLiteral("time_seconds")).toDouble();
        if (!std::isfinite(duration) || duration < 0.000001) return Fail(error, tr("Video intervals must be at least one microsecond."));
        concat += "file '" + name.toUtf8() + "'\nduration " + QByteArray::number(duration, 'g', 17) + '\n';
    }
    concat += "file '" + frames.last().toObject().value(QStringLiteral("file")).toString().toUtf8() + "'\n";
    encoderConcatPath_ = QDir(sequenceDirectory).filePath(QStringLiteral(".tsunami-timing-%1.ffconcat").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    QFile list(encoderConcatPath_);
    if (!list.open(QIODevice::WriteOnly) || list.write(concat) != concat.size()) {
        list.close();
        QFile::remove(encoderConcatPath_);
        encoderConcatPath_.clear();
        return Fail(error, tr("Cannot write video timing list."));
    }
    list.close();
    videoTemporaryPath_ = QDir(QFileInfo(destination).absolutePath()).filePath(QStringLiteral(".tsunami-video-%1.mp4").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    encoder_ = new QProcess(this);
    encoder_->setWorkingDirectory(sequenceDirectory);
    encoder_->setProcessChannelMode(QProcess::MergedChannels);
    encoderTail_.clear();
    connect(encoder_, &QProcess::readyRead, this, [this] {
        if (!encoder_) return;
        encoderTail_ += encoder_->readAll();
        if (encoderTail_.size() > 8192) encoderTail_ = encoderTail_.right(8192);
    });
    connect(encoder_, &QProcess::finished, this, [this, lifetime = std::move(lifetime)](int code, QProcess::ExitStatus status) {
        (void)lifetime;
        finishVideo(code, static_cast<int>(status));
    });
    connect(encoder_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError errorCode) {
        if (errorCode == QProcess::FailedToStart) finishVideo(-1, static_cast<int>(QProcess::CrashExit));
    });
    encoder_->start(executable, {QStringLiteral("-nostdin"), QStringLiteral("-n"), QStringLiteral("-f"), QStringLiteral("concat"),
        QStringLiteral("-safe"), QStringLiteral("1"), QStringLiteral("-i"), QFileInfo(encoderConcatPath_).fileName(),
        QStringLiteral("-vsync"), QStringLiteral("vfr"), QStringLiteral("-an"), QStringLiteral("-c:v"), QStringLiteral("libx264"),
        // Keep decoding/presentation order identical for sparse, nonuniform
        // input frames. B-frame reordering can shorten the MP4 muxer's reported
        // tail duration even when the individual presentation timestamps agree.
        QStringLiteral("-bf"), QStringLiteral("0"),
        QStringLiteral("-vf"), QStringLiteral("pad=ceil(iw/2)*2:ceil(ih/2)*2"),
        QStringLiteral("-threads"), QStringLiteral("2"), QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
        QStringLiteral("-movflags"), QStringLiteral("+faststart"), videoTemporaryPath_});
    status_->setText(tr("Encoding MP4 with indexed physical intervals (FFmpeg, 2 threads)."));
    return true;
}

bool AnalysisPanel::exportVideoSequence(const QString& sequenceDirectory, const QString& destination,
                                        const QString& ffmpegExecutable, QString* error)
{
    if (error) error->clear();
    if (busy_) return Fail(error, tr("An analysis/export is already running."));
    canceled_ = std::make_shared<std::atomic_bool>(false);
    videoDestination_ = destination;
    setBusy(true);
    if (!startVideoEncoder(sequenceDirectory, destination, ffmpegExecutable, error)) {
        setBusy(false);
        return false;
    }
    return true;
}

void AnalysisPanel::finishVideo(int code, int status)
{
    if (!encoder_) return;
    const bool success = !canceled_->load() && code == 0 && status == static_cast<int>(QProcess::NormalExit) &&
        QFileInfo(videoTemporaryPath_).size() > 0 && !QFileInfo::exists(videoDestination_) &&
        QFile::rename(videoTemporaryPath_, videoDestination_);
    if (success) status_->setText(tr("Video exported: %1. Physical times are printed in each frame; final frame duration equals the preceding interval.").arg(videoDestination_));
    else {
        QFile::remove(videoTemporaryPath_);
        status_->setText(canceled_->load() ? tr("Video export canceled.") : tr("Video encoding failed; destination preserved. %1").arg(QString::fromUtf8(encoderTail_)));
    }
    videoTemporaryPath_.clear();
    if (!encoderConcatPath_.isEmpty()) QFile::remove(encoderConcatPath_);
    encoderConcatPath_.clear();
    encoder_->deleteLater(); encoder_ = nullptr;
    videoDirectory_.reset();
    setBusy(false);
    emit videoExportFinished(success, videoDestination_, success ? QString() : status_->text());
}
