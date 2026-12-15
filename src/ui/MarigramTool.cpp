#include "MarigramTool.h"

#include "AnalysisExport.h"
#include "WorkspaceMapTools.h"
#include "model/GridDataset.h"
#include "model/Project.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QShortcut>
#include <QSignalBlocker>
#include <QThreadPool>
#include <QToolTip>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace {
constexpr int MaximumPoints = 24;
constexpr int PointNumberRole = Qt::UserRole;
constexpr int RecordedRole = Qt::UserRole + 1;

QThreadPool* ReaderPool()
{
    static QThreadPool pool;
    pool.setMaxThreadCount(1);
    return &pool;
}

QColor TraceColor(int number)
{
    return QColor::fromHsv(static_cast<int>((static_cast<qint64>(number - 1) * 137 + 207) % 360), 210, 178);
}

QString CsvField(QString value)
{
    value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + value + QLatin1Char('"');
}

bool Fail(QString* error, const QString& reason)
{
    if (error) *error = reason;
    return false;
}
}

class MarigramTool::Chart final : public QWidget
{
public:
    struct Curve {
        QString label;
        QColor color;
        QList<QPointF> samples;
        bool recorded = false;
    };

    explicit Chart(QWidget* parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("marigramChart"));
        setMinimumSize(250, 168);
        setMouseTracking(true);
    }

    void setCurves(QList<Curve> curves)
    {
        curves_ = std::move(curves);
        tMin_ = yMin_ = std::numeric_limits<double>::infinity();
        tMax_ = yMax_ = -tMin_;
        for (const auto& curve : curves_) {
            if (curve.samples.isEmpty()) continue;
            tMin_ = qMin(tMin_, curve.samples.first().x());
            tMax_ = qMax(tMax_, curve.samples.last().x());
            for (const auto& sample : curve.samples) {
                if (!std::isfinite(sample.y())) continue;
                yMin_ = qMin(yMin_, sample.y());
                yMax_ = qMax(yMax_, sample.y());
            }
        }
        yScale_ = 1.0;
        if (!std::isfinite(yMin_)) { yMin_ = -1; yMax_ = 1; }
        else {
            yScale_ = qMax(1.0, qMax(std::abs(yMin_), std::abs(yMax_)));
            yMin_ /= yScale_;
            yMax_ /= yScale_;
            if (yMin_ == yMax_) { yMin_ -= 0.05; yMax_ += 0.05; }
        }
        update();
    }

    void setUnavailableReason(const QString& reason)
    {
        unavailable_ = reason;
        update();
    }

    QImage exportImage() const
    {
        const QFontMetrics metrics(font());
        int width = 900;
        for (const auto& curve : curves_)
            width = qMax(width, qMin(1800, metrics.horizontalAdvance(curve.label.simplified()) + 64));
        const int rowHeight = metrics.height() + 8;
        QImage image(width, 420 + static_cast<int>(curves_.size()) * rowHeight + 20, QImage::Format_ARGB32_Premultiplied);
        if (image.isNull()) return {};
        image.fill(palette().base().color());
        QPainter painter(&image);
        painter.setFont(font());
        draw(painter, QRect(0, 0, width, 420));
        int y = 425;
        for (const auto& curve : curves_) {
            painter.setPen(QPen(curve.color, 2, curve.recorded ? Qt::DashLine : Qt::SolidLine));
            painter.drawLine(18, y + rowHeight / 2, 39, y + rowHeight / 2);
            painter.setPen(palette().text().color());
            painter.drawText(QRect(48, y, width - 58, rowHeight), Qt::AlignVCenter,
                             metrics.elidedText(curve.label.simplified(), Qt::ElideRight, width - 58));
            y += rowHeight;
        }
        return image;
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        draw(painter, rect());
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        const QRectF plot = plotRect(rect());
        if (curves_.isEmpty() || !plot.contains(event->position())) { QToolTip::hideText(); return; }
        const double time = tMin_ + (event->position().x() - plot.left()) / plot.width() * (tMax_ - tMin_);
        const QPointF* nearest = nullptr;
        const Curve* selected = nullptr;
        double distance = std::numeric_limits<double>::infinity();
        for (const auto& curve : curves_) {
            const auto begin = curve.samples.cbegin(), end = curve.samples.cend();
            if (begin == end) continue;
            auto next = std::lower_bound(begin, end, time, [](const QPointF& sample, double t) { return sample.x() < t; });
            if (next != begin && (next == end || time - (next - 1)->x() < next->x() - time)) --next;
            const auto pixel = map(plot, *next);
            const double dy = std::isfinite(next->y()) ? pixel.y() - event->position().y() : plot.height();
            const double d = std::hypot(pixel.x() - event->position().x(), dy);
            if (d < distance) { distance = d; selected = &curve; nearest = &*next; }
        }
        if (!nearest) return;
        const QString value = std::isfinite(nearest->y())
            ? MarigramTool::tr("%1 m").arg(locale().toString(nearest->y(), 'g', 8)) : MarigramTool::tr("Gap");
        const QString timeLabel = MarigramTool::tr("%1 min").arg(locale().toString(nearest->x() / 60.0, 'g', 9));
        QToolTip::showText(event->globalPosition().toPoint(),
                          selected->label + QLatin1Char('\n') + timeLabel + QStringLiteral("  |  ") + value,
                          this, plot.toRect());
    }

private:
    QRectF plotRect(const QRectF& rect) const
    {
        return rect.adjusted(fontMetrics().horizontalAdvance(QStringLiteral("−0.00000")) + 16,
                             24, -26, -2 * fontMetrics().height() - 10);
    }

    QPointF map(const QRectF& plot, const QPointF& sample) const
    {
        const double x = tMax_ == tMin_ ? 0.5 : (sample.x() - tMin_) / (tMax_ - tMin_);
        const double y = (sample.y() / yScale_ - yMin_) / (yMax_ - yMin_);
        return {plot.left() + x * plot.width(), plot.bottom() - y * plot.height()};
    }

    QString formatTime(double seconds, bool longRun) const
    {
        if (!longRun) return locale().toString(seconds / 60.0, 'g', 5);
        const double minutes = std::floor(seconds / 60.0);
        const QString hours = QString::number(std::floor(minutes / 60.0), 'f', 0).rightJustified(2, QLatin1Char('0'));
        return QStringLiteral("%1:%2").arg(hours)
            .arg(static_cast<int>(std::fmod(minutes, 60.0)), 2, 10, QLatin1Char('0'));
    }

    void draw(QPainter& painter, const QRectF& bounds) const
    {
        painter.fillRect(bounds, palette().base());
        painter.setPen(palette().text().color());
        if (curves_.isEmpty()) {
            painter.drawText(bounds.adjusted(12, 0, -12, 0), Qt::AlignCenter | Qt::TextWordWrap,
                             unavailable_.isEmpty() ? MarigramTool::tr("Click a cell on the map.") : unavailable_);
            return;
        }
        const QRectF plot = plotRect(bounds);
        const int height = fontMetrics().height();
        const bool longRun = tMax_ >= 3600 && tMax_ - tMin_ >= 240;
        painter.drawText(QRectF(plot.left(), bounds.top() + 2, plot.width(), height),
                         Qt::AlignLeft, MarigramTool::tr("Water level η (m)"));
        painter.drawText(QRectF(plot.left(), plot.bottom() + height + 5, plot.width(), height),
                         Qt::AlignCenter, longRun ? MarigramTool::tr("Time (hh:mm)") : MarigramTool::tr("Time (min)"));
        const int divisions = qBound(2, static_cast<int>(plot.width() / 100), 6);
        for (int i = 0; i <= divisions; ++i) {
            if (tMax_ == tMin_ && i != divisions / 2) continue;
            const double fraction = tMax_ == tMin_ ? 0.5 : static_cast<double>(i) / divisions;
            const double x = plot.left() + fraction * plot.width();
            painter.setPen(palette().mid().color());
            painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom() + 3));
            painter.setPen(palette().text().color());
            painter.drawText(QRectF(x - 50, plot.bottom() + 4, 100, height), Qt::AlignCenter,
                             formatTime(tMin_ + fraction * (tMax_ - tMin_), longRun));
        }
        for (int i = 0; i <= 3; ++i) {
            const double fraction = static_cast<double>(i) / 3.0;
            const double y = plot.bottom() - fraction * plot.height();
            painter.setPen(palette().mid().color());
            painter.drawLine(QPointF(plot.left() - 3, y), QPointF(plot.right(), y));
            painter.setPen(palette().text().color());
            const double value = (yMin_ + fraction * (yMax_ - yMin_)) * yScale_;
            painter.drawText(QRectF(bounds.left(), y - height / 2.0, plot.left() - bounds.left() - 6, height),
                             Qt::AlignRight, locale().toString(value, 'g', 5));
        }
        painter.save();
        painter.setClipRect(plot.adjusted(-3, -3, 3, 3));
        painter.setRenderHint(QPainter::Antialiasing);
        bool anyFinite = false;
        for (const auto& curve : curves_) {
            painter.setPen(QPen(curve.color, 1.8, curve.recorded ? Qt::DashLine : Qt::SolidLine));
            QPainterPath path;
            bool continuous = false;
            for (qsizetype i = 0; i < curve.samples.size(); ++i) {
                const auto& sample = curve.samples.at(i);
                if (!std::isfinite(sample.y())) { continuous = false; continue; }
                anyFinite = true;
                const auto pixel = map(plot, sample);
                if (continuous) path.lineTo(pixel);
                else {
                    path.moveTo(pixel);
                    if (i + 1 == curve.samples.size() || !std::isfinite(curve.samples.at(i + 1).y()))
                        painter.drawEllipse(pixel, 2.2, 2.2);
                }
                continuous = true;
            }
            painter.drawPath(path);
        }
        if (!anyFinite) {
            painter.setPen(palette().text().color());
            painter.drawText(plot, Qt::AlignCenter, MarigramTool::tr("All samples are gaps."));
        }
        painter.restore();
    }

    QList<Curve> curves_;
    QString unavailable_;
    double tMin_ = 0, tMax_ = 0, yMin_ = 0, yMax_ = 0, yScale_ = 1;
};

MarigramTool::MarigramTool(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("marigramPanel"));
    auto* layout = new QVBoxLayout(this);
    auto* content = new QHBoxLayout;
    chart_ = new Chart(this);
    content->addWidget(chart_, 2);
    legend_ = new QListWidget(this);
    legend_->setObjectName(QStringLiteral("marigramLegend"));
    legend_->setAccessibleName(tr("Marigram points"));
    legend_->setWordWrap(true);
    legend_->setMinimumSize(218, 90);
    content->addWidget(legend_, 1);
    layout->addLayout(content, 1);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("marigramStatus"));
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    status_->hide();
    progress_ = new QProgressBar(this);
    progress_->setObjectName(QStringLiteral("marigramProgress"));
    progress_->setAccessibleName(tr("Marigram reading progress"));
    progress_->hide();
    layout->addWidget(status_);
    layout->addWidget(progress_);

    auto* actions = new QHBoxLayout;
    const auto button = [this, actions](const QString& name, const char* objectName, auto slot) {
        auto* item = new QPushButton(name, this);
        item->setObjectName(QString::fromLatin1(objectName));
        item->setAutoDefault(false);
        actions->addWidget(item);
        connect(item, &QPushButton::clicked, this, slot);
        return item;
    };
    remove_ = button(tr("Remove point"), "marigramRemove", [this] { removeSelected(); });
    saveGauge_ = button(tr("Save as gauge"), "marigramSaveGauge", [this] {
        QString error;
        if (!saveSelectedGauge(&error)) status_->setText(error);
        else status_->setText(tr("Gauge added to the project."));
        status_->show();
    });
    actions->addStretch();
    csv_ = button(tr("Export CSV"), "marigramCsv", [this] { exportDialog(false); });
    png_ = button(tr("Export PNG"), "marigramPng", [this] { exportDialog(true); });
    layout->addLayout(actions);
    connect(legend_, &QListWidget::currentItemChanged, this, [this] { updateButtons(); });
    connect(legend_, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        if (!item->data(RecordedRole).toBool()) return;
        const int number = item->data(PointNumberRole).toInt();
        for (auto& point : points_)
            if (point.number == number) point.showRecorded = item->checkState() == Qt::Checked;
        updateChart();
    });
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &MarigramTool::cancelRequested);
    updateButtons();
}

MarigramTool::~MarigramTool()
{
    if (pending_) pending_->cancel();
}

void MarigramTool::setProject(Project* project)
{
    project_ = project;
    updateButtons();
}

void MarigramTool::setSource(ResultDataset* dataset, const QString& id, const FrameData* frame,
                            const GridDataset* terrain)
{
    const auto request = dataset ? dataset->frameReadRequest(id) : std::nullopt;
    if (request && dataset_ == dataset && generation_ == request->generation &&
        (id_ == id || (source_ && std::any_of(source_->frames.cbegin(), source_->frames.cend(),
                                             [&id](const auto& entry) { return entry.eta.datasetId == id; }))) &&
        (source_ || !frame)) return;
    resetSource();
    dataset_ = dataset;
    id_ = id;
    generation_ = request ? request->generation : 0;
    if (!dataset || dataset->manifestSha256().isEmpty()) {
        unavailable_ = tr("Select a result package with water-level frames.");
    } else if (dataset->frameCount() == 0) {
        const auto selected = dataset->datasetMetadata(id);
        const auto ids = dataset->datasetIds();
        const bool hasOtherFrames = std::any_of(ids.cbegin(), ids.cend(), [dataset](const QString& candidate) {
            const auto metadata = dataset->datasetMetadata(candidate);
            return metadata && !metadata->isStatic() && !metadata->datasetType.contains(QStringLiteral("maximum"));
        });
        unavailable_ = selected && !hasOtherFrames && selected->datasetType.contains(QStringLiteral("maximum"))
            ? tr("The package has no time frames — only maxima.") : tr("The package has no water-level time frames.");
    } else if (!frame) {
        unavailable_ = tr("Wait for the selected result to load.");
    } else {
        auto source = MarigramSeries::prepare(*dataset, id, *frame, terrain);
        if (source.frames.isEmpty()) unavailable_ = tr("Select a water-level field with time frames.");
        else source_ = std::make_shared<const MarigramSeries::Source>(std::move(source));
    }
    chart_->setUnavailableReason(unavailable_);
}

void MarigramTool::resetSource()
{
    cancel();
    source_.reset();
    dataset_.clear();
    id_.clear();
    unavailable_.clear();
    chart_->setUnavailableReason({});
    points_.clear();
    nextNumber_ = 1;
    status_->hide();
    rebuildLegend();
    emit markersChanged();
}

void MarigramTool::sample(QPointF scenePosition, bool append, const GridDataset* terrain)
{
    cancel();
    emit openRequested();
    status_->show();
    if (!source_) { status_->setText(unavailable_); return; }
    if (!std::isfinite(scenePosition.x()) || !std::isfinite(scenePosition.y()) ||
        !QRectF(0, 0, source_->columns, source_->rows).contains(scenePosition) ||
        scenePosition.x() >= source_->columns || scenePosition.y() >= source_->rows) {
        status_->setText(tr("Choose a cell inside the result grid."));
        return;
    }
    const int row = static_cast<int>(scenePosition.y());
    const int column = static_cast<int>(scenePosition.x());
    if (!append) {
        points_.clear();
        nextNumber_ = 1;
        rebuildLegend();
        emit markersChanged();
    }
    if (points_.size() >= MaximumPoints) {
        status_->setText(tr("Remove a point before adding another (limit %1).").arg(MaximumPoints));
        return;
    }
    for (qsizetype i = 0; i < points_.size(); ++i) {
        if (points_.at(i).row == row && points_.at(i).column == column) {
            for (int index = 0; index < legend_->count(); ++index) {
                auto* item = legend_->item(index);
                if (item->data(PointNumberRole).toInt() == points_.at(i).number) { legend_->setCurrentItem(item); break; }
            }
            status_->hide();
            return;
        }
    }
    const auto& registration = source_->registration;
    const bool terrainMatches = terrain && terrain->isLoaded() && terrain->rows() == source_->rows &&
        terrain->cols() == source_->columns &&
        (!registration.registered() || (terrain->isGeoreferenced() &&
         registration == MarigramSeries::Grid{terrain->xllCorner(), terrain->yllCorner(), terrain->cellSize(), terrain->cellSize()}));
    const bool valid = !terrainMatches || terrain->isValidCell(row, column);
    const auto offset = static_cast<std::size_t>(row) * static_cast<std::size_t>(source_->columns) +
        static_cast<std::size_t>(column);
    const bool placementAllowed = registration.registered() && valid && (!terrain || !terrain->isLoaded() || terrainMatches) &&
        (!source_->validMask || (offset < source_->validMask->size() && source_->validMask->at(offset)));
    const QPointF coordinate = source_->center(row, column);
    const QString key = QStringList{source_->directory, source_->manifestSha256, source_->frames.first().eta.datasetId,
        QString::number(row), QString::number(column), QString::number(coordinate.x(), 'g', 17),
        QString::number(coordinate.y(), 'g', 17), QString::number(source_->noData, 'g', 17),
        QString::number(registration.dx, 'g', 17), QString::number(registration.dy, 'g', 17),
        QString::number(valid)}.join(QLatin1Char('\n'));
    if (const auto* cached = cache_.object(key)) { accept(row, column, placementAllowed, *cached); return; }

    status_->setText(tr("Reading water-level frames…"));
    progress_->setRange(0, 0);
    progress_->show();
    auto* watcher = new QFutureWatcher<MarigramSeries::Outcome>(this);
    pending_ = watcher;
    connect(watcher, &QFutureWatcher<MarigramSeries::Outcome>::progressValueChanged, this, [this, watcher](int value) {
        if (pending_ != watcher || value <= 0) return;
        progress_->setRange(0, watcher->progressMaximum());
        progress_->setValue(value);
    });
    connect(watcher, &QFutureWatcher<MarigramSeries::Outcome>::finished, this,
            [this, watcher, key, row, column, placementAllowed] {
        watcher->deleteLater();
        if (pending_ != watcher) return;
        pending_ = nullptr;
        progress_->hide();
        if (watcher->isCanceled() || watcher->future().resultCount() == 0) return;
        const auto result = watcher->result();
        if (result.error.isEmpty()) {
            const auto sampleCount = result.point.samples.size() +
                (result.recorded ? result.recorded->samples.size() : 0);
            cache_.insert(key, new MarigramSeries::Outcome(result), qMax(qsizetype{256}, sampleCount));
        }
        accept(row, column, placementAllowed, result);
    });
    watcher->setFuture(QtConcurrent::run(ReaderPool(),
        [source = source_, row, column, valid](QPromise<MarigramSeries::Outcome>& promise) {
            promise.setProgressRange(0, 100);
            const LoadControl control{[&promise] { return promise.isCanceled(); }, [&promise, &source](const LoadProgress& progress) {
                if (!progress.datasetsTotal) return;
                const bool native = progress.phase == QStringLiteral("native");
                const int start = !native && source->native ? 50 : 0;
                const int span = native || source->native ? 50 : 100;
                promise.setProgressValue(start + static_cast<int>(progress.datasetsCompleted * span / progress.datasetsTotal));
            }};
            try {
                auto result = MarigramSeries::read(*source, row, column, valid, control);
                if (!promise.isCanceled()) promise.addResult(std::move(result));
            } catch (...) {
                MarigramSeries::Outcome failure;
                failure.error = tr("The marigram could not be calculated.");
                if (!promise.isCanceled()) promise.addResult(std::move(failure));
            }
        }));
}

void MarigramTool::cancel()
{
    if (!pending_) return;
    auto* watcher = std::exchange(pending_, nullptr);
    watcher->cancel();
    progress_->hide();
    status_->setText(tr("Marigram reading cancelled."));
}

void MarigramTool::accept(int row, int column, bool placementAllowed, const MarigramSeries::Outcome& outcome)
{
    if (!outcome.error.isEmpty()) {
        status_->setText(outcome.error);
        status_->show();
        return;
    }
    const int number = nextNumber_++;
    points_.append({row, column, number, TraceColor(number), outcome, false, placementAllowed});
    status_->setText(outcome.warning);
    status_->setVisible(!outcome.warning.isEmpty());
    rebuildLegend();
    emit markersChanged();
}

QString MarigramTool::packageName() const
{
    const QString folder = QDir(source_->directory).dirName();
    return folder.isEmpty() || folder == source_->runId ? source_->runId
        : QStringLiteral("%1 (%2)").arg(folder, source_->runId);
}

QString MarigramTool::pointLabel(const Point& point, bool recorded) const
{
    using MarigramSeries::Method;
    const QPointF position = recorded ? point.data.recorded->gaugePosition : source_->center(point.row, point.column);
    const auto coordinate = source_->registration.registered() ?
        (source_->crs.contains(QStringLiteral("4326")) || source_->crs.contains(QStringLiteral("lon_lat"))
            ? tr("lon %1, lat %2") : tr("x %1, y %2")) : tr("grid x %1, y %2");
    const QString location = coordinate.arg(locale().toString(position.x(), 'g', 10), locale().toString(position.y(), 'g', 10));
    const auto cell = tr("row %1, column %2").arg(point.row + 1).arg(point.column + 1);
    const auto method = [&] {
        if (recorded) return tr("Recorded gauge %1").arg(point.data.recorded->gaugeId);
        switch (point.data.point.method) {
        case Method::Native: return tr("Native DG");
        case Method::NativeAndRaster: return tr("Native DG and raster");
        default: return tr("Raster");
        }
    }();
    const QString firstLine = recorded ? QStringLiteral("%1 · %2").arg(method, location)
        : QStringLiteral("%1 · %2 · %3").arg(point.number).arg(location, cell);
    const QString secondLine = recorded ? packageName() : QStringLiteral("%1 · %2").arg(packageName(), method);
    return firstLine + QLatin1Char('\n') + secondLine;
}

void MarigramTool::rebuildLegend()
{
    const QSignalBlocker blocker(legend_);
    legend_->clear();
    QListWidgetItem* selected = nullptr;
    for (const auto& point : points_) {
        const auto add = [this, &point](bool recorded) {
            const auto label = pointLabel(point, recorded);
            auto* item = new QListWidgetItem(label, legend_);
            item->setToolTip(label);
            item->setForeground(point.color);
            item->setData(PointNumberRole, point.number);
            item->setData(RecordedRole, recorded);
            if (recorded) item->setCheckState(point.showRecorded ? Qt::Checked : Qt::Unchecked);
            return item;
        };
        selected = add(false);
        if (point.data.recorded) add(true);
    }
    legend_->setCurrentItem(selected);
    updateChart();
    updateButtons();
}

void MarigramTool::updateChart()
{
    QList<Chart::Curve> curves;
    for (const auto& point : points_) {
        curves.append({pointLabel(point, false), point.color, point.data.point.samples, false});
        if (point.showRecorded && point.data.recorded)
            curves.append({pointLabel(point, true), point.color, point.data.recorded->samples, true});
    }
    chart_->setCurves(std::move(curves));
}

void MarigramTool::updateButtons()
{
    const auto* item = legend_->currentItem();
    const int number = item ? item->data(PointNumberRole).toInt() : 0;
    const auto point = std::find_if(points_.cbegin(), points_.cend(), [number](const Point& p) { return p.number == number; });
    remove_->setEnabled(point != points_.cend());
    saveGauge_->setEnabled(project_ && point != points_.cend() && point->gaugePlacementAllowed);
    saveGauge_->setToolTip(saveGauge_->isEnabled() ? QString() : tr("Select a point registered to the project grid."));
    csv_->setEnabled(!points_.isEmpty());
    png_->setEnabled(!points_.isEmpty());
}

void MarigramTool::removeSelected()
{
    const auto* item = legend_->currentItem();
    if (!item) return;
    const int number = item->data(PointNumberRole).toInt();
    points_.removeIf([number](const Point& point) { return point.number == number; });
    rebuildLegend();
    emit markersChanged();
}

QList<MarigramMarker> MarigramTool::markers() const
{
    QList<MarigramMarker> result;
    for (const auto& point : points_)
        result.append({{point.column + 0.5, point.row + 0.5}, point.color, point.number});
    return result;
}

bool MarigramTool::saveSelectedGauge(QString* error)
{
    const auto* item = legend_->currentItem();
    const int number = item ? item->data(PointNumberRole).toInt() : 0;
    const auto point = std::find_if(points_.cbegin(), points_.cend(), [number](const Point& p) { return p.number == number; });
    if (!project_ || point == points_.cend() || !point->gaugePlacementAllowed)
        return Fail(error, tr("Select a point registered to the project grid."));
    const auto position = source_->center(point->row, point->column);
    auto gauges = project_->document().gauges();
    for (const auto& gauge : gauges)
        if (gauge.x == position.x() && gauge.y == position.y())
            return Fail(error, tr("A gauge already exists at this point."));
    int numberToUse = 1;
    QString id;
    do {
        id = QStringLiteral("gauge-%1").arg(numberToUse++);
    } while (std::any_of(gauges.cbegin(), gauges.cend(), [&id](const GaugeDefinition& gauge) { return gauge.id == id; }));
    gauges.append({id, position.x(), position.y()});
    return project_->setGauges(gauges, error);
}

bool MarigramTool::exportCsv(const QString& path, QString* error) const
{
    if (points_.isEmpty()) return Fail(error, tr("Select a point on the map before exporting."));
    if (!AnalysisExport::validateDestination(path, error)) return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    const QByteArray header = "point,method,run_id,manifest_sha256,package,crs,vertical_datum,row,column,x,y,gauge_id,time_seconds,eta_m\r\n";
    if (file.write(header) != header.size()) return Fail(error, file.errorString());
    const auto write = [&](const Point& point, const MarigramSeries::Trace& trace) {
        using MarigramSeries::Method;
        const bool recorded = trace.method == Method::Recorded;
        const auto position = recorded ? trace.gaugePosition : source_->center(point.row, point.column);
        const QString method = trace.method == Method::Native ? QStringLiteral("native_dg")
            : trace.method == Method::NativeAndRaster ? QStringLiteral("native_dg_and_raster")
            : recorded ? QStringLiteral("recorded_gauge") : QStringLiteral("raster");
        const QStringList prefix{QString::number(point.number), method, CsvField(source_->runId),
            CsvField(source_->manifestSha256), CsvField(packageName()), CsvField(source_->crs), CsvField(source_->datum),
            recorded ? QString() : QString::number(point.row + 1), recorded ? QString() : QString::number(point.column + 1),
            QString::number(position.x(), 'g', 17), QString::number(position.y(), 'g', 17), CsvField(trace.gaugeId)};
        const auto start = prefix.join(QLatin1Char(',')).toUtf8() + ',';
        for (const auto& sample : trace.samples) {
            QByteArray line = start + QByteArray::number(sample.x(), 'g', 17) + ',';
            if (std::isfinite(sample.y())) line += QByteArray::number(sample.y(), 'g', 17);
            line += "\r\n";
            if (file.write(line) != line.size()) return false;
        }
        return true;
    };
    for (const auto& point : points_) {
        if (!write(point, point.data.point) || (point.showRecorded && point.data.recorded && !write(point, *point.data.recorded)))
            return Fail(error, file.errorString());
    }
    return file.commit() || Fail(error, file.errorString());
}

bool MarigramTool::exportPng(const QString& path, QString* error) const
{
    if (points_.isEmpty()) return Fail(error, tr("Select a point on the map before exporting."));
    if (!AnalysisExport::validateDestination(path, error)) return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    if (!chart_->exportImage().save(&file, "PNG")) return Fail(error, tr("Could not write the marigram PNG."));
    return file.commit() || Fail(error, file.errorString());
}

void MarigramTool::exportDialog(bool png)
{
    const auto path = QFileDialog::getSaveFileName(this, png ? tr("Export marigram PNG") : tr("Export marigram CSV"),
        png ? QStringLiteral("marigram.png") : QStringLiteral("marigram.csv"),
        png ? tr("PNG images (*.png)") : tr("CSV files (*.csv)"));
    if (path.isEmpty()) return;
    QString error;
    if (!(png ? exportPng(path, &error) : exportCsv(path, &error))) {
        status_->setText(error);
        status_->show();
    }
}
