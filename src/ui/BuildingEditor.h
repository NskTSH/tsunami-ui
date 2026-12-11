#pragma once

#include "model/ModelDraft.h"
#include <functional>
#include <optional>

#include "model/BuildingModel.h"
#include "model/RfDesignProfile.h"

#include <QHash>
#include <QPointer>
#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QComboBox;
class QTableWidget;
class Project;
class BuildingFootprintPreview;

// Shared project editor. Invalid or conflicted local form text is retained
// until explicitly applied/discarded; it never silently replaces another view.
class BuildingEditor : public QWidget
{
    Q_OBJECT
public:
    explicit BuildingEditor(QWidget* parent = nullptr);
    void setProject(Project* project);
    // Pure snapshots for the shared scenario/model transaction. No source I/O.
    void setSharedAuthoringCommit(std::function<bool(QString*)> callback);
    bool capturePendingModel(ModelDraft& base, ModelDraft& proposed, QString* error = nullptr) const;
    quint64 authoringEditGeneration() const { return authoringGeneration_; }
    void acceptSharedModel(const ModelDraft& accepted);

    Project* project() const;
    bool hasPendingEdits() const { return buildingPending_ || rfPending_ || authoringOverride_.has_value(); }
    bool commitPendingEdits(QString* error = nullptr);
    bool prepareForProjectSave(QString* error = nullptr) { return commitPendingEdits(error); }
    void discardPendingEdits();

    QString selectedBuildingId() const { return selectedId_; }
    bool selectBuilding(const QString& id, QString* error = nullptr);
    bool addBuilding(const BuildingModel& building, QString* error = nullptr);
    bool updateBuilding(const QString& id, const BuildingModel& building, QString* error = nullptr);
    bool removeBuilding(const QString& id, QString* error = nullptr);

signals:
    void pendingEditsChanged(bool pending);
    void validationFailed(const QString& error);
    void buildingSelectionChanged(const QString& id);
    void buildingsChanged();

private:
    void projectDraftChanged();
    void rebuildCatalog();
    void loadBuilding(const BuildingModel* building);
    void loadRfProfile(const RfDesignProfile& profile);
    void markBuildingEdited();
    void markRfEdited();
    void refreshStatus(const QString& message = {});
    bool fail(QString* error, const QString& message);
    bool captureBuilding(BuildingModel& building, QString* error) const;
    bool captureRfProfile(RfDesignProfile& profile, QString* error) const;
    void newBuilding();
    void duplicateBuilding();
    void addReferenceRow();
    void addCaseRow();

    QPointer<Project> project_;
    std::function<bool(QString*)> sharedAuthoringCommit_;
    quint64 authoringGeneration_ = 1;
    void noteAuthoringEdit();

    QListWidget* catalog_ = nullptr;
    QWidget* buildingForm_ = nullptr;
    QHash<QString, QLineEdit*> buildingText_;
    QPlainTextEdit* footprint_ = nullptr;
    QPlainTextEdit* buildingNotes_ = nullptr;
    QComboBox* representation_ = nullptr;
    QHash<QString, QLineEdit*> rfText_;
    QComboBox* rfObjectKind_ = nullptr;
    QPlainTextEdit* rfBasis_ = nullptr;
    QPlainTextEdit* rfNotes_ = nullptr;
    QTableWidget* references_ = nullptr;
    QTableWidget* cases_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* catalogDate_ = nullptr;
    BuildingFootprintPreview* footprintPreview_ = nullptr;
    QString selectedId_;
    BuildingModel loadedBuilding_;
    bool buildingExisted_ = false;
    RfDesignProfile loadedRf_;
    bool buildingPending_ = false;
    bool rfPending_ = false;
    bool updating_ = false;
    bool publishing_ = false;
    std::optional<ModelDraft> authoringBaseline_;
    std::optional<ModelDraft> authoringOverride_;
    bool publishModelCandidate(const ModelDraft&,QString* error);

};
