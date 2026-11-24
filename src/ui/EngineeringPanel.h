#pragma once

#include "ui/EngineeringWorkflowController.h"
#include <QHash>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

// New staged widget, no MainWindow overlay. All raw form text remains local
// until the shared D coordinator settles EVERY participant in one B CAS.
class EngineeringPanel final : public QWidget
{
    Q_OBJECT
public:
    explicit EngineeringPanel(QWidget* parent = nullptr);
    ~EngineeringPanel() override;
    bool setController(const QSharedPointer<EngineeringWorkflowController>&, QString* error = nullptr);
    QSharedPointer<EngineeringWorkflowController> controller() const { return controller_; }
    bool hasPendingEdits() const { return planPending_ || structuralPending_ || sourcePending_ || detachPending_; }
    quint64 editGeneration() const { return generation_; }
    QString selectedBuildingId() const { return selectedId_; }
    bool selectBuilding(const QString& id, QString* error = nullptr);
    bool capturePending(ScenarioModelEdit&, QString* error = nullptr) const;
    bool pendingModelDraft(ModelDraft&, QString* error = nullptr) const;
    void discardPendingEdits();
    ScenarioAuthoringCoordinator::StartResult applyPending(QString* error = nullptr);
    ScenarioAuthoringCoordinator::StartResult detachSelectedPlan(
        const std::function<bool(const QString& preview)>& confirm, QString* error = nullptr);

signals:
    void pendingEditsChanged(bool pending);
    void validationFailed(const QString& error);
    void buildingSelectionChanged(const QString& id);

private:
    void markEdited(bool structural, bool source = false);
    void refreshFromModel(const ModelDraft& model);
    void refreshResults();
    void refreshActions();
    void showStatus(const QString& message);
    bool reject(QString* error, const QString& message) const;
    const BuildingModel* selectedBuilding(const ModelDraft& model) const;
    const StructuralModelAssetRef* selectedAsset(const ModelDraft& model) const;
    bool capturePlan(EngineeringDraft&, QString* error) const;
    bool captureStructural(StructuralModelAsset&, QString* error) const;
    void displayStructural(const StructuralModelAsset&);
    void createStructural();
    void importStructural();
    void loadStructural();
    void bindRecorded();
    void addStatic();
    void addCombination();
    void addCheck();
    void exportRequest();
    void operationFinished(quint64 serial, const QString& operation, bool success, const QString& error);
    void sourceOperation(const std::function<bool(QString*)>& action, bool structural = false, bool source = false);

    QSharedPointer<EngineeringWorkflowController> controller_;
    ModelDraft baseModel_;
    ProjectMountLeaseSet baseLifetime_; // Pending forms keep their accepted backing alive; no authority/ready flag.
    QString selectedId_;
    quint64 generation_ = 1;
    bool updating_ = false, planPending_ = false, structuralPending_ = false, sourcePending_ = false;
    bool operationArmed_ = false, structuralArmed_ = false, recordedArmed_ = false;
    bool detachPending_ = false, settlementPending_ = false;
    quint64 settlementSerial_ = 0;
    quint64 operationGeneration_ = 0, operationSerial_ = 0, acceptedGeneration_ = 0;
    QComboBox* buildings_ = nullptr;
    QComboBox* rfCase_ = nullptr;
    QLabel* geometry_ = nullptr;
    QLabel* assetInfo_ = nullptr;
    QLabel* sourceInfo_ = nullptr;
    QLabel* requestInfo_ = nullptr;
    QLabel* completenessInfo_ = nullptr;
    QLabel* status_ = nullptr;
    QHash<QString, QLineEdit*> structural_;
    QHash<QString, QLineEdit*> source_;
    QPlainTextEdit* polygon_ = nullptr;
    QPlainTextEdit* sourceBasis_ = nullptr;
    QTableWidget* propertyBasis_ = nullptr;
    QTableWidget* cases_ = nullptr;
    QTableWidget* combinations_ = nullptr;
    QTableWidget* checks_ = nullptr;
    QTableWidget* results_ = nullptr;
    QVector<EngineeringCaseBinding> loadedCases_;
    QVector<QPushButton*> actions_;
    QPushButton* cancel_ = nullptr;
};
