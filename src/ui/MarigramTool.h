#pragma once

#include "model/MarigramSeries.h"

#include <QCache>
#include <QColor>
#include <QPointer>
#include <QWidget>

class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class Project;
template<class T> class QFutureWatcher;

struct MarigramMarker;

class MarigramTool final : public QWidget
{
    Q_OBJECT
public:
    explicit MarigramTool(QWidget* parent = nullptr);
    ~MarigramTool() override;
    void setProject(Project* project);
    void setSource(ResultDataset* dataset, const QString& id, const FrameData* frame,
                   const GridDataset* terrain);
    void resetSource();
    QString unavailableReason() const { return unavailable_; }
    void sample(QPointF scenePosition, bool append, const GridDataset* terrain);
    void cancel();
    QList<MarigramMarker> markers() const;
    bool exportCsv(const QString& path, QString* error = nullptr) const;
    bool exportPng(const QString& path, QString* error = nullptr) const;
    bool saveSelectedGauge(QString* error = nullptr);

signals:
    void openRequested();
    void markersChanged();
    void cancelRequested();

private:
    class Chart;
    struct Point {
        int row = 0, column = 0, number = 0;
        QColor color;
        MarigramSeries::Outcome data;
        bool showRecorded = false;
        bool gaugePlacementAllowed = false;
    };
    void accept(int row, int column, bool placementAllowed, const MarigramSeries::Outcome& outcome);
    void rebuildLegend();
    void updateChart();
    void updateButtons();
    void removeSelected();
    QString pointLabel(const Point& point, bool recorded) const;
    QString packageName() const;
    void exportDialog(bool png);

    QPointer<Project> project_;
    QPointer<ResultDataset> dataset_;
    QString id_, unavailable_;
    quint64 generation_ = 0;
    std::shared_ptr<const MarigramSeries::Source> source_;
    QCache<QString, MarigramSeries::Outcome> cache_{200000};
    QFutureWatcher<MarigramSeries::Outcome>* pending_ = nullptr;
    QList<Point> points_;
    int nextNumber_ = 1;
    Chart* chart_ = nullptr;
    QListWidget* legend_ = nullptr;
    QLabel* status_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QPushButton* remove_ = nullptr;
    QPushButton* saveGauge_ = nullptr;
    QPushButton* csv_ = nullptr;
    QPushButton* png_ = nullptr;
};
