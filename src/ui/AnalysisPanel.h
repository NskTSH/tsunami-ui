#pragma once

#include "AnalysisExport.h"
#include "model/WorkspaceDocument.h"

#include <QHash>
#include <QPointer>
#include <QWidget>
#include <atomic>
#include <memory>
#include <utility>

class Project;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QSpinBox;
class QPushButton;
class QProcess;
class QTemporaryDir;
class QGraphicsScene;
class QTreeWidget;
class QResizeEvent;
class BuildingLoadPanel;
class NativeAnalysisPanel;
template<class T> class QFutureWatcher;

// Per-view analysis. Derived fields never replace the shared project datasets.
// A follows the active result by default; A/B selectors can choose another
// admitted project layer. Comparisons reverify both packages in a worker and
// require a matching bathymetry artifact plus explicit grid configuration.
class AnalysisPanel : public QWidget {
    Q_OBJECT
public:
    explicit AnalysisPanel(Project* project, const QString& viewId,
                           QWidget* parent = nullptr);
    ~AnalysisPanel() override;

    // The map window (view) whose result, profile and recipe the panel works on.
    // Pending recipe edits are committed to the previous view first; false
    // (and the panel stays) when they cannot be.
    QString viewId() const { return viewId_; }
    bool setViewId(const QString& viewId, QString* error = nullptr);

    void setActiveResult(ResultDataset* dataset, const QString& datasetId,
                         const std::shared_ptr<FrameData>& frame,
                         QGraphicsScene* scene, const QImage& = {});
    // Persisted vertices use sample coordinates: sample (r,c) is (c,r).
    // No CRS or physical-distance assumption is made.
    void setProfilePolyline(const QVector<QPointF>& points);
    QVector<QPointF> profilePolyline() const;
    const QVector<AnalysisCurve>& curves() const { return curves_; }
    std::shared_ptr<const FrameData> differenceFrame() const { return difference_; }
    QString statusText() const;
    bool isBusy() const;
    bool hasPendingRecipe() const { return recipeDirty_ || nativeRecipeDirty_; }
    bool commitPendingRecipe(QString* error = nullptr);
    void restoreRecipe();
    void resetRecipe();
    const AnalysisContext& analysisContext() const { return graphContext_; }
    const std::optional<ComparisonNorms>& comparisonNorms() const { return norms_; }
    bool exportComparisonReport(const QString& path, QString* error = nullptr) const;
    NativeAnalysisPanel* nativeAnalysisPanel() const { return nativeAnalysis_; }

    // Direct entry points are also used by headless interaction tests.
    bool calculateProfile(QString* error = nullptr);
    bool selectComparisonLayers(const QString& layerA, const QString& layerB);
    void compareSelected();
    void cancelWork();
    // Controlled, asynchronous entry for an existing admitted PNG sequence.
    // Does not own/delete the source directory. Requires a new destination;
    // reports completion separately from process startup. Used by UI/tests.
    bool exportVideoSequence(const QString& sequenceDirectory, const QString& destination,
                             const QString& ffmpegExecutable, QString* error = nullptr);

signals:
    void profilePolylineChanged(const QVector<QPointF>& points);
    void comparisonFinished(bool success, const QString& error);
    void videoExportFinished(bool success, const QString& destination, const QString& error);

protected:
    void resizeEvent(QResizeEvent* event) override;
    // A result field dragged from the object tree onto source A or B selects it.
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct JobResult;
    struct Source;
    void refreshSources();
    std::optional<Source> sourceForCombo(QComboBox* combo, QString* error);
    void finishComparison();
    void updatePreview();
    void updateRunDiagnostics();
    void exportGraph();
    void exportMap();
    void exportAnimation(bool video);
    void finishAnimation();
    void finishVideo(int code, int status);
    bool startVideoEncoder(const QString& sequenceDirectory, const QString& destination,
                           const QString& executable, QString* error);
    void setBusy(bool busy);
    bool captureRecipe(WorkspaceAnalysisRecipe& recipe, QString* error) const;
    void recipeEdited(bool commit);
    void applyRecipeSource(QComboBox* combo, const WorkspaceResultSelection& source, bool enabled, bool reference);
    bool commitPendingNativeRecipe(QString* error);
    void refreshNativeSource();

    QPointer<Project> project_;
    QString viewId_;
    // Per map: whether source A / B followed the active map result when left.
    QHash<QString, std::pair<bool, bool>> followsActive_;
    QPointer<ResultDataset> activeDataset_;
    QString activeDatasetId_;
    std::shared_ptr<FrameData> activeFrame_;
    QPointer<QGraphicsScene> activeScene_;
    AnalysisContext graphContext_;
    QVector<AnalysisCurve> curves_;
    std::shared_ptr<FrameData> difference_;
    std::vector<std::uint8_t> differenceMask_;
    std::shared_ptr<const FrameData> referenceFrame_;
    std::shared_ptr<const FrameData> profileFrame_;
    QString referenceRunId_;
    ProfileGridGeometry profileGeometry_;
    ProfileGridGeometry referenceProfileGeometry_;
    std::optional<ComparisonNorms> norms_;
    std::optional<WorkspaceAnalysisRecipe> loadedRecipe_;
    std::optional<WorkspaceNativeAnalysisRecipe> loadedNativeRecipe_;
    QList<QPointF> loadedPolyline_;
    bool recipeDirty_ = false, restoringRecipe_ = false;
    bool nativeRecipeDirty_ = false, nativeSourceOverride_ = false;
    QComboBox* sourceA_ = nullptr;
    QComboBox* sourceB_ = nullptr;
    QComboBox* interpolation_ = nullptr;
    QPlainTextEdit* vertices_ = nullptr;
    QSpinBox* samples_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* preview_ = nullptr;
    QTreeWidget* runDiagnostics_ = nullptr;
    BuildingLoadPanel* buildingLoads_ = nullptr;
    NativeAnalysisPanel* nativeAnalysis_ = nullptr;
    QPushButton* compare_ = nullptr;
    QPushButton* profile_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QVector<QPushButton*> exportButtons_;
    QFutureWatcher<JobResult>* comparisonWatcher_ = nullptr;
    QFutureWatcher<JobResult>* animationWatcher_ = nullptr;
    std::shared_ptr<std::atomic_bool> canceled_;
    QProcess* encoder_ = nullptr;
    std::unique_ptr<QTemporaryDir> videoDirectory_;
    QString videoDestination_;
    QString videoTemporaryPath_;
    QString encoderConcatPath_;
    QString encoderPath_;
    QByteArray encoderTail_;
    bool busy_ = false;
    quint64 activeGeneration_ = 0;
    quint64 jobGeneration_ = 0;
};
