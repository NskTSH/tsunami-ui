#include "EngineeringPanel.h"
#include "model/Project.h"
#include "model/BuildingLoadSeries.h"
#include <QColor>
#include <QAbstractItemModel>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>
#include <cmath>
#include <algorithm>

namespace {
QString number(double value) { return QString::number(value, 'g', 17); }
QString optional(const std::optional<double>& value) { return value ? number(*value) : QString(); }
QLabel* label(const char* name, const QString& text = {})
{ auto* value = new QLabel(text); value->setObjectName(QString::fromLatin1(name)); value->setTextFormat(Qt::PlainText); value->setWordWrap(true); value->setTextInteractionFlags(Qt::TextSelectableByMouse); return value; }
QString cell(const QTableWidget* table, int row, int column)
{ const auto* item = table->item(row, column); return item ? item->text().trimmed() : QString(); }
QString rawCell(const QTableWidget* table, int row, int column)
{ const auto* item = table->item(row, column); return item ? item->text() : QString(); }
void put(QTableWidget* table, int row, int column, const QString& value, bool editable = true)
{ auto* item = new QTableWidgetItem(value); if (!editable) item->setFlags(item->flags() & ~Qt::ItemIsEditable); table->setItem(row, column, item); }
void listCell(QTableWidget* table, int row, int column, const QStringList& values)
{ put(table, row, column, values.join("; ")); table->item(row, column)->setData(Qt::UserRole, values); }
QStringList list(const QTableWidget* table, int row, int column)
{
    const auto* item = table->item(row, column); const auto text = cell(table, row, column);
    if (item && item->data(Qt::UserRole).isValid()) { const auto old = item->data(Qt::UserRole).toStringList(); if (text == old.join("; ").trimmed()) return old; }
    QStringList values; for (const auto& part : text.split(';', Qt::SkipEmptyParts)) values.append(part.trimmed()); return values;
}
class BoundedDelegate final : public QStyledItemDelegate {
public:
    explicit BoundedDelegate(QObject* parent) : QStyledItemDelegate(parent) {}
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    { auto* editor = QStyledItemDelegate::createEditor(parent, option, index); if (auto* edit = qobject_cast<QLineEdit*>(editor)) edit->setMaxLength(4096); return editor; }
};
QStringList basisIds() { return {"normative_reference", "declared_engineering_criterion", "artificial_contract_test"}; }
QStringList basisLabels() { return {QObject::tr("Captured RF clauses"), QObject::tr("Declared engineering criterion"), QObject::tr("Artificial contract test")}; }
QStringList applicabilityIds() { return {"applicable", "needs_review", "not_applicable"}; }
QStringList applicabilityLabels() { return {QObject::tr("Applicable"), QObject::tr("Needs review"), QObject::tr("Excluded with justification")}; }
QStringList kindIds() { return {"recorded_object_loads", "declared_static_resultant"}; }
QStringList kindLabels() { return {QObject::tr("Recorded history"), QObject::tr("Declared static action")}; }
void choiceCell(QTableWidget* target, int row, int column, const QString& id, const QStringList& ids, const QStringList& labels, bool editable = true)
{ const auto index = ids.indexOf(id); put(target, row, column, index >= 0 ? labels[index] : id, editable); target->item(row, column)->setData(Qt::UserRole, id); }
QString choice(const QTableWidget* target, int row, int column, const QStringList& ids, const QStringList& labels)
{ const auto* item = target->item(row, column); const auto id = item ? item->data(Qt::UserRole).toString() : QString(); const auto index = ids.indexOf(id); return index >= 0 && cell(target, row, column) == labels[index] ? id : cell(target, row, column); }
class ChoiceDelegate final : public QStyledItemDelegate {
    QStringList ids_, labels_;
public:
    ChoiceDelegate(QStringList ids, QStringList labels, QObject* parent) : QStyledItemDelegate(parent), ids_(std::move(ids)), labels_(std::move(labels)) {}
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex&) const override
    { auto* editor = new QComboBox(parent); editor->addItem(QObject::tr("Choose…"), QString()); for (qsizetype i = 0; i < ids_.size(); ++i) editor->addItem(labels_[i], ids_[i]); return editor; }
    void setEditorData(QWidget* editor, const QModelIndex& index) const override
    { if (auto* combo = qobject_cast<QComboBox*>(editor)) { auto id = index.data(Qt::UserRole).toString(); if (id.isEmpty()) id = index.data(Qt::EditRole).toString(); combo->setCurrentIndex(combo->findData(id)); } }
    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override
    { if (const auto* combo = qobject_cast<QComboBox*>(editor)) { model->setData(index, combo->currentData(), Qt::UserRole); model->setData(index, combo->currentData().toString().isEmpty() ? QString() : combo->currentText(), Qt::EditRole); } }
};
QTableWidget* table(const char* name, const QStringList& columns)
{
    auto* value = new QTableWidget(0, static_cast<int>(columns.size())); value->setObjectName(QString::fromLatin1(name));
    value->setHorizontalHeaderLabels(columns); value->setSelectionBehavior(QAbstractItemView::SelectRows); value->setSelectionMode(QAbstractItemView::SingleSelection);
    value->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents); value->horizontalHeader()->setStretchLastSection(true);
    value->setItemDelegate(new BoundedDelegate(value)); return value;
}
bool finite(const QString& text, double& output, QString* error, const QString& field)
{
    bool converted = false; const auto value = text.trimmed().toDouble(&converted);
    if (!converted || !std::isfinite(value)) { if (error) *error = QObject::tr("%1 requires an explicit finite number.").arg(field); return false; }
    output = value; return true;
}
bool nullable(const QString& text, std::optional<double>& value, QString* error, const QString& field)
{ if (text.trimmed().isEmpty()) { value.reset(); return true; } double parsed = 0; if (!finite(text, parsed, error, field)) return false; value = parsed; return true; }
QStringList propertyIds() { return {"mass_kg", "centre_of_mass_xyz_m", "friction_coefficient", "bearing_limit_pa", "tie_down_capacity_n"}; }

QString displayedCheckStatus(EngineeringCheckStatus status)
{
    switch (status) {
    case EngineeringCheckStatus::Pass: return EngineeringPanel::tr("PASS");
    case EngineeringCheckStatus::Fail: return EngineeringPanel::tr("FAIL");
    case EngineeringCheckStatus::NeedsInput: return EngineeringPanel::tr("NEEDS_INPUT");
    case EngineeringCheckStatus::NotExecuted: return EngineeringPanel::tr("NOT_EXECUTED");
    case EngineeringCheckStatus::NotApplicable: return EngineeringPanel::tr("NOT_APPLICABLE");
    }
    return {};
}
}

EngineeringPanel::EngineeringPanel(QWidget* parent) : QWidget(parent)
{
    setObjectName("engineeringPanel"); auto* outer = new QVBoxLayout(this);
    outer->addWidget(label("engineeringScope", tr("Prepare declared structural inputs and explicit load combinations; exchange requests with an engineering provider. Imported findings belong to their captured request. RF applicability remains subject to review.")));
    buildings_ = new QComboBox; buildings_->setObjectName("engineeringBuilding"); outer->addWidget(buildings_);
    geometry_ = label("engineeringGeometry"); outer->addWidget(geometry_);
    auto* tabs = new QTabWidget; tabs->setObjectName("engineeringTabs"); outer->addWidget(tabs, 1);
    const auto button = [this](QHBoxLayout* row, const QString& text, const char* name, const std::function<void()>& action) {
        auto* value = new QPushButton(text); value->setObjectName(QString::fromLatin1(name)); row->addWidget(value); actions_.append(value);
        connect(value, &QPushButton::clicked, this, action); return value;
    };
    auto* structuralPage = new QWidget; auto* structuralLayout = new QVBoxLayout(structuralPage);
    assetInfo_ = label("engineeringAssetIdentity"); structuralLayout->addWidget(assetInfo_);
    structuralLayout->addWidget(label("engineeringUnknownHelp", tr("Blank properties mean unknown. Zero friction or tie-down capacity is an explicit known zero. No mass, weight or resistance is inferred.")));
    auto* scroll = new QScrollArea; scroll->setWidgetResizable(true); auto* formPage = new QWidget; auto* form = new QFormLayout(formPage);
    const auto field = [this, form](const QString& id, const QString& title, int maximum = 64) {
        auto* edit = new QLineEdit; edit->setObjectName("engineering_" + id); edit->setMaxLength(maximum); structural_.insert(id, edit); form->addRow(title, edit);
        connect(edit, &QLineEdit::textChanged, this, [this] { markEdited(true); });
    };
    field("asset_id", tr("Project asset ID"), 128); field("model_id", tr("Model ID"), 128); field("model_revision", tr("Explicit model revision"));
    field("mass_kg", tr("Declared mass [kg]")); field("com_x", tr("Centre of mass X [m]")); field("com_y", tr("Centre of mass Y [m]")); field("com_z", tr("Centre of mass Z [m]"));
    field("friction_coefficient", tr("Friction coefficient [1]")); field("bearing_limit_pa", tr("Bearing limit [Pa]")); field("tie_down_capacity_n", tr("Tie-down capacity [N]"));
    field("support_z", tr("Support elevation Z [m]")); polygon_ = new QPlainTextEdit; polygon_->setObjectName("engineeringSupportPolygon");
    polygon_->setPlaceholderText(tr("One world X Y point per line; review the support footprint explicitly.")); form->addRow(tr("Support footprint [m]"), polygon_);
    connect(polygon_, &QPlainTextEdit::textChanged, this, [this] { markEdited(true); }); scroll->setWidget(formPage); structuralLayout->addWidget(scroll, 1);
    propertyBasis_ = table("engineeringPropertyBasis", {tr("Property"), tr("Captured RF reference ID (optional)"), tr("Declared basis / source note")}); propertyBasis_->setRowCount(5);
    for (int row = 0; row < 5; ++row) { put(propertyBasis_, row, 0, propertyIds()[row], false); put(propertyBasis_, row, 1, {}); put(propertyBasis_, row, 2, {}); }
    connect(propertyBasis_, &QTableWidget::cellChanged, this, [this] { markEdited(true); }); structuralLayout->addWidget(propertyBasis_);
    auto* structuralActions = new QHBoxLayout;
    button(structuralActions, tr("Copy building outline/base"), "engineeringCopySupport", [this] {
        if (const auto* selected = selectedBuilding(baseModel_)) { QStringList points; for (const auto& p : selected->footprint) points.append(number(p.x()) + ' ' + number(p.y())); polygon_->setPlainText(points.join('\n')); structural_["support_z"]->setText(number(selected->baseElevation)); markEdited(true); }
    });
    button(structuralActions, tr("Load current model"), "engineeringLoadModel", [this] { loadStructural(); });
    button(structuralActions, tr("Import structural model…"), "engineeringImportModel", [this] { importStructural(); });
    button(structuralActions, tr("Apply structural model"), "engineeringApplyModel", [this] { createStructural(); });
    structuralLayout->addLayout(structuralActions); tabs->addTab(structuralPage, tr("Structural inputs"));

    auto* casesPage = new QWidget; auto* casesLayout = new QVBoxLayout(casesPage); sourceInfo_ = label("engineeringRecordedSource"); casesLayout->addWidget(sourceInfo_);
    auto* sourceActions = new QHBoxLayout;
    button(sourceActions, tr("Open recorded run package…"), "engineeringOpenRecorded", [this] {
        const QPointer<EngineeringPanel> alive(this); const auto path = QFileDialog::getExistingDirectory(this, tr("Recorded run package")); if (!alive || path.isEmpty() || !controller_) return;
        QString error; if (!controller_->openRecorded(path, {}, {}, {}, &error)) showStatus(error);
    }); casesLayout->addLayout(sourceActions);
    auto* sourceForm = new QFormLayout;
    const auto sourceField = [this, sourceForm](const QString& id, const QString& title) {
        auto* edit = new QLineEdit; edit->setMaxLength(128); edit->setObjectName("engineering_" + id); source_.insert(id, edit); sourceForm->addRow(title, edit);
        connect(edit, &QLineEdit::textChanged, this, [this] { markEdited(false, true); });
    };
    sourceField("case_id", tr("Recorded case binding ID")); rfCase_ = new QComboBox; rfCase_->setObjectName("engineeringRfCase"); sourceForm->addRow(tr("Captured RF design case"), rfCase_);
    connect(rfCase_, &QComboBox::currentIndexChanged, this, [this] { markEdited(false, true); });
    sourceField("action_id", tr("Declared action ID")); sourceBasis_ = new QPlainTextEdit; sourceBasis_->setObjectName("engineeringCaseBasis");
    sourceForm->addRow(tr("Load-selection basis"), sourceBasis_); connect(sourceBasis_, &QPlainTextEdit::textChanged, this, [this] { markEdited(false, true); }); casesLayout->addLayout(sourceForm);
    auto* bindingActions = new QHBoxLayout;
    button(bindingActions, tr("Bind / replace recorded case"), "engineeringBindRecorded", [this] { bindRecorded(); });
    button(bindingActions, tr("Add explicit static action"), "engineeringAddStatic", [this] { addStatic(); });
    button(bindingActions, tr("Remove selected case"), "engineeringRemoveCase", [this] { if (cases_->currentRow() >= 0) { cases_->removeRow(cases_->currentRow()); markEdited(false); } });
    casesLayout->addLayout(bindingActions);
    cases_ = table("engineeringCases", {tr("Case ID"), tr("RF case ID"), tr("Action ID"), tr("Basis"), tr("Kind"), tr("Source"), "Fx [N]", "Fy [N]", "Fz [N]", "Mx [N*m]", "My [N*m]", "Mz [N*m]", tr("Reference X [m]"), tr("Reference Y [m]"), tr("Reference Z [m]")});
    connect(cases_, &QTableWidget::cellChanged, this, [this] { markEdited(false); }); casesLayout->addWidget(cases_, 1);
    casesLayout->addWidget(label("engineeringStaticHelp", tr("Static actions are whole declared vectors on the building, in the displayed world frame. Enter all six components and the exact reference point. No self-weight or moment transfer is calculated.")));
    tabs->addTab(casesPage, tr("Recorded and static actions"));

    auto* checksPage = new QWidget; auto* checksLayout = new QVBoxLayout(checksPage);
    checksLayout->addWidget(label("engineeringCombinationHelp", tr("Each combination needs exactly one recorded history. Every term requires an explicit coefficient and purpose. Clauses and ID lists use semicolons; no coefficient or method is supplied implicitly.")));
    combinations_ = table("engineeringCombinations", {tr("Combination ID"), tr("Name"), tr("Case ID"), tr("Coefficient"), tr("Purpose"), tr("RF reference ID"), tr("Clauses")});
    connect(combinations_, &QTableWidget::cellChanged, this, [this] { markEdited(false); }); checksLayout->addWidget(combinations_, 1);
    auto* combinationActions = new QHBoxLayout;
    button(combinationActions, tr("Add combination term"), "engineeringAddTerm", [this] { addCombination(); });
    button(combinationActions, tr("Remove term"), "engineeringRemoveTerm", [this] { if (combinations_->currentRow() >= 0) { combinations_->removeRow(combinations_->currentRow()); markEdited(false); } }); checksLayout->addLayout(combinationActions);
    checks_ = table("engineeringChecks", {tr("Check ID"), tr("Combination IDs"), tr("Method ID"), tr("Method version"), tr("Basis kind"), tr("Applicability"), tr("RF reference ID"), tr("Clauses"), tr("Required properties"), tr("Justification")});
    checks_->setItemDelegateForColumn(4, new ChoiceDelegate(basisIds(), basisLabels(), checks_));
    checks_->setItemDelegateForColumn(5, new ChoiceDelegate(applicabilityIds(), applicabilityLabels(), checks_));
    connect(checks_, &QTableWidget::cellChanged, this, [this] { markEdited(false); }); checksLayout->addWidget(checks_, 1);
    checksLayout->addWidget(label("engineeringCheckHelp", tr("Choose captured RF clauses, a declared engineering criterion or an artificial contract test. Exclusion needs an explicit justification. Required property IDs: mass_kg, centre_of_mass_xyz_m, friction_coefficient, bearing_limit_pa, tie_down_capacity_n. Capturing an RF reference does not establish compliance.")));
    auto* checkActions = new QHBoxLayout;
    button(checkActions, tr("Add requested check"), "engineeringAddCheck", [this] { addCheck(); });
    button(checkActions, tr("Remove check"), "engineeringRemoveCheck", [this] { if (checks_->currentRow() >= 0) { checks_->removeRow(checks_->currentRow()); markEdited(false); } }); checksLayout->addLayout(checkActions);
    tabs->addTab(checksPage, tr("Combinations and checks"));

    auto* resultsPage = new QWidget; auto* resultsLayout = new QVBoxLayout(resultsPage);
    requestInfo_ = label("engineeringRequestIdentity"); completenessInfo_ = label("engineeringCompleteness"); resultsLayout->addWidget(requestInfo_); resultsLayout->addWidget(completenessInfo_);
    auto* exchangeActions = new QHBoxLayout;
    button(exchangeActions, tr("Export new request…"), "engineeringExportRequest", [this] { exportRequest(); });
    button(exchangeActions, tr("Open exact request…"), "engineeringOpenRequest", [this] { const QPointer<EngineeringPanel> alive(this); const auto path = QFileDialog::getExistingDirectory(this, tr("Exact request package")); if (alive && !path.isEmpty() && controller_) { QString error; if (!controller_->openExactRequest(path, &error)) showStatus(error); } });
    button(exchangeActions, tr("Import response…"), "engineeringImportResponse", [this] { const QPointer<EngineeringPanel> alive(this); const auto path = QFileDialog::getExistingDirectory(this, tr("Response package")); if (alive && !path.isEmpty() && controller_) { QString error; if (!controller_->importResponse(path, &error)) showStatus(error); } });
    resultsLayout->addLayout(exchangeActions);
    results_ = table("engineeringResults", {tr("Object"), tr("Combination"), tr("Check"), tr("Status"), tr("Demand"), tr("Resistance"), tr("Reported utilization"), tr("Governing sample"), tr("Missing inputs"), tr("Reason / limitations"), tr("Evidence IDs")});
    results_->setEditTriggers(QAbstractItemView::NoEditTriggers); resultsLayout->addWidget(results_, 1);
    resultsLayout->addWidget(label("engineeringAssessmentScope", tr("Results are read-only provider declarations bound to the exact request. Completeness and failures are independent. This view does not establish execution by a DLL or overall RF compliance.")));
    tabs->addTab(resultsPage, tr("Request and response"));
    auto* finalActions = new QHBoxLayout;
    button(finalActions, tr("Apply all pending views"), "engineeringApplyPlan", [this] { QString error; if (applyPending(&error) == ScenarioAuthoringCoordinator::StartResult::Rejected) showStatus(error); });
    button(finalActions, tr("Discard local engineering edits"), "engineeringDiscard", [this] { discardPendingEdits(); });
    button(finalActions, tr("Detach engineering plan…"), "engineeringDetachPlan", [this] {
        QString error; const QPointer<EngineeringPanel> alive(this);
        const auto result = detachSelectedPlan([alive](const QString& preview) {
            if (!alive) return false;
            QMessageBox confirmation(alive.data()); confirmation.setWindowTitle(tr("Detach selected building's engineering plan")); confirmation.setTextFormat(Qt::PlainText);
            confirmation.setText(preview); confirmation.setStandardButtons(QMessageBox::Yes | QMessageBox::Cancel); confirmation.setDefaultButton(QMessageBox::Cancel);
            return confirmation.exec() == QMessageBox::Yes;
        }, &error);
        if (alive && result == ScenarioAuthoringCoordinator::StartResult::Rejected) alive->showStatus(error);
    });
    cancel_ = new QPushButton(tr("Cancel operation")); cancel_->setObjectName("engineeringCancel"); finalActions->addWidget(cancel_);
    connect(cancel_, &QPushButton::clicked, this, [this] { if (controller_) { controller_->cancelCurrent(); if (controller_->settlement() && controller_->settlement()->isBusy()) controller_->settlement()->cancel(); } }); outer->addLayout(finalActions);
    status_ = label("engineeringStatus"); outer->addWidget(status_);
    connect(buildings_, &QComboBox::activated, this, [this](int index) {
        const auto id = buildings_->itemData(index).toString(); QString error;
        if (!selectBuilding(id, &error)) { const QSignalBlocker block(buildings_); buildings_->setCurrentIndex(buildings_->findData(selectedId_)); showStatus(error); }
    });
    refreshFromModel({}); refreshResults(); refreshActions();
}
EngineeringPanel::~EngineeringPanel()
{ if (controller_ && controller_->settlement()) controller_->settlement()->unregisterModelView(this); }
bool EngineeringPanel::setController(const QSharedPointer<EngineeringWorkflowController>& value, QString* error)
{
    if (controller_ == value) return true;
    if (hasPendingEdits() || (controller_ && (controller_->isBusy() || (controller_->settlement() && controller_->settlement()->isBusy())))) return reject(error, tr("Apply/discard local edits and finish/cancel the active operation before changing projects."));
    if (controller_) { if (controller_->settlement()) controller_->settlement()->unregisterModelView(this); disconnect(controller_.data(), nullptr, this, nullptr); if (controller_->settlement() && controller_->settlement()->project()) disconnect(controller_->settlement()->project(), nullptr, this, nullptr); }
    controller_ = value;
    if (controller_) {
        auto* coordinator = controller_->settlement();
        if (!coordinator || !coordinator->registerModelView(this,
            [this](ScenarioModelEdit& output, QString* failure) { return capturePending(output, failure); },
            [this] { return generation_; }, [this](const ModelDraft& model) { acceptedGeneration_ = generation_; if (generation_ != std::numeric_limits<quint64>::max()) ++generation_; planPending_ = detachPending_ = false; refreshFromModel(model); emit pendingEditsChanged(hasPendingEdits()); }, error)) { controller_.reset(); return false; }
        connect(coordinator, &ScenarioAuthoringCoordinator::busyChanged, this, [this] { refreshActions(); });
        connect(controller_.data(), &EngineeringWorkflowController::operationStarted, this, [this](quint64 serial, const QString&) { if (operationArmed_) { operationSerial_ = serial; operationGeneration_ = generation_; } });
        connect(controller_.data(), &EngineeringWorkflowController::busyChanged, this, [this] { refreshActions(); });
        connect(controller_.data(), &EngineeringWorkflowController::operationFinished, this, &EngineeringPanel::operationFinished);
        connect(controller_.data(), &EngineeringWorkflowController::progressChanged, this, [this](const QString& phase, quint64 done, quint64 total) { showStatus(total ? tr("%1: %2 / %3 bytes").arg(phase).arg(done).arg(total) : phase); });
        connect(coordinator->project(), &Project::modelDraftChanged, this, [this] {
            if (!controller_ || !controller_->settlement() || !controller_->settlement()->project()) return;
            if (!hasPendingEdits()) refreshFromModel(controller_->settlement()->project()->modelDraft());
            else showStatus(tr("Accepted project data changed. Local form text is retained and will be merged/checked before Apply."));
        });
        refreshFromModel(coordinator->project()->modelDraft());
    } else refreshFromModel({});
    refreshResults(); refreshActions(); return true;
}
bool EngineeringPanel::reject(QString* error, const QString& reason) const
{ if (error) *error = reason; return false; }
void EngineeringPanel::showStatus(const QString& message) { status_->setText(message); }
void EngineeringPanel::markEdited(bool structural, bool source)
{
    if (updating_) return;
    detachPending_ = false; // Any new raw edit cancels an unaccepted detach intent.
    if (generation_ == std::numeric_limits<quint64>::max()) { planPending_ = true; emit pendingEditsChanged(true); showStatus(tr("Editor generation is exhausted. Reopen the view before editing.")); return; }
    ++generation_; if (structural) structuralPending_ = true; else if (source) sourcePending_ = true; else planPending_ = true;
    if (controller_ && controller_->settlement()) controller_->settlement()->noteViewEdit();
    emit pendingEditsChanged(true); showStatus(tr("Local engineering edits are pending. Apply the structural/source operation or settle all pending views."));
}
const BuildingModel* EngineeringPanel::selectedBuilding(const ModelDraft& model) const
{ for (const auto& value : model.buildings) if (value.id == selectedId_) return &value; return nullptr; }
const StructuralModelAssetRef* EngineeringPanel::selectedAsset(const ModelDraft& model) const
{
    if (!model.engineering) return nullptr;
    QString asset; for (const auto& value : model.engineering->plans) if (value.objectId == selectedId_) asset = value.modelAssetId;
    for (const auto& value : model.engineering->models) if (value.assetId == asset) return &value;
    return nullptr;
}
void EngineeringPanel::refreshFromModel(const ModelDraft& model)
{
    const QScopedValueRollback<bool> guard(updating_, true); baseModel_ = model;
    // Copies only owner-held lifetimes. A pending form is not refreshed by
    // external edits; its old backing survives Project reset/history eviction.
    // These handles do not manufacture B source proof or fresh byte admission.
    baseLifetime_ = controller_ && controller_->settlement() && controller_->settlement()->project()
        ? controller_->settlement()->project()->sourceLifetime() : ProjectMountLeaseSet{};
    buildings_->clear(); for (const auto& value : model.buildings) buildings_->addItem(value.name.isEmpty() ? value.id : value.name + " [" + value.id + ']', value.id);
    if (buildings_->findData(selectedId_) < 0) selectedId_ = model.buildings.isEmpty() ? QString() : model.buildings[0].id;
    buildings_->setCurrentIndex(buildings_->findData(selectedId_));
    const auto* selected = selectedBuilding(model);
    geometry_->setText(selected ? tr("Building %1; %2 vertices; CRS %3; datum %4. World XYZ, Z up; force N, moment N*m. Geometry is bound from the merged project on Apply.").arg(selected->id).arg(selected->footprint.size()).arg(selected->horizontalCrs, selected->verticalDatum) : tr("Add/select a building in the shared building catalogue first."));
    rfCase_->clear(); rfCase_->addItem(tr("Select an RF design case"), QString()); for (const auto& item : model.rfProfile.cases) rfCase_->addItem(item.name.isEmpty() ? item.id : item.name + " [" + item.id + ']', item.id);
    const auto* asset = selectedAsset(model);
    assetInfo_->setText(asset ? tr("Asset %1; model %2 revision %3; SHA %4; %5 bytes.").arg(asset->assetId, asset->modelId, asset->modelRevision, asset->asset.expectedSha256).arg(asset->asset.sizeBytes) : tr("No structural asset. Create a declared model or import a matching model."));
    if (!structuralPending_) {
        for (auto* field : structural_) field->clear(); polygon_->clear();
        for (int row = 0; row < propertyBasis_->rowCount(); ++row) { put(propertyBasis_, row, 1, {}); put(propertyBasis_, row, 2, {}); }
        if (asset) { structural_["asset_id"]->setText(asset->assetId); structural_["model_id"]->setText(asset->modelId); structural_["model_revision"]->setText(asset->modelRevision); }
        if (asset && controller_ && controller_->loadedModel() && controller_->loadedModelSha256() == asset->asset.expectedSha256 && controller_->loadedModelBytes() == asset->asset.sizeBytes) displayStructural(*controller_->loadedModel());
    }
    loadedCases_.clear(); combinations_->setRowCount(0); checks_->setRowCount(0);
    const EngineeringObjectPlan* selectedPlan = nullptr; if (model.engineering) for (const auto& value : model.engineering->plans) if (value.objectId == selectedId_) selectedPlan = &value;
    if (selectedPlan) loadedCases_ = selectedPlan->caseBindings;
    cases_->setRowCount(static_cast<int>(loadedCases_.size()));
    for (int row = 0; row < cases_->rowCount(); ++row) {
        const auto& value = loadedCases_[row]; put(cases_, row, 0, value.id); cases_->item(row, 0)->setData(Qt::UserRole, row);
        put(cases_, row, 1, value.rfCaseId); put(cases_, row, 2, value.actionId); put(cases_, row, 3, value.basis); choiceCell(cases_, row, 4, value.kind, kindIds(), kindLabels(), false);
        put(cases_, row, 5, value.recorded ? tr("Run %1; object %2; %3 exact samples; SHA %4").arg(value.recorded->runId, value.recorded->objectId).arg(value.recorded->sampleCount).arg(value.loadSnapshot->expectedSha256) : tr("Declared static resultant"), false);
        for (int component = 0; component < 6; ++component) put(cases_, row, component + 6, value.staticResultant ? number(value.staticResultant->values[static_cast<std::size_t>(component)]) : tr("recorded"), bool(value.staticResultant));
        for (int axis = 0; axis < 3; ++axis) put(cases_, row, axis + 12, value.staticResultant ? number(value.staticResultant->referenceXyzM[static_cast<std::size_t>(axis)]) : number(value.recorded->referenceXyzM[static_cast<std::size_t>(axis)]), bool(value.staticResultant));
    }
    if (selectedPlan) {
        for (const auto& combination : selectedPlan->combinations) for (const auto& term : combination.terms) {
            const int row = combinations_->rowCount(); combinations_->insertRow(row); put(combinations_, row, 0, combination.id); put(combinations_, row, 1, combination.name); put(combinations_, row, 2, term.caseBindingId); put(combinations_, row, 3, number(term.coefficient)); put(combinations_, row, 4, term.purpose); put(combinations_, row, 5, term.basisReferenceId); listCell(combinations_, row, 6, term.clauses);
        }
        for (const auto& check : selectedPlan->requestedChecks) {
            const int row = checks_->rowCount(); checks_->insertRow(row); put(checks_, row, 0, check.checkId); listCell(checks_, row, 1, check.combinationIds); put(checks_, row, 2, check.methodId); put(checks_, row, 3, check.methodVersion); choiceCell(checks_, row, 4, check.basisKind, basisIds(), basisLabels()); choiceCell(checks_, row, 5, check.applicability, applicabilityIds(), applicabilityLabels()); put(checks_, row, 6, check.referenceId); listCell(checks_, row, 7, check.clauses); listCell(checks_, row, 8, check.requiredPropertyIds); put(checks_, row, 9, check.justification);
        }
    }
    refreshActions();
}
bool EngineeringPanel::capturePlan(EngineeringDraft& draft, QString* error) const
{
    auto* selectedPlan = static_cast<EngineeringObjectPlan*>(nullptr); for (auto& value : draft.plans) if (value.objectId == selectedId_) selectedPlan = &value;
    if (!selectedPlan) return reject(error, tr("Create/import the building's structural model before editing its plan."));
    if (cases_->rowCount() > 16 || combinations_->rowCount() > 256 || checks_->rowCount() > 512) return reject(error, tr("Engineering tables exceed the authoring bounds."));
    auto candidate = *selectedPlan; candidate.caseBindings.clear(); candidate.combinations.clear(); candidate.requestedChecks.clear();
    for (int row = 0; row < cases_->rowCount(); ++row) {
        const auto* identity = cases_->item(row, 0); const int original = identity && identity->data(Qt::UserRole).isValid() ? identity->data(Qt::UserRole).toInt() : -1;
        EngineeringCaseBinding binding;
        const auto kind = choice(cases_, row, 4, kindIds(), kindLabels());
        if (kind == "recorded_object_loads") { if (original < 0 || original >= loadedCases_.size() || !loadedCases_[original].recorded) return reject(error, tr("Recorded source identity is missing; bind an admitted result again.")); binding = loadedCases_[original]; }
        else {
            if (kind != "declared_static_resultant") return reject(error, tr("Unknown action kind; choose a declared static action or bind an admitted recorded source."));
            binding.kind = "declared_static_resultant"; EngineeringStaticResultant value; const auto* selected = selectedBuilding(baseModel_); if (!selected) return reject(error, tr("Selected building was removed.")); value.horizontalCrs = selected->horizontalCrs; value.verticalDatum = selected->verticalDatum;
            for (int component = 0; component < 6; ++component) if (!finite(cell(cases_, row, component + 6), value.values[static_cast<std::size_t>(component)], error, tr("Static component"))) return false;
            for (int axis = 0; axis < 3; ++axis) if (!finite(cell(cases_, row, axis + 12), value.referenceXyzM[static_cast<std::size_t>(axis)], error, tr("Static reference"))) return false;
            binding.staticResultant = value;
        }
        binding.id = cell(cases_, row, 0); binding.rfCaseId = cell(cases_, row, 1); binding.actionId = cell(cases_, row, 2); binding.basis = rawCell(cases_, row, 3);
        if (!binding.validate(error)) return false; candidate.caseBindings.append(binding);
    }
    for (int row = 0; row < combinations_->rowCount(); ++row) {
        EngineeringCombinationTerm term; term.caseBindingId = cell(combinations_, row, 2); term.purpose = rawCell(combinations_, row, 4); term.basisReferenceId = cell(combinations_, row, 5); term.clauses = list(combinations_, row, 6);
        if (!finite(cell(combinations_, row, 3), term.coefficient, error, tr("Combination coefficient"))) return false;
        const auto id = cell(combinations_, row, 0), name = rawCell(combinations_, row, 1); EngineeringCombination* combination = nullptr;
        for (auto& item : candidate.combinations) if (item.id == id) combination = &item;
        if (!combination) { EngineeringCombination value; value.id = id; value.name = name; candidate.combinations.append(value); combination = &candidate.combinations.last(); }
        if (combination->name != name) return reject(error, tr("Rows of one combination must have the same explicit name."));
        combination->terms.append(term);
    }
    for (int row = 0; row < checks_->rowCount(); ++row) {
        EngineeringRequestedCheck check; check.checkId = cell(checks_, row, 0); check.combinationIds = list(checks_, row, 1); check.methodId = cell(checks_, row, 2); check.methodVersion = rawCell(checks_, row, 3); check.basisKind = choice(checks_, row, 4, basisIds(), basisLabels()); check.applicability = choice(checks_, row, 5, applicabilityIds(), applicabilityLabels()); check.referenceId = cell(checks_, row, 6); check.clauses = list(checks_, row, 7); check.requiredPropertyIds = list(checks_, row, 8); check.justification = rawCell(checks_, row, 9); candidate.requestedChecks.append(check);
    }
    if (!candidate.validate(error)) return false; *selectedPlan = std::move(candidate); return draft.validate(error);
}
bool EngineeringPanel::pendingModelDraft(ModelDraft& output, QString* error) const
{
    if ((structuralPending_ && !structuralArmed_) || (sourcePending_ && !recordedArmed_)) return reject(error, tr("Apply or discard the pending structural model / recorded-source form before settling the project."));
    auto candidate = baseModel_;
    if (detachPending_) {
        if (!candidate.engineering) return reject(error, tr("The selected engineering plan is no longer in the captured model."));
        auto& plans = candidate.engineering->plans;
        plans.erase(std::remove_if(plans.begin(), plans.end(), [this](const auto& item) { return item.objectId == selectedId_; }), plans.end());
    } else if (planPending_) { auto draft = candidate.engineering.value_or(EngineeringDraft{}); if (!capturePlan(draft, error)) return false; candidate.engineering = std::move(draft); }
    // D merges all participants, then validates the combined model; a source
    // transform may deliberately repair an old geometry/source binding first.
    output = std::move(candidate); return true;
}
bool EngineeringPanel::capturePending(ScenarioModelEdit& output, QString* error) const
{ if (generation_ == std::numeric_limits<quint64>::max()) return reject(error, tr("Editor generation is exhausted. Reopen the view.")); ModelDraft proposed; if (!pendingModelDraft(proposed, error)) return false; output = {baseModel_, std::move(proposed), generation_}; return true; }
ScenarioAuthoringCoordinator::StartResult EngineeringPanel::applyPending(QString* error)
{
    if (!controller_ || !controller_->settlement() || controller_->isRetiring() || controller_->isBusy() || controller_->settlement()->isBusy() || settlementSerial_ == std::numeric_limits<quint64>::max()) {
        reject(error, tr("The shared authoring coordinator is unavailable, busy or retiring.")); return ScenarioAuthoringCoordinator::StartResult::Rejected;
    }
    const auto serial = ++settlementSerial_; settlementPending_ = true; const QPointer<EngineeringPanel> view(this);
    const auto result = controller_->settlement()->settle(error, {}, [view, serial](bool success, const QString& failure) {
        if (!view || view->settlementSerial_ != serial || !view->settlementPending_) return;
        view->settlementPending_ = false; view->refreshActions();
        view->showStatus(success ? tr("All pending views committed as one project operation.") : failure);
        if (!success) emit view->validationFailed(failure);
    });
    if (result != ScenarioAuthoringCoordinator::StartResult::Pending) {
        settlementPending_ = false; refreshActions();
        if (result == ScenarioAuthoringCoordinator::StartResult::Completed) showStatus(tr("All pending views committed as one project operation."));
    }
    return result;
}
ScenarioAuthoringCoordinator::StartResult EngineeringPanel::detachSelectedPlan(
    const std::function<bool(const QString&)>& confirm, QString* error)
{
    const auto rejected = [&](const QString& reason) { reject(error, reason); return ScenarioAuthoringCoordinator::StartResult::Rejected; };
    if (!controller_ || !controller_->settlement() || controller_->isBusy() || controller_->settlement()->isBusy() || controller_->isRetiring() || settlementSerial_ == std::numeric_limits<quint64>::max()) return rejected(tr("Finish/cancel the active operation before detaching a plan, or reopen an exhausted editor."));
    if (structuralPending_ || sourcePending_) return rejected(tr("Apply/discard the structural or recorded-source form before detaching its plan. Its text is retained."));
    if (!baseModel_.engineering || generation_ == std::numeric_limits<quint64>::max()) return rejected(tr("Select an existing engineering plan."));
    const EngineeringObjectPlan* found = nullptr; for (const auto& item : baseModel_.engineering->plans) if (item.objectId == selectedId_) found = &item;
    if (!found || !confirm) return rejected(tr("Select an existing engineering plan and review the detachment preview."));
    const auto selected = *found; const auto generation = generation_; const auto id = selectedId_;
    const auto expectedController = controller_; const QPointer<EngineeringPanel> alive(this);
    const auto controllerSerial = controller_->operationSerial(), settlementSerial = settlementSerial_;
    const QPointer<Project> expectedProject(controller_->settlement()->project());
    const auto capture = expectedProject ? expectedProject->captureScenarioEdit(error) : nullptr;
    const auto epoch = controller_->settlement()->viewEpoch();
    if (!capture) return rejected(tr("Project state does not admit a detachment preview."));
    QStringList recorded;
    for (const auto& item : selected.caseBindings) if (item.recorded) recorded.append(tr("• %1: run %2; snapshot SHA %3").arg(item.id, item.recorded->runId, item.loadSnapshot->expectedSha256));
    const auto preview = tr("Detach engineering plan for building %1?\n\nRemove %2 case bindings, %3 combinations and %4 requested checks from this building.\nRecorded associations:\n%5\n\nRetain the structural asset catalogue (asset %6) and immutable run packages. This command changes project references only; Undo restores the associations.\n\nUnapplied rows for this plan are discarded on success. Other valid pending views are committed in the same Undo operation.")
        .arg(id).arg(selected.caseBindings.size()).arg(selected.combinations.size()).arg(selected.requestedChecks.size()).arg(recorded.isEmpty() ? tr("None") : recorded.join('\n'), selected.modelAssetId);
    const bool accepted = confirm(preview);
    if (!alive) { if (error) *error = tr("The engineering view was closed during confirmation."); return ScenarioAuthoringCoordinator::StartResult::Rejected; }
    if (!accepted) return rejected(tr("Detachment cancelled; the project and local form are unchanged."));
    if (controller_ != expectedController || !controller_->settlement() || controller_->settlement()->project() != expectedProject || controller_->settlement()->viewEpoch() != epoch)
        return rejected(tr("Project or pending views changed while the preview was open. Review the current plan again."));
    if (controller_->isBusy() || controller_->settlement()->isBusy() || controller_->isRetiring() ||
        controller_->operationSerial() != controllerSerial || settlementSerial_ != settlementSerial ||
        settlementSerial_ == std::numeric_limits<quint64>::max())
        return rejected(tr("An operation started or retirement began while the preview was open. Review the plan again after the operation completes."));
    const auto currentCapture = expectedProject ? expectedProject->captureScenarioEdit(error) : nullptr;
    if (!currentCapture || currentCapture->revision() != capture->revision()) return rejected(tr("Accepted Project data changed while the preview was open. Review the current plan again."));
    if (generation_ != generation || selectedId_ != id || !baseModel_.engineering) return rejected(tr("The selected plan changed while its preview was open. Review the current plan again."));
    const EngineeringObjectPlan* current = nullptr; for (const auto& item : baseModel_.engineering->plans) if (item.objectId == id) current = &item;
    if (!current || current->toJson() != selected.toJson()) return rejected(tr("The selected plan changed while its preview was open. Review the current plan again."));
    detachPending_ = planPending_ = true; ++generation_; controller_->settlement()->noteViewEdit(); emit pendingEditsChanged(true);
    return applyPending(error);
}
void EngineeringPanel::discardPendingEdits()
{
    if (controller_ && (controller_->isBusy() || (controller_->settlement() && controller_->settlement()->isBusy()))) { showStatus(tr("Cancel and wait for the current operation before discarding its form.")); return; }
    planPending_ = structuralPending_ = sourcePending_ = detachPending_ = false; if (generation_ != std::numeric_limits<quint64>::max()) ++generation_;
    { const QScopedValueRollback<bool> guard(updating_, true); for (auto* field : source_) field->clear(); sourceBasis_->clear(); }
    if (controller_ && controller_->settlement() && controller_->settlement()->project()) { controller_->settlement()->noteViewEdit(); refreshFromModel(controller_->settlement()->project()->modelDraft()); }
    else refreshFromModel({}); emit pendingEditsChanged(false); showStatus(tr("Local engineering edits discarded."));
}
bool EngineeringPanel::selectBuilding(const QString& id, QString* error)
{
    if (id == selectedId_) return true;
    if (generation_ == std::numeric_limits<quint64>::max()) return reject(error, tr("Editor generation is exhausted. Reopen the view."));
    if (hasPendingEdits() || (controller_ && (controller_->isBusy() || (controller_->settlement() && controller_->settlement()->isBusy())))) return reject(error, tr("Apply/discard local edits and finish/cancel the operation before selecting another building."));
    bool found = false; for (const auto& value : baseModel_.buildings) if (value.id == id) found = true;
    if (!found) return reject(error, tr("Building is not in the accepted project catalogue."));
    selectedId_ = id; ++generation_; refreshFromModel(baseModel_); emit buildingSelectionChanged(id); return true;
}
bool EngineeringPanel::captureStructural(StructuralModelAsset& output, QString* error) const
{
    const auto* selected = selectedBuilding(baseModel_); if (!selected) return reject(error, tr("Select a building first."));
    StructuralModelAsset body; body.modelId = structural_["model_id"]->text().trimmed(); body.modelRevision = structural_["model_revision"]->text(); body.objectId = selectedId_;
    body.horizontalCrs = selected->horizontalCrs; body.verticalDatum = selected->verticalDatum; body.authoringGeometrySha256 = QString::fromLatin1(engineeringGeometrySha256(*selected, error));
    if (!nullable(structural_["mass_kg"]->text(), body.properties.massKg, error, tr("Mass")) || !nullable(structural_["friction_coefficient"]->text(), body.properties.frictionCoefficient, error, tr("Friction")) || !nullable(structural_["bearing_limit_pa"]->text(), body.properties.bearingLimitPa, error, tr("Bearing limit")) || !nullable(structural_["tie_down_capacity_n"]->text(), body.properties.tieDownCapacityN, error, tr("Tie-down capacity"))) return false;
    const QStringList com{structural_["com_x"]->text(), structural_["com_y"]->text(), structural_["com_z"]->text()};
    if (!com[0].trimmed().isEmpty() || !com[1].trimmed().isEmpty() || !com[2].trimmed().isEmpty()) { std::array<double, 3> value; for (int axis = 0; axis < 3; ++axis) if (!finite(com[axis], value[static_cast<std::size_t>(axis)], error, tr("All centre-of-mass coordinates"))) return false; body.properties.centreOfMassXyzM = value; }
    if (!finite(structural_["support_z"]->text(), body.supportZM, error, tr("Support elevation"))) return false;
    const auto raw = polygon_->toPlainText(); if (raw.size() > 256 * 1024) return reject(error, tr("Support footprint text exceeds its authoring bound."));
    for (const auto& line : raw.split('\n')) { if (line.trimmed().isEmpty()) continue; const auto parts = line.trimmed().split(QRegularExpression("[\\s,;]+"), Qt::SkipEmptyParts); double x = 0, y = 0; if (parts.size() != 2 || !finite(parts.value(0), x, error, tr("Support X")) || !finite(parts.value(1), y, error, tr("Support Y"))) return false; body.supportPolygonXyM.append({x, y}); }
    for (int row = 0; row < 5; ++row) { const auto reference = cell(propertyBasis_, row, 1), note = rawCell(propertyBasis_, row, 2); if (!reference.isEmpty() || !note.isEmpty()) body.propertyBasis.append({propertyIds()[row], reference, note}); }
    if (!body.validate(error)) return false; output = std::move(body); return true;
}
void EngineeringPanel::displayStructural(const StructuralModelAsset& value)
{
    const QScopedValueRollback<bool> guard(updating_, true);
    structural_["model_id"]->setText(value.modelId); structural_["model_revision"]->setText(value.modelRevision); structural_["mass_kg"]->setText(optional(value.properties.massKg)); structural_["friction_coefficient"]->setText(optional(value.properties.frictionCoefficient)); structural_["bearing_limit_pa"]->setText(optional(value.properties.bearingLimitPa)); structural_["tie_down_capacity_n"]->setText(optional(value.properties.tieDownCapacityN));
    for (int axis = 0; axis < 3; ++axis) structural_[QStringList{"com_x", "com_y", "com_z"}[axis]]->setText(value.properties.centreOfMassXyzM ? number((*value.properties.centreOfMassXyzM)[static_cast<std::size_t>(axis)]) : QString());
    structural_["support_z"]->setText(number(value.supportZM)); QStringList points; for (const auto& p : value.supportPolygonXyM) points.append(number(p.x()) + ' ' + number(p.y())); polygon_->setPlainText(points.join('\n'));
    for (int row = 0; row < 5; ++row) { put(propertyBasis_, row, 1, {}); put(propertyBasis_, row, 2, {}); for (const auto& basis : value.propertyBasis) if (basis.propertyId == propertyIds()[row]) { put(propertyBasis_, row, 1, basis.referenceId); put(propertyBasis_, row, 2, basis.note); } }
}
void EngineeringPanel::sourceOperation(const std::function<bool(QString*)>& action, bool structural, bool source)
{
    if (!controller_) { showStatus(tr("No engineering controller is attached.")); return; }
    const QScopedValueRollback<bool> arm(operationArmed_, true), structuralArm(structuralArmed_, structural), sourceArm(recordedArmed_, source);
    QString error; if (!action(&error)) { showStatus(error); emit validationFailed(error); }
}
void EngineeringPanel::createStructural()
{ StructuralModelAsset body; QString error; if (!captureStructural(body, &error)) { showStatus(error); emit validationFailed(error); return; } const auto asset = structural_["asset_id"]->text().trimmed(); sourceOperation([this, body, asset](QString* failure) { return controller_->createStructural(selectedId_, asset, body, failure); }, true); }
void EngineeringPanel::importStructural()
{ const QPointer<EngineeringPanel> alive(this); const auto path = QFileDialog::getOpenFileName(this, tr("Structural model JSON"), {}, tr("Structural JSON (*.json)")); if (!alive || path.isEmpty()) return; const auto asset = structural_["asset_id"]->text().trimmed(); sourceOperation([this, path, asset](QString* failure) { return controller_->importStructural(selectedId_, asset, path, failure); }, true); }
void EngineeringPanel::loadStructural()
{
    if (hasPendingEdits()) { showStatus(tr("Apply/discard local edits before reading the current model.")); return; }
    const auto* asset = selectedAsset(baseModel_); const auto* selected = selectedBuilding(baseModel_); if (!controller_ || !asset || !selected) { showStatus(tr("Select a building with a structural asset.")); return; }
    const auto reference = *asset; const auto target = *selected; const auto profile = baseModel_.rfProfile;
    sourceOperation([this, reference, target, profile](QString* failure) { return controller_->loadStructural(reference, target, profile, failure); });
}
void EngineeringPanel::bindRecorded()
{
    if (sourceBasis_->toPlainText().size() > 4096) { showStatus(tr("Load-selection basis exceeds4096 characters.")); return; }
    const auto caseId = source_["case_id"]->text().trimmed(), actionId = source_["action_id"]->text().trimmed(), rf = rfCase_->currentData().toString(), basis = sourceBasis_->toPlainText();
    sourceOperation([this, caseId, actionId, rf, basis](QString* failure) { return controller_->bindRecorded(selectedId_, caseId, rf, actionId, basis, failure); }, false, true);
}
void EngineeringPanel::addStatic()
{
    if (cases_->rowCount() >= 16) { showStatus(tr("A building plan supports at most16 cases.")); return; }
    const int row = cases_->rowCount(); cases_->insertRow(row); for (int column = 0; column < cases_->columnCount(); ++column) put(cases_, row, column, {}, column != 4 && column != 5);
    choiceCell(cases_, row, 4, "declared_static_resultant", kindIds(), kindLabels(), false); put(cases_, row, 5, tr("Declared static resultant"), false); cases_->item(row, 0)->setData(Qt::UserRole, -1); markEdited(false);
}
void EngineeringPanel::addCombination()
{ if (combinations_->rowCount() >= 256) { showStatus(tr("Combination term limit reached.")); return; } const int row = combinations_->rowCount(); combinations_->insertRow(row); for (int column = 0; column < combinations_->columnCount(); ++column) put(combinations_, row, column, {}); markEdited(false); }
void EngineeringPanel::addCheck()
{ if (checks_->rowCount() >= 512) { showStatus(tr("Requested-check limit reached.")); return; } const int row = checks_->rowCount(); checks_->insertRow(row); for (int column = 0; column < checks_->columnCount(); ++column) put(checks_, row, column, {}); choiceCell(checks_, row, 5, "needs_review", applicabilityIds(), applicabilityLabels()); markEdited(false); }
void EngineeringPanel::exportRequest()
{
    if (!controller_) return;
    // Choose a parent, then a NEW child name; the package writer forbids overwrite.
    const QPointer<EngineeringPanel> alive(this); const auto path = QFileDialog::getSaveFileName(this, tr("New request directory (must not exist)")); if (!alive || path.isEmpty()) return;
    sourceOperation([this, path](QString* failure) { return controller_->exportRequest(selectedId_, path, failure); });
}
void EngineeringPanel::operationFinished(quint64 serial, const QString& operation, bool success, const QString& error)
{
    const bool sameOperation = serial == operationSerial_ && (generation_ == operationGeneration_ ||
        (acceptedGeneration_ == operationGeneration_ && generation_ == operationGeneration_ + 1));
    const auto* currentAsset = selectedAsset(baseModel_);
    const bool bodyMatches = currentAsset && controller_ && controller_->loadedModel() &&
        currentAsset->asset.expectedSha256 == controller_->loadedModelSha256() && currentAsset->asset.sizeBytes == controller_->loadedModelBytes() && controller_->loadedModel()->objectId == selectedId_;
    if (success && sameOperation && bodyMatches && (operation == "structural-create" || operation == "structural-import" || operation == "structural-read")) {
        structuralPending_ = false; if (controller_->loadedModel()) displayStructural(*controller_->loadedModel());
    }
    if (success && operation == "recorded-bind" && sameOperation) sourcePending_ = false;
    if (success && controller_ && controller_->settlement() && controller_->settlement()->project() && !hasPendingEdits()) refreshFromModel(controller_->settlement()->project()->modelDraft());
    if (controller_ && controller_->recorded()) { const auto source = controller_->recorded(); sourceInfo_->setText(tr("Recorded run %1; manifest SHA %2; %3 objects; CRS %4; datum %5. Bind by exact object identity; current geometry does not replace recorded geometry.").arg(source->runId, source->manifestSha256).arg(source->series->objectIds().size()).arg(source->series->horizontalCrs(), source->series->verticalDatum())); }
    refreshResults(); refreshActions(); emit pendingEditsChanged(hasPendingEdits());
    showStatus(success ? tr("%1 completed. Draft edits use the shared project Undo/Redo; request/response views remain read-only captured assessments.").arg(operation) : error);
}
void EngineeringPanel::refreshActions()
{
    const bool busy = controller_ && (controller_->isBusy() || (controller_->settlement() && controller_->settlement()->isBusy()));
    const bool idle = controller_ && controller_->settlement() && !busy && !controller_->isRetiring();
    const bool available = idle && !selectedId_.isEmpty(); const bool asset = selectedAsset(baseModel_) != nullptr;
    bool hasPlan = false; if (baseModel_.engineering) for (const auto& item : baseModel_.engineering->plans) if (item.objectId == selectedId_) hasPlan = true;
    for (auto* action : actions_) {
        const auto name = action->objectName(); bool enabled = available;
        if (name == "engineeringOpenRecorded" || name == "engineeringOpenRequest" || name == "engineeringApplyPlan" || name == "engineeringDiscard") enabled = idle;
        else if (name == "engineeringImportResponse") enabled = idle && controller_->request().has_value();
        else if (name == "engineeringBindRecorded") enabled = available && asset && bool(controller_->recorded());
        else if (name == "engineeringDetachPlan") enabled = available && hasPlan;
        else if (name == "engineeringAddStatic" || name == "engineeringRemoveCase" || name == "engineeringAddTerm" || name == "engineeringRemoveTerm" || name == "engineeringAddCheck" || name == "engineeringRemoveCheck" || name == "engineeringExportRequest" || name == "engineeringLoadModel") enabled = available && asset;
        action->setEnabled(enabled);
    }
    buildings_->setEnabled(!busy); cancel_->setEnabled(busy);
}
void EngineeringPanel::refreshResults()
{
    results_->setRowCount(0);
    if (!controller_ || !controller_->request()) { requestInfo_->setText(tr("No captured request. Export this building or open an exact saved request package.")); completenessInfo_->setText(tr("No response admitted.")); return; }
    const auto& request = *controller_->request(); requestInfo_->setText(tr("Request %1; exact manifest SHA %2; captured object %3; CRS %4; datum %5; directory %6. Later project edits do not retarget this request.").arg(request.requestId, controller_->requestManifestSha256(), request.building.id, request.building.horizontalCrs, request.building.verticalDatum, controller_->requestDirectory()));
    if (!controller_->response()) { completenessInfo_->setText(tr("No response admitted. Requested checks have not been executed by this UI.")); return; }
    const auto& response = *controller_->response(); const auto& summary = controller_->completeness();
    const auto coverageLabel = response.coverageStatus == "complete" ? tr("complete") : tr("partial");
    completenessInfo_->setText(tr("Declared provider %1 version %2; row coverage %3. Complete: %4; failures: %5; PASS %6, FAIL %7, NEEDS_INPUT %8, NOT_EXECUTED %9, NOT_APPLICABLE %10. No overall RF compliance conclusion.").arg(response.providerName, response.providerVersion, coverageLabel, summary.isComplete ? tr("yes") : tr("no"), summary.hasFailures ? tr("yes") : tr("no")).arg(summary.passed.count(true)).arg(summary.failed.count(true)).arg(summary.needsInput.count(true)).arg(summary.notExecuted.count(true)).arg(summary.notApplicable.count(true)));
    results_->setRowCount(static_cast<int>(summary.rowKeys.size()));
    for (int row = 0; row < results_->rowCount(); ++row) {
        const auto key = summary.rowKeys[row]; const auto slash = key.indexOf('/'); const auto combination = key.first(slash), check = key.mid(slash + 1);
        const EngineeringResultRow* supplied = nullptr; for (const auto& value : response.rows) if (value.combinationId == combination && value.checkId == check) supplied = &value;
        put(results_, row, 0, request.building.id, false); put(results_, row, 1, combination, false); put(results_, row, 2, check, false);
        const auto status = supplied ? supplied->status : EngineeringCheckStatus::NotExecuted;
        put(results_, row, 3, displayedCheckStatus(status), false);
        const auto quantity = [](const std::optional<EngineeringQuantity>& value) { return value ? number(value->value) + ' ' + value->units : QStringLiteral("—"); };
        put(results_, row, 4, supplied ? quantity(supplied->demand) : QStringLiteral("—"), false); put(results_, row, 5, supplied ? quantity(supplied->resistance) : QStringLiteral("—"), false);
        put(results_, row, 6, supplied && supplied->reportedUtilization ? number(*supplied->reportedUtilization) : QStringLiteral("—"), false);
        QString governing; if (supplied && supplied->governing) { const auto& g = *supplied->governing; governing = tr("%1; index %2; step %3; t=%4 s").arg(g.caseBindingId).arg(g.index).arg(g.completedStep).arg(number(g.timeS)); }
        put(results_, row, 7, governing, false); put(results_, row, 8, supplied ? supplied->missingInputIds.join("; ") : QString(), false);
        put(results_, row, 9, supplied ? supplied->reason + (supplied->limitations.isEmpty() ? QString() : " | " + supplied->limitations.join("; ")) : tr("No response row supplied; assessment remains incomplete."), false); put(results_, row, 10, supplied ? supplied->evidenceArtifactIds.join("; ") : QString(), false);
        results_->item(row, 3)->setBackground(status == EngineeringCheckStatus::Fail ? QColor(255, 215, 215) : status == EngineeringCheckStatus::Pass ? QColor(215, 245, 220) : status == EngineeringCheckStatus::NeedsInput ? QColor(255, 238, 190) : QColor(230, 235, 240));
    }
}
