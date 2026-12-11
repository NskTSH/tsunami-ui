#pragma once

#include "AnalysisExport.h"

#include <QWidget>
#include <vector>
#include <QCheckBox>
#include <QPolygonF>
#include <optional>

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
    void setMinDepth(double d);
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
    };
    QVector<DisplayedSample> displayedSamples() const;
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

private slots:
    void onShowCoastlineToggled(bool state);

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    struct CoastNode {
        int row, col;
        double etaMax;
        int componentId = -1;
        bool isSeparator = false;
    };

    std::vector<CoastNode> findCoastNodes();
    std::vector<CoastNode> orderCoastNodes(const std::vector<CoastNode> &nodes);
    void updateInfoLabel();
    void chooseExport(const QString& format);

    int droppedComponentCount_ = 0;
    int displayedNodeCount_ = 0;
    double coastLengthCells_ = 0.0;
    std::optional<double> coastLengthKm_;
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
