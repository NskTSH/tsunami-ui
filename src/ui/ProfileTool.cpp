#include "ProfileTool.h"
#include "model/GridDataset.h"

#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QComboBox>
#include <QSpinBox>
#include <QLabel>
#include <QSignalBlocker>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QToolButton>
#include <algorithm>
#include <cmath>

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
} // namespace

ProfileTool::ProfileTool(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);

    auto* controls = new QHBoxLayout;
    controls->addWidget(new QLabel(tr("Mode:")));
    modeCombo_ = new QComboBox;
    modeCombo_->setObjectName(QStringLiteral("profileModeCombo"));
    modeCombo_->addItems({tr("Row"), tr("Column")});
    connect(modeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int idx) { mode_ = static_cast<Mode>(idx); extractProfile(); });
    controls->addWidget(modeCombo_);

    controls->addWidget(new QLabel(tr("Index:")));
    indexSpin_ = new QSpinBox;
    indexSpin_->setObjectName(QStringLiteral("profileIndexSpin"));
    indexSpin_->setRange(0, 0);
    connect(indexSpin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, [this](int v) { selectedIndex_ = v; extractProfile(); });
    controls->addWidget(indexSpin_);

    controls->addWidget(new QLabel(tr("Variable:")));
    varCombo_ = new QComboBox;
    varCombo_->setObjectName(QStringLiteral("profileVariableCombo"));
    varCombo_->addItems({tr("D (bathymetry)"), tr("Selected result")});
    connect(varCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) { extractProfile(); });
    controls->addWidget(varCombo_);

    controls->addStretch();
    exportButton_ = new QToolButton(this);
    exportButton_->setObjectName(QStringLiteral("profileExportButton"));
    exportButton_->setText(tr("Export"));
    exportButton_->setPopupMode(QToolButton::InstantPopup);
    auto* exports = new QMenu(exportButton_);
    for (const QString& format : {QStringLiteral("csv"), QStringLiteral("png"), QStringLiteral("svg"), QStringLiteral("pdf")}) {
        exports->addAction(format.toUpper(), this, [this, format] { chooseExport(format); });
    }
    exportButton_->setMenu(exports);
    exportButton_->setEnabled(false);
    controls->addWidget(exportButton_);
    layout->addLayout(controls);

    infoLabel_ = new QLabel;
    infoLabel_->setObjectName(QStringLiteral("profileInfoLabel"));
    infoLabel_->setWordWrap(true);
    layout->addWidget(infoLabel_);

    setMinimumHeight(200);
}

void ProfileTool::setGridDataset(GridDataset* grid)
{
    grid_ = grid;
    extractProfile();
}

void ProfileTool::setFrameData(const std::vector<double>& values, int rows, int cols)
{
    if (rows <= 0 || cols <= 0 || values.size() != static_cast<size_t>(rows) * static_cast<size_t>(cols)) {
        clearFrameData();
        return;
    }
    frameData_ = values;
    frameRows_ = rows;
    frameCols_ = cols;
    extractProfile();
}

void ProfileTool::clearFrameData()
{
    frameData_.clear();
    frameRows_ = 0;
    frameCols_ = 0;
    resultContext_.clear();
    resultUnits_.clear();
    analysisContext_ = {};
    // Unavailable selected data must not silently turn into bathymetry.
    const QSignalBlocker blocker(varCombo_);
    varCombo_->setItemText(1, tr("Selected result"));
    varCombo_->setToolTip({});
    varCombo_->setCurrentIndex(1);
    extractProfile();
}

void ProfileTool::setResultContext(const QString& label, const QString& units)
{
    resultContext_ = label;
    resultUnits_ = units;
    const QSignalBlocker blocker(varCombo_);
    varCombo_->setItemText(1, units.isEmpty()
                                 ? tr("Selected result")
                                 : tr("Selected result [%1]").arg(units));
    varCombo_->setToolTip(label);
    varCombo_->setCurrentIndex(1);
    extractProfile();
}

void ProfileTool::setAnalysisContext(const AnalysisContext& context)
{
    analysisContext_ = ExplicitUnknowns(context);
    setResultContext(analysisContext_.caption(), analysisContext_.units);
}

AnalysisContext ProfileTool::analysisContext() const
{
    AnalysisContext context = analysisContext_;
    if (varCombo_->currentIndex() == 0) {
        context = {};
        context.datasetId = QStringLiteral("input-bathymetry");
        context.field = QStringLiteral("bathymetry");
        context.units = QStringLiteral("m");
    }
    context = ExplicitUnknowns(context);
    context.operation = QStringLiteral("exact %1 profile at index %2; coordinates are grid samples")
        .arg(mode_ == Row ? QStringLiteral("row") : QStringLiteral("column")).arg(selectedIndex_);
    return context;
}

QVector<AnalysisCurve> ProfileTool::exportCurves() const
{
    if (profile_.empty()) return {};
    AnalysisCurve curve;
    curve.name = tr("%1 %2").arg(mode_ == Row ? tr("Row") : tr("Column")).arg(selectedIndex_);
    curve.points.reserve(static_cast<qsizetype>(profile_.size()));
    for (size_t index = 0; index < profile_.size(); ++index)
        curve.points.append(QPointF(static_cast<double>(index), profile_.at(index)));
    return {curve};
}

bool ProfileTool::exportCsv(const QString& path, QString* error) const
{
    if (error) error->clear();
    if (profile_.empty() || std::any_of(profile_.begin(), profile_.end(),
            [](double value) { return !std::isfinite(value); }))
        return Fail(error, tr("A finite, nonempty displayed profile is required."));
    if (!AnalysisExport::validateDestination(path, error)) return false;
    const auto context = analysisContext();
    const QStringList prefix{Csv(context.runId), Csv(context.referenceRunId), Csv(context.datasetId),
        Csv(context.field), Number(context.timeSeconds), Csv(context.units), Csv(context.horizontalCrs),
        Csv(context.verticalDatum), Csv(context.gridIdentity), Csv(context.operation)};
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    const QByteArray header = "run_id,reference_run_id,dataset_id,field,time_seconds,value_units,horizontal_crs,vertical_datum,grid_identity,operation,mode,selected_index,sample_index,row,column,value\r\n";
    if (file.write(header) != header.size()) return Fail(error, file.errorString());
    for (size_t index = 0; index < profile_.size(); ++index) {
        const auto sample = static_cast<qulonglong>(index);
        QStringList row = prefix;
        row.append({Csv(mode_ == Row ? QStringLiteral("row") : QStringLiteral("column")),
            QString::number(selectedIndex_), QString::number(sample),
            mode_ == Row ? QString::number(selectedIndex_) : QString::number(sample),
            mode_ == Row ? QString::number(sample) : QString::number(selectedIndex_), Number(profile_.at(index))});
        const auto bytes = (row.join(QLatin1Char(',')) + QStringLiteral("\r\n")).toUtf8();
        if (file.write(bytes) != bytes.size()) return Fail(error, file.errorString());
    }
    return file.commit() || Fail(error, file.errorString());
}

bool ProfileTool::exportGraph(const QString& path, QString* error) const
{
    const auto curves = exportCurves();
    const auto context = analysisContext();
    const auto label = mode_ == Row ? tr("Column") : tr("Row");
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("png")) return AnalysisExport::writeGraphPng(path, curves, label, QStringLiteral("cell"), context, error);
    if (suffix == QStringLiteral("svg")) return AnalysisExport::writeGraphSvg(path, curves, label, QStringLiteral("cell"), context, error);
    if (suffix == QStringLiteral("pdf")) return AnalysisExport::writeGraphPdf(path, curves, label, QStringLiteral("cell"), context, error);
    return Fail(error, tr("Choose a PNG, SVG, or PDF graph filename."));
}

void ProfileTool::chooseExport(const QString& format)
{
    const auto path = QFileDialog::getSaveFileName(this, tr("Export displayed profile"),
        QStringLiteral("profile.") + format, format.toUpper() + QStringLiteral(" (*.") + format + QLatin1Char(')'));
    if (path.isEmpty()) return;
    QString error;
    const bool success = format == QStringLiteral("csv") ? exportCsv(path, &error) : exportGraph(path, &error);
    if (!success) QMessageBox::warning(this, tr("Profile export failed"), error);
}

void ProfileTool::selectRow(int row)
{
    mode_ = Row;
    modeCombo_->setCurrentIndex(0);
    indexSpin_->setValue(row);
    extractProfile();
}

void ProfileTool::selectColumn(int col)
{
    mode_ = Column;
    modeCombo_->setCurrentIndex(1);
    indexSpin_->setValue(col);
    extractProfile();
}

void ProfileTool::extractProfile()
{
    profile_.clear();
    const bool useFrame = varCombo_->currentIndex() == 1;
    const int rows = useFrame ? frameRows_ : (grid_ ? grid_->rows() : 0);
    const int cols = useFrame ? frameCols_ : (grid_ ? grid_->cols() : 0);
    const int indexCount = mode_ == Row ? rows : cols;
    {
        const QSignalBlocker blocker(indexSpin_);
        indexSpin_->setMaximum(std::max(0, indexCount - 1));
        selectedIndex_ = indexSpin_->value();
        indexSpin_->setEnabled(indexCount > 0);
    }

    if (mode_ == Row) {
        int row = selectedIndex_;
        if (useFrame && row >= 0 && row < frameRows_) {
            for (int c = 0; c < cols; ++c)
                profile_.push_back(frameData_[static_cast<size_t>(row) * cols + c]);
        } else if (!useFrame && grid_ && row >= 0 && row < grid_->rows()) {
            for (int c = 0; c < grid_->cols(); ++c)
                profile_.push_back(grid_->value(row, c));
        }
    } else {
        int col = selectedIndex_;
        if (useFrame && col >= 0 && col < frameCols_) {
            for (int r = 0; r < rows; ++r)
                profile_.push_back(frameData_[static_cast<size_t>(r) * frameCols_ + col]);
        } else if (!useFrame && grid_ && col >= 0 && col < grid_->cols()) {
            for (int r = 0; r < grid_->rows(); ++r)
                profile_.push_back(grid_->value(r, col));
        }
    }

    if (!profile_.empty()) {
        profileMin_ = *std::min_element(profile_.begin(), profile_.end());
        profileMax_ = *std::max_element(profile_.begin(), profile_.end());
    } else {
        profileMin_ = 0;
        profileMax_ = 0;
    }

    const QString context = useFrame ? resultContext_ : tr("Bathymetry");
    const QString units = useFrame ? resultUnits_ : QStringLiteral("m");
    exportButton_->setEnabled(!profile_.empty());
    infoLabel_->setText(tr("%1 | %2 %3: %4 points, range [%5, %6] %7")
                            .arg(context.isEmpty() ? tr("Selected result unavailable") : context)
                            .arg(mode_ == Row ? tr("Row") : tr("Col"))
                            .arg(selectedIndex_)
                            .arg(profile_.size())
                            .arg(profileMin_, 0, 'f', 2)
                            .arg(profileMax_, 0, 'f', 2)
                            .arg(units));
    update();
}

void ProfileTool::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), Qt::white);

    int margin = 40;
    const int chartTop = std::max(margin + 30, infoLabel_->geometry().bottom() + 20);
    QRect chartRect = rect().adjusted(margin, chartTop, -margin, -margin);
    if (chartRect.width() < 20 || chartRect.height() < 20 || profile_.empty())
        return;

    double range = profileMax_ - profileMin_;
    if (range < 1e-12) range = 1.0;

    // Axes
    p.setPen(Qt::black);
    p.drawLine(chartRect.bottomLeft(), chartRect.bottomRight());
    p.drawLine(chartRect.bottomLeft(), chartRect.topLeft());

    // Y labels
    p.drawText(chartRect.topLeft() + QPoint(-35, 12), QString::number(profileMax_, 'f', 1));
    p.drawText(chartRect.bottomLeft() + QPoint(-35, 0), QString::number(profileMin_, 'f', 1));

    // Profile line
    p.setPen(QPen(QColor(0, 80, 180), 1.5));
    const double dx = profile_.size() > 1
        ? static_cast<double>(chartRect.width()) / static_cast<double>(profile_.size() - 1) : 0.0;

    QPainterPath path;
    for (size_t i = 0; i < profile_.size(); ++i) {
        double x = profile_.size() == 1 ? chartRect.center().x() : chartRect.left() + i * dx;
        double y = chartRect.bottom() - (profile_[i] - profileMin_) / range * chartRect.height();
        if (profile_.size() == 1)
            p.drawEllipse(QPointF(x, y), 3.0, 3.0);
        else if (i == 0)
            path.moveTo(x, y);
        else
            path.lineTo(x, y);
    }
    p.drawPath(path);
}
