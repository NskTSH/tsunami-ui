#pragma once

#include "model/ModelDraft.h"
#include <functional>
#include <optional>

#include "model/PreparedDomain.h"
#include "model/LocalDomainPreparation.h"
#include "model/RasterSource.h"

#include <QFuture>
#include <QPointer>
#include <QSharedPointer>
#include <QStringList>
#include <QWidget>

#include <atomic>
#include <memory>
#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class AsyncDomainPreparation;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTimer;
class QTreeWidgetItem;
class QTemporaryFile;
class DomainFormNote;
class DomainGeometryPreview;
class DomainHierarchyEditor;
class Project;
class PreparedDomainInspector;
class QtThreadRetirementGroup;

// Preparation and manifest admission run locally on workers. Solver libraries
// are required only for a subsequent numerical run, never for building data.
class DomainBuilderWidget : public QWidget
{
    Q_OBJECT
public:
    explicit DomainBuilderWidget(QWidget* parent = nullptr);
    ~DomainBuilderWidget() override;
    void setToolPath(const QString& path);
    void setInputPath(const QString& path);
    void setApplicationOwnedOutput(bool enabled);
    bool isBusy() const { return busy_; }
    void cancelWork();
    // Returns whether asynchronous admission started. workFinished reports its
    // completion; the status label distinguishes admission failure/cancellation.
    bool openPreparedDomain(const QString& path, QString* error = nullptr);
    bool saveRunupScenario(const QString& path, QString* error = nullptr);
    QStringList preparationArguments(QString* error = nullptr, bool materializeDefinition = true) const;
    std::optional<LocalDomainPreparationOptions> preparationOptions(QString* error = nullptr) const;
    bool rasterImportOptions(RasterImportOptions& output, QString* error = nullptr) const;
    QJsonObject preparationDefinition() const;
    bool setPreparationDefinition(const QJsonObject&, QString* error = nullptr);
    DomainHierarchyEditor* hierarchyEditor() const { return hierarchy_; }
    void showHierarchyPage();
    void setProject(Project* project);
    // Pure snapshots for the shared scenario/model transaction. No source I/O.
    void setSharedAuthoringCommit(std::function<bool(QString*)> callback);
    bool capturePendingModel(ModelDraft& base, ModelDraft& proposed, QString* error = nullptr) const;
    quint64 authoringEditGeneration() const { return authoringGeneration_; }
    void acceptSharedModel(const ModelDraft& accepted);

    QJsonObject draftState() const;
    // Applies a validated local draft; commitPendingDraft publishes it to the
    // shared Project. Applying a draft never starts an I/O worker.
    bool setDraftState(const QJsonObject&, QString* error = nullptr);
    bool commitPendingDraft(QString* error = nullptr);
    bool hasPendingDraft() const;
    void discardPendingDraft();
    // Solver-free, bounded read of the current source and selected crop. The
    // result is a snapshot, invalidated when its input interpretation changes.
    bool inspectSource(QString* error = nullptr);
    QJsonObject inspectionReport() const;

signals:
    void gridOpenRequested(const QString& path);
    void sourcePreviewRequested(QString path, RasterImportOptions options);
    void scenarioCreated(const QString& path);
    void workFinished();
    void pendingDraftChanged(bool pending);
    void inspectionFinished();

private:
    struct LoadOutcome {
        std::optional<PreparedDomain> domain;
        QString error;
    };
    struct InspectionOutcome { QJsonObject report; };
    class InspectionTask;
    void startPreparation();
    bool startManifestLoad(const QString& path, QString* error = nullptr);
    void setBusy(bool busy);
    void finishWork(const QString& message);
    void refreshPreview();
    void refreshProfile();
    void refreshRootGeometry();
    void setCropEditorsEnabled(bool enabled);
    void scheduleScenarioValidation();
    void refreshScenarioValidation();
    RunupScenarioOptions scenarioOptions() const;
    bool applyDraftState(const QJsonObject&, QString* error);
    void restoreProjectDraft();
    void sharedDraftChanged();
    void draftEdited(bool commit);
    void refreshDraftStatus();
    void rasterImportEdited(bool commit);
    void refreshRasterControls();
    void refreshInspection();
    QJsonObject sourceInspectionKey() const;

    std::optional<PreparedDomain> domain_;
    QPointer<Project> project_;
    std::function<bool(QString*)> sharedAuthoringCommit_;
    quint64 authoringGeneration_ = 1;
    bool generationConnected_ = false;
    void noteAuthoringEdit();
    bool captureDomainState(QJsonObject&,QString* error) const;

    QJsonObject initialDraftState_;
    QJsonObject baselineDraftState_;
    QJsonObject publishedDomainState_;
    QJsonObject restoredNumbers_;
    QJsonObject restoredDisplayNumbers_;
    QJsonObject admittedGeometryState_;
    QString preparedManifestPath_;
    QString normalizedSolver_;
    bool restoringDraft_ = false;
    bool publishingDraft_ = false;
    bool pendingProjectRefresh_ = false;
    bool preserveAdmissionDraft_ = false;
    bool rasterImportPresent_ = false;
    RasterImportOptions restoredRasterImport_;
    QLabel* draftStatus_ = nullptr;
    QPushButton* reloadDraft_ = nullptr;
    QPushButton* verifySavedDomain_ = nullptr;
    bool applicationOwnedOutput_ = false;
    QFuture<LoadOutcome> load_;
    QPointer<InspectionTask> inspectionTask_;
    QSharedPointer<QtThreadRetirementGroup> inspectionOwner_, preparationOwner_;
    QJsonObject sourceInspection_, sourceInspectionKey_;
    std::shared_ptr<std::atomic_bool> cancellation_;
    quint64 epoch_ = 0;
    bool busy_ = false;
    bool cancelled_ = false;
    bool timedOut_ = false;
    mutable std::unique_ptr<QTemporaryFile> definitionFile_;
    bool updatingDefinition_ = false;
    QPointer<AsyncDomainPreparation> preparation_;
    QTimer* timeout_ = nullptr;
    QTimer* scenarioValidationTimer_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QWidget* hierarchyPage_ = nullptr;
    QWidget* preparationForm_ = nullptr;
    QWidget* runupForm_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* geometrySummary_ = nullptr;
    DomainFormNote* preparationQuality_ = nullptr;
    QPushButton* inspect_ = nullptr;
    PreparedDomainInspector* inspector_ = nullptr;
    bool previewDomainShown_ = false;
    DomainFormNote* profileNote_ = nullptr;
    DomainFormNote* scenarioValidation_ = nullptr;
    DomainGeometryPreview* preview_ = nullptr;
    DomainHierarchyEditor* hierarchy_ = nullptr;
    QCheckBox* definitionEnabled_ = nullptr;
    QLineEdit* input_ = nullptr;
    QLineEdit* output_ = nullptr;
    QLineEdit* crs_ = nullptr;
    QLineEdit* datum_ = nullptr;
    QComboBox* sourceVertical_ = nullptr;
    QCheckBox* sourceRegistration_ = nullptr;
    QLineEdit* sourceX_ = nullptr;
    QLineEdit* sourceY_ = nullptr;
    QLineEdit* sourceCell_ = nullptr;
    QCheckBox* sourceNoData_ = nullptr;
    QLineEdit* sourceNoDataValue_ = nullptr;
    QPushButton* sourcePreview_ = nullptr;
    QCheckBox* crop_ = nullptr;
    QSpinBox* column_ = nullptr;
    QSpinBox* row_ = nullptr;
    QSpinBox* columns_ = nullptr;
    QSpinBox* rows_ = nullptr;
    QSpinBox* refinement_ = nullptr;
    QCheckBox* mesh_ = nullptr;
    QComboBox* solver_ = nullptr;
    QTreeWidgetItem* hierarchyTimeGroup_ = nullptr;
    QComboBox* timeStepping_ = nullptr;
    QTreeWidgetItem* dynamicMeshGroup_ = nullptr;
    QDoubleSpinBox* dryDepth_ = nullptr;
    QCheckBox* dynamicAdaptation_ = nullptr;
    QSpinBox* adaptationInterval_ = nullptr;
    QSpinBox* adaptationLevels_ = nullptr;
    QSpinBox* adaptationElements_ = nullptr;
    QDoubleSpinBox* refineThreshold_ = nullptr;
    QDoubleSpinBox* coarsenThreshold_ = nullptr;
    QCheckBox* refineWetFront_ = nullptr;
    QDoubleSpinBox* stillWater_ = nullptr;
    QDoubleSpinBox* step_ = nullptr;
    QSpinBox* steps_ = nullptr;
    QDoubleSpinBox* maxCfl_ = nullptr;
    QComboBox* boundary_ = nullptr;
    QCheckBox* patch_ = nullptr;
    QSpinBox* interface_ = nullptr;
    QSpinBox* patchRatio_ = nullptr;
    QCheckBox* wave_ = nullptr;
    QDoubleSpinBox* waveX_ = nullptr;
    QDoubleSpinBox* waveY_ = nullptr;
    QDoubleSpinBox* waveA_ = nullptr;
    QDoubleSpinBox* waveB_ = nullptr;
    QDoubleSpinBox* waveAmplitude_ = nullptr;
    QDoubleSpinBox* waveRotation_ = nullptr;
    QLineEdit* license_ = nullptr;
    QLineEdit* version_ = nullptr;
    QPushButton* open_ = nullptr;
    QPushButton* prepare_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* showGrid_ = nullptr;
    QPushButton* save_ = nullptr;
};
