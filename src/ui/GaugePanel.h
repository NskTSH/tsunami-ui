#pragma once

#include "model/GaugeDefinition.h"
#include "model/GaugeSeries.h"
#include "model/ProjectMountLease.h"

#include <QWidget>
#include <QFuture>
#include <QHash>

#include <atomic>
#include <memory>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTableWidget;
class GaugeChart;

class GaugePanel : public QWidget
{
    Q_OBJECT
public:
    explicit GaugePanel(QWidget* parent = nullptr);
    ~GaugePanel() override;
    QList<GaugeDefinition> points() const { return points_; }
    bool setPoints(const QList<GaugeDefinition>& points, QString* error = nullptr);
    bool addPoint(double x, double y, QString* error = nullptr);
    quint64 sampleIntervalSteps() const { return sampleIntervalSteps_; }
    void setSampleIntervalSteps(quint64 interval);
    void setSeries(const GaugeSeries& series);
    void clearSeries(const QString& message = {});
    void loadRunPackage(const QString& path, const QString& expectedRunId,
                        const QString& expectedManifestSha256 = {});
    bool isSeriesLoading() const { return seriesLoading_; }
    const GaugeSeries& series() const { return series_; }
    QStringList selectedGaugeIds() const;
    void setSelectedGaugeIds(const QStringList& ids);
    bool exportSelectedCsv(const QString& path, QString* error = nullptr) const;

signals:
    void pointsChanged();
    void sampleIntervalChanged(quint64 interval);
    void pointPlacementRequested();
    void seriesLoadFinished(bool success, const QString& error);

private:
    void rebuildPoints();
    void editPoint(int row, int column);
    void refreshChart();
    void showError(const QString& error);
    void invalidateSeriesLoad();

    struct LoadOutcome {
        GaugeSeries series;
        QString error;
        bool success = false;
    };

    QList<GaugeDefinition> points_;
    quint64 sampleIntervalSteps_ = 1;
    GaugeSeries series_;
    QTableWidget* pointsTable_ = nullptr;
    QLineEdit* intervalEdit_ = nullptr;
    QListWidget* traces_ = nullptr;
    QLabel* context_ = nullptr;
    QLabel* error_ = nullptr;
    QPushButton* exportSeries_ = nullptr;
    GaugeChart* chart_ = nullptr;
    quint64 loadEpoch_ = 0;
    bool seriesLoading_ = false;
    QString selectedPackage_;
    QString selectedRunId_;
    QString selectedManifestSha256_;
    std::shared_ptr<std::atomic_bool> loadCancelled_;
    QHash<quint64, QFuture<LoadOutcome>> loads_;
};
