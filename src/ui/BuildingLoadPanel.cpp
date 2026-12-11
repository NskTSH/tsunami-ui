#include "BuildingLoadPanel.h"
#include "BuildingResultMap.h"

#include "model/BuildingLoadSeries.h"

#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {
bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

constexpr qsizetype MaximumPreviewPoints = 2000;

QJsonObject CompactMetadata(const BuildingLoadSeries& series, const QString& id)
{
    const auto source = series.objectMetadata(id);
    QJsonObject result;
    // The immutable reader also owns the full cell/face mapping. A tooltip or
    // graph caption needs its identity and reference, not up to 100000 faces.
    for (const auto* key : {"id", "name", "base_elevation", "top_elevation", "reference_x", "reference_y", "reference_z",
            "original_area", "mapped_area", "geometry_sha256", "root_binding_sha256"})
        if (source.contains(QLatin1String(key))) result.insert(QLatin1String(key), source.value(QLatin1String(key)));
    return result;
}

QVector<AnalysisCurve> LoadCurves(const BuildingLoadSeries& series, const QString& id,
                                 bool moments, qsizetype maximumPoints)
{
    const auto& times = series.timeSeconds();
    const QColor colors[]{QColor(25, 85, 175), QColor(185, 55, 35), QColor(35, 135, 65)};
    const BuildingLoadComponent forces[]{BuildingLoadComponent::ForceX, BuildingLoadComponent::ForceY, BuildingLoadComponent::ForceZ};
    const BuildingLoadComponent torques[]{BuildingLoadComponent::MomentX, BuildingLoadComponent::MomentY, BuildingLoadComponent::MomentZ};
    QVector<AnalysisCurve> result;
    for (int component = 0; component < 3; ++component) {
        AnalysisCurve curve;
        curve.name = (moments ? QStringLiteral("M") : QStringLiteral("F")) + QStringLiteral("xyz").mid(component, 1);
        curve.color = colors[component];
        const auto values = series.values(id, moments ? torques[component] : forces[component]);
        const auto append = [&](qsizetype index) { curve.points.append(QPointF(times.at(index), values.at(index))); };
        if (maximumPoints > 0 && times.size() > maximumPoints) {
            // Preserve both extrema of every time bucket, in original order.
            // Construct at most maximumPoints QPointFs, including endpoints.
            curve.points.reserve(maximumPoints);
            append(0);
            const qsizetype buckets = (maximumPoints - 2) / 2;
            const qsizetype interior = times.size() - 2;
            for (qsizetype bucket = 0; bucket < buckets; ++bucket) {
                const qsizetype first = 1 + bucket * interior / buckets;
                const qsizetype end = 1 + (bucket + 1) * interior / buckets;
                if (first >= end) continue;
                qsizetype minimum = first, maximum = first;
                for (qsizetype index = first + 1; index < end; ++index) {
                    if (values.at(index) < values.at(minimum)) minimum = index;
                    if (values.at(index) > values.at(maximum)) maximum = index;
                }
                append(std::min(minimum, maximum));
                if (minimum != maximum) append(std::max(minimum, maximum));
            }
            append(times.size() - 1);
        } else {
            curve.points.reserve(times.size());
            for (qsizetype index = 0; index < times.size(); ++index) append(index);
        }
        result.append(std::move(curve));
    }
    return result;
}

QImage Preview(const QVector<AnalysisCurve>& curves, const QString& units, double selectedTime)
{
    QImage image(640, 180, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.setPen(Qt::black);
    painter.drawText(8, 16, units);
    if (curves.isEmpty() || curves.first().points.isEmpty()) return image;
    double minimum = 0, maximum = 0;
    const double start = curves.first().points.first().x();
    const double finish = curves.first().points.last().x();
    for (const auto& curve : curves) for (const auto& point : curve.points) {
        minimum = std::min(minimum, point.y()); maximum = std::max(maximum, point.y());
    }
    painter.drawText(8, 36, QString::number(maximum, 'g', 5));
    painter.drawText(8, 145, QString::number(minimum, 'g', 5));
    painter.drawLine(70, 25, 70, 145); painter.drawLine(70, 145, 625, 145);
    painter.drawText(70, 165, QString::number(start, 'g', 5));
    painter.drawText(515, 165, QStringLiteral("%1 s").arg(finish, 0, 'g', 5));
    int legend = std::max(85, 8 + painter.fontMetrics().horizontalAdvance(units) + 16);
    for (const auto& curve : curves) {
        painter.setPen(QPen(curve.color, 1.5));
        painter.drawText(legend, 16, curve.name); legend += 130;
        QPolygonF line;
        // A bounded display sampling only; exports retain every admitted sample.
        const qsizetype stride = std::max<qsizetype>(1, (curve.points.size() + 1999) / 2000);
        for (qsizetype i = 0; i < curve.points.size(); i += stride) {
            const auto& point = curve.points.at(i);
            line.append(QPointF(70 + (point.x() - start) / std::max(1e-15, finish - start) * 555,
                145 - (point.y() - minimum) / (maximum > minimum ? maximum - minimum : 1.0) * 120));
        }
        const auto& last = curve.points.last();
        line.append(QPointF(70 + (last.x() - start) / std::max(1e-15, finish - start) * 555,
            145 - (last.y() - minimum) / (maximum > minimum ? maximum - minimum : 1.0) * 120));
        if (line.size() > 1) painter.drawPolyline(line); else painter.drawPoint(line.first());
    }
    if (std::isfinite(selectedTime) && selectedTime >= start && selectedTime <= finish) {
        const double x = 70 + (selectedTime - start) / std::max(1e-15, finish - start) * 555;
        painter.setPen(QPen(QColor(185, 30, 135), 1, Qt::DashLine));
        painter.drawLine(QPointF(x, 25), QPointF(x, 145));
    }
    return image;
}
}

BuildingLoadPanel::BuildingLoadPanel(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("buildingLoadPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel(tr("Building loads from run:")));
    objects_ = new QComboBox;
    objects_->setObjectName(QStringLiteral("buildingLoadObject"));
    row->addWidget(objects_, 1); layout->addLayout(row);
    metadata_ = new QLabel;
    metadata_->setObjectName(QStringLiteral("buildingLoadMetadata"));
    metadata_->setWordWrap(true); metadata_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(metadata_);
    sampleControls_ = new QWidget;
    auto* sampleRow = new QHBoxLayout(sampleControls_);
    sampleRow->setContentsMargins(0, 0, 0, 0);
    sampleRow->addWidget(new QLabel(tr("Recorded sample:")));
    sample_ = new QSpinBox; sample_->setObjectName(QStringLiteral("buildingLoadSample"));
    sample_->setMinimum(1); sampleRow->addWidget(sample_);
    component_ = new QComboBox; component_->setObjectName(QStringLiteral("buildingLoadComponent"));
    component_->addItems({QStringLiteral("Fx [N]"), QStringLiteral("Fy [N]"), QStringLiteral("Fz [N]"),
        QStringLiteral("Mx [N*m]"), QStringLiteral("My [N*m]"), QStringLiteral("Mz [N*m]")});
    sampleRow->addWidget(component_, 1); layout->addWidget(sampleControls_);
    sampleValues_ = new QLabel; sampleValues_->setObjectName(QStringLiteral("buildingLoadSampleValues"));
    sampleValues_->setWordWrap(true); sampleValues_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(sampleValues_);
    map_ = new BuildingResultMap;
    layout->addWidget(map_);
    mapProvenance_ = new QLabel; mapProvenance_->setObjectName(QStringLiteral("buildingResultMapProvenance"));
    mapProvenance_->setWordWrap(true); mapProvenance_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(mapProvenance_);
    forces_ = new QLabel;
    forces_->setObjectName(QStringLiteral("buildingLoadForcePlot"));
    forces_->setMinimumHeight(125); forces_->setMaximumHeight(180); forces_->setScaledContents(true);
    moments_ = new QLabel;
    moments_->setObjectName(QStringLiteral("buildingLoadMomentPlot"));
    moments_->setMinimumHeight(125); moments_->setMaximumHeight(180); moments_->setScaledContents(true);
    layout->addWidget(forces_); layout->addWidget(moments_);
    auto* actions = new QHBoxLayout;
    const auto button = [this, actions](const QString& text, const char* name, const std::function<void()>& action) {
        auto* value = new QPushButton(text);
        value->setObjectName(QString::fromLatin1(name));
        actions->addWidget(value); exports_.append(value);
        connect(value, &QPushButton::clicked, this, action);
    };
    button(tr("CSV: all load components"), "buildingLoadExportCsv", [this] { chooseCsv(); });
    button(tr("Export forces"), "buildingLoadExportForces", [this] { chooseGraph(false); });
    button(tr("Export moments"), "buildingLoadExportMoments", [this] { chooseGraph(true); });
    layout->addLayout(actions);
    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("buildingLoadStatus")); status_->setWordWrap(true);
    layout->addWidget(status_);
    connect(objects_, &QComboBox::currentIndexChanged, this, &BuildingLoadPanel::updateSelection);
    connect(sample_, &QSpinBox::valueChanged, this, &BuildingLoadPanel::updateSample);
    connect(component_, &QComboBox::currentIndexChanged, this, [this](int index) {
        map_->setComponent(static_cast<BuildingLoadComponent>(index));
    });
    connect(map_, &BuildingResultMap::objectSelectionChanged, this, [this](const QString& id) {
        if (!id.isEmpty()) selectObject(id);
    });
    setSeries({});
}

void BuildingLoadPanel::setSeries(std::shared_ptr<const BuildingLoadSeries> series)
{
    if (series_ == series && !status_->text().isEmpty()) return;
    const QString previous = selectedObjectId();
    series_ = std::move(series);
    map_->setSeries(series_);
    mapProvenance_->setText(map_->statusText());
    {
        const QSignalBlocker blocker(sample_);
        const auto count = series_ && series_->isLoaded() ? series_->timeSeconds().size() : 0;
        sample_->setRange(1, std::max(1, static_cast<int>(count)));
        // A new source always starts at its first recorded sample; no physical
        // time or object value is inherited from the previously displayed run.
        sample_->setValue(1);
        sample_->setSuffix(tr(" / %1").arg(count));
    }
    {
        const QSignalBlocker blocker(objects_);
        objects_->clear();
        if (series_ && series_->isLoaded()) for (const auto& id : series_->objectIds()) {
            const auto metadata = series_->objectMetadata(id);
            const auto name = metadata.value(QStringLiteral("name")).toString();
            objects_->addItem(name.isEmpty() ? id : tr("%1 [%2]").arg(name, id), id);
        }
        const int selected = objects_->findData(previous);
        if (selected >= 0) objects_->setCurrentIndex(selected);
    }
    updateSelection();
}

QString BuildingLoadPanel::selectedObjectId() const { return objects_->currentData().toString(); }
bool BuildingLoadPanel::selectObject(const QString& id)
{
    const int index = objects_->findData(id);
    if (index < 0) return false;
    objects_->setCurrentIndex(index);
    return true;
}

qsizetype BuildingLoadPanel::selectedSampleIndex() const
{ return series_ && series_->isLoaded() && !series_->timeSeconds().isEmpty() ? sample_->value() - 1 : -1; }

bool BuildingLoadPanel::selectSampleIndex(qsizetype index)
{
    if (!series_ || index < 0 || index >= series_->timeSeconds().size()) return false;
    sample_->setValue(static_cast<int>(index) + 1); return true;
}

void BuildingLoadPanel::updateSelection()
{
    forceCurves_.clear(); momentCurves_.clear();
    const QString id = selectedObjectId();
    const bool available = series_ && series_->isLoaded() && !id.isEmpty();
    objects_->setEnabled(available);
    objects_->setVisible(available); metadata_->setVisible(available);
    sample_->setEnabled(available); component_->setEnabled(available);
    sampleControls_->setVisible(available); sampleValues_->setVisible(available);
    map_->setVisible(available); mapProvenance_->setVisible(available);
    for (auto* button : exports_) { button->setEnabled(available); button->setVisible(available); }
    forces_->setVisible(available); moments_->setVisible(available);
    if (!available) {
        metadata_->setText(tr("This result has no admitted building-load series."));
        metadata_->setToolTip({}); forces_->clear(); moments_->clear();
        sampleValues_->clear();
        status_->setText(tr("This result has no building-load series. Object loads require a supporting solver and recorded object geometry in the result package."));
        emit objectSelectionChanged({});
        return;
    }
    const auto& times = series_->timeSeconds();
    forceCurves_ = LoadCurves(*series_, id, false, MaximumPreviewPoints);
    momentCurves_ = LoadCurves(*series_, id, true, MaximumPreviewPoints);
    const auto object = CompactMetadata(*series_, id);
    const QString metadata = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
    const QString reference = object.value("reference_x").isDouble() && object.value("reference_y").isDouble() && object.value("reference_z").isDouble()
        ? tr("(%1, %2, %3) m").arg(object.value("reference_x").toDouble(), 0, 'g', 10)
            .arg(object.value("reference_y").toDouble(), 0, 'g', 10).arg(object.value("reference_z").toDouble(), 0, 'g', 10)
        : tr("See recorded object metadata");
    metadata_->setText(tr("Run %1; object %2; method %3. Moment reference: %4; axes X/Y/Z in the recorded CRS %5; datum %6.")
        .arg(series_->runId(), id, series_->method(), reference, series_->horizontalCrs(), series_->verticalDatum()));
    metadata_->setToolTip(metadata);
    map_->selectObject(id);
    updateSample();
    QString caption = tr("Hydrostatic pressure component only. %1 recorded sample(s); forces [%2], moments [%3], time [%4]. Structural strength and RF compliance were not evaluated.")
        .arg(times.size()).arg(series_->forceUnits(), series_->momentUnits(), series_->timeUnits());
    if (times.size() > MaximumPreviewPoints)
        caption += tr(" Display curves use at most %1 points per component, retaining each time bucket's minimum and maximum. CSV and graph exports contain every recorded sample.").arg(MaximumPreviewPoints);
    status_->setText(caption);
    emit objectSelectionChanged(id);
}

void BuildingLoadPanel::updateSample()
{
    const auto index = selectedSampleIndex();
    if (!series_ || index < 0 || selectedObjectId().isEmpty()) { sampleValues_->clear(); return; }
    const auto& times = series_->timeSeconds();
    const auto& steps = series_->completedSteps();
    const double seconds = times.at(index);
    const BuildingLoadComponent components[]{BuildingLoadComponent::ForceX, BuildingLoadComponent::ForceY, BuildingLoadComponent::ForceZ,
        BuildingLoadComponent::MomentX, BuildingLoadComponent::MomentY, BuildingLoadComponent::MomentZ};
    QStringList values;
    const QString names[]{QStringLiteral("Fx"), QStringLiteral("Fy"), QStringLiteral("Fz"), QStringLiteral("Mx"), QStringLiteral("My"), QStringLiteral("Mz")};
    for (int component = 0; component < 6; ++component) {
        const auto componentValues = series_->values(selectedObjectId(), components[component]);
        if (index >= componentValues.size()) { sampleValues_->setText(tr("Recorded load sample is unavailable.")); return; }
        values.append(QStringLiteral("%1=%2 %3").arg(names[component]).arg(componentValues.at(index), 0, 'g', 12)
            .arg(component < 3 ? series_->forceUnits() : series_->momentUnits()));
    }
    sampleValues_->setText(tr("t=%1 s; completed step %2. %3")
        .arg(seconds, 0, 'g', 12).arg(steps.at(index)).arg(values.join(QStringLiteral("; "))));
    map_->setSampleIndex(index);
    forces_->setPixmap(QPixmap::fromImage(Preview(forceCurves_, tr("Force [%1]").arg(series_->forceUnits()), seconds)));
    moments_->setPixmap(QPixmap::fromImage(Preview(momentCurves_, tr("Moment [%1]").arg(series_->momentUnits()), seconds)));
    emit sampleSelectionChanged(index, seconds);
}

AnalysisContext BuildingLoadPanel::context(bool moments) const
{
    AnalysisContext result;
    if (!series_) return result;
    result.runId = series_->runId(); result.datasetId = series_->datasetId();
    result.field = moments ? tr("Building moment") : tr("Building force");
    result.units = moments ? series_->momentUnits() : series_->forceUnits();
    result.horizontalCrs = series_->horizontalCrs(); result.verticalDatum = series_->verticalDatum();
    const auto metadata = CompactMetadata(*series_, selectedObjectId());
    result.gridIdentity = metadata.value("root_binding_sha256").toString();
    result.operation = tr("Object %1; method %2; hydrostatic pressure component; run manifest SHA-256 %3; recorded metadata %4")
        .arg(selectedObjectId(), series_->method(), series_->manifestSha256(),
            QString::fromUtf8(QJsonDocument(metadata).toJson(QJsonDocument::Compact)));
    return result;
}

bool BuildingLoadPanel::exportCsv(const QString& path, QString* error) const
{
    if (!series_ || selectedObjectId().isEmpty()) return Fail(error, tr("Select a recorded building load first."));
    if (!AnalysisExport::validateDestination(path, error)) return false;
    return series_->exportCsv(path, {selectedObjectId()}, error);
}

bool BuildingLoadPanel::exportGraph(const QString& path, bool moments, QString* error) const
{
    if (!series_ || selectedObjectId().isEmpty()) return Fail(error, tr("Select a recorded building load first."));
    // Allocate full graph geometry only for the explicit export operation.
    const auto curves = LoadCurves(*series_, selectedObjectId(), moments, 0);
    const auto metadata = context(moments);
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("csv")) return AnalysisExport::writeGraphCsv(path, curves, QStringLiteral("Time"), QStringLiteral("s"), metadata, error);
    if (suffix == QStringLiteral("png")) return AnalysisExport::writeGraphPng(path, curves, tr("Time"), QStringLiteral("s"), metadata, error);
    if (suffix == QStringLiteral("svg")) return AnalysisExport::writeGraphSvg(path, curves, tr("Time"), QStringLiteral("s"), metadata, error);
    if (suffix == QStringLiteral("pdf")) return AnalysisExport::writeGraphPdf(path, curves, tr("Time"), QStringLiteral("s"), metadata, error);
    return Fail(error, tr("Choose a .csv, .png, .svg or .pdf filename."));
}

void BuildingLoadPanel::chooseCsv()
{
    const QString path = QFileDialog::getSaveFileName(this, tr("Export recorded object loads"), {}, tr("CSV (*.csv)"));
    if (path.isEmpty()) return;
    QString error;
    status_->setText(exportCsv(path, &error) ? tr("Exported %1").arg(path) : error);
}
void BuildingLoadPanel::chooseGraph(bool moments)
{
    const QString path = QFileDialog::getSaveFileName(this, moments ? tr("Export recorded moments") : tr("Export recorded forces"), {},
        tr("PNG (*.png);;SVG (*.svg);;PDF (*.pdf);;CSV (*.csv)"));
    if (path.isEmpty()) return;
    QString error;
    status_->setText(exportGraph(path, moments, &error) ? tr("Exported %1").arg(path) : error);
}
