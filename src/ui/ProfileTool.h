#pragma once

#include "AnalysisExport.h"

#include <QWidget>
#include <vector>

class QComboBox;
class QSpinBox;
class QLabel;
class QToolButton;
class GridDataset;
class ResultDataset;

// Displays 1D cross-section profile along a row or column
class ProfileTool : public QWidget
{
    Q_OBJECT

public:
    explicit ProfileTool(QWidget* parent = nullptr);

    void setGridDataset(GridDataset* grid);

    // Set current frame data for dynamic profile
    void setFrameData(const std::vector<double>& values, int rows, int cols);
    void clearFrameData();
    void setResultContext(const QString& label, const QString& units);
    void setAnalysisContext(const AnalysisContext& context);
    AnalysisContext analysisContext() const;
    bool exportCsv(const QString& path, QString* error = nullptr) const;
    bool exportGraph(const QString& path, QString* error = nullptr) const;
    QVector<AnalysisCurve> exportCurves() const;
    const std::vector<double>& profileValues() const { return profile_; }
    QString resultContext() const { return resultContext_; }

    // Select row or column
    void selectRow(int row);
    void selectColumn(int col);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void extractProfile();
    void chooseExport(const QString& format);

    enum Mode { Row, Column };

    GridDataset* grid_ = nullptr;
    std::vector<double> frameData_;
    int frameRows_ = 0;
    int frameCols_ = 0;
    QString resultContext_;
    QString resultUnits_;
    AnalysisContext analysisContext_;

    Mode mode_ = Row;
    int selectedIndex_ = 0;
    std::vector<double> profile_;
    double profileMin_ = 0.0;
    double profileMax_ = 0.0;

    QComboBox* modeCombo_ = nullptr;
    QSpinBox* indexSpin_ = nullptr;
    QComboBox* varCombo_ = nullptr;
    QLabel* infoLabel_ = nullptr;
    QToolButton* exportButton_ = nullptr;
};
