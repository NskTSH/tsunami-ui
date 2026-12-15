#pragma once

#include "AnalysisExport.h"

#include <QWidget>
#include <vector>
#include <QCheckBox>
#include <QPolygonF>
#include <optional>

class QDoubleSpinBox;
class QLabel;
class QToolButton;
class GridDataset;

// Displays a bar chart of max wave heights along a coastline region
class CoastHistogramTool : public QWidget
{
    Q_OBJECT

public:
    explicit CoastHistogramTool(QWidget* parent = nullptr);

    void setGridDataset(GridDataset* grid);
    // The isobath that separates the coast from the sea: cells shallower than
    // this are land. setMinDepth gives the default (the calculation's minimum
    // depth); a value typed into the panel (setIsobath) wins over it until the
    // user types the default back.
    void setMinDepth(double d);
    void setIsobath(double depth);
    double isobath() const { return minDepth_; }
    bool isobathOverridden() const { return minDepth_ != parameterDepth_; }
    void setResultContext(const QString& label, const QString& units, bool supported);
    QString resultContext() const { return resultContext_; }
    void setAnalysisContext(const AnalysisContext& context);
    AnalysisContext analysisContext() const;
    struct DisplayedSample {
        int displayIndex = 0;
        int row = 0;
        int column = 0;
        int componentId = 0;
        double value = 0.0;
        // Along the coast from the start of its stretch (km, or grid cells
        // when the reference has no metric distance: see distanceInKm).
        double distance = 0.0;
    };
    QVector<DisplayedSample> displayedSamples() const;
    // Where each stretch of coast starts and ends (scene coordinates) and its
    // length: the marks on the map that the X axis counts from.
    struct CoastEnd {
        int componentId = 0;
        QPointF start;
        QPointF end;
        double length = 0.0;
    };
    QVector<CoastEnd> coastEnds() const;
    bool distanceInKm() const { return distanceInKm_; }
    QString distanceText(double distance) const;
    // Every stretch is walked from its other end.
    void setReversed(bool reversed);
    bool reversed() const { return reversed_; }
    QVector<AnalysisCurve> exportCurves() const;
    bool exportCsv(const QString& path, QString* error = nullptr) const;
    bool exportGraph(const QString& path, QString* error = nullptr) const;

    // The legacy rectangle takes inclusive row/column indices. Polygon
    // vertices instead use scene coordinates, with cells centred at n + 0.5.
    void setRegion(int rowMin, int rowMax, int colMin, int colMax);
    void setRegion(const QRectF& rect);
    void setPolygon(const QPolygonF& polygon);
    const QPolygonF& polygon() const { return polygon_; }
    // A tabified dock can be obscured while its child widget remains visible.
    void setDockVisible(bool visible);
    bool outlineVisible() const { return dockVisible_.value_or(isVisible()); }
    void setCoordinateReference(const QString& crs, bool spherical);
    static bool containsCell(const QPolygonF& polygon, int row, int column);
    static QRect cellBounds(const QRectF& bounds, int rows, int columns);
    void setEtaMaxData(const std::vector<double>& etaMax, int rows, int cols);
    void updateEtaMaxData();

    void setGlobalMaxEta(double maxEta, int selectionId);
    int currentSelectionId() const;

    // Forgets a scale measured over a result set that is no longer loaded, and
    // invalidates any scan still reporting against it.
    void resetScaleAuthority();

    void clearRegion();
    void clearEtaMaxData();
    bool hasRegion() const;

    void recompute();

signals:
    void regionSelected(int rowMin, int rowMax, int colMin, int colMax);
    void coastlineCellsCalculated(const QVector<QPointF>& cells);
    void showCoastlineChanged(bool visible);
    void coastlineLabelsReady(const QMap<int, QPointF>& labels);
    void outlineChanged();
    // The stretches were walked anew (their ends moved).
    void coastEndsChanged();
    // The bar under the pointer (valid = false: none), its cell centre in
    // scene coordinates and a description.
    void sampleHovered(bool valid, const QPointF& scenePoint, const QString& text);

private slots:
    void onShowCoastlineToggled(bool state);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    struct CoastNode {
        int row, col;
        double etaMax;
        int componentId = -1;
        bool isSeparator = false;
        double distance = 0.0;
    };

    std::vector<CoastNode> findCoastNodes();
    std::vector<CoastNode> orderCoastNodes(const std::vector<CoastNode> &nodes);
    void updateInfoLabel();
    void chooseExport(const QString& format);
    void setHovered(int index);
    void applyIsobath(double depth);
    void updateIsobathTip();

    int droppedComponentCount_ = 0;
    int displayedNodeCount_ = 0;
    double coastLengthCells_ = 0.0;
    std::optional<double> coastLengthKm_;
    bool distanceInKm_ = false;
    bool reversed_ = false;
    int hoveredIndex_ = -1;
    QRectF chartRect_;
    double barWidth_ = 0.0;
    QToolButton* reverseButton_ = nullptr;
    QDoubleSpinBox* isobathSpin_ = nullptr;
    double parameterDepth_ = 7.0;
    QString horizontalCrs_;
    bool spherical_ = false;
    std::optional<bool> dockVisible_;
    QString resultContext_;
    QString resultUnits_ = QStringLiteral("m");
    AnalysisContext analysisContext_;
    bool resultSupported_ = true;
    double globalMaxEta_ = 0;
    int selectionId_ = 0;

    // Set once the background scan over every frame has reported a max for the
    // current selection. Until then the scale tracks the frames seen so far and
    // only ever grows, so bars never rescale downwards mid-animation.
    bool globalMaxFromScan_ = false;

    // True once a coast pass has run against the samples currently held. Dropped
    // by setEtaMaxData when the sample shape changes and by setMinDepth, the two
    // things that can change what the pass would find. Without it the region is
    // rescanned on every animation frame.
    bool coastNodesComputed_ = false;

    GridDataset* grid_ = nullptr;
    std::vector<double> etaMaxData_;
    int etaRows_ = 0;
    int etaCols_ = 0;
    double minDepth_ = 7.0;

    QPolygonF polygon_;

    std::vector<CoastNode> coastNodes_;
    QLabel* infoLabel_ = nullptr;
    QToolButton* exportButton_ = nullptr;

    QCheckBox* showCoastlineCheckBox_ = nullptr;
};
