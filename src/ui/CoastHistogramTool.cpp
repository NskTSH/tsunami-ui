#include "CoastHistogramTool.h"
#include "WorkspaceMapTools.h"
#include "model/GridDataset.h"

#include <QPainter>
#include <QVBoxLayout>
#include <QLabel>
#include <QLineF>
#include <QLocale>
#include <QFontMetrics>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMenu>
#include <QCursor>
#include <QDoubleSpinBox>
#include <QSignalBlocker>
#include <QMessageBox>
#include <QMouseEvent>
#include <QSaveFile>
#include <QToolButton>
#include <QToolTip>
#include <algorithm>
#include <cmath>
#include <queue>
#include <unordered_set>
#include <unordered_map>

namespace {
QString Csv(QString value)
{
    value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + value + QLatin1Char('"');
}

QString Number(const double value)
{
    return std::isfinite(value) ? QString::number(value, 'g', 17) : QStringLiteral("unknown");
}

AnalysisContext ExplicitUnknowns(AnalysisContext context)
{
    for (QString* value : {&context.runId, &context.datasetId, &context.field,
             &context.units, &context.horizontalCrs, &context.verticalDatum, &context.gridIdentity}) {
        if (value->isEmpty()) *value = QStringLiteral("unknown");
    }
    return context;
}

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

// A round step (1, 2 or 5 times a power of ten) not below the wanted one.
double NiceStep(double wanted)
{
    if (!(wanted > 0.0) || !std::isfinite(wanted)) return 1.0;
    const double magnitude = std::pow(10.0, std::floor(std::log10(wanted)));
    for (const double factor : {1.0, 2.0, 5.0})
        if (factor * magnitude >= wanted) return factor * magnitude;
    return 10.0 * magnitude;
}
} // namespace

CoastHistogramTool::CoastHistogramTool(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);

    showCoastlineCheckBox_ = new QCheckBox(tr("Show coastline"), this);
    showCoastlineCheckBox_->setChecked(true);
    auto* controls = new QHBoxLayout;
    controls->addWidget(showCoastlineCheckBox_);
    // Owner 15.12: where does the line start? The X axis counts from the start
    // mark of each stretch on the map; this walks the stretches the other way.
    reverseButton_ = new QToolButton(this);
    reverseButton_->setObjectName(QStringLiteral("coastReverseButton"));
    reverseButton_->setText(tr("Reverse direction"));
    reverseButton_->setToolTip(tr("Count the distance from the other end of each stretch of coast"));
    reverseButton_->setCheckable(true);
    connect(reverseButton_, &QToolButton::toggled, this, &CoastHistogramTool::setReversed);
    controls->addWidget(reverseButton_);
    // Owner 15.12: how is the coast changed? By its isobath here and by
    // dragging the polygon vertices on the map.
    auto* isobathLabel = new QLabel(tr("Coast isobath:"), this);
    controls->addWidget(isobathLabel);
    isobathSpin_ = new QDoubleSpinBox(this);
    isobathSpin_->setObjectName(QStringLiteral("coastIsobathSpin"));
    isobathSpin_->setRange(0.0, 11000.0);
    isobathSpin_->setDecimals(1);
    isobathSpin_->setSingleStep(1.0);
    isobathSpin_->setSuffix(tr(" m"));
    isobathSpin_->setKeyboardTracking(false);
    isobathSpin_->setValue(minDepth_);
    isobathLabel->setBuddy(isobathSpin_);
    connect(isobathSpin_, &QDoubleSpinBox::valueChanged, this, &CoastHistogramTool::setIsobath);
    controls->addWidget(isobathSpin_);
    controls->addStretch();
    exportButton_ = new QToolButton(this);
    exportButton_->setObjectName(QStringLiteral("coastExportButton"));
    exportButton_->setText(tr("Export"));
    exportButton_->setPopupMode(QToolButton::InstantPopup);
    auto* exports = new QMenu(exportButton_);
    for (const QString& format : {QStringLiteral("csv"), QStringLiteral("png"), QStringLiteral("svg"), QStringLiteral("pdf")})
        exports->addAction(format.toUpper(), this, [this, format] { chooseExport(format); });
    exportButton_->setMenu(exports);
    exportButton_->setEnabled(false);
    controls->addWidget(exportButton_);
    layout->addLayout(controls);
    connect(showCoastlineCheckBox_, &QCheckBox::toggled, this, &CoastHistogramTool::onShowCoastlineToggled);

    infoLabel_ = new QLabel(tr("Draw a polygon on the grid to see coastal maximum heights."));
    infoLabel_->setObjectName(QStringLiteral("coastInfoLabel"));
    infoLabel_->setWordWrap(true);
    layout->addWidget(infoLabel_);
    layout->addStretch();
    setMinimumHeight(220);
    setMouseTracking(true);
    updateIsobathTip();
}

void CoastHistogramTool::setGridDataset(GridDataset* grid)
{
    grid_ = grid;
    coastNodesComputed_ = false;
}

void CoastHistogramTool::setResultContext(const QString& label, const QString& units, bool supported)
{
    const bool supportChanged = resultSupported_ != supported;
    resultContext_ = label;
    resultUnits_ = units;
    resultSupported_ = supported;
    showCoastlineCheckBox_->setEnabled(supported);
    if (supportChanged || !supported) {
        resetScaleAuthority();
        clearEtaMaxData();
    }
    updateInfoLabel();
    update();
}

void CoastHistogramTool::setAnalysisContext(const AnalysisContext& context)
{
    analysisContext_ = ExplicitUnknowns(context);
    resultContext_ = analysisContext_.caption();
    resultUnits_ = analysisContext_.units;
    updateInfoLabel();
    update();
}

AnalysisContext CoastHistogramTool::analysisContext() const
{
    auto context = ExplicitUnknowns(analysisContext_);
    QStringList vertices;
    for (const QPointF& point : polygon_)
        vertices.append(QStringLiteral("(%1,%2)").arg(Number(point.x()), Number(point.y())));
    context.operation = QStringLiteral("coast display; absolute elevation graph; depth threshold %1 m; polygon scene vertices %2; repeated walk nodes retained")
        .arg(Number(minDepth_), vertices.join(QLatin1Char(' ')));
    return context;
}

QVector<CoastHistogramTool::DisplayedSample> CoastHistogramTool::displayedSamples() const
{
    QVector<DisplayedSample> samples;
    if (!resultSupported_) return samples;
    samples.reserve(static_cast<qsizetype>(coastNodes_.size()));
    for (size_t index = 0; index < coastNodes_.size(); ++index) {
        const auto& node = coastNodes_.at(index);
        if (!node.isSeparator)
            samples.append({static_cast<int>(index), node.row, node.col, node.componentId, node.etaMax, node.distance});
    }
    return samples;
}

QVector<CoastHistogramTool::CoastEnd> CoastHistogramTool::coastEnds() const
{
    QVector<CoastEnd> ends;
    if (!resultSupported_) return ends;
    bool fresh = true;
    for (const auto& node : coastNodes_) {
        if (node.isSeparator) {
            fresh = true;
            continue;
        }
        const QPointF at = WorkspaceMapTools::sampleToScene(QPointF(node.col, node.row));
        if (fresh || ends.isEmpty() || ends.last().componentId != node.componentId) {
            ends.append({node.componentId, at, at, 0.0});
            fresh = false;
        } else if (node.distance > ends.last().length) {
            // The farthest point along the stretch (a walk may retrace a branch).
            ends.last().end = at;
            ends.last().length = node.distance;
        }
    }
    return ends;
}

QString CoastHistogramTool::distanceText(const double distance) const
{
    const QString number = locale().toString(distance, 'f', distance < 10.0 ? 2 : 1);
    return distanceInKm_ ? tr("%1 km").arg(number) : tr("%1 cells").arg(number);
}

void CoastHistogramTool::setReversed(const bool reversed)
{
    if (reverseButton_->isChecked() != reversed) {
        const QSignalBlocker blocker(reverseButton_);
        reverseButton_->setChecked(reversed);
    }
    if (reversed_ == reversed) return;
    reversed_ = reversed;
    coastNodesComputed_ = false;
    if (hasRegion() && grid_ && grid_->isLoaded() && !etaMaxData_.empty()) recompute();
}

QVector<AnalysisCurve> CoastHistogramTool::exportCurves() const
{
    QVector<AnalysisCurve> curves;
    if (!resultSupported_) return curves;
    bool startSegment = true;
    for (size_t index = 0; index < coastNodes_.size(); ++index) {
        const auto& node = coastNodes_.at(index);
        if (node.isSeparator) {
            startSegment = true;
            continue;
        }
        if (startSegment) {
            AnalysisCurve curve;
            curve.name = tr("Coast component %1").arg(node.componentId);
            curves.append(curve);
            startSegment = false;
        }
        curves.last().points.append(QPointF(static_cast<double>(index), std::abs(node.etaMax)));
    }
    return curves;
}

bool CoastHistogramTool::exportCsv(const QString& path, QString* error) const
{
    if (error) error->clear();
    const auto samples = displayedSamples();
    if (samples.isEmpty() || std::any_of(samples.cbegin(), samples.cend(),
            [](const DisplayedSample& sample) { return !std::isfinite(sample.value); }))
        return Fail(error, tr("Finite, nonempty displayed coastline samples are required."));
    if (!AnalysisExport::validateDestination(path, error)) return false;
    const auto context = analysisContext();
    const QStringList prefix{Csv(context.runId), Csv(context.referenceRunId), Csv(context.datasetId),
        Csv(context.field), Number(context.timeSeconds), Csv(context.units), Csv(context.horizontalCrs),
        Csv(context.verticalDatum), Csv(context.gridIdentity), Csv(context.operation)};
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    const QByteArray header = "run_id,reference_run_id,dataset_id,field,time_seconds,value_units,horizontal_crs,vertical_datum,grid_identity,operation,display_index,component_id,row,column,value,displayed_absolute_value,distance_from_start,distance_units\r\n";
    if (file.write(header) != header.size()) return Fail(error, file.errorString());
    for (const auto& sample : samples) {
        QStringList row = prefix;
        row.append({QString::number(sample.displayIndex), QString::number(sample.componentId),
            QString::number(sample.row), QString::number(sample.column), Number(sample.value), Number(std::abs(sample.value)),
            Number(sample.distance), distanceInKm_ ? QStringLiteral("km") : QStringLiteral("cell")});
        const auto bytes = (row.join(QLatin1Char(',')) + QStringLiteral("\r\n")).toUtf8();
        if (file.write(bytes) != bytes.size()) return Fail(error, file.errorString());
    }
    return file.commit() || Fail(error, file.errorString());
}

bool CoastHistogramTool::exportGraph(const QString& path, QString* error) const
{
    const auto curves = exportCurves();
    auto context = analysisContext();
    context.field = QStringLiteral("absolute ") + context.field;
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("png")) return AnalysisExport::writeGraphPng(path, curves, tr("Display index (gaps retained)"), QStringLiteral("cell"), context, error);
    if (suffix == QStringLiteral("svg")) return AnalysisExport::writeGraphSvg(path, curves, tr("Display index (gaps retained)"), QStringLiteral("cell"), context, error);
    if (suffix == QStringLiteral("pdf")) return AnalysisExport::writeGraphPdf(path, curves, tr("Display index (gaps retained)"), QStringLiteral("cell"), context, error);
    return Fail(error, tr("Choose a PNG, SVG, or PDF graph filename."));
}

void CoastHistogramTool::chooseExport(const QString& format)
{
    const auto path = QFileDialog::getSaveFileName(this, tr("Export displayed coastline"),
        QStringLiteral("coastline.") + format, tr("%1 (*.%2)").arg(format.toUpper(), format));
    if (path.isEmpty()) return;
    QString error;
    const bool success = format == QStringLiteral("csv") ? exportCsv(path, &error) : exportGraph(path, &error);
    if (!success) QMessageBox::warning(this, tr("Coastline export failed"), error);
}

void CoastHistogramTool::updateInfoLabel()
{
    exportButton_->setEnabled(resultSupported_ && !coastNodes_.empty());
    QString context = resultContext_.isEmpty() ? tr("Water-surface elevation") : resultContext_;
    if (hasRegion()) {
        const QString length = coastLengthKm_ ? tr("%L1 km of coast").arg(*coastLengthKm_, 0, 'f', 2)
            : tr("%L1 grid intervals of coast").arg(coastLengthCells_, 0, 'f', 1);
        context = tr("Coastal polygon (%1 nodes, %2)").arg(displayedNodeCount_).arg(length)
            + QLatin1Char('\n') + tr("Distance is counted from the start mark of each stretch on the map (green circle).")
            + QLatin1Char('\n') + tr("To change the coast, drag the white vertices of the polygon on the map or change the isobath.")
            + QLatin1Char('\n') + context;
    }
    if (!resultSupported_) {
        infoLabel_->setText(tr("%1 | Coastal elevation analysis is unavailable for this field.").arg(context));
    } else if (etaMaxData_.empty()) {
        infoLabel_->setText(tr("%1 | No selected elevation data.").arg(context));
    } else if (!hasRegion()) {
        infoLabel_->setText(tr("%1 | Draw a polygon on the grid.").arg(context));
    } else if (droppedComponentCount_ > 0) {
        infoLabel_->setText(tr("%1 | %2 small components filtered").arg(context).arg(droppedComponentCount_));
    } else {
        infoLabel_->setText(context);
    }
}

// A different threshold picks out a different coast, so the memo no longer says
// anything. Rebuild here rather than leaving the invalidation for the next
// animation frame: a paused view would otherwise keep showing the old
// threshold's coastline indefinitely.
void CoastHistogramTool::setMinDepth(double d)
{
    const bool overridden = isobathOverridden();
    parameterDepth_ = d;
    if (!overridden) applyIsobath(d);
    updateIsobathTip();
}

void CoastHistogramTool::setIsobath(double depth)
{
    applyIsobath(depth);
    updateIsobathTip();
}

void CoastHistogramTool::applyIsobath(double depth)
{
    if (isobathSpin_ && isobathSpin_->value() != depth) {
        const QSignalBlocker block(isobathSpin_);
        isobathSpin_->setValue(depth);
    }
    if (depth == minDepth_) {
        return;
    }

    minDepth_ = depth;
    coastNodesComputed_ = false;

    if (hasRegion() && grid_ && grid_->isLoaded() && !etaMaxData_.empty()) {
        recompute();
    }
}

void CoastHistogramTool::updateIsobathTip()
{
    if (!isobathSpin_) return;
    const QString tip = tr("Depth that separates the coast from the sea: cells shallower than this are land, "
                           "and the coast is the sea cells next to them. Default: the minimum calculation depth "
                           "of the parameters, %1 m. The vertices of the polygon can be dragged on the map.")
                            .arg(QLocale().toString(parameterDepth_));
    isobathSpin_->setToolTip(isobathOverridden() ? tip + QLatin1Char('\n') + tr("Changed here: type %1 to return to the default.")
                                                       .arg(QLocale().toString(parameterDepth_))
                                                 : tip);
}

void CoastHistogramTool::setRegion(int rowMin, int rowMax, int colMin, int colMax)
{
    if (rowMin > rowMax || colMin > colMax) { clearRegion(); return; }
    setRegion(QRectF(colMin, rowMin, static_cast<double>(colMax) - colMin + 1.0,
                    static_cast<double>(rowMax) - rowMin + 1.0));
}

void CoastHistogramTool::setRegion(const QRectF& rect)
{
    if (rect.isEmpty()) { clearRegion(); return; }
    setPolygon({rect.topLeft(), rect.topRight(), rect.bottomRight(), rect.bottomLeft()});
}

void CoastHistogramTool::setPolygon(const QPolygonF& polygon)
{
    if (polygon.size() < 3 || std::any_of(polygon.cbegin(), polygon.cend(), [](const QPointF& p) {
            return !std::isfinite(p.x()) || !std::isfinite(p.y());
        })) {
        clearRegion();
        return;
    }
    selectionId_++;
    globalMaxEta_ = 0;
    globalMaxFromScan_ = false;
    droppedComponentCount_ = 0;
    polygon_ = polygon;
    recompute();
    emit outlineChanged();
}

void CoastHistogramTool::setCoordinateReference(const QString& crs, bool spherical)
{
    if (horizontalCrs_ == crs && spherical_ == spherical) return;
    horizontalCrs_ = crs;
    spherical_ = spherical;
    if (hasRegion()) recompute();
}

void CoastHistogramTool::setDockVisible(bool visible)
{
    dockVisible_ = visible;
    emit outlineChanged();
}

bool CoastHistogramTool::containsCell(const QPolygonF& polygon, int row, int column)
{
    if (polygon.isEmpty()) return false;
    const QPointF point(column + 0.5, row + 0.5);
    bool inside = false;
    QPointF a = polygon.constLast();
    for (const QPointF& b : polygon) {
        const QPointF ab = b - a;
        const QPointF ap = point - a;
        const double cross = ab.x() * ap.y() - ab.y() * ap.x();
        if (std::abs(cross) <= 1e-9 &&
            point.x() >= std::min(a.x(), b.x()) && point.x() <= std::max(a.x(), b.x()) &&
            point.y() >= std::min(a.y(), b.y()) && point.y() <= std::max(a.y(), b.y()))
            return true;
        if ((a.y() > point.y()) != (b.y() > point.y()) &&
            point.x() < a.x() + ap.y() * ab.x() / ab.y())
            inside = !inside;
        a = b;
    }
    return inside;
}

QRect CoastHistogramTool::cellBounds(const QRectF& bounds, int rows, int columns)
{
    const int top = static_cast<int>(std::clamp(std::ceil(bounds.top() - 0.5), 0.0, double(rows)));
    const int bottom = static_cast<int>(std::clamp(std::floor(bounds.bottom() - 0.5), -1.0, double(rows - 1)));
    const int left = static_cast<int>(std::clamp(std::ceil(bounds.left() - 0.5), 0.0, double(columns)));
    const int right = static_cast<int>(std::clamp(std::floor(bounds.right() - 0.5), -1.0, double(columns - 1)));
    return QRect(QPoint(left, top), QPoint(right, bottom));
}

void CoastHistogramTool::clearRegion() {
    selectionId_++;
    globalMaxEta_ = 0;
    globalMaxFromScan_ = false;
    polygon_.clear();
    droppedComponentCount_ = 0;
    recompute();
    emit outlineChanged();
}

// Drops the eta samples along with the result set they came from. Without this
// a later selection would silently build a histogram out of unloaded results.
void CoastHistogramTool::clearEtaMaxData() {
    selectionId_++;
    etaMaxData_.clear();
    etaRows_ = 0;
    etaCols_ = 0;
    globalMaxEta_ = 0;
    globalMaxFromScan_ = false;
    coastNodesComputed_ = false;
    recompute();
}

bool CoastHistogramTool::hasRegion() const {
    return !polygon_.isEmpty();
}

void CoastHistogramTool::setEtaMaxData(const std::vector<double>& etaMax, int rows, int cols)
{
    if (!resultSupported_ || rows <= 0 || cols <= 0 ||
        etaMax.size() != static_cast<size_t>(rows) * static_cast<size_t>(cols)) {
        clearEtaMaxData();
        return;
    }
    // Which coastal cells have a sample is decided by the shape of the samples,
    // so only a change of shape can change the answer findCoastNodes gave. Frame
    // after frame of one result set carries the same shape and keeps the memo,
    // which is what stops a full region rescan on every animation tick.
    if (rows != etaRows_ || cols != etaCols_ || etaMax.size() != etaMaxData_.size()) {
        coastNodesComputed_ = false;
    }

    etaMaxData_ = etaMax;
    etaRows_ = rows;
    etaCols_ = cols;
    updateInfoLabel();
}

void CoastHistogramTool::updateEtaMaxData() {
    if (!resultSupported_ || etaMaxData_.empty()) {
        return;
    }

    // Driven by the memo rather than by whether the coast came out empty: gating
    // on emptiness would freeze a partial coast found against a smaller frame,
    // and would equally defeat the invalidation done by setMinDepth().
    if (!coastNodesComputed_ && hasRegion() && grid_ && grid_->isLoaded()) {
        recompute();
        return;
    }

    if (coastNodes_.empty()) {
        return;
    }

    double maxEta = 0;
    for (auto& node : coastNodes_) {
        if (node.isSeparator) {
            continue;
        }

        if (node.row < 0 || node.row >= etaRows_ ||
            node.col < 0 || node.col >= etaCols_) {
            continue;
        }

        int idx = node.row * etaCols_ + node.col;
        if (idx >= 0 && idx < static_cast<int>(etaMaxData_.size())) {
            node.etaMax = etaMaxData_[idx];

            double absEta = std::abs(node.etaMax);
            if (absEta > maxEta) {
                maxEta = absEta;
            }
        }
    }

    // Until the background scan reports the max across every frame, track the
    // frames seen so far and only ever grow. Latching the first frame's max
    // instead would leave every later, larger wave drawn off the chart.
    if (!globalMaxFromScan_ && maxEta > globalMaxEta_) {
        globalMaxEta_ = maxEta;
    }

    update();
}

void CoastHistogramTool::recompute()
{
    coastNodes_ = findCoastNodes();

    // A pass ran against the samples in hand, so memoize it whatever it found.
    // A pass that reached only some of the coast is not worth repeating against
    // the same shape -- it would give the same answer -- and setEtaMaxData drops
    // the memo when the shape changes, which is the only way the answer can
    // improve.
    coastNodesComputed_ = hasRegion() && grid_ && grid_->isLoaded() && !etaMaxData_.empty();

    // The walk retraces out of dead ends, so one cell can appear several times
    // in the series. The map overlay and the cell count describe the coast
    // itself, so they take each cell once.
    QVector<QPointF> points;
    std::unordered_set<long long> uniqueCells;
    coastLengthCells_ = 0.0;
    coastLengthKm_ = WorkspaceMapTools::sceneDistanceKm(grid_, horizontalCrs_, spherical_, {}, {});
    std::optional<QPointF> previous;
    // Along the coast from the start of each stretch: a step counts when it
    // first reaches a node (as the length above), retracing adds nothing.
    std::vector<double> alongCells(coastNodes_.size(), 0.0);
    std::vector<double> alongKm(coastNodes_.size(), 0.0);
    double cells = 0.0;
    double kms = 0.0;
    int stretch = -1;
    for (size_t nodeIndex = 0; nodeIndex < coastNodes_.size(); ++nodeIndex) {
        const auto& node = coastNodes_[nodeIndex];
        if (node.isSeparator) {
            previous.reset();
            continue;
        }
        if (!previous || node.componentId != stretch) {
            previous.reset();
            cells = 0.0;
            kms = 0.0;
            stretch = node.componentId;
        }

        const long long cellKey =
            (static_cast<long long>(node.row) << 32) | static_cast<unsigned int>(node.col);
        const QPointF sample(node.col, node.row);
        const auto center = WorkspaceMapTools::sampleToScene(sample);
        if (uniqueCells.insert(cellKey).second) {
            points.append(sample);
            // Count the step that first reaches the node. Retracing a branch
            // to reach another part of the coast adds no coastline length.
            if (previous) {
                const double step = QLineF(*previous, center).length();
                coastLengthCells_ += step;
                cells += step;
                if (coastLengthKm_) {
                    if (const auto km = WorkspaceMapTools::sceneDistanceKm(grid_, horizontalCrs_, spherical_, *previous, center)) {
                        *coastLengthKm_ += *km;
                        kms += *km;
                    } else {
                        coastLengthKm_.reset();
                    }
                }
            }
        }
        alongCells[nodeIndex] = cells;
        alongKm[nodeIndex] = kms;
        previous = center;
    }
    distanceInKm_ = coastLengthKm_.has_value();
    for (size_t nodeIndex = 0; nodeIndex < coastNodes_.size(); ++nodeIndex)
        coastNodes_[nodeIndex].distance = distanceInKm_ ? alongKm[nodeIndex] : alongCells[nodeIndex];
    if (hoveredIndex_ >= 0) setHovered(-1);
    emit coastlineCellsCalculated(points);

    QMap<int, QPointF> labels;
    int currentId = -1;
    for (const auto& node : coastNodes_) {
        if (node.componentId != currentId && node.componentId > 0) {
            labels[node.componentId] = QPointF(node.col, node.row);
            currentId = node.componentId;
        }
    }
    emit coastlineLabelsReady(labels);
    emit coastEndsChanged();

    displayedNodeCount_ = static_cast<int>(uniqueCells.size());
    updateInfoLabel();

    // Seed the scale from the frame in hand so the first paint of a selection is
    // drawn to size rather than against the 1.0 m fallback while the background
    // scan is still running.
    if (!globalMaxFromScan_) {
        double maxEta = 0;
        for (const auto& node : coastNodes_) {
            if (node.isSeparator) {
                continue;
            }
            maxEta = std::max(maxEta, std::abs(node.etaMax));
        }
        if (maxEta > globalMaxEta_) {
            globalMaxEta_ = maxEta;
        }
    }

    update();
}

/*
 * orderCoastNodes orders coastline nodes along the coastline.
 *
 * Complex cases:
 * 1. Islands / Closed loops.
 * A smooth closed contour runs out of unvisited cells before the walk can
 * dead-end, so its perimeter is emitted once. A ragged one can still dead-end
 * and retrace; the walk is a greedy heuristic, not a guarantee.
 *
 * 2. Breaks (multiple components).
 * The algorithm orders all found components separately.
 * This allows for outputting data for all found components, adding separators.
 *
 * 3. Coves.
 * Traversal starts at an extremal cell; a dead end is left by retracing the
 * walked path, re-emitting those cells so the series stays spatially continuous.
 */
std::vector<CoastHistogramTool::CoastNode> CoastHistogramTool::orderCoastNodes(const std::vector<CoastNode>& nodes)
{
    droppedComponentCount_ = 0;

    const int nodeCount = static_cast<int>(nodes.size());
    if (nodeCount == 0) {
        return {};
    }

    std::vector<std::vector<int>> adj(nodes.size());

    std::unordered_map<int, std::unordered_map<int, int>> spatialIndex;
    for (int i = 0; i < nodeCount; ++i) {
        spatialIndex[nodes[i].row][nodes[i].col] = i;
    }

    const int dr8[] = {-1, -1, -1, 0, 0, 1, 1, 1};
    const int dc8[] = {-1, 0, 1, -1, 1, -1, 0, 1};

    for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
        int r = nodes[i].row;
        int c = nodes[i].col;

        for (int d = 0; d < 8; ++d) {
            int nr = r + dr8[d];
            int nc = c + dc8[d];

            auto rowIt = spatialIndex.find(nr);
            if (rowIt != spatialIndex.end()) {
                auto colIt = rowIt->second.find(nc);

                if (colIt != rowIt->second.end()) {
                    int j = colIt->second;

                    if (j > i) {
                        adj[i].push_back(j);
                        adj[j].push_back(i);
                    }
                }
            }
        }
    }

    // Finding all connected components
    std::vector<bool> visited(nodes.size(), false);
    std::vector<std::vector<int>> components;

    for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
        if (!visited[i]) {
            std::vector<int> comp;
            std::queue<int> q;
            q.push(i);
            visited[i] = true;
            while (!q.empty()) {
                int v = q.front(); q.pop();
                comp.push_back(v);
                for (int nb : adj[v]) {
                    if (!visited[nb]) {
                        visited[nb] = true;
                        q.push(nb);
                    }
                }
            }
            components.push_back(comp);
        }
    }

    std::vector<CoastNode> finalOrderedNodes;

    // Scratch buffers shared by every component. Each pass stamps them with its
    // component index rather than reallocating, so ordering stays O(nodes)
    // instead of O(components x nodes).
    std::vector<int> bfsStamp(nodes.size(), -1);
    std::vector<int> walkStamp(nodes.size(), -1);
    std::vector<int> walkStack;

    // Far end of a BFS from an arbitrary member of the component. On an open
    // coast that is a tip, so the walk starts at one end rather than the middle.
    // Edges never leave a component, so the BFS cannot escape it.
    auto findEndpoint = [&](int startIdx, int stamp) -> int {
        std::queue<std::pair<int, int>> q; // Node - Distance from the start

        bfsStamp[startIdx] = stamp;
        q.push({startIdx, 0});

        int farthestNode = startIdx;
        int maxDist = 0;
        while (!q.empty()) {
            auto [node, dist] = q.front();
            q.pop();

            if (dist > maxDist) {
                maxDist = dist;
                farthestNode = node;
            }

            for (int neighbour : adj[node]) {
                if (bfsStamp[neighbour] == stamp) {
                    continue;
                }

                bfsStamp[neighbour] = stamp;
                q.push({neighbour, dist + 1});
            }
        }

        return farthestNode;
    };

    // Walk the coast, always stepping onto the most constrained unvisited
    // neighbour: fewest unvisited neighbours of its own, orthogonal before
    // diagonal. Eight-connected contours carry diagonal chords, so a walk that
    // just takes the first unvisited neighbour cuts corners and has to come back
    // for the cell it skipped; taking the most constrained cell first holds a
    // smooth contour to a single pass. It is a greedy heuristic and a ragged
    // contour can still box it in, which costs retrace, never correctness.
    //
    // On a dead end the walk retraces its own path, re-emitting those cells,
    // until it reaches one with an unvisited neighbour. That retrace is what
    // keeps a cove continuous: the series walks in and back out, as a survey
    // along the shore would.
    //
    // Iterative by necessity: the recursive form descended about half the
    // component and overflowed the stack on large islands.
    auto traverseComponent = [&](int startNode, int stamp, int compSize) -> std::vector<int> {
        std::vector<int> result;
        result.reserve(compSize);
        walkStack.clear();

        auto unvisitedDegree = [&](int node) {
            int degree = 0;
            for (int neighbour : adj[node]) {
                if (walkStamp[neighbour] != stamp) {
                    ++degree;
                }
            }
            return degree;
        };

        auto isDiagonalStep = [&](int from, int to) {
            return nodes[from].row != nodes[to].row && nodes[from].col != nodes[to].col;
        };

        int current = startNode;
        int visitedCount = 1;
        walkStamp[current] = stamp;
        result.push_back(current);
        walkStack.push_back(current);

        while (visitedCount < compSize) {
            int next = -1;
            int bestDegree = 0;
            bool bestIsDiagonal = false;

            for (int neighbour : adj[current]) {
                if (walkStamp[neighbour] == stamp) {
                    continue;
                }

                const int degree = unvisitedDegree(neighbour);
                const bool diagonal = isDiagonalStep(current, neighbour);

                if (next == -1 || degree < bestDegree ||
                    (degree == bestDegree && bestIsDiagonal && !diagonal)) {
                    next = neighbour;
                    bestDegree = degree;
                    bestIsDiagonal = diagonal;
                }
            }

            if (next != -1) {
                walkStamp[next] = stamp;
                ++visitedCount;
                result.push_back(next);
                walkStack.push_back(next);
                current = next;
                continue;
            }

            walkStack.pop_back();
            if (walkStack.empty()) {
                break;
            }

            current = walkStack.back();
            result.push_back(current);
        }

        return result;
    };

    // Ordering of nodes in each component
    int componentCounter = 0;
    int droppedComponents = 0;
    for (int compIdx = 0; compIdx < static_cast<int>(components.size()); ++compIdx) {
        const auto& comp = components[compIdx];

        // Components this small are coastal noise (stray cells, single rocks);
        // they are reported as a filtered count instead of being plotted.
        const int MINIMUM_COMPONENT_SIZE = 5;
        if (static_cast<int>(comp.size()) < MINIMUM_COMPONENT_SIZE) {
            droppedComponents++;
            continue;
        }

        componentCounter++;

        int startNode = findEndpoint(comp[0], compIdx);
        std::vector<int> path = traverseComponent(startNode, compIdx, static_cast<int>(comp.size()));

        // Add separator
        if (!finalOrderedNodes.empty()) {
            CoastNode separator;
            separator.row = -1;
            separator.col = -1;
            separator.etaMax = -1.0;
            separator.isSeparator = true;
            finalOrderedNodes.push_back(separator);
        }

        for (int idx : path) {
            CoastNode node = nodes[idx];
            node.componentId = componentCounter;
            finalOrderedNodes.push_back(node);
        }
    }

    droppedComponentCount_ = droppedComponents;
    return finalOrderedNodes;
}

std::vector<CoastHistogramTool::CoastNode> CoastHistogramTool::findCoastNodes()
{
    std::vector<CoastNode> nodes;
    if (!resultSupported_ || !hasRegion() || !grid_ || !grid_->isLoaded() || etaMaxData_.empty())
        return nodes;

    int rows = grid_->rows();
    int cols = grid_->cols();

    const QRect cells = cellBounds(polygon_.boundingRect(), rows, cols);

    static const int dr[] = {-1, -1, -1, 0, 0, 1, 1, 1};
    static const int dc[] = {-1, 0, 1, -1, 1, -1, 0, 1};

    for (int r = cells.top(); r <= cells.bottom(); ++r) {
        for (int c = cells.left(); c <= cells.right(); ++c) {
            double depth = grid_->value(r, c);
            // Coastal water node: depth >= minDepth (water) adjacent to land
            if (depth < minDepth_) continue;

            bool adjacentToLand = false;
            for (int d = 0; d < 8; ++d) {
                int nr = r + dr[d];
                int nc = c + dc[d];
                if (nr < 0 || nr >= rows || nc < 0 || nc >= cols) {
                    adjacentToLand = true; // edge of grid = land
                    break;
                }
                if (grid_->value(nr, nc) < minDepth_) {
                    adjacentToLand = true;
                    break;
                }
            }

            if (!adjacentToLand || !containsCell(polygon_, r, c)) {
                continue;
            }

            // The eta grid is sized independently of the bathymetry, so the
            // index is checked against the samples actually held, not just
            // against the declared dimensions. A coastal cell the samples do not
            // reach carries no wave height and is left out.
            if (r >= etaRows_ || c >= etaCols_) {
                continue;
            }

            const size_t idx = static_cast<size_t>(r) * etaCols_ + c;
            if (idx >= etaMaxData_.size()) {
                continue;
            }

            nodes.push_back({r, c, etaMaxData_[idx]});
        }
    }

    auto ordered = orderCoastNodes(nodes);
    if (reversed_) {
        // Each stretch from its other end; the stretches keep their order.
        auto begin = ordered.begin();
        while (begin != ordered.end()) {
            const auto end = std::find_if(begin, ordered.end(), [](const CoastNode& node) { return node.isSeparator; });
            std::reverse(begin, end);
            begin = end == ordered.end() ? end : end + 1;
        }
    }
    return ordered;
}

void CoastHistogramTool::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    emit outlineChanged();
}

void CoastHistogramTool::hideEvent(QHideEvent* event)
{
    QWidget::hideEvent(event);
    emit outlineChanged();
}

void CoastHistogramTool::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    // The window's colours (a dark Windows theme gives a dark chart); the
    // exported graphs keep their own light page.
    p.fillRect(rect(), palette().base());
    p.setPen(palette().text().color());
    const bool dark = palette().base().color().lightness() < 128;

    if (!resultSupported_ || coastNodes_.empty()) {
        p.drawText(rect().adjusted(8, infoLabel_->geometry().bottom() + 8, -8, 0), Qt::AlignCenter | Qt::TextWordWrap,
                   resultSupported_ ? tr("No coast data") : tr("Select elevation or maximum elevation"));
        return;
    }

    // A result file may carry an overflowing token (QString::toDouble yields
    // infinity), which would turn every bar height into NaN and hand QRectF
    // non-finite geometry.
    const double scaleMax = (globalMaxEta_ > 0 && std::isfinite(globalMaxEta_)) ? globalMaxEta_ : 1.0;
    const QFontMetrics metrics(p.font());
    const int lineHeight = metrics.height();
    constexpr int tickLen = 5;
    constexpr int labelGap = 3;
    constexpr int edgePad = 8;
    const int titleTop = infoLabel_->geometry().bottom() + 7;
    const int plotTop = titleTop + 2 * lineHeight + 8;
    const int plotBottom = height() - 2 * lineHeight - tickLen - labelGap - edgePad;
    const int plotHeight = plotBottom - plotTop + 1;
    if (plotHeight < lineHeight + labelGap) return;

    // Reserve room from the actual font and values. The shortest dock has
    // fewer Y ticks so their labels remain distinct even at fractional DPI.
    const int yTickCount = std::clamp(plotHeight / (lineHeight + labelGap), 1, 5);
    QStringList yLabels;
    int numberWidth = 0;
    for (int i = 0; i <= yTickCount; ++i) {
        const QString label = locale().toString(scaleMax * (i / static_cast<double>(yTickCount)), 'g', 4);
        numberWidth = std::max(numberWidth, metrics.horizontalAdvance(label));
        yLabels.append(label);
    }
    const int plotLeft = edgePad + numberWidth + labelGap + tickLen;
    const QRect chartRect(plotLeft, plotTop, width() - plotLeft - 2 * edgePad, plotHeight);
    if (chartRect.width() < 10) return;

    const int barCount = static_cast<int>(coastNodes_.size());
    const double barWidth = static_cast<double>(chartRect.width()) / barCount;
    chartRect_ = chartRect;
    barWidth_ = barWidth;

    const QString yTitle = tr("Absolute elevation (%1)").arg(resultUnits_.isEmpty() ? tr("unknown units") : resultUnits_);
    p.drawText(QRect(edgePad, titleTop, width() - 2 * edgePad, lineHeight),
               Qt::AlignLeft | Qt::AlignVCenter,
               metrics.elidedText(yTitle, Qt::ElideRight, width() - 2 * edgePad));
    p.drawLine(chartRect.bottomLeft(), chartRect.bottomRight());
    p.drawLine(chartRect.bottomLeft(), chartRect.topLeft());

    int currentComponentId = -1;
    int visualIdx = 0;
    double componentLabelEnd = chartRect.left() - labelGap;
    for (int i = 0; i < barCount; ++i) {
        const auto& node = coastNodes_[i];
        double x = chartRect.left() + visualIdx * barWidth;

        // Draw separator
        if (node.isSeparator) {
            p.save();
            QPen separatorPen(Qt::red, 1, Qt::DashLine);
            p.setPen(separatorPen);
            double lineX = x + barWidth / 2.0;
            p.drawLine(QPointF(lineX, chartRect.top()), QPointF(lineX, chartRect.bottom()));
            p.restore();
            currentComponentId = -1;
            visualIdx++;
            continue;
        }

        if (node.componentId != currentComponentId && node.componentId > 0) {
            currentComponentId = node.componentId;

            const QString label = QString::number(currentComponentId);
            const int w = metrics.horizontalAdvance(label);
            const double left = x + barWidth * 0.4 - w / 2.0;
            if (left >= componentLabelEnd + labelGap && left + w <= chartRect.right()) {
                p.drawText(QRectF(left, chartRect.top() - lineHeight - labelGap, w, lineHeight),
                           Qt::AlignCenter, label);
                componentLabelEnd = left + w;
            }
        }

        // Held to the plot area: a sample above the current scale would
        // otherwise be painted across the axes and over the rest of the widget.
        // Reachable while the background scan of every frame is still running.
        // std::clamp cannot filter a NaN, so non-finite samples are dropped to
        // zero first rather than reaching QRectF.
        const double eta = coastNodes_[i].etaMax;
        double h = std::isfinite(eta) ? (std::abs(eta) / scaleMax) * (plotHeight - 1) : 0.0;
        h = std::clamp(h, 0.0, static_cast<double>(plotHeight - 1));

        QRectF bar(x, chartRect.bottom() - h,
                   barWidth * 0.8, h);
        p.fillRect(bar, i == hoveredIndex_ ? QColor(255, 140, 0) : dark ? QColor(70, 150, 235) : QColor(0, 100, 200));
        p.drawRect(bar);

        visualIdx++;
    }

    // Y-axis tick marks
    const int yLabelRight = chartRect.left() - tickLen - labelGap;
    for (int i = 0; i <= yTickCount; ++i) {
        const int y = chartRect.bottom() - qRound((i / static_cast<double>(yTickCount)) * (plotHeight - 1));
        p.drawLine(chartRect.left() - tickLen, y, chartRect.left(), y);
        p.drawText(QRect(yLabelRight - numberWidth, y - lineHeight / 2, numberWidth, lineHeight),
                   Qt::AlignRight | Qt::AlignVCenter, yLabels.at(i));
    }

    // X-axis label
    const int xTicksTop = chartRect.bottom() + tickLen + labelGap;
    const QString xTitle = distanceInKm_
        ? tr("Distance along the coast from the start of each stretch, km")
        : tr("Distance along the coast from the start of each stretch, grid cells");
    p.drawText(QRect(chartRect.left(), xTicksTop + lineHeight + labelGap, chartRect.width(), lineHeight),
               Qt::AlignCenter, metrics.elidedText(xTitle, Qt::ElideRight, chartRect.width()));

    // X-axis tick marks: the distance from the start of each stretch (the
    // start mark on the map), at a round step about 70 pixels apart.
    double total = 0.0;
    double stretchLength = 0.0;
    for (int i = 0; i <= barCount; ++i) {
        if (i == barCount || coastNodes_[i].isSeparator) {
            total += stretchLength;
            stretchLength = 0.0;
            continue;
        }
        stretchLength = std::max(stretchLength, coastNodes_[i].distance);
    }
    const double tickStep = NiceStep(total * 70.0 / std::max(1, chartRect.width()));
    double xLabelEnd = -1e9;
    double nextTick = 0.0;
    bool fresh = true;
    for (int i = 0; i < barCount; ++i) {
        const auto& node = coastNodes_[i];
        if (node.isSeparator) {
            fresh = true;
            continue;
        }
        if (fresh) {
            nextTick = 0.0;
            fresh = false;
        }
        if (node.distance + 1e-9 * std::max(1.0, tickStep) < nextTick) continue;
        const double tick = std::floor(node.distance / tickStep + 1e-9) * tickStep;
        nextTick = tick + tickStep;
        const double x = chartRect.left() + (i + 0.4) * barWidth;
        const QString label = locale().toString(tick, 'g', 6);
        const int w = metrics.horizontalAdvance(label);
        const double left = x - w / 2.0;
        if (left >= xLabelEnd + labelGap && left + w <= width()) {
            p.drawLine(QPointF(x, chartRect.bottom()), QPointF(x, chartRect.bottom() + tickLen));
            p.drawText(QRectF(left, xTicksTop, w, lineHeight), Qt::AlignCenter, label);
            xLabelEnd = left + w;
        }
    }
}

void CoastHistogramTool::mouseMoveEvent(QMouseEvent* event)
{
    QWidget::mouseMoveEvent(event);
    int index = -1;
    if (barWidth_ > 0.0 && chartRect_.contains(event->position())) {
        const int at = static_cast<int>((event->position().x() - chartRect_.left()) / barWidth_);
        if (at >= 0 && at < static_cast<int>(coastNodes_.size()) && !coastNodes_[static_cast<size_t>(at)].isSeparator)
            index = at;
    }
    setHovered(index);
}

void CoastHistogramTool::leaveEvent(QEvent* event)
{
    QWidget::leaveEvent(event);
    setHovered(-1);
}

void CoastHistogramTool::setHovered(const int index)
{
    if (index == hoveredIndex_) return;
    hoveredIndex_ = index;
    update();
    if (index < 0 || index >= static_cast<int>(coastNodes_.size())) {
        hoveredIndex_ = -1;
        QToolTip::hideText();
        emit sampleHovered(false, {}, {});
        return;
    }
    const auto& node = coastNodes_[static_cast<size_t>(index)];
    const QString text = tr("Stretch %1: %2 from the start, %3 %4")
        .arg(node.componentId).arg(distanceText(node.distance))
        .arg(locale().toString(node.etaMax, 'f', 2), resultUnits_);
    if (underMouse()) QToolTip::showText(QCursor::pos(), text, this);
    emit sampleHovered(true, WorkspaceMapTools::sampleToScene(QPointF(node.col, node.row)), text);
}

void CoastHistogramTool::onShowCoastlineToggled(bool state) {
    emit showCoastlineChanged(state);
}

void CoastHistogramTool::setGlobalMaxEta(double maxEta, int selectionId) {
    if (selectionId != selectionId_) {
        return;
    }
    globalMaxEta_ = maxEta;
    globalMaxFromScan_ = true;
    update();
}

int CoastHistogramTool::currentSelectionId() const {
    return selectionId_;
}

void CoastHistogramTool::resetScaleAuthority() {
    // Bumping the id makes any scan still in flight report against a selection
    // that no longer exists, so its answer is discarded rather than applied to
    // the new result set.
    selectionId_++;
    globalMaxEta_ = 0;
    globalMaxFromScan_ = false;
    update();
}
