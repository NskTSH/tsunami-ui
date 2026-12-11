#include "GaugePanel.h"
#include "AnalysisExport.h"

#include <QAbstractItemView>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QCoreApplication>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <limits>

class GaugeChart final : public QWidget
{
    Q_DECLARE_TR_FUNCTIONS(GaugeChart)

public:
    explicit GaugeChart(QWidget* parent = nullptr) : QWidget(parent)
    {
        setMinimumHeight(190);
        setObjectName(QStringLiteral("gaugeSeriesChart"));
    }
    void setSeries(const GaugeSeries& series, const QStringList& selected)
    {
        series_ = series;
        selected_ = selected;
        update();
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().base());
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF chart = QRectF(rect()).adjusted(64, 16, -18, -44);
        if (chart.width() <= 1 || chart.height() <= 1) return;
        painter.setPen(palette().text().color());
        if (selected_.isEmpty() || series_.timeSeconds().isEmpty()) {
            painter.drawText(rect(), Qt::AlignCenter, tr("Select gauge traces to plot eta(t)."));
            return;
        }
        const auto& time = series_.timeSeconds();
        double low = std::numeric_limits<double>::max();
        double high = std::numeric_limits<double>::lowest();
        for (const QString& id : selected_) {
            for (double value : series_.etaValues(id)) {
                low = std::min(low, value);
                high = std::max(high, value);
            }
        }
        if (!std::isfinite(low) || !std::isfinite(high) || low > high) return;
        const double timeSpan = std::max(time.last() - time.first(), 1e-15);
        // Normalize before subtracting to keep finite extreme values drawable.
        const double scale = std::max({1.0, std::abs(low), std::abs(high)});
        double scaledLow = low / scale;
        double scaledHigh = high / scale;
        if (scaledHigh == scaledLow) { scaledLow -= 0.5; scaledHigh += 0.5; }
        painter.drawLine(chart.bottomLeft(), chart.bottomRight());
        painter.drawLine(chart.bottomLeft(), chart.topLeft());
        painter.drawText(QRectF(0, chart.top() - 7, 59, 18), Qt::AlignRight,
                         QString::number(high, 'g', 5));
        painter.drawText(QRectF(0, chart.bottom() - 9, 59, 18), Qt::AlignRight,
                         QString::number(low, 'g', 5));
        painter.drawText(QRectF(chart.left(), chart.bottom() + 4, 100, 18),
                         Qt::AlignLeft, QString::number(time.first(), 'g', 6));
        painter.drawText(QRectF(chart.right() - 100, chart.bottom() + 4, 100, 18),
                         Qt::AlignRight, QString::number(time.last(), 'g', 6));
        painter.drawText(QRectF(chart.left(), chart.bottom() + 22, chart.width(), 18),
                         Qt::AlignCenter, tr("Physical time [s]"));
        painter.save();
        painter.translate(15, chart.center().y());
        painter.rotate(-90);
        painter.drawText(QRectF(-70, -10, 140, 20), Qt::AlignCenter, tr("Water level eta [m]"));
        painter.restore();
        painter.save();
        painter.setClipRect(chart.adjusted(-3, -3, 3, 3));
        for (qsizetype trace = 0; trace < selected_.size(); ++trace) {
            const auto values = series_.etaValues(selected_.at(trace));
            painter.setPen(QPen(QColor::fromHsv(static_cast<int>((trace * 83) % 360), 190, 180), 1.6));
            QPainterPath path;
            for (qsizetype row = 0; row < values.size(); ++row) {
                const double x = time.size() == 1 ? chart.center().x() :
                    chart.left() + (time.at(row) - time.first()) / timeSpan * chart.width();
                const double y = chart.bottom() - (values.at(row) / scale - scaledLow) /
                    (scaledHigh - scaledLow) * chart.height();
                if (row == 0) path.moveTo(x, y); else path.lineTo(x, y);
                if (values.size() == 1) painter.drawEllipse(QPointF(x, y), 3, 3);
            }
            painter.drawPath(path);
        }
        painter.restore();
    }
private:
    GaugeSeries series_;
    QStringList selected_;
};

GaugePanel::GaugePanel(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    auto* description = new QLabel(tr("Observation coordinates use the registered input grid CRS."));
    description->setWordWrap(true);
    layout->addWidget(description);
    auto* pointButtons = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add point"));
    add->setObjectName(QStringLiteral("addGaugeButton"));
    auto* map = new QPushButton(tr("Place on map"));
    map->setObjectName(QStringLiteral("placeGaugeButton"));
    auto* remove = new QPushButton(tr("Remove"));
    auto* import = new QPushButton(tr("Import points…"));
    auto* exportPoints = new QPushButton(tr("Export points…"));
    for (QPushButton* button : {add, map, remove}) pointButtons->addWidget(button);
    pointButtons->addStretch();
    layout->addLayout(pointButtons);
    auto* transferButtons = new QHBoxLayout;
    transferButtons->addWidget(import);
    transferButtons->addWidget(exportPoints);
    transferButtons->addStretch();
    layout->addLayout(transferButtons);
    pointsTable_ = new QTableWidget(0, 3);
    pointsTable_->setObjectName(QStringLiteral("gaugePointsTable"));
    pointsTable_->setHorizontalHeaderLabels({tr("ID"), tr("X"), tr("Y")});
    pointsTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    pointsTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    pointsTable_->setMinimumHeight(110);
    pointsTable_->setMaximumHeight(190);
    layout->addWidget(pointsTable_);
    auto* cadence = new QHBoxLayout;
    cadence->addWidget(new QLabel(tr("Observe every solver steps:")));
    intervalEdit_ = new QLineEdit(QStringLiteral("1"));
    intervalEdit_->setObjectName(QStringLiteral("gaugeSampleIntervalEdit"));
    cadence->addWidget(intervalEdit_);
    layout->addLayout(cadence);
    error_ = new QLabel;
    error_->setObjectName(QStringLiteral("gaugeErrorLabel"));
    error_->setWordWrap(true);
    error_->setStyleSheet(QStringLiteral("color: #b03030"));
    error_->setVisible(false);
    layout->addWidget(error_);
    context_ = new QLabel(tr("No point-gauge series loaded."));
    context_->setObjectName(QStringLiteral("gaugeSeriesContext"));
    context_->setWordWrap(true);
    layout->addWidget(context_);
    traces_ = new QListWidget;
    traces_->setObjectName(QStringLiteral("gaugeTraceSelection"));
    traces_->setSelectionMode(QAbstractItemView::MultiSelection);
    traces_->setMaximumHeight(85);
    layout->addWidget(traces_);
    chart_ = new GaugeChart;
    layout->addWidget(chart_, 1);
    exportSeries_ = new QPushButton(tr("Export selected traces as CSV…"));
    exportSeries_->setEnabled(false);
    layout->addWidget(exportSeries_);

    connect(add, &QPushButton::clicked, this, [this] { addPoint(0.0, 0.0); });
    connect(map, &QPushButton::clicked, this, &GaugePanel::pointPlacementRequested);
    connect(remove, &QPushButton::clicked, this, [this] {
        const auto selected = pointsTable_->selectionModel()->selectedRows();
        QList<int> rows;
        for (const auto& index : selected) rows.append(index.row());
        std::sort(rows.begin(), rows.end(), std::greater<int>{});
        for (int row : rows) points_.removeAt(row);
        if (!rows.isEmpty()) { rebuildPoints(); showError({}); emit pointsChanged(); }
    });
    connect(import, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Import observation points"), {}, tr("CSV (*.csv)"));
        if (path.isEmpty()) return;
        QList<GaugeDefinition> candidate;
        QString problem;
        if (!GaugeDefinitions::importCsv(path, candidate, &problem)) { showError(problem); return; }
        setPoints(candidate);
        emit pointsChanged();
    });
    connect(exportPoints, &QPushButton::clicked, this, [this] {
        const auto points = points_;
        const QString path = QFileDialog::getSaveFileName(this, tr("Export observation points"), {}, tr("CSV (*.csv)"));
        if (path.isEmpty()) return;
        QString problem;
        if (AnalysisExport::validateDestination(path, &problem)) GaugeDefinitions::exportCsv(path, points, &problem);
        showError(problem);
    });
    connect(pointsTable_, &QTableWidget::cellChanged, this, &GaugePanel::editPoint);
    connect(intervalEdit_, &QLineEdit::editingFinished, this, [this] {
        bool ok = false;
        const QString text = intervalEdit_->text();
        const quint64 interval = text.toULongLong(&ok);
        static const QRegularExpression positive(QStringLiteral("^[1-9][0-9]*$"));
        if (!ok || !positive.match(text).hasMatch()) {
            intervalEdit_->setText(QString::number(sampleIntervalSteps_));
            showError(tr("Observation interval must be a positive whole number of solver steps."));
            return;
        }
        setSampleIntervalSteps(interval);
        showError({});
        emit sampleIntervalChanged(interval);
    });
    connect(traces_, &QListWidget::itemSelectionChanged, this, &GaugePanel::refreshChart);
    connect(exportSeries_, &QPushButton::clicked, this, [this] {
        const auto series = series_;
        const auto selection = selectedGaugeIds();
        const QString path = QFileDialog::getSaveFileName(this, tr("Export gauge traces"), {}, tr("CSV (*.csv)"));
        if (path.isEmpty()) return;
        QString problem;
        if (AnalysisExport::validateDestination(path, &problem)) series.exportCsv(path, selection, &problem);
        showError(problem);
    });
}

GaugePanel::~GaugePanel()
{
    invalidateSeriesLoad();
    for (auto& future : loads_) future.waitForFinished();
}

void GaugePanel::invalidateSeriesLoad()
{
    ++loadEpoch_;
    if (loadCancelled_) loadCancelled_->store(true);
    seriesLoading_ = false;
    selectedPackage_.clear();
    selectedRunId_.clear();
    selectedManifestSha256_.clear();
}

void GaugePanel::loadRunPackage(const QString& path, const QString& expectedRunId,
                                const QString& expectedManifestSha256)
{
    if (path == selectedPackage_ && expectedRunId == selectedRunId_ &&
        expectedManifestSha256 == selectedManifestSha256_) return;
    clearSeries();
    if (path.isEmpty()) return;
    ProjectMountLeaseSet lifetime;
    QString lifetimeError;
    if (!ProjectMountStore::retainPaths({path}, lifetime, &lifetimeError)) {
        if (lifetimeError.isEmpty()) lifetimeError = tr("Gauge package source lifetime is unavailable.");
        clearSeries(tr("Gauge series unavailable: %1").arg(lifetimeError));
        emit seriesLoadFinished(false, lifetimeError);
        return;
    }
    selectedPackage_ = path;
    selectedRunId_ = expectedRunId;
    selectedManifestSha256_ = expectedManifestSha256;
    seriesLoading_ = true;
    context_->setText(tr("Loading point-gauge series for run %1…").arg(expectedRunId));
    const quint64 epoch = loadEpoch_;
    loadCancelled_ = std::make_shared<std::atomic_bool>(false);
    const auto cancellation = loadCancelled_;
    // The worker captures value inputs only. QObject lifetime and all visible
    // state remain on the owner thread; obsolete completions are discarded.
    auto future = QtConcurrent::run([path, expectedRunId, expectedManifestSha256, cancellation, lifetime = std::move(lifetime)] {
        (void)lifetime;
        LoadOutcome outcome;
        LoadControl control;
        control.cancelled = [cancellation] { return cancellation->load(); };
        outcome.success = outcome.series.loadRunPackage(path, expectedRunId, &outcome.error, {}, control,
                                                        expectedManifestSha256);
        return outcome;
    });
    loads_.insert(epoch, future);
    auto* watcher = new QFutureWatcher<LoadOutcome>(this);
    connect(watcher, &QFutureWatcher<LoadOutcome>::finished, this,
            [this, watcher, epoch, path, expectedRunId, expectedManifestSha256] {
        const LoadOutcome outcome = watcher->result();
        loads_.remove(epoch);
        watcher->deleteLater();
        if (epoch != loadEpoch_) return;
        if (outcome.success) setSeries(outcome.series);
        else clearSeries(tr("Gauge series unavailable: %1").arg(outcome.error));
        selectedPackage_ = path;
        selectedRunId_ = expectedRunId;
        selectedManifestSha256_ = expectedManifestSha256;
        emit seriesLoadFinished(outcome.success, outcome.error);
    });
    watcher->setFuture(future);
}

bool GaugePanel::setPoints(const QList<GaugeDefinition>& points, QString* error)
{
    // Project notifications also cover camera/time changes. Compare committed
    // data so an unrelated notification does not replace an active cell editor.
    if (points == points_) {
        if (error) error->clear();
        return true;
    }
    const QString problem = GaugeDefinitions::validate(points);
    if (error) *error = problem;
    if (!problem.isEmpty()) { showError(problem); return false; }
    points_ = points;
    rebuildPoints();
    showError({});
    return true;
}

bool GaugePanel::addPoint(double x, double y, QString* error)
{
    qsizetype ordinal = 1;
    QString id;
    do {
        id = QStringLiteral("gauge-%1").arg(ordinal++);
    } while (std::any_of(points_.cbegin(), points_.cend(), [&id](const auto& point) { return point.id == id; }));
    auto candidate = points_;
    candidate.append({id, x, y});
    if (!setPoints(candidate, error)) return false;
    pointsTable_->selectRow(pointsTable_->rowCount() - 1);
    emit pointsChanged();
    return true;
}

void GaugePanel::setSampleIntervalSteps(quint64 interval)
{
    if (interval == 0 || interval == sampleIntervalSteps_) return;
    sampleIntervalSteps_ = interval;
    intervalEdit_->setText(QString::number(interval));
}

void GaugePanel::rebuildPoints()
{
    const QSignalBlocker blocker(pointsTable_);
    pointsTable_->setRowCount(static_cast<int>(points_.size()));
    for (int row = 0; row < pointsTable_->rowCount(); ++row) {
        const auto& point = points_.at(row);
        pointsTable_->setItem(row, 0, new QTableWidgetItem(point.id));
        pointsTable_->setItem(row, 1, new QTableWidgetItem(QString::number(point.x, 'g', 17)));
        pointsTable_->setItem(row, 2, new QTableWidgetItem(QString::number(point.y, 'g', 17)));
    }
}

void GaugePanel::editPoint(int row, int column)
{
    if (row < 0 || row >= points_.size() || column < 0 || column > 2) return;
    auto candidate = points_;
    bool ok = true;
    const QString text = pointsTable_->item(row, column)->text();
    if (column == 0) candidate[row].id = text;
    if (column == 1) candidate[row].x = text.toDouble(&ok);
    if (column == 2) candidate[row].y = text.toDouble(&ok);
    const QString problem = ok ? GaugeDefinitions::validate(candidate) : tr("Coordinate must be a finite number.");
    if (!problem.isEmpty()) { rebuildPoints(); showError(problem); return; }
    points_ = std::move(candidate);
    showError({});
    emit pointsChanged();
}

void GaugePanel::setSeries(const GaugeSeries& series)
{
    invalidateSeriesLoad();
    const QStringList previous = selectedGaugeIds();
    series_ = series;
    {
        const QSignalBlocker blocker(traces_);
        traces_->clear();
        traces_->addItems(series_.gaugeIds());
        for (int row = 0; row < traces_->count(); ++row)
            traces_->item(row)->setSelected(previous.isEmpty() || previous.contains(traces_->item(row)->text()));
    }
    if (series_.isLoaded()) {
        context_->setText(tr("Run %1 | %2 | time [s], eta [m] | CRS: %3 | datum: %4")
            .arg(series_.runId(), series_.datasetId(), series_.horizontalCrs(), series_.verticalDatum()));
    } else {
        context_->setText(tr("No point-gauge series loaded."));
    }
    refreshChart();
}

void GaugePanel::clearSeries(const QString& message)
{
    setSeries(GaugeSeries{});
    if (!message.isEmpty()) context_->setText(message);
}

QStringList GaugePanel::selectedGaugeIds() const
{
    QStringList ids;
    for (int row = 0; row < traces_->count(); ++row)
        if (traces_->item(row)->isSelected()) ids.append(traces_->item(row)->text());
    return ids;
}

void GaugePanel::setSelectedGaugeIds(const QStringList& ids)
{
    const QSignalBlocker blocker(traces_);
    for (int row = 0; row < traces_->count(); ++row)
        traces_->item(row)->setSelected(ids.contains(traces_->item(row)->text()));
    refreshChart();
}

bool GaugePanel::exportSelectedCsv(const QString& path, QString* error) const
{
    return AnalysisExport::validateDestination(path, error) && series_.exportCsv(path, selectedGaugeIds(), error);
}

void GaugePanel::refreshChart()
{
    const QStringList selected = selectedGaugeIds();
    chart_->setSeries(series_, selected);
    exportSeries_->setEnabled(series_.isLoaded() && !selected.isEmpty());
    qsizetype ordinal = 0;
    for (int row = 0; row < traces_->count(); ++row) {
        auto* item = traces_->item(row);
        item->setForeground(item->isSelected()
            ? QBrush(QColor::fromHsv(static_cast<int>((ordinal++ * 83) % 360), 190, 180))
            : palette().text());
    }
}

void GaugePanel::showError(const QString& error)
{
    error_->setText(error);
    error_->setVisible(!error.isEmpty());
}
