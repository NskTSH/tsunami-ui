#include "NativeAnalysisPanel.h"
#include "AnalysisExport.h"
#include "model/ResultDataset.h"
#include "model/WorkspaceDocument.h"
#include "solver/PreparedBuildingGeometry.h"
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QSpinBox>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
bool Fail(QString* error, const QString& text) { if (error) *error = text; return false; }
QString Number(double value) { return QString::number(value, 'g', 17); }
QString DisplayNumber(double value) { return QString::number(value, 'g', 8); }
QString Csv(QString value) { value.replace('"', QStringLiteral("\"\"")); return '"' + value + '"'; }
QString SampleStatus(const NativeAnalysisSample& sample) { return sample.toJson().value("status").toString(); }
QString DisplayStatus(const NativeAnalysisSample& sample)
{
    switch (sample.status) {
    case NativeSampleStatus::Valid: return NativeAnalysisPanel::tr("Valid");
    case NativeSampleStatus::OutsideMesh: return NativeAnalysisPanel::tr("Outside mesh");
    case NativeSampleStatus::Masked: return NativeAnalysisPanel::tr("No terrain support");
    case NativeSampleStatus::AmbiguousBoundary: return NativeAnalysisPanel::tr("Shared edge: choose side");
    case NativeSampleStatus::SelectedElementMiss: return NativeAnalysisPanel::tr("Outside selected element");
    }
    return {};
}
QString QuantityLabel(quint32 quantity)
{
    switch (quantity) {
    case 1: return NativeAnalysisPanel::tr("Water surface elevation");
    case 2: return NativeAnalysisPanel::tr("Water depth");
    case 3: return NativeAnalysisPanel::tr("Discharge X");
    case 4: return NativeAnalysisPanel::tr("Discharge Y");
    case 5: return NativeAnalysisPanel::tr("Bed elevation");
    case 6: return NativeAnalysisPanel::tr("Velocity X");
    case 7: return NativeAnalysisPanel::tr("Velocity Y");
    }
    return NativeAnalysisPanel::tr("Unknown quantity");
}
bool Decimal(const QString& value, quint64& output)
{
    bool ok = false; const auto result = value.toULongLong(&ok);
    if (!ok || !QRegularExpression(QStringLiteral("\\A(?:0|[1-9][0-9]*)\\z")).match(value).hasMatch()) return false;
    output = result; return true;
}
struct NativePreviewData
{
    struct Stroke { QPointF from, to; bool line = false; };
    QVector<Stroke> strokes;
    QString title, valueUnits, xUnits;
    double minimum = std::numeric_limits<double>::infinity(), maximum = -minimum;
    double start = 0, end = 0;
};

std::shared_ptr<const NativePreviewData> PreparePreview(const NativeAnalysisSamples& result, bool temporal)
{
    auto data = std::make_shared<NativePreviewData>();
    if (result.samples.isEmpty()) return data;
    data->title = QuantityLabel(result.samples.front().quantity); data->valueUnits = result.context.value("value_units").toString();
    data->xUnits = temporal ? QStringLiteral("s") : result.context.value("distance_units").toString();
    for (const auto& sample : result.samples) if (sample.isValid()) { data->minimum = std::min(data->minimum, sample.value); data->maximum = std::max(data->maximum, sample.value); }
    data->start = temporal ? result.samples.front().timeSeconds : result.samples.front().distance;
    data->end = temporal ? result.samples.back().timeSeconds : result.samples.back().distance;
    const auto coordinates = [&](const NativeAnalysisSample& sample) {
        return QPointF(temporal ? sample.timeSeconds : sample.distance, sample.value);
    };
    // Display is bounded. Any invalid sample in a bucket breaks the line;
    // a preview must never join across an excluded/ambiguous interval.
    const qsizetype stride = std::max<qsizetype>(1, (result.samples.size() + 1999) / 2000);
    const bool spatialProfile = result.context.value("operation").toString() == QStringLiteral("native_uniform_arc_length_profile");
    std::optional<QPointF> previous;
    std::optional<std::pair<quint64, quint64>> previousSupport;
    for (qsizetype first = 0; first < result.samples.size(); first += stride) {
        const qsizetype last = std::min(result.samples.size(), first + stride);
        bool allValid = true, oneSupport = true; qsizetype low = first, high = first;
        const auto support = std::pair{result.samples[first].epochId, result.samples[first].elementIndex};
        for (qsizetype i = first; i < last; ++i) {
            if (!result.samples[i].isValid()) { allValid = false; continue; }
            if (std::pair{result.samples[i].epochId, result.samples[i].elementIndex} != support) oneSupport = false;
            if (!result.samples[low].isValid() || result.samples[i].value < result.samples[low].value) low = i;
            if (!result.samples[high].isValid() || result.samples[i].value > result.samples[high].value) high = i;
        }
        if (!allValid) { previous.reset(); previousSupport.reset(); continue; }
        // A spatial DG trace may jump between two valid samples when neither
        // hits the shared edge. Joining them would invent inter-element values.
        // Mixed display buckets retain points only; temporal traces and raw
        // single-element DOF plots keep their usual presentation.
        const bool connect = !spatialProfile || oneSupport;
        if (spatialProfile && (!connect || (previousSupport && *previousSupport != support))) previous.reset();
        const std::array<qsizetype, 4> chosen{first, std::min(low, high), std::max(low, high), last - 1};
        for (const auto index : chosen) {
            const auto point = coordinates(result.samples[index]);
            data->strokes.append({previous.value_or(point), point, connect && previous.has_value()});
            if (connect) previous = point;
        }
        if (spatialProfile) { if (connect) previousSupport = support; else previousSupport.reset(); }
    }
    return data;
}

// The worker has already reduced the numerical result to at most 8000 strokes.
// Resize paints this small immutable geometry at the actual pixel width;
// labels keep their normal font and no source file or full result is scanned.
class NativePreviewLabel final : public QLabel
{
    Q_DECLARE_TR_FUNCTIONS(NativePreviewLabel)

public:
    void setPreview(std::shared_ptr<const NativePreviewData> plotData) { data_ = std::move(plotData); updateImage(); }
    QSize sizeHint() const override { return {480, 200}; }
protected:
    void resizeEvent(QResizeEvent* event) override { QLabel::resizeEvent(event); updateImage(); }
private:
    void updateImage()
    {
        if (!data_) { clear(); setToolTip({}); return; }
        const auto& plot = *data_;
        QImage image(std::clamp(contentsRect().width(), 1, 1440), std::clamp(contentsRect().height(), 1, 220), QImage::Format_RGB32);
        image.fill(Qt::white); QPainter painter(&image); painter.setFont(font()); painter.setPen(Qt::black);
        const auto metrics = painter.fontMetrics();
        painter.drawText(8, 18, plot.title + " [" + plot.valueUnits + ']');
        if (!std::isfinite(plot.minimum)) {
            painter.drawText(image.rect().adjusted(10, 40, -10, -5), Qt::TextWordWrap,
                             tr("No valid observations; see sample status."));
        } else {
            const double left = std::min(image.width() / 2.0, static_cast<double>(std::max(45,
                std::max(metrics.horizontalAdvance(DisplayNumber(plot.minimum)), metrics.horizontalAdvance(DisplayNumber(plot.maximum))) + 10)));
            const double right = std::max(left + 1, static_cast<double>(image.width() - 16));
            const double top = 35, bottom = std::max(top + 1, static_cast<double>(image.height() - 35));
            painter.drawText(4, 45, DisplayNumber(plot.maximum)); painter.drawText(4, static_cast<int>(bottom), DisplayNumber(plot.minimum));
            painter.drawLine(QPointF(left, top), QPointF(left, bottom)); painter.drawLine(QPointF(left, bottom), QPointF(right, bottom));
            const auto finish = DisplayNumber(plot.end) + ' ' + plot.xUnits;
            painter.drawText(static_cast<int>(left), image.height() - 12, DisplayNumber(plot.start));
            painter.drawText(std::max(static_cast<int>(left), image.width() - 8 - metrics.horizontalAdvance(finish)), image.height() - 12, finish);
            painter.setPen(QPen(QColor(35, 90, 180), 1.5));
            const auto position = [&](const QPointF& point) {
                const double span = plot.maximum - plot.minimum;
                const double ordinate = plot.maximum <= plot.minimum ? 0 : std::isfinite(span)
                    ? (point.y() - plot.minimum) / span
                    : (point.y() * 0.5 - plot.minimum * 0.5) / (plot.maximum * 0.5 - plot.minimum * 0.5);
                return QPointF(left + (point.x() - plot.start) / (plot.end > plot.start ? plot.end - plot.start : 1) * (right - left),
                    bottom - ordinate * (bottom - top));
            };
            for (const auto& stroke : plot.strokes) { if (stroke.line) painter.drawLine(position(stroke.from), position(stroke.to)); else painter.drawPoint(position(stroke.to)); }
        }
        painter.end(); setPixmap(QPixmap::fromImage(image));
        setToolTip(std::isfinite(plot.minimum) ? tr("Value range: %1 to %2 %3\nHorizontal range: %4 to %5 %6")
            .arg(Number(plot.minimum), Number(plot.maximum), plot.valueUnits, Number(plot.start), Number(plot.end), plot.xUnits)
            : tr("No valid observations; see sample status."));
    }
    std::shared_ptr<const NativePreviewData> data_;
};

bool WriteExport(const QString& path, const NativeAnalysisSamples& result,
                 const std::shared_ptr<std::atomic_bool>& cancelled, QString* error)
{
    if (!AnalysisExport::validateDestination(path, error)) return false;
    const auto context = QJsonDocument(result.context).toJson(QJsonDocument::Compact);
    if (context.size() > 64 * 1024 * 1024 || result.samples.isEmpty()) return Fail(error, NativeAnalysisPanel::tr("Native export is empty or its provenance exceeds 64 MiB."));
    const bool json = QFileInfo(path).suffix().compare("json", Qt::CaseInsensitive) == 0;
    const auto contextSha = QString::fromLatin1(QCryptographicHash::hash(context, QCryptographicHash::Sha256).toHex());
    QSaveFile file(path); file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    const auto write = [&](const QByteArray& bytes) { return file.write(bytes) == bytes.size() || Fail(error, file.errorString()); };
    if (json) {
        if (!write("{\"format\":\"nsktsh-native-analysis\",\"schema_version\":1,\"context\":" + context + ",\"samples\":[")) return false;
    } else if (!write("sample_index,status,x,y,distance,distance_units,time_seconds,step,epoch_id,element_index,basis,quantity,value,value_units,boundary_policy,run_id,manifest_sha256,field_artifact_id,field_sha256,mesh_sha256,terrain_mask_sha256,context_sha256,context_json\r\n")) return false;
    const auto frames = result.context.value("frame_bindings").toArray();
    for (qsizetype i = 0; i < result.samples.size(); ++i) {
        if (cancelled->load(std::memory_order_acquire)) { file.cancelWriting(); return Fail(error, NativeAnalysisPanel::tr("Native export cancelled.")); }
        const auto& sample = result.samples[i];
        if (json) {
            if (!write((i ? QByteArray(",") : QByteArray()) + QJsonDocument(sample.toJson()).toJson(QJsonDocument::Compact))) return false;
        } else {
            const auto binding = frames.isEmpty() ? result.context : frames[i].toObject();
            const auto sampleObject = sample.toJson();
            const QStringList row{QString::number(i), Csv(SampleStatus(sample)), Number(sample.point.x()), Number(sample.point.y()), Number(sample.distance),
                Csv(result.context.value("distance_units").toString()), Number(sample.timeSeconds), QString::number(sample.step), QString::number(sample.epochId),
                Csv(sampleObject.value("element_index").toString()), QString::number(sample.basis), QString::number(sample.quantity),
                sample.isValid() ? Number(sample.value) : QString(), Csv(result.context.value("value_units").toString()), Csv(sampleObject.value("boundary_policy").toString()),
                Csv(result.context.value("run_id").toString()), Csv(result.context.value("source_manifest_sha256").toString()),
                Csv(binding.value("field_artifact_id").toString()), Csv(binding.value("field_sha256").toString()), Csv(binding.value("mesh_sha256").toString()),
                Csv(result.context.value("terrain_valid_mask_sha256").toString()), Csv(contextSha), Csv(i == 0 ? QString::fromUtf8(context) : QString())};
            if (!write((row.join(',') + "\r\n").toUtf8())) return false;
        }
    }
    if (json && !write("]}")) return false;
    if (cancelled->load(std::memory_order_acquire)) { file.cancelWriting(); return Fail(error, NativeAnalysisPanel::tr("Native export cancelled.")); }
    return file.commit() || Fail(error, file.errorString());
}
}

struct NativeAnalysisPanel::Job
{
    bool success = false, exported = false, temporal = false;
    QString error, path;
    std::shared_ptr<NativeAnalysisSamples> samples;
    std::shared_ptr<const NativePreviewData> preview;
    quint64 valid = 0;
};

NativeAnalysisPanel::NativeAnalysisPanel(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("nativeAnalysisPanel"));
    auto* layout = new QVBoxLayout(this); layout->setContentsMargins(0, 0, 0, 0);
    auto* toggle = new QToolButton; toggle->setText(tr("Native mesh analysis")); toggle->setCheckable(true);
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon); toggle->setArrowType(Qt::RightArrow); toggle->setObjectName("nativeAnalysisToggle"); layout->addWidget(toggle);
    sourceLabel_ = new QLabel; sourceLabel_->setWordWrap(true); sourceLabel_->setMinimumWidth(0); sourceLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    sourceLabel_->setObjectName("nativeAnalysisSource"); layout->addWidget(sourceLabel_);
    auto* useActive = new QPushButton(tr("Use active result for native analysis")); useActive->setObjectName("nativeAnalysisUseActive"); layout->addWidget(useActive);
    connect(useActive, &QPushButton::clicked, this, [this] { restoredFieldId_.clear(); restoredElementEpoch_.reset(); emit useActiveSourceRequested(); edited(); });
    body_ = new QWidget; body_->setVisible(false); layout->addWidget(body_); auto* form = new QGridLayout(body_); form->setContentsMargins(0, 0, 0, 0); form->setColumnStretch(1, 1);
    connect(toggle, &QToolButton::toggled, this, [this, toggle](bool open) { body_->setVisible(open); toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow); });
    operation_ = new QComboBox; operation_->setObjectName("nativeAnalysisOperation");
    operation_->addItem(tr("Point value"), "point"); operation_->addItem(tr("Element degrees of freedom"), "element");
    operation_->addItem(tr("Polyline profile"), "profile"); operation_->addItem(tr("Point time series"), "time_series");
    field_ = new QComboBox; field_->setObjectName("nativeAnalysisField");
    policy_ = new QComboBox; policy_->setObjectName("nativeAnalysisBoundaryPolicy");
    policy_->addItem(tr("Report ambiguous shared edge"), static_cast<int>(NativeBoundaryPolicy::RejectAmbiguous));
    policy_->addItem(tr("Take lowest element number"), static_cast<int>(NativeBoundaryPolicy::LowestElementIndex));
    policy_->addItem(tr("Take specified element side"), static_cast<int>(NativeBoundaryPolicy::SelectedElement));
    for (auto* combo : {operation_, field_, policy_}) { combo->setMinimumWidth(0); combo->setMinimumContentsLength(10); combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); }
    form->addWidget(new QLabel(tr("Operation:")), 0, 0); form->addWidget(operation_, 0, 1);
    form->addWidget(new QLabel(tr("Saved field:")), 1, 0); form->addWidget(field_, 1, 1);
    form->addWidget(new QLabel(tr("Shared edge:")), 2, 0); form->addWidget(policy_, 2, 1);
    x_ = new QLineEdit("0"); x_->setObjectName("nativeAnalysisX"); y_ = new QLineEdit("0"); y_->setObjectName("nativeAnalysisY");
    element_ = new QLineEdit("0"); element_->setObjectName("nativeAnalysisElement");
    form->addWidget(new QLabel(tr("Mesh X:")), 3, 0); form->addWidget(x_, 3, 1);
    form->addWidget(new QLabel(tr("Mesh Y:")), 4, 0); form->addWidget(y_, 4, 1);
    auto* elementLabel = new QLabel(tr("Element in saved epoch:")); elementLabel->setWordWrap(true); form->addWidget(elementLabel, 5, 0); form->addWidget(element_, 5, 1);
    vertices_ = new QPlainTextEdit; vertices_->setObjectName("nativeAnalysisPolyline"); vertices_->setPlaceholderText("0.5, 0.1\n2.5, 0.1"); vertices_->setMaximumHeight(85);
    form->addWidget(new QLabel(tr("Mesh X,Y polyline:")), 6, 0, 1, 2); form->addWidget(vertices_, 7, 0, 1, 2);
    samples_ = new QSpinBox; samples_->setObjectName("nativeAnalysisSamples"); samples_->setRange(2, 1000000); samples_->setValue(200);
    form->addWidget(new QLabel(tr("Profile samples:")), 8, 0); form->addWidget(samples_, 8, 1);
    calculate_ = new QPushButton(tr("Calculate native analysis")); calculate_->setObjectName("nativeAnalysisCalculate");
    cancel_ = new QPushButton(tr("Cancel")); cancel_->setObjectName("nativeAnalysisCancel");
    form->addWidget(calculate_, 9, 0); form->addWidget(cancel_, 9, 1);
    preview_ = new NativePreviewLabel; preview_->setObjectName("nativeAnalysisPreview"); preview_->setMinimumWidth(0); preview_->setMinimumHeight(120);
    preview_->setMaximumHeight(220); preview_->setScaledContents(false); preview_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); form->addWidget(preview_, 10, 0, 1, 2);
    table_ = new QTableWidget; table_->setObjectName("nativeAnalysisTable"); table_->setColumnCount(7);
    table_->setHorizontalHeaderLabels({tr("Status"), tr("X"), tr("Y"), tr("Time [s]"), tr("Epoch"), tr("Element"), tr("Value")});
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers); table_->setMaximumHeight(210); table_->setMinimumWidth(0);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents); table_->horizontalHeader()->setStretchLastSection(true); form->addWidget(table_, 11, 0, 1, 2);
    export_ = new QPushButton(tr("Export native CSV / JSON")); export_->setObjectName("nativeAnalysisExport"); form->addWidget(export_, 12, 0, 1, 2);
    status_ = new QLabel; status_->setObjectName("nativeAnalysisStatus"); status_->setWordWrap(true); status_->setMinimumWidth(0); status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); form->addWidget(status_, 13, 0, 1, 2);
    watcher_ = new QFutureWatcher<Job>(this); connect(watcher_, &QFutureWatcher<Job>::finished, this, &NativeAnalysisPanel::finish);
    connect(calculate_, &QPushButton::clicked, this, [this] { QString error; if (!calculate(&error)) status_->setText(error); });
    connect(cancel_, &QPushButton::clicked, this, &NativeAnalysisPanel::cancel); connect(export_, &QPushButton::clicked, this, &NativeAnalysisPanel::chooseExport);
    for (auto* edit : {x_, y_, element_}) connect(edit, &QLineEdit::textChanged, this, &NativeAnalysisPanel::edited);
    for (auto* combo : {operation_, field_, policy_}) connect(combo, &QComboBox::currentIndexChanged, this, &NativeAnalysisPanel::edited);
    connect(vertices_, &QPlainTextEdit::textChanged, this, &NativeAnalysisPanel::edited); connect(samples_, &QSpinBox::valueChanged, this, &NativeAnalysisPanel::edited);
    setSource(nullptr);
}
NativeAnalysisPanel::~NativeAnalysisPanel() { if (cancelled_) cancelled_->store(true); watcher_->waitForFinished(); }
QString NativeAnalysisPanel::statusText() const { return status_->text(); }
ResultDataset* NativeAnalysisPanel::sourceDataset() const { return source_; }
void NativeAnalysisPanel::clearResult() { result_.reset(); static_cast<NativePreviewLabel*>(preview_)->setPreview(nullptr); table_->setRowCount(0); }

void NativeAnalysisPanel::setSource(ResultDataset* source)
{
    const QString directory = source ? source->directory() : QString(), run = source ? source->runId() : QString(), sha = source ? source->manifestSha256() : QString();
    if (source_ == source && directory_ == directory && runId_ == run && manifestSha256_ == sha && !sourceLabel_->text().isEmpty()) return;
    QObject::disconnect(sourceDestroyed_);
    ++generation_; cancellationRequested_ = false; if (cancelled_) cancelled_->store(true); clearResult();
    source_ = source; directory_ = directory; runId_ = run; manifestSha256_ = sha; sourceLifetime_ = source ? source->sourceLifetime() : ProjectMountLeaseSet{};
    const auto index = source ? source->nativeResults() : nullptr; fields_ = index ? index->fields() : QList<NativeResultField>{};
    const QScopedValueRollback restoring(restoring_, true); const auto selectedId = restoredFieldId_.isEmpty() ? field_->currentData().toString() : restoredFieldId_;
    field_->clear();
    for (const auto& field : fields_) {
        field_->addItem(tr("%1 | t=%2 s | epoch %3 | P%4").arg(QuantityLabel(field.quantity), Number(field.timeSeconds), QString::number(field.epochId), QString::number(field.basis - 1)), field.artifactId);
        field_->setItemData(field_->count() - 1, tr("Saved artifact: %1\nSHA-256: %2").arg(field.artifactId, field.sha256), Qt::ToolTipRole);
    }
    const int selected = field_->findData(selectedId); if (selected >= 0) field_->setCurrentIndex(selected);
    if (source) sourceDestroyed_ = connect(source, &QObject::destroyed, this, [this] { setSource(nullptr); });
    const QString units = index && PreparedBuildingGeometry::metricCrsSupported(index->horizontalCrs()) ? tr("m") : tr("declared units");
    sourceLabel_->setText(index ? tr("Run %1 | mesh X,Y [%2] | CRS: %3 | datum: %4. Values come directly from the saved mesh; shared-edge choices are explicit.").arg(run, units, index->horizontalCrs(), index->verticalDatum())
        : tr("The active result has no saved native mesh fields. Select a run that records them to use this tool."));
    status_->setText(index ? tr("Choose a saved field and calculate. Raster row/column coordinates do not apply here. Missing terrain and ambiguous edges become gaps; native wet/dry masks are unavailable in this format.") : tr("No native field selected."));
    updateControls();
}
void NativeAnalysisPanel::updateControls()
{
    const bool available = !fields_.isEmpty() && !manifestSha256_.isEmpty();
    calculate_->setEnabled(!busy_ && available); cancel_->setEnabled(busy_); export_->setEnabled(!busy_ && result_ && !result_->samples.isEmpty());
    for (auto* combo : {operation_, field_, policy_}) combo->setEnabled(!busy_ && available);
    for (auto* edit : {x_, y_, element_}) edit->setEnabled(!busy_ && available);
    vertices_->setEnabled(!busy_ && available); samples_->setEnabled(!busy_ && available);
    const auto operation = operation_->currentData().toString();
    const auto showRow = [&](int row, bool visible) {
        const auto* layout = qobject_cast<QGridLayout*>(body_->layout());
        for (int column = 0; column < layout->columnCount(); ++column) if (const auto* item = layout->itemAtPosition(row, column)) if (auto* widget = item->widget()) widget->setVisible(visible);
    };
    showRow(2, operation != "element");
    showRow(3, operation == "point" || operation == "time_series"); showRow(4, operation == "point" || operation == "time_series");
    showRow(5, operation == "element" || (operation != "profile" && policy_->currentData().toInt() == static_cast<int>(NativeBoundaryPolicy::SelectedElement)));
    for (int row = 6; row <= 8; ++row) showRow(row, operation == "profile");
    showRow(10, operation != "point");
}
void NativeAnalysisPanel::edited()
{
    if (restoring_) return;
    ++generation_; if (cancelled_) cancelled_->store(true); clearResult(); restoredFieldId_.clear(); restoredElementEpoch_.reset(); updateControls();
    status_->setText(tr("Inputs changed. Calculate native analysis to update the result.")); emit recipeEdited();
}
bool NativeAnalysisPanel::captureQuery(NativePointQuery& query, QString* error) const
{
    bool xOk = false, yOk = false; query.point = {x_->text().trimmed().toDouble(&xOk), y_->text().trimmed().toDouble(&yOk)};
    query.boundaryPolicy = static_cast<NativeBoundaryPolicy>(policy_->currentData().toInt());
    if (!xOk || !yOk || !std::isfinite(query.point.x()) || !std::isfinite(query.point.y())) return Fail(error, tr("Enter finite native mesh X and Y coordinates."));
    if (query.boundaryPolicy == NativeBoundaryPolicy::SelectedElement) {
        quint64 element = 0; if (!Decimal(element_->text().trimmed(), element)) return Fail(error, tr("Element number must be a nonnegative decimal integer."));
        const auto found = std::find_if(fields_.cbegin(), fields_.cend(), [&](const auto& field) { return field.artifactId == field_->currentData().toString(); });
        if (found == fields_.cend()) return Fail(error, tr("Select an admitted native field before selecting its element."));
        query.elementIndex = element; query.elementEpochId = restoredElementEpoch_.value_or(found->epochId);
    }
    return true;
}
bool NativeAnalysisPanel::capturePolyline(QVector<QPointF>& vertices, QString* error) const
{
    const auto lines = vertices_->toPlainText().trimmed().split('\n');
    if (lines.size() < 2 || lines.size() > NativeResultAnalysis::MaximumProfileVertices) return Fail(error, tr("Enter 2..4096 native mesh X,Y vertices, one per line."));
    QVector<QPointF> candidate; candidate.reserve(lines.size());
    for (const auto& line : lines) {
        const auto tokens = line.trimmed().split(QRegularExpression("[,;\\s]+"), Qt::SkipEmptyParts); bool xOk = false, yOk = false;
        const double x = tokens.size() == 2 ? tokens[0].toDouble(&xOk) : 0, y = tokens.size() == 2 ? tokens[1].toDouble(&yOk) : 0;
        if (!xOk || !yOk || !std::isfinite(x) || !std::isfinite(y)) return Fail(error, tr("Each native polyline line must contain two finite coordinates."));
        candidate.append({x, y});
    }
    vertices = std::move(candidate); return true;
}

bool NativeAnalysisPanel::calculate(QString* error)
{
    if (error) error->clear(); if (busy_) return Fail(error, tr("Native analysis is already running."));
    if (beforeCalculate_ && !beforeCalculate_(error)) return false;
    if (fields_.isEmpty() || directory_.isEmpty() || manifestSha256_.isEmpty()) return Fail(error, tr("Select a result with admitted native fields."));
    const auto id = field_->currentData().toString();
    if (!restoredFieldId_.isEmpty() && restoredFieldId_ != id) return Fail(error, tr("The field from the saved native recipe is unavailable; select its matching run or choose another field explicitly."));
    const auto field = std::find_if(fields_.cbegin(), fields_.cend(), [&](const auto& f) { return f.artifactId == id; });
    if (field == fields_.cend()) return Fail(error, tr("The saved native field is unavailable in this run."));
    if (restoredElementEpoch_ && *restoredElementEpoch_ != field->epochId) return Fail(error, tr("The native field does not belong to the mesh epoch saved in this recipe."));
    const QString operation = operation_->currentData().toString(); NativePointQuery query; QVector<QPointF> vertices; quint64 element = 0;
    if (operation == "element") { if (!Decimal(element_->text().trimmed(), element)) return Fail(error, tr("Enter an element number in this saved epoch.")); }
    else if (operation == "profile") {
        if (!capturePolyline(vertices, error)) return false;
        query.boundaryPolicy = static_cast<NativeBoundaryPolicy>(policy_->currentData().toInt());
        if (query.boundaryPolicy == NativeBoundaryPolicy::SelectedElement) return Fail(error, tr("For a multi-element profile choose ambiguity reporting or the lowest element number."));
    } else if (!captureQuery(query, error)) return false;
    const auto queryRecipe = recipe(error); if (queryRecipe.isEmpty()) return false;
    const auto selected = *field; const auto directory = directory_, run = runId_, sha = manifestSha256_; const auto lifetime = sourceLifetime_;
    const int samples = samples_->value(); cancelled_ = std::make_shared<std::atomic_bool>(false); const auto cancelled = cancelled_;
    jobGeneration_ = ++generation_; cancellationRequested_ = false; clearResult(); busy_ = true; updateControls(); status_->setText(tr("Reading verified native fields and analysing in the background…"));
    watcher_->setFuture(QtConcurrent::run([directory, run, sha, lifetime, selected, operation, query, vertices, element, samples, queryRecipe, cancelled] {
        Q_UNUSED(lifetime); Job job; job.samples = std::make_shared<NativeAnalysisSamples>(); const LoadControl control{[cancelled] { return cancelled->load(std::memory_order_acquire); }, {}};
        try {
            std::shared_ptr<const NativeResultAnalysis> analysis;
            if (!NativeResultAnalysis::loadRunPackage(directory, run, analysis, &job.error, control, sha)) return job;
            const auto found = std::find_if(analysis->fields().cbegin(), analysis->fields().cend(), [&](const auto& f) { return f.artifactId == selected.artifactId && f.sha256 == selected.sha256; });
            if (found == analysis->fields().cend()) { job.error = NativeAnalysisPanel::tr("Native field identity changed after selection."); return job; }
            const auto index = found - analysis->fields().cbegin();
            if (operation == "profile") job.success = analysis->samplePolyline(index, vertices, samples, query.boundaryPolicy, *job.samples, &job.error, control);
            else if (operation == "time_series") { job.temporal = true; job.success = analysis->pointTimeSeries(selected.quantity, query, *job.samples, &job.error, control); }
            else {
                std::shared_ptr<const NativeAnalysisFrame> frame; if (!analysis->frame(index, frame, &job.error, control)) return job;
                job.samples->context = frame->context();
                if (operation == "element") {
                    NativeAnalysisElement details; if (!frame->element(element, details, &job.error)) return job;
                    job.samples->context = details.context; job.samples->context.insert("element_area", details.area);
                    job.samples->context.insert("distance_units", "dof_index");
                    for (qsizetype i = 0; i < details.nodalValues.size(); ++i) {
                        NativeAnalysisSample sample; sample.status = NativeSampleStatus::Valid; sample.value = details.nodalValues[i];
                        sample.elementIndex = element; sample.epochId = selected.epochId; sample.step = selected.step; sample.timeSeconds = selected.timeSeconds; sample.basis = selected.basis; sample.quantity = selected.quantity; sample.distance = static_cast<double>(i);
                        sample.boundaryPolicy = NativeBoundaryPolicy::SelectedElement; sample.boundaryMatches = 1;
                        sample.point = selected.basis == 1 ? (details.vertices[0] + details.vertices[1] + details.vertices[2]) / 3 : i < 3 ? details.vertices[static_cast<std::size_t>(i)] :
                            (details.vertices[static_cast<std::size_t>(i - 3)] + details.vertices[static_cast<std::size_t>((i - 2) % 3)]) / 2;
                        job.samples->samples.append(sample);
                    }
                    job.success = true;
                } else {
                    NativeAnalysisSample sample; job.success = frame->evaluate(query, sample, &job.error, control);
                    job.samples->context.insert("operation", "native_point"); job.samples->context.insert("boundary_policy", sample.toJson().value("boundary_policy"));
                    job.samples->context.insert("point", QJsonArray{query.point.x(), query.point.y()}); job.samples->samples.append(sample);
                }
            }
            if (job.success && !control.isCancelled()) {
                job.samples->context.insert("query_recipe", queryRecipe);
                if (operation == "profile") {
                    job.samples->context.insert("spatial_plot_policy", "break_between_recorded_elements_and_epochs");
                    job.samples->context.insert("spatial_plot_description", "Profile lines stop at recorded element and mesh epoch boundaries; no inter-element interpolation is drawn. Excluded samples remain gaps; mixed display buckets show points only. Numeric samples and exports retain their recorded element identities.");
                }
                for (const auto& sample : job.samples->samples) if (sample.isValid()) ++job.valid;
                job.preview = PreparePreview(*job.samples, job.temporal);
            } else job.success = false;
        } catch (...) { job.success = false; job.error = NativeAnalysisPanel::tr("Native analysis could not be allocated or completed."); }
        return job;
    }));
    return true;
}
void NativeAnalysisPanel::cancel() { if (!busy_) return; if (cancelled_) cancelled_->store(true); ++generation_; cancellationRequested_ = true; status_->setText(tr("Cancelling native analysis/export…")); }
void NativeAnalysisPanel::finish()
{
    const auto job = watcher_->result(); busy_ = false; const bool current = jobGeneration_ == generation_ && cancelled_ && !cancelled_->load();
    if (!current) {
        if (cancellationRequested_) status_->setText(tr("Native analysis/export cancelled."));
        cancellationRequested_ = false;
        updateControls(); const auto error = tr("Cancelled or discarded because the native source/input changed.");
        if (job.exported) emit exportFinished(false, job.path, error); else emit analysisFinished(false, error);
        return;
    }
    if (job.exported) {
        status_->setText(job.success ? tr("Native analysis exported with sample statuses and immutable source provenance.") : job.error);
        if (result_ && result_->context.contains("spatial_plot_policy")) status_->setText(status_->text() + ' ' + tr("Profile lines stop at element boundaries; no interpolation between elements is drawn."));
        updateControls(); emit exportFinished(job.success, job.path, job.error); return;
    }
    if (job.success) {
        result_ = job.samples; static_cast<NativePreviewLabel*>(preview_)->setPreview(job.preview);
        table_->horizontalHeaderItem(6)->setText(tr("Value [%1]").arg(result_->context.value("value_units").toString()));
        table_->setRowCount(static_cast<int>(std::min<qsizetype>(200, result_->samples.size())));
        for (int row = 0; row < table_->rowCount(); ++row) {
            const auto& sample = result_->samples[row]; const auto sampleObject = sample.toJson();
            const QStringList cells{DisplayStatus(sample), DisplayNumber(sample.point.x()), DisplayNumber(sample.point.y()), DisplayNumber(sample.timeSeconds), QString::number(sample.epochId), sampleObject.value("element_index").toString(), sample.isValid() ? DisplayNumber(sample.value) : tr("—")};
            const QStringList exact{DisplayStatus(sample), Number(sample.point.x()), Number(sample.point.y()), Number(sample.timeSeconds) + " s",
                QString::number(sample.epochId), sampleObject.value("element_index").toString(), sample.isValid() ? Number(sample.value) + ' ' + result_->context.value("value_units").toString() : tr("No observation")};
            for (int column = 0; column < cells.size(); ++column) { auto* item = new QTableWidgetItem(cells[column]); item->setToolTip(exact[column]); table_->setItem(row, column, item); }
        }
        status_->setText(tr("Native analysis: %1 valid, %2 excluded/ambiguous samples. Table shows the first %3; CSV/JSON retain all samples. Preview never joins across gaps. Native wet/dry masks are not recorded.")
            .arg(job.valid).arg(static_cast<quint64>(result_->samples.size()) - job.valid).arg(table_->rowCount()));
        if (result_->context.contains("spatial_plot_policy")) status_->setText(status_->text() + ' ' + tr("Profile lines stop at element boundaries; no interpolation between elements is drawn."));
    } else { clearResult(); status_->setText(job.error); }
    updateControls(); emit analysisFinished(job.success, job.error);
}
bool NativeAnalysisPanel::exportAsync(const QString& path, QString* error)
{
    if (error) error->clear();
    if (busy_ || !result_ || result_->samples.isEmpty()) return Fail(error, tr("Calculate native analysis before exporting."));
    if (!AnalysisExport::validateDestination(path, error)) return false;
    const auto suffix = QFileInfo(path).suffix().toLower(); if (suffix != "csv" && suffix != "json") return Fail(error, tr("Choose a .csv or .json native analysis destination."));
    cancelled_ = std::make_shared<std::atomic_bool>(false); const auto cancelled = cancelled_; const auto samples = result_;
    jobGeneration_ = ++generation_; busy_ = true; updateControls(); status_->setText(tr("Exporting all native samples in the background…"));
    watcher_->setFuture(QtConcurrent::run([path, samples, cancelled] { Job job; job.exported = true; job.path = path; try { job.success = WriteExport(path, *samples, cancelled, &job.error); } catch (...) { job.error = NativeAnalysisPanel::tr("Native export could not be completed."); } return job; }));
    return true;
}
void NativeAnalysisPanel::chooseExport()
{
    const auto path = QFileDialog::getSaveFileName(this, tr("Export native analysis"), {}, tr("CSV (*.csv);;JSON (*.json)"));
    if (path.isEmpty()) return; QString error; if (!exportAsync(path, &error)) status_->setText(error);
}

QJsonObject NativeAnalysisPanel::recipe(QString* error) const
{
    if (error) error->clear(); NativePointQuery query; QVector<QPointF> polyline;
    const QString operation = operation_->currentData().toString(); quint64 element = 0;
    if (!Decimal(element_->text().trimmed(), element)) { Fail(error, tr("Finish the stored element number in Operation: Element degrees of freedom before saving or calculating. Use a nonnegative decimal integer.")); return {}; }
    bool xOk = false, yOk = false;
    query.point = {x_->text().trimmed().toDouble(&xOk), y_->text().trimmed().toDouble(&yOk)};
    if (!xOk || !yOk || !std::isfinite(query.point.x()) || !std::isfinite(query.point.y())) { Fail(error, tr("Finish the stored Mesh X/Y coordinates in Operation: Point value before saving or calculating. Both coordinates must be finite numbers.")); return {}; }
    QString polylineError;
    if (!vertices_->toPlainText().trimmed().isEmpty() && !capturePolyline(polyline, &polylineError)) {
        Fail(error, tr("Finish the stored mesh X,Y polyline in Operation: Polyline profile before saving or calculating. %1").arg(polylineError)); return {};
    }
    if (operation == "profile" && polyline.isEmpty()) { Fail(error, tr("Finish the stored mesh X,Y polyline in Operation: Polyline profile before saving or calculating. Enter at least two vertices.")); return {}; }
    QJsonArray vertices; for (const auto& point : polyline) vertices.append(QJsonArray{point.x(), point.y()});
    const auto selected = std::find_if(fields_.cbegin(), fields_.cend(), [&](const auto& f) { return f.artifactId == field_->currentData().toString(); });
    const std::optional<quint64> epoch = restoredElementEpoch_ ? restoredElementEpoch_ : selected != fields_.cend() ? std::optional<quint64>(selected->epochId) : std::nullopt;
    return {{"schema_version", 1}, {"operation", operation}, {"field_artifact_id", restoredFieldId_.isEmpty() ? field_->currentData().toString() : restoredFieldId_},
        {"point", QJsonArray{query.point.x(), query.point.y()}}, {"element_index", QString::number(element)}, {"element_epoch_id", epoch ? QJsonValue(QString::number(*epoch)) : QJsonValue(QJsonValue::Null)},
        {"boundary_policy", policy_->currentData().toInt()}, {"polyline", vertices}, {"sample_count", samples_->value()}};
}
bool NativeAnalysisPanel::restoreRecipe(const QJsonObject& object, QString* error)
{
    if (error) error->clear();
    const auto point = object.value("point").toArray(), vertices = object.value("polyline").toArray();
    const auto operation = object.value("operation").toString(), field = object.value("field_artifact_id").toString(); quint64 element = 0;
    const double policy = object.value("boundary_policy").toDouble(-1), count = object.value("sample_count").toDouble(-1);
    WorkspaceNativeAnalysisRecipe validation; validation.query = object;
    if (!validation.validate(error)) return false;
    if (object.size() != 9 || object.value("schema_version") != QJsonValue(1) || operation_->findData(operation) < 0 ||
        !object.value("field_artifact_id").isString() || field.size() > 256 || point.size() != 2 || !point[0].isDouble() || !point[1].isDouble() ||
        !std::isfinite(point[0].toDouble()) || !std::isfinite(point[1].toDouble()) || !Decimal(object.value("element_index").toString(), element) ||
        policy < 0 || policy > 2 || std::floor(policy) != policy || count < 2 || count > NativeResultAnalysis::MaximumSamples || std::floor(count) != count ||
        !object.value("polyline").isArray() || vertices.size() > NativeResultAnalysis::MaximumProfileVertices || (vertices.size() == 1) || (operation == "profile" && vertices.size() < 2))
        return Fail(error, tr("Saved native analysis recipe is malformed or unsupported."));
    QStringList lines;
    for (const auto& value : vertices) {
        const auto vertex = value.toArray(); if (vertex.size() != 2 || !vertex[0].isDouble() || !vertex[1].isDouble() || !std::isfinite(vertex[0].toDouble()) || !std::isfinite(vertex[1].toDouble()))
            return Fail(error, tr("Saved native profile contains an invalid coordinate."));
        lines.append(Number(vertex[0].toDouble()) + ',' + Number(vertex[1].toDouble()));
    }
    const QScopedValueRollback restoring(restoring_, true); ++generation_; if (cancelled_) cancelled_->store(true); clearResult();
    operation_->setCurrentIndex(operation_->findData(operation)); policy_->setCurrentIndex(policy_->findData(static_cast<int>(policy)));
    x_->setText(Number(point[0].toDouble())); y_->setText(Number(point[1].toDouble())); element_->setText(QString::number(element));
    vertices_->setPlainText(lines.join('\n')); samples_->setValue(static_cast<int>(count)); restoredFieldId_ = field;
    quint64 epoch = 0; restoredElementEpoch_ = object.value("element_epoch_id").isNull() ? std::nullopt : Decimal(object.value("element_epoch_id").toString(), epoch) ? std::optional<quint64>(epoch) : std::nullopt;
    const int selected = field_->findData(field); if (selected >= 0) field_->setCurrentIndex(selected);
    status_->setText(tr("Native recipe restored without calculation. Choose its matching result package and calculate explicitly.")); updateControls(); return true;
}
