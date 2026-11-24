#pragma once

#include "model/NativeResultAnalysis.h"
#include "model/ProjectMountLease.h"
#include <QPointer>
#include <QWidget>
#include <atomic>
#include <functional>

class ResultDataset;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
template<class T> class QFutureWatcher;

// Coordinates are the recorded native mesh coordinates, independent of the
// raster-profile tool's row/column coordinates. Package admission, analysis,
// preview and streaming exports execute in a cancellable worker.
class NativeAnalysisPanel final : public QWidget
{
    Q_OBJECT
public:
    explicit NativeAnalysisPanel(QWidget* parent = nullptr);
    ~NativeAnalysisPanel() override;
    void setSource(ResultDataset* source);
    ResultDataset* sourceDataset() const;
    void setBeforeCalculate(std::function<bool(QString*)> callback) { beforeCalculate_ = std::move(callback); }
    bool isBusy() const { return busy_; }
    QString statusText() const;
    std::shared_ptr<const NativeAnalysisSamples> result() const { return result_; }
    bool calculate(QString* error = nullptr);
    void cancel();
    // Starts an atomic background CSV or JSON export. Completion is signalled.
    bool exportAsync(const QString& path, QString* error = nullptr);
    QJsonObject recipe(QString* error = nullptr) const;
    // Restores authoring inputs only; never loads data or starts calculation.
    bool restoreRecipe(const QJsonObject& recipe, QString* error = nullptr);

signals:
    void analysisFinished(bool success, const QString& error);
    void exportFinished(bool success, const QString& path, const QString& error);
    void recipeEdited();
    void useActiveSourceRequested();

private:
    struct Job;
    void finish();
    void updateControls();
    void edited();
    void clearResult();
    void chooseExport();
    bool captureQuery(NativePointQuery& query, QString* error) const;
    bool capturePolyline(QVector<QPointF>& vertices, QString* error) const;

    QPointer<ResultDataset> source_;
    QMetaObject::Connection sourceDestroyed_;
    QString directory_, runId_, manifestSha256_;
    ProjectMountLeaseSet sourceLifetime_;
    QList<NativeResultField> fields_;
    QString restoredFieldId_;
    std::optional<quint64> restoredElementEpoch_;
    std::function<bool(QString*)> beforeCalculate_;
    QWidget* body_ = nullptr;
    QComboBox* operation_ = nullptr;
    QComboBox* field_ = nullptr;
    QComboBox* policy_ = nullptr;
    QLineEdit* x_ = nullptr;
    QLineEdit* y_ = nullptr;
    QLineEdit* element_ = nullptr;
    QPlainTextEdit* vertices_ = nullptr;
    QSpinBox* samples_ = nullptr;
    QLabel* sourceLabel_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* preview_ = nullptr;
    QTableWidget* table_ = nullptr;
    QPushButton* calculate_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* export_ = nullptr;
    QFutureWatcher<Job>* watcher_ = nullptr;
    std::shared_ptr<std::atomic_bool> cancelled_;
    std::shared_ptr<const NativeAnalysisSamples> result_;
    bool busy_ = false, restoring_ = false, cancellationRequested_ = false;
    quint64 generation_ = 0, jobGeneration_ = 0;
};
