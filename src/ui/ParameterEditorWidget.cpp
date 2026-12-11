#include "ParameterEditorWidget.h"
#include "DecimalSpinBox.h"
#include "PropertyGrid.h"
#include "model/ParameterSet.h"
#include "model/GridDataset.h"

#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QComboBox>
#include <QLabel>
#include <QTableWidget>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>

ParameterEditorWidget::ParameterEditorWidget(ParameterSet* parameters, QWidget* parent)
    : QWidget(parent),
      params_(parameters ? parameters : new ParameterSet(this))
{
    setupUI();
    syncUIFromModel();

    connect(params_, &ParameterSet::parameterChanged,
            this, &ParameterEditorWidget::updateCFLIndicator);
    connect(params_, &ParameterSet::parameterChanged,
            this, &ParameterEditorWidget::syncUIFromModel);
}

void ParameterEditorWidget::setupUI()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    setupSimulationGroup();
    setupGridGroup();
    setupBathymetryGroup();
    setupCFLIndicator();
    setupSourcesGroup();

    // A property grid like PetroGM's: categories of name | value rows. The
    // sources are a collection, edited as a table in their own category.
    auto* grid = new PropertyGrid(this);
    grid->setObjectName(QStringLiteral("parameterPropertyGrid"));
    grid->setColumnWidth(0, 160);

    QTreeWidgetItem* simulation = grid->addCategory(tr("Simulation"));
    grid->addRow(simulation, tr("delta_t"), deltaTSpin_, tr("Time step of the solver, seconds"));
    grid->addRow(simulation, tr("Timesteps"), timestepsSpin_);
    grid->addRow(simulation, tr("Threads"), numThreadsSpin_);
    grid->addRow(simulation, tr("Subgrids"), numSubgridsSpin_);
    grid->addRow(simulation, tr("Boundary exchange"), boundaryExchangeCombo_);
    grid->addRow(simulation, tr("Hat boundary exchange"), hatBoundaryExchangeCombo_);

    QTreeWidgetItem* gridCategory = grid->addCategory(tr("Grid"));
    grid->addRow(gridCategory, tr("Coordinate system"), coordSystemCombo_);
    grid->addRow(gridCategory, tr("delta_x type"), deltaXTypeCombo_);
    grid->addRow(gridCategory, tr("delta_x step"), deltaXStepSpin_);
    grid->addRow(gridCategory, tr("delta_y type"), deltaYTypeCombo_);
    grid->addRow(gridCategory, tr("delta_y step"), deltaYStepSpin_);

    QTreeWidgetItem* bathymetry = grid->addCategory(tr("Bathymetry"));
    grid->addRow(bathymetry, tr("Generation type"), bathGenTypeCombo_);
    grid->addRow(bathymetry, tr("Input type"), bathTypeCombo_);
    grid->addRow(bathymetry, tr("Min depth"), minDepthSpin_, tr("Cells shallower than this are not calculated"));

    QTreeWidgetItem* cfl = grid->addCategory(tr("CFL estimate (advisory)"));
    grid->addRow(cfl, tr("Max depth"), maxDepthSpin_);
    grid->addRow(cfl, tr("CFL number"), cflLabel_);
    grid->addSpanningRow(cfl, depthSourceLabel_);
    auto* cflNotice = new QLabel(tr(
        "This still-water estimate does not approve a calculation. "
        "The solver checks the effective grid, flow and numerical scheme."));
    cflNotice->setWordWrap(true);
    grid->addSpanningRow(cfl, cflNotice);

    QTreeWidgetItem* sources = grid->addCategory(tr("Sources"));
    auto* sourceEditor = new QWidget;
    auto* sourceLayout = new QVBoxLayout(sourceEditor);
    sourceLayout->setContentsMargins(0, 2, 0, 2);
    sourceTable_->setMinimumHeight(110);
    sourceLayout->addWidget(sourceTable_);
    sourceLayout->addWidget(sourceValidationLabel_);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(addSourceBtn_);
    buttons->addWidget(removeSourceBtn_);
    buttons->addStretch();
    sourceLayout->addLayout(buttons);
    grid->addSpanningRow(sources, sourceEditor);

    grid->expandAll();
    mainLayout->addWidget(grid);
}

void ParameterEditorWidget::setupSimulationGroup()
{
    deltaTSpin_ = new DecimalSpinBox;
    deltaTSpin_->setRange(0.001, 1000.0);
    deltaTSpin_->setDecimals(4);
    deltaTSpin_->setSuffix(tr(" s"));
    connect(deltaTSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, [this](double v) { params_->setDeltaT(v); });

    timestepsSpin_ = new QSpinBox;
    timestepsSpin_->setRange(1, 1000000);
    connect(timestepsSpin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, [this](int v) { params_->setTimesteps(v); });

    numThreadsSpin_ = new QSpinBox;
    numThreadsSpin_->setRange(1, 256);
    connect(numThreadsSpin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, [this](int v) { params_->setNumThreads(v); });

    numSubgridsSpin_ = new QSpinBox;
    numSubgridsSpin_->setRange(1, 256);
    connect(numSubgridsSpin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, [this](int v) { params_->setNumSubgrids(v); });

    boundaryExchangeCombo_ = new QComboBox;
    boundaryExchangeCombo_->addItem(tr("0 - Free wave exit"), 0);
    boundaryExchangeCombo_->addItem(tr("1 - Reflection"), 1);
    boundaryExchangeCombo_->addItem(tr("2 - Periodic"), 2);
    boundaryExchangeCombo_->addItem(tr("3 - Sponge layer"), 3);
    connect(boundaryExchangeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int idx) {
                params_->setBoundaryExchangeType(
                    boundaryExchangeCombo_->itemData(idx).toInt());
            });

    hatBoundaryExchangeCombo_ = new QComboBox;
    hatBoundaryExchangeCombo_->addItem(tr("0 - Free wave exit"), 0);
    hatBoundaryExchangeCombo_->addItem(tr("1 - Reflection"), 1);
    hatBoundaryExchangeCombo_->addItem(tr("2 - Periodic"), 2);
    hatBoundaryExchangeCombo_->addItem(tr("3 - Sponge layer"), 3);
    connect(hatBoundaryExchangeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int idx) {
                params_->setHatBoundaryExchangeType(
                    hatBoundaryExchangeCombo_->itemData(idx).toInt());
            });
}

void ParameterEditorWidget::setupGridGroup()
{
    deltaXTypeCombo_ = new QComboBox;
    deltaXTypeCombo_->setObjectName(QStringLiteral("deltaXTypeCombo"));
    deltaXTypeCombo_->addItem(tr("0 - Uniform"), 0);
    deltaXTypeCombo_->addItem(tr("1 - Variable"), 1);
    connect(deltaXTypeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int idx) {
                params_->setDeltaXType(deltaXTypeCombo_->itemData(idx).toInt());
            });

    deltaXStepSpin_ = new DecimalSpinBox;
    deltaXStepSpin_->setDecimals(12);
    deltaXStepSpin_->setRange(0.0, 1e7);
    deltaXStepSpin_->setSuffix(tr(" m"));
    connect(deltaXStepSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, [this](double v) { params_->setDeltaXStep(v); });

    deltaYTypeCombo_ = new QComboBox;
    deltaYTypeCombo_->setObjectName(QStringLiteral("deltaYTypeCombo"));
    deltaYTypeCombo_->addItem(tr("0 - Uniform"), 0);
    deltaYTypeCombo_->addItem(tr("1 - Variable"), 1);
    connect(deltaYTypeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int idx) {
                params_->setDeltaYType(deltaYTypeCombo_->itemData(idx).toInt());
            });

    deltaYStepSpin_ = new DecimalSpinBox;
    deltaYStepSpin_->setDecimals(12);
    deltaYStepSpin_->setRange(0.0, 1e7);
    deltaYStepSpin_->setSuffix(tr(" m"));
    connect(deltaYStepSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, [this](double v) { params_->setDeltaYStep(v); });

    coordSystemCombo_ = new QComboBox;
    coordSystemCombo_->addItem(tr("Cartesian"), static_cast<int>(CoordSystem::Cartesian));
    coordSystemCombo_->addItem(tr("Spherical"), static_cast<int>(CoordSystem::Spherical));
    connect(coordSystemCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int idx) {
                params_->setCoordSystem(
                    static_cast<CoordSystem>(coordSystemCombo_->itemData(idx).toInt()));
            });
}

void ParameterEditorWidget::setupBathymetryGroup()
{
    bathGenTypeCombo_ = new QComboBox;
    bathGenTypeCombo_->addItem(tr("0 - Flat bottom"), 0);
    bathGenTypeCombo_->addItem(tr("1 - From file"), 1);
    connect(bathGenTypeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int idx) {
                params_->setInputBathymetryGenerationType(
                    bathGenTypeCombo_->itemData(idx).toInt());
            });

    bathTypeCombo_ = new QComboBox;
    bathTypeCombo_->addItem(tr("0 - Z format"), 0);
    bathTypeCombo_->addItem(tr("1 - ASC format"), 1);
    connect(bathTypeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int idx) {
                params_->setInputBathymetryType(
                    bathTypeCombo_->itemData(idx).toInt());
            });

    minDepthSpin_ = new DecimalSpinBox;
    minDepthSpin_->setRange(0.0, 10000.0);
    minDepthSpin_->setDecimals(2);
    minDepthSpin_->setSuffix(tr(" m"));
    connect(minDepthSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, [this](double v) { params_->setMinimumDepthToCalculate(v); });
}

void ParameterEditorWidget::setupSourcesGroup()
{
    sourceTable_ = new QTableWidget(0, 7);
    sourceTable_->setObjectName(QStringLiteral("sourceTable"));
    sourceTable_->setHorizontalHeaderLabels(
        {tr("Name"), tr("Type"), tr("Center X"), tr("Center Y"),
         tr("Radius 1"), tr("Radius 2"), tr("Angle (deg)")});
    sourceTable_->setToolTip(tr(
        "Type 0: ellipsoid. Centers and radii use the source coordinates of "
        "the imported scenario; angle is in degrees. Radii must be positive."));
    sourceTable_->horizontalHeader()->setStretchLastSection(true);
    sourceTable_->setSelectionBehavior(QTableWidget::SelectRows);
    sourceTable_->setSelectionMode(QTableWidget::SingleSelection);

    sourceValidationLabel_ = new QLabel;
    sourceValidationLabel_->setObjectName(QStringLiteral("sourceValidationMessage"));
    sourceValidationLabel_->setWordWrap(true);
    sourceValidationLabel_->setStyleSheet(QStringLiteral("color: #b00020;"));
    sourceValidationLabel_->hide();

    // Sync inline edits back to model
    connect(sourceTable_, &QTableWidget::cellChanged,
            this, &ParameterEditorWidget::onSourceCellChanged);

    addSourceBtn_ = new QPushButton(tr("Add Source"));
    connect(addSourceBtn_, &QPushButton::clicked, this, &ParameterEditorWidget::addSource);

    removeSourceBtn_ = new QPushButton(tr("Remove Source"));
    connect(removeSourceBtn_, &QPushButton::clicked, this, &ParameterEditorWidget::removeSelectedSource);
}

void ParameterEditorWidget::setupCFLIndicator()
{
    maxDepthSpin_ = new DecimalSpinBox;
    maxDepthSpin_->setObjectName(QStringLiteral("cflDepthSpin"));
    maxDepthSpin_->setRange(1.0, 20000.0);
    maxDepthSpin_->setDecimals(1);
    maxDepthSpin_->setValue(4000.0);
    maxDepthSpin_->setSuffix(tr(" m"));
    connect(maxDepthSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, [this](double) { updateCFLIndicator(); });

    cflLabel_ = new QLabel;
    cflLabel_->setObjectName(QStringLiteral("cflEstimateLabel"));
    cflLabel_->setWordWrap(true);
    cflLabel_->setMinimumWidth(200);
    depthSourceLabel_ = new QLabel;
    depthSourceLabel_->setWordWrap(true);
    updateCFLIndicator();
}

void ParameterEditorWidget::setGridDataset(GridDataset* grid)
{
    if (grid_ != grid) {
        if (grid_) disconnect(grid_, nullptr, this, nullptr);
        grid_ = grid;
        if (grid_) {
            connect(grid_, &GridDataset::dataLoaded,
                    this, &ParameterEditorWidget::updateCFLIndicator);
        }
    }
    updateCFLIndicator();
}

void ParameterEditorWidget::syncUIFromModel()
{
    // Block signals while syncing to avoid feedback loops
    const QSignalBlocker b1(deltaTSpin_);
    const QSignalBlocker b2(timestepsSpin_);
    const QSignalBlocker b3(numThreadsSpin_);
    const QSignalBlocker b4(numSubgridsSpin_);
    const QSignalBlocker b5(boundaryExchangeCombo_);
    const QSignalBlocker b6(hatBoundaryExchangeCombo_);
    const QSignalBlocker b7(deltaXTypeCombo_);
    const QSignalBlocker b8(deltaXStepSpin_);
    const QSignalBlocker b9(deltaYTypeCombo_);
    const QSignalBlocker b10(deltaYStepSpin_);
    const QSignalBlocker b11(coordSystemCombo_);
    const QSignalBlocker b12(bathGenTypeCombo_);
    const QSignalBlocker b13(bathTypeCombo_);
    const QSignalBlocker b14(minDepthSpin_);

    deltaTSpin_->setValue(params_->deltaT());
    timestepsSpin_->setValue(params_->timesteps());
    numThreadsSpin_->setValue(params_->numThreads());
    numSubgridsSpin_->setValue(params_->numSubgrids());

    // Preserve imported parameter variants not listed by this editor.
    const auto selectValue = [this](QComboBox* combo, int value) {
        int index = combo->findData(value);
        if (index < 0) {
            combo->addItem(tr("%1 - Imported value").arg(value), value);
            index = combo->count() - 1;
        }
        combo->setCurrentIndex(index);
    };
    selectValue(boundaryExchangeCombo_, params_->boundaryExchangeType());
    selectValue(hatBoundaryExchangeCombo_, params_->hatBoundaryExchangeType());

    selectValue(deltaXTypeCombo_, params_->deltaXType());
    deltaXStepSpin_->setValue(params_->deltaXStep());

    selectValue(deltaYTypeCombo_, params_->deltaYType());
    deltaYStepSpin_->setValue(params_->deltaYStep());

    int csIdx = coordSystemCombo_->findData(static_cast<int>(params_->coordSystem()));
    coordSystemCombo_->setCurrentIndex(csIdx >= 0 ? csIdx : 0);
    const bool spherical = params_->coordSystem() == CoordSystem::Spherical;
    for (auto* spin : {deltaXStepSpin_, deltaYStepSpin_}) {
        spin->setSuffix(spherical ? tr(" (legacy)") : tr(" m"));
        spin->setToolTip(spherical
            ? tr("The spherical solver derives metric spacing from ASC "
                 "georeferencing. These legacy values are retained for export.")
            : tr("Cartesian grid spacing in metres."));
    }

    int bgIdx = bathGenTypeCombo_->findData(params_->inputBathymetryGenerationType());
    bathGenTypeCombo_->setCurrentIndex(bgIdx >= 0 ? bgIdx : 0);

    int btIdx = bathTypeCombo_->findData(params_->inputBathymetryType());
    bathTypeCombo_->setCurrentIndex(btIdx >= 0 ? btIdx : 0);

    minDepthSpin_->setValue(params_->minimumDepthToCalculate());

    updateSourceTable();
    updateCFLIndicator();
}

void ParameterEditorWidget::updateCFLIndicator()
{
    const bool loaded = grid_ && grid_->isLoaded();
    const double maxDepth = loaded ? grid_->maxValue() : maxDepthSpin_->value();
    maxDepthSpin_->setReadOnly(loaded);
    maxDepthSpin_->setButtonSymbols(loaded ? QAbstractSpinBox::NoButtons
                                         : QAbstractSpinBox::UpDownArrows);
    depthSourceLabel_->setText(loaded
        ? tr("Depth from loaded bathymetry (positive water depth, metres).")
        : tr("No bathymetry loaded: depth is a manual assumption."));
    if (loaded && std::isfinite(maxDepth) && maxDepth > 0.0) {
        const QSignalBlocker blocker(maxDepthSpin_);
        maxDepthSpin_->setMinimum(0.0);
        maxDepthSpin_->setMaximum(std::max(20000.0, maxDepth));
        maxDepthSpin_->setValue(maxDepth);
    } else if (loaded) {
        const QSignalBlocker blocker(maxDepthSpin_);
        maxDepthSpin_->setMinimum(0.0);
        maxDepthSpin_->setValue(0.0);
    }

    const bool spherical = params_->coordSystem() == CoordSystem::Spherical;
    QString unavailable;
    if (spherical && !(loaded && grid_->isGeoreferenced() && grid_->cellSize() > 0.0)) {
        unavailable = tr("Spherical spacing comes from the georeferenced bathymetry; load it.");
    } else if (!spherical && (params_->deltaXType() != 0 || params_->deltaYType() != 0)) {
        unavailable = tr("Variable grid spacing requires solver validation.");
    } else if (!std::isfinite(maxDepth) || maxDepth <= 0.0) {
        unavailable = tr("No finite positive water depth is available.");
    } else if (!spherical && (params_->deltaXStep() <= 0.0 || params_->deltaYStep() <= 0.0)) {
        unavailable = tr("Positive Cartesian grid spacing is required.");
    }
    if (!unavailable.isEmpty()) {
        cflLabel_->setText(tr("Unavailable: %1").arg(unavailable));
        cflLabel_->setStyleSheet(QString());
        return;
    }

    double cfl = params_->computeCFL(maxDepth);
    if (spherical) {
        // Metric steps of the lon/lat raster: dy = R*dphi, dx = R*cos(phi)*dlambda,
        // the narrowest cell at the latitude farthest from the equator.
        constexpr double EarthRadius = 6371000.0;
        constexpr double Degree = 3.14159265358979323846 / 180.0;
        const double step = grid_->cellSize() * Degree;
        const double south = grid_->yllCorner();
        const double north = south + grid_->rows() * grid_->cellSize();
        const double extremeLatitude = std::min(89.0, std::max(std::abs(south), std::abs(north)));
        const double dy = EarthRadius * step;
        const double dx = EarthRadius * std::cos(extremeLatitude * Degree) * step;
        cfl = params_->deltaT() * std::sqrt(9.81 * maxDepth) * (1.0 / dx + 1.0 / dy);
    }
    if (!std::isfinite(cfl)) {
        cflLabel_->setText(tr("Unavailable: non-finite estimate."));
        cflLabel_->setStyleSheet(QString());
        return;
    }
    cflLabel_->setText(QString::number(cfl, 'f', 4) +
        (cfl < 1.0 ? tr("  (estimate)") : tr("  (estimate at or above 1)")));
    cflLabel_->setStyleSheet(cfl < 1.0 ? QString()
        : QStringLiteral("color: #a05000; font-weight: bold;"));
}

void ParameterEditorWidget::updateSourceTable()
{
    const QSignalBlocker blocker(sourceTable_);
    const auto& sources = params_->sources();
    sourceTable_->setRowCount(static_cast<int>(sources.size()));

    for (int i = 0; i < static_cast<int>(sources.size()); ++i) {
        const auto& s = sources[i];
        sourceTable_->setItem(i, 0, new QTableWidgetItem(s.name));
        sourceTable_->setItem(i, 1, new QTableWidgetItem(QString::number(s.type)));
        sourceTable_->setItem(i, 2, new QTableWidgetItem(QString::number(s.centerX, 'g', 17)));
        sourceTable_->setItem(i, 3, new QTableWidgetItem(QString::number(s.centerY, 'g', 17)));
        sourceTable_->setItem(i, 4, new QTableWidgetItem(QString::number(s.radius1, 'g', 17)));
        sourceTable_->setItem(i, 5, new QTableWidgetItem(QString::number(s.radius2, 'g', 17)));
        sourceTable_->setItem(i, 6, new QTableWidgetItem(QString::number(s.angle, 'g', 17)));
    }
}

void ParameterEditorWidget::onSourceCellChanged(int row, int column)
{
    if (row < 0 || row >= static_cast<int>(params_->sources().size()) ||
        column < 0 || column >= sourceTable_->columnCount() ||
        !sourceTable_->item(row, column))
        return;

    auto sources = params_->sources();
    auto& s = sources[row];
    const QString text = sourceTable_->item(row, column)->text().trimmed();
    bool converted = true;

    switch (column) {
        case 0: s.name = text; break;
        case 1: s.type = text.toInt(&converted); break;
        case 2: s.centerX = text.toDouble(&converted); break;
        case 3: s.centerY = text.toDouble(&converted); break;
        case 4: s.radius1 = text.toDouble(&converted); break;
        case 5: s.radius2 = text.toDouble(&converted); break;
        case 6: s.angle = text.toDouble(&converted); break;
    }

    QString error;
    if (!converted) {
        error = tr("Enter a complete number; use a dot as the decimal separator.");
    } else if (!ParameterSet::validateSource(s, &error) && error.isEmpty()) {
        error = tr("The source parameters are invalid.");
    }
    if (!error.isEmpty()) {
        updateSourceTable();
        sourceTable_->setCurrentCell(row, column);
        {
            const QSignalBlocker blocker(sourceTable_);
            sourceTable_->item(row, column)->setToolTip(error);
        }
        sourceValidationLabel_->setText(tr("Source %1, %2: %3 Previous value restored.")
            .arg(row + 1).arg(sourceTable_->horizontalHeaderItem(column)->text(), error));
        sourceValidationLabel_->show();
        return;
    }

    sourceValidationLabel_->clear();
    sourceValidationLabel_->hide();
    params_->setSources(sources);
}

void ParameterEditorWidget::addSource()
{
    SourceParams s;
    s.name = tr("Source_%1").arg(params_->sources().size() + 1);
    s.type = 0;
    s.radius1 = 1.0;
    s.radius2 = 1.0;
    params_->addSource(s);
    updateSourceTable();
}

void ParameterEditorWidget::removeSelectedSource()
{
    int row = sourceTable_->currentRow();
    if (row >= 0) {
        params_->removeSource(row);
        updateSourceTable();
    }
}

bool ParameterEditorWidget::loadFromFile(const QString& path, QString* error)
{
    if (!params_->loadFromFile(path, error)) return false;
    sourceValidationLabel_->clear();
    sourceValidationLabel_->hide();
    syncUIFromModel();
    return true;
}

bool ParameterEditorWidget::saveToFile(const QString& path, QString* error)
{
    return params_->saveToFile(path, error);
}
