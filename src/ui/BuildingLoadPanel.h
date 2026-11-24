#pragma once

#include "AnalysisExport.h"

#include <QWidget>
#include <memory>

class BuildingLoadSeries;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class BuildingResultMap;

// A result view: all identities, reference points and values come from the
// admitted run, independently of later edits to the project building catalog.
class BuildingLoadPanel final : public QWidget
{
    Q_OBJECT
public:
    explicit BuildingLoadPanel(QWidget* parent = nullptr);
    void setSeries(std::shared_ptr<const BuildingLoadSeries> series);
    std::shared_ptr<const BuildingLoadSeries> series() const { return series_; }
    QString selectedObjectId() const;
    bool selectObject(const QString& id);
    qsizetype selectedSampleIndex() const;
    bool selectSampleIndex(qsizetype index);
    BuildingResultMap* resultMap() const { return map_; }
    const QVector<AnalysisCurve>& forceCurves() const { return forceCurves_; }
    const QVector<AnalysisCurve>& momentCurves() const { return momentCurves_; }
    bool exportCsv(const QString& path, QString* error = nullptr) const;
    bool exportGraph(const QString& path, bool moments, QString* error = nullptr) const;

signals:
    void objectSelectionChanged(const QString& id);
    void sampleSelectionChanged(qsizetype index, double timeSeconds);

private:
    void updateSelection();
    void updateSample();
    void chooseCsv();
    void chooseGraph(bool moments);
    AnalysisContext context(bool moments) const;

    std::shared_ptr<const BuildingLoadSeries> series_;
    QComboBox* objects_ = nullptr;
    BuildingResultMap* map_ = nullptr;
    QComboBox* component_ = nullptr;
    QWidget* sampleControls_ = nullptr;
    QSpinBox* sample_ = nullptr;
    QLabel* sampleValues_ = nullptr;
    QLabel* mapProvenance_ = nullptr;
    QLabel* metadata_ = nullptr;
    QLabel* forces_ = nullptr;
    QLabel* moments_ = nullptr;
    QLabel* status_ = nullptr;
    QVector<QPushButton*> exports_;
    QVector<AnalysisCurve> forceCurves_;
    QVector<AnalysisCurve> momentCurves_;
};
