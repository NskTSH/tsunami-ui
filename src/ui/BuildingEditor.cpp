#include "BuildingEditor.h"
#include "PropertyGrid.h"

#include "model/ModelDraft.h"
#include "model/Project.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QCoreApplication>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace {
enum ReferenceColumn { RefId, RefDesignation, RefEdition, RefAmendments, RefClauses,
    RefSource, RefHash, RefApplicability, RefJustification, ReferenceColumns };
enum CaseColumn { CaseId, CaseName, CaseDirection, CaseWaterLevel, CaseDescription, CaseColumns };
constexpr int UnknownObjectKindRole = Qt::UserRole + 1;

QString Number(double value) { return QString::number(value, 'g', 17); }
QString NewId(const QString& prefix)
{
    return prefix + QUuid::createUuid().toString(QUuid::WithoutBraces);
}
const BuildingModel* FindBuilding(const ModelDraft& draft, const QString& id)
{
    for (const auto& building : draft.buildings) if (building.id == id) return &building;
    return nullptr;
}
QString Cell(const QTableWidget* table, int row, int column)
{
    const auto* item = table->item(row, column);
    return item ? item->text().trimmed() : QString{};
}
void SetCell(QTableWidget* table, int row, int column, const QString& text)
{
    table->setItem(row, column, new QTableWidgetItem(text));
}
QStringList List(const QString& text)
{
    QStringList result;
    for (const auto& item : text.split(';', Qt::SkipEmptyParts)) {
        const auto trimmed = item.trimmed();
        if (!trimmed.isEmpty()) result.append(trimmed);
    }
    return result;
}
void SetListCell(QTableWidget* table, int row, int column, const QStringList& values)
{
    auto* item = new QTableWidgetItem(values.join(QStringLiteral("; ")));
    item->setData(Qt::UserRole, values);
    table->setItem(row, column, item);
}
QStringList ListCell(const QTableWidget* table, int row, int column)
{
    const auto* item = table->item(row, column);
    if (item && item->data(Qt::UserRole).isValid()) {
        const auto original = item->data(Qt::UserRole).toStringList();
        if (item->text().trimmed() == original.join(QStringLiteral("; ")).trimmed()) return original;
    }
    return List(Cell(table, row, column));
}
bool ReadNumber(const QString& text, double& output, QString* error, const QString& label)
{
    bool converted = false;
    const double value = text.trimmed().toDouble(&converted);
    if (!converted || !std::isfinite(value)) {
        if (error) *error = QObject::tr("%1 requires a finite number (decimal point '.').").arg(label);
        return false;
    }
    output = value;
    return true;
}
bool ReadOptional(const QString& text, std::optional<double>& output,
                  QString* error, const QString& label)
{
    if (text.trimmed().isEmpty()) { output.reset(); return true; }
    double value = 0;
    if (!ReadNumber(text, value, error, label)) return false;
    output = value;
    return true;
}
QPushButton* Button(const QString& text, const char* name)
{
    auto* button = new QPushButton(text);
    button->setObjectName(QString::fromLatin1(name));
    return button;
}
QTableWidget* Table(const char* name, const QStringList& labels)
{
    auto* table = new QTableWidget(0, static_cast<int>(labels.size()));
    table->setObjectName(QString::fromLatin1(name));
    table->setHorizontalHeaderLabels(labels);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    table->setWordWrap(false);
    return table;
}

void AddTextArea(PropertyGrid* grid, QTreeWidgetItem* category, const QString& name, QPlainTextEdit* editor)
{
    auto* row = new QWidget;
    auto* layout = new QVBoxLayout(row);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);
    auto* label = new QLabel(name);
    label->setWordWrap(true);
    label->setBuddy(editor);
    layout->addWidget(label);
    layout->addWidget(editor);
    grid->addSpanningRow(category, row);
}
}

class BuildingFootprintPreview final : public QWidget
{
    Q_DECLARE_TR_FUNCTIONS(BuildingFootprintPreview)

public:
    explicit BuildingFootprintPreview(QWidget* parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("buildingFootprintPreview"));
        setMinimumHeight(150);
    }
    void setFootprint(const QString& text)
    {
        points_.clear();
        valid_ = true;
        for (const auto& line : text.split(QLatin1Char('\n'))) {
            if (line.trimmed().isEmpty()) continue;
            const auto parts = line.trimmed().split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts);
            double x = 0, y = 0;
            if (parts.size() != 2 || !ReadNumber(parts.value(0), x, nullptr, {}) ||
                !ReadNumber(parts.value(1), y, nullptr, {}) || std::abs(x) > 1e12 || std::abs(y) > 1e12 ||
                points_.size() >= BuildingModel::MaximumVertices) {
                points_.clear(); valid_ = false; break;
            }
            points_.append(QPointF(x, y));
        }
        update();
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().base());
        painter.setPen(palette().text().color());
        if (!valid_ || points_.size() < 3) {
            painter.drawText(rect().adjusted(8, 8, -8, -8), Qt::AlignCenter,
                valid_ ? tr("Footprint preview — Cartesian metres") : tr("Invalid footprint input"));
            return;
        }
        double west = points_.first().x(), east = west, south = points_.first().y(), north = south;
        for (const auto& point : points_) {
            west = std::min(west, point.x()); east = std::max(east, point.x());
            south = std::min(south, point.y()); north = std::max(north, point.y());
        }
        const QRectF canvas = QRectF(rect()).adjusted(18, 12, -18, -34);
        const double scale = std::min(canvas.width() / std::max(1.0, east - west),
                                       canvas.height() / std::max(1.0, north - south));
        const QPointF center = canvas.center();
        const QPointF modelCenter((west + east) / 2.0, (south + north) / 2.0);
        QPainterPath path;
        for (qsizetype index = 0; index < points_.size(); ++index) {
            const auto point = points_.at(index) - modelCenter;
            const QPointF display = center + QPointF(point.x() * scale, -point.y() * scale);
            if (index == 0) path.moveTo(display); else path.lineTo(display);
        }
        path.closeSubpath();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(QColor(90, 145, 190, 80));
        painter.setPen(QPen(QColor(35, 90, 135), 1.5));
        painter.drawPath(path);
        painter.setPen(palette().text().color());
        painter.drawText(rect().adjusted(6, height() - 27, -6, -4), Qt::AlignCenter,
            tr("X %1…%2 m; Y %3…%4 m").arg(west, 0, 'g', 5).arg(east, 0, 'g', 5).arg(south, 0, 'g', 5).arg(north, 0, 'g', 5));
    }
private:
    QVector<QPointF> points_;
    bool valid_ = true;
};

BuildingEditor::BuildingEditor(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("buildingEditor"));
    auto* layout = new QVBoxLayout(this);
    auto* note = new QLabel(tr("Tsunami loads and structural checks require a calculation provider."));
    note->setWordWrap(true);
    layout->addWidget(note);
    auto* tabs = new QTabWidget;
    tabs->setObjectName(QStringLiteral("buildingEditorTabs"));
    layout->addWidget(tabs, 1);

    auto* buildingsPage = new QWidget;
    auto* buildingsLayout = new QVBoxLayout(buildingsPage);
    auto* actions = new QHBoxLayout;
    auto* add = Button(tr("New building"), "buildingAdd");
    auto* duplicate = Button(tr("Duplicate"), "buildingDuplicate");
    auto* remove = Button(tr("Remove"), "buildingRemove");
    actions->addWidget(add); actions->addWidget(duplicate); actions->addWidget(remove);
    actions->addStretch();
    buildingsLayout->addLayout(actions);
    auto* splitter = new QSplitter(Qt::Vertical);
    splitter->setChildrenCollapsible(false);
    catalog_ = new QListWidget;
    catalog_->setObjectName(QStringLiteral("buildingCatalog"));
    splitter->addWidget(catalog_);
    auto* form = new PropertyGrid;
    buildingForm_ = form;
    form->setObjectName(QStringLiteral("buildingPropertyGrid"));
    auto buildingText = [this, form](QTreeWidgetItem* category, const QString& key,
            const QString& label, bool readOnly = false) {
        auto* input = new QLineEdit;
        input->setObjectName(QStringLiteral("building_") + key);
        input->setAccessibleName(label);
        input->setReadOnly(readOnly);
        buildingText_.insert(key, input);
        form->addRow(category, label, input);
        if (!readOnly) connect(input, &QLineEdit::textChanged, this, [this] { markBuildingEdited(); });
        return input;
    };
    auto* identity = form->addCategory(tr("Identity"));
    buildingText(identity, "id", tr("Object ID"), true);
    buildingText(identity, "name", tr("Name"));
    buildingText(identity, "type", tr("Object type"));
    buildingText(identity, "purpose", tr("Purpose"));
    auto* coordinates = form->addCategory(tr("Coordinates"));
    buildingText(coordinates, "horizontal_crs", tr("Cartesian CRS (metres)"));
    buildingText(coordinates, "vertical_datum", tr("Vertical datum"));
    auto* geometry = form->addCategory(tr("Geometry"));
    footprint_ = new QPlainTextEdit;
    footprint_->setObjectName(QStringLiteral("building_footprint"));
    footprint_->setPlaceholderText(tr("0 0\n10 0\n10 10\n0 10"));
    footprint_->setFixedHeight(footprint_->fontMetrics().lineSpacing() * 6 + 12);
    AddTextArea(form, geometry, tr("Footprint vertices (m), one X Y pair per line"), footprint_);
    footprintPreview_ = new BuildingFootprintPreview;
    form->addSpanningRow(geometry, footprintPreview_);
    connect(footprint_, &QPlainTextEdit::textChanged, this, [this] {
        footprintPreview_->setFootprint(footprint_->toPlainText());
        markBuildingEdited();
    });
    buildingText(geometry, "base_elevation", tr("Base elevation (m)"));
    buildingText(geometry, "height", tr("Height (m)"));
    buildingText(geometry, "floor_elevation", tr("Floor elevation (m)"))->setPlaceholderText(tr("Optional"));
    buildingText(geometry, "openings_fraction", tr("Openings fraction (0 to 1)"));
    buildingText(geometry, "orientation_degrees", tr("Principal orientation (°)"));
    auto* orientationNote = new QLabel(tr("The footprint uses world coordinates. Changing the orientation leaves the vertices in place."));
    orientationNote->setWordWrap(true);
    form->addSpanningRow(geometry, orientationNote);
    auto* flow = form->addCategory(tr("Flow and structure"));
    representation_ = new QComboBox;
    representation_->setObjectName(QStringLiteral("building_representation"));
    representation_->addItem(tr("Rigid obstacle"), QStringLiteral("rigid_obstacle"));
    representation_->addItem(tr("Face barrier"), QStringLiteral("face_barrier"));
    representation_->addItem(tr("Porous approximation"), QStringLiteral("porous_approximation"));
    const auto representationLabel = tr("Planned flow representation");
    representation_->setAccessibleName(representationLabel);
    form->addRow(flow, representationLabel, representation_);
    connect(representation_, &QComboBox::currentIndexChanged, this, [this] { markBuildingEdited(); });
    buildingText(flow, "material", tr("Material and structure"));
    buildingText(flow, "foundation", tr("Foundation and soil"));
    buildingText(flow, "structural_reference", tr("Structural model reference"));
    buildingText(flow, "geometry_source", tr("Geometry source"));
    buildingNotes_ = new QPlainTextEdit;
    buildingNotes_->setObjectName(QStringLiteral("building_notes"));
    buildingNotes_->setFixedHeight(buildingNotes_->fontMetrics().lineSpacing() * 4 + 12);
    buildingNotes_->setAccessibleName(tr("Notes"));
    form->addSpanningRow(form->addCategory(tr("Notes")), buildingNotes_);
    connect(buildingNotes_, &QPlainTextEdit::textChanged, this, [this] { markBuildingEdited(); });
    splitter->addWidget(form);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({84, 480});
    buildingsLayout->addWidget(splitter, 1);
    tabs->addTab(buildingsPage, tr("Buildings"));

    auto* rfTabs = new QTabWidget;
    rfTabs->setObjectName(QStringLiteral("rfProfileTabs"));
    auto* rfForm = new PropertyGrid;
    rfForm->setObjectName(QStringLiteral("rfDesignBasisPropertyGrid"));
    auto* profile = rfForm->addCategory(tr("Profile"));
    auto* rfNote = new QLabel(tr("This profile is a draft. It records applicability and review details without calculating structural compliance."));
    rfNote->setWordWrap(true);
    rfForm->addSpanningRow(profile, rfNote);
    auto rfText = [this, rfForm](QTreeWidgetItem* category, const QString& key, const QString& label) {
        auto* input = new QLineEdit;
        input->setObjectName(QStringLiteral("rfProfile_") + key);
        input->setAccessibleName(label);
        rfText_.insert(key, input);
        rfForm->addRow(category, label, input);
        connect(input, &QLineEdit::textChanged, this, [this] { markRfEdited(); });
        return input;
    };
    rfText(profile, "profile_id", tr("Profile ID"));
    rfText(profile, "profile_version", tr("Profile version"));
    rfObjectKind_ = new QComboBox;
    rfObjectKind_->setObjectName(QStringLiteral("rfProfile_object_kind"));
    rfObjectKind_->setAccessibleName(tr("Object kind"));
    rfObjectKind_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    rfObjectKind_->addItem(tr("Ordinary coastal building"), QStringLiteral("ordinary_coastal_building"));
    rfObjectKind_->addItem(tr("Hydraulic structure"), QStringLiteral("hydraulic_structure"));
    rfObjectKind_->addItem(tr("Bridge"), QStringLiteral("bridge"));
    rfObjectKind_->addItem(tr("Special structure"), QStringLiteral("special_structure"));
    rfObjectKind_->addItem(tr("Evacuation structure"), QStringLiteral("evacuation_structure"));
    rfForm->addRow(profile, rfObjectKind_->accessibleName(), rfObjectKind_);
    connect(rfObjectKind_, &QComboBox::currentIndexChanged, this, [this] { markRfEdited(); });
    rfText(profile, "project_stage", tr("Project stage"));
    rfText(profile, "project_date", tr("Project date"))->setPlaceholderText(tr("YYYY-MM-DD"));
    rfText(profile, "classification_system", tr("Classification system"));
    rfText(profile, "object_class", tr("Object class"));
    auto* review = rfForm->addCategory(tr("Review"));
    rfText(review, "reviewed_by", tr("Profile reviewer"));
    rfText(review, "reviewed_on", tr("Review date"))->setPlaceholderText(tr("YYYY-MM-DD"));
    catalogDate_ = new QLabel;
    catalogDate_->setObjectName(QStringLiteral("rfProfile_catalogCheckedOn"));
    rfForm->addRow(review, tr("Catalogue checked"), catalogDate_, tr("Date the default catalogue metadata was checked."));
    auto* basis = rfForm->addCategory(tr("Basis and notes"));
    rfBasis_ = new QPlainTextEdit;
    rfBasis_->setObjectName(QStringLiteral("rfProfile_application_basis"));
    rfBasis_->setFixedHeight(rfBasis_->fontMetrics().lineSpacing() * 4 + 12);
    AddTextArea(rfForm, basis, tr("Applicability basis"), rfBasis_);
    rfNotes_ = new QPlainTextEdit;
    rfNotes_->setObjectName(QStringLiteral("rfProfile_notes"));
    rfNotes_->setFixedHeight(rfNotes_->fontMetrics().lineSpacing() * 4 + 12);
    AddTextArea(rfForm, basis, tr("Assumptions and notes"), rfNotes_);
    connect(rfBasis_, &QPlainTextEdit::textChanged, this, [this] { markRfEdited(); });
    connect(rfNotes_, &QPlainTextEdit::textChanged, this, [this] { markRfEdited(); });
    rfTabs->addTab(rfForm, tr("Design basis"));

    auto* refsPage = new QWidget;
    auto* refsLayout = new QVBoxLayout(refsPage);
    auto* refsNote = new QLabel(tr("Keep the selected edition, amendments and clauses. List entries are separated with ';'. Applicability: needs_review, applicable or not_applicable; exclusion requires a reason."));
    refsNote->setWordWrap(true);
    refsLayout->addWidget(refsNote);
    references_ = Table("rfProfileReferences", {tr("ID"), tr("Document"), tr("Edition"), tr("Amendments"),
        tr("Clauses"), tr("Source URL"), tr("Source SHA-256"), tr("Applicability"), tr("Justification")});
    refsLayout->addWidget(references_, 1);
    auto* refsActions = new QHBoxLayout;
    auto* addReference = Button(tr("Add document"), "rfReferenceAdd");
    auto* removeReference = Button(tr("Remove document"), "rfReferenceRemove");
    refsActions->addWidget(addReference); refsActions->addWidget(removeReference); refsActions->addStretch();
    refsLayout->addLayout(refsActions);
    connect(references_, &QTableWidget::itemChanged, this, [this] { markRfEdited(); });
    connect(addReference, &QPushButton::clicked, this, &BuildingEditor::addReferenceRow);
    connect(removeReference, &QPushButton::clicked, this, [this] {
        if (references_->currentRow() >= 0) { references_->removeRow(references_->currentRow()); markRfEdited(); }
    });
    rfTabs->addTab(refsPage, tr("Normative references"));

    auto* casesPage = new QWidget;
    auto* casesLayout = new QVBoxLayout(casesPage);
    auto* casesNote = new QLabel(tr("Design cases record the agreed inputs and assumptions. Empty direction or water level means unspecified, not zero."));
    casesNote->setWordWrap(true);
    casesLayout->addWidget(casesNote);
    cases_ = Table("rfProfileCases", {tr("ID"), tr("Name"), tr("Direction [deg]"), tr("Water level [m]"), tr("Description / source")});
    casesLayout->addWidget(cases_, 1);
    auto* casesActions = new QHBoxLayout;
    auto* addCase = Button(tr("Add case"), "rfCaseAdd");
    auto* removeCase = Button(tr("Remove case"), "rfCaseRemove");
    casesActions->addWidget(addCase); casesActions->addWidget(removeCase); casesActions->addStretch();
    casesLayout->addLayout(casesActions);
    connect(cases_, &QTableWidget::itemChanged, this, [this] { markRfEdited(); });
    connect(addCase, &QPushButton::clicked, this, &BuildingEditor::addCaseRow);
    connect(removeCase, &QPushButton::clicked, this, [this] {
        if (cases_->currentRow() >= 0) { cases_->removeRow(cases_->currentRow()); markRfEdited(); }
    });
    rfTabs->addTab(casesPage, tr("Design cases"));
    tabs->addTab(rfTabs, tr("RF profile"));

    auto* commitActions = new QHBoxLayout;
    auto* apply = Button(tr("Apply edits to project"), "buildingApply");
    auto* discard = Button(tr("Discard local edits"), "buildingDiscard");
    commitActions->addWidget(apply); commitActions->addWidget(discard); commitActions->addStretch();
    layout->addLayout(commitActions);
    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("buildingEditorStatus"));
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(status_);
    connect(add, &QPushButton::clicked, this, &BuildingEditor::newBuilding);
    connect(duplicate, &QPushButton::clicked, this, &BuildingEditor::duplicateBuilding);
    connect(remove, &QPushButton::clicked, this, [this] {
        QString error;
        if (!selectedId_.isEmpty()) removeBuilding(selectedId_, &error);
    });
    connect(apply, &QPushButton::clicked, this, [this] { QString error; commitPendingEdits(&error); });
    connect(discard, &QPushButton::clicked, this, &BuildingEditor::discardPendingEdits);
    connect(catalog_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* current) {
        if (updating_ || !current) return;
        const QString id = current->data(Qt::UserRole).toString();
        QString error;
        if (!selectBuilding(id, &error)) rebuildCatalog();
    });
    setProject(nullptr);
}

void BuildingEditor::setProject(Project* project)
{
    if (project_) disconnect(project_, nullptr, this, nullptr);
    project_ = project;
    buildingPending_ = false; rfPending_ = false; selectedId_.clear(); buildingExisted_ = false;
    authoringOverride_.reset();authoringBaseline_.reset();noteAuthoringEdit();
    if (project_) {
        connect(project_, &Project::modelDraftChanged, this, &BuildingEditor::projectDraftChanged);
        connect(project_, &QObject::destroyed, this, [this] { setProject(nullptr); });
        if (!project_->modelDraft().buildings.isEmpty()) selectedId_ = project_->modelDraft().buildings.first().id;
    }
    setEnabled(project_ != nullptr);
    rebuildCatalog();
    if (project_) loadRfProfile(project_->modelDraft().rfProfile);
    else loadRfProfile(RfDesignProfile{});
    const auto* selected = project_ ? FindBuilding(project_->modelDraft(), selectedId_) : nullptr;
    buildingExisted_ = selected != nullptr;
    loadBuilding(selected);
    emit pendingEditsChanged(false);
    refreshStatus();
}

Project* BuildingEditor::project() const { return project_.data(); }

bool BuildingEditor::fail(QString* error, const QString& message)
{
    if (error) *error = message;
    refreshStatus(message);
    emit validationFailed(message);
    return false;
}

void BuildingEditor::refreshStatus(const QString& message)
{
    if (!message.isEmpty()) { status_->setText(message); return; }
    if (!project_) { status_->setText(tr("No project.")); return; }
    if (rfObjectKind_->currentData(UnknownObjectKindRole).toBool()) {
        status_->setText(tr("Unknown RF object kind: %1. Select a supported kind to apply profile changes.")
            .arg(rfObjectKind_->currentData().toString()));
        return;
    }
    status_->setText(hasPendingEdits()
        ? tr("Local edits are not yet in the project. Apply or discard them before changing the document.")
        : tr("%1 building(s). RF profile: draft; structural checks have not been executed.").arg(project_->modelDraft().buildings.size()));
}

void BuildingEditor::markBuildingEdited()
{
    if (updating_ || selectedId_.isEmpty()) return;
    const bool wasPending = hasPendingEdits();
    if(sharedAuthoringCommit_ && !wasPending && project_)authoringBaseline_=project_->modelDraft();
    buildingPending_ = true;
    noteAuthoringEdit();
    if (sharedAuthoringCommit_ || !wasPending) emit pendingEditsChanged(true);
    refreshStatus();
}
void BuildingEditor::markRfEdited()
{
    if (updating_) return;
    const bool wasPending = hasPendingEdits();
    if(sharedAuthoringCommit_ && !wasPending && project_)authoringBaseline_=project_->modelDraft();
    rfPending_ = true;
    noteAuthoringEdit();
    if (sharedAuthoringCommit_ || !wasPending) emit pendingEditsChanged(true);
    refreshStatus();
}

void BuildingEditor::rebuildCatalog()
{
    const QScopedValueRollback<bool> updating(updating_, true);
    catalog_->clear();
    if (!project_) return;
    for (const auto& building : project_->modelDraft().buildings) {
        auto* item = new QListWidgetItem(building.name.isEmpty() ? building.id : building.name, catalog_);
        item->setData(Qt::UserRole, building.id);
        item->setToolTip(building.id);
        if (building.id == selectedId_) catalog_->setCurrentItem(item);
    }
}

void BuildingEditor::loadBuilding(const BuildingModel* building)
{
    const QScopedValueRollback<bool> updating(updating_, true);
    loadedBuilding_ = building ? *building : BuildingModel{};
    buildingForm_->setEnabled(building != nullptr);
    const auto& value = loadedBuilding_;
    const QHash<QString, QString> values{{"id", value.id}, {"name", value.name}, {"type", value.displayType()},
        {"purpose", value.purpose}, {"horizontal_crs", value.horizontalCrs}, {"vertical_datum", value.verticalDatum},
        {"base_elevation", Number(value.baseElevation)}, {"height", Number(value.height)},
        {"floor_elevation", value.floorElevation ? Number(*value.floorElevation) : QString{}},
        {"openings_fraction", Number(value.openingsFraction)}, {"orientation_degrees", Number(value.orientationDegrees)},
        {"material", value.material}, {"foundation", value.foundation}, {"structural_reference", value.structuralReference},
        {"geometry_source", value.geometrySource}};
    for (auto it = values.cbegin(); it != values.cend(); ++it) buildingText_.value(it.key())->setText(it.value());
    QStringList vertices;
    for (const auto& point : value.footprint) vertices.append(Number(point.x()) + QLatin1Char(' ') + Number(point.y()));
    footprint_->setPlainText(vertices.join(QLatin1Char('\n')));
    representation_->setCurrentIndex(representation_->findData(value.representation));
    buildingNotes_->setPlainText(value.notes);
}

void BuildingEditor::loadRfProfile(const RfDesignProfile& value)
{
    const QScopedValueRollback<bool> updating(updating_, true);
    loadedRf_ = value;
    const QHash<QString, QString> values{{"profile_id", value.profileId}, {"profile_version", value.profileVersion},
        {"project_stage", value.projectStage}, {"project_date", value.projectDate},
        {"classification_system", value.classificationSystem}, {"object_class", value.objectClass},
        {"reviewed_by", value.reviewedBy}, {"reviewed_on", value.reviewedOn}};
    for (auto it = values.cbegin(); it != values.cend(); ++it) rfText_.value(it.key())->setText(it.value());
    const int lastKind = rfObjectKind_->count() - 1;
    if (rfObjectKind_->itemData(lastKind, UnknownObjectKindRole).toBool())
        rfObjectKind_->removeItem(lastKind);
    int kindIndex = rfObjectKind_->findData(value.objectKind);
    if (kindIndex < 0) {
        kindIndex = rfObjectKind_->count();
        rfObjectKind_->addItem(tr("Unknown object kind: %1").arg(value.objectKind), value.objectKind);
        rfObjectKind_->setItemData(kindIndex, true, UnknownObjectKindRole);
    }
    rfObjectKind_->setCurrentIndex(kindIndex);
    rfBasis_->setPlainText(value.applicationBasis);
    rfNotes_->setPlainText(value.notes);
    catalogDate_->setText(value.catalogCheckedOn);
    references_->setRowCount(static_cast<int>(value.references.size()));
    int row = 0;
    for (const auto& reference : value.references) {
        const QStringList cells{reference.id, reference.designation, reference.edition,
            reference.amendments.join("; "), reference.clauses.join("; "), reference.sourceUrl,
            reference.sourceSha256, reference.applicability, reference.justification};
        for (int column = 0; column < cells.size(); ++column) SetCell(references_, row, column, cells.at(column));
        SetListCell(references_, row, RefAmendments, reference.amendments);
        SetListCell(references_, row, RefClauses, reference.clauses);
        ++row;
    }
    cases_->setRowCount(static_cast<int>(value.cases.size()));
    row = 0;
    for (const auto& designCase : value.cases) {
        const QStringList cells{designCase.id, designCase.name,
            designCase.directionDegrees ? Number(*designCase.directionDegrees) : QString{},
            designCase.waterLevel ? Number(*designCase.waterLevel) : QString{}, designCase.description};
        for (int column = 0; column < cells.size(); ++column) SetCell(cases_, row, column, cells.at(column));
        ++row;
    }
}

void BuildingEditor::projectDraftChanged()
{
    if (publishing_ || !project_) return;
    if (!buildingPending_) {
        const auto* current = FindBuilding(project_->modelDraft(), selectedId_);
        if (!current) {
            selectedId_ = project_->modelDraft().buildings.isEmpty() ? QString{} : project_->modelDraft().buildings.first().id;
            current = FindBuilding(project_->modelDraft(), selectedId_);
        }
        buildingExisted_ = current != nullptr;
        loadBuilding(current);
    }
    rebuildCatalog();
    if (!rfPending_) loadRfProfile(project_->modelDraft().rfProfile);
    refreshStatus();
    emit buildingsChanged();
}

bool BuildingEditor::captureBuilding(BuildingModel& output, QString* error) const
{
    output = loadedBuilding_;
    auto text = [this](const QString& key) { return buildingText_.value(key)->text().trimmed(); };
    output.name = text("name"); output.purpose = text("purpose");
    const QString shownType = text("type");
    if (shownType != loadedBuilding_.displayType().trimmed()) output.type = shownType;
    output.horizontalCrs = text("horizontal_crs"); output.verticalDatum = text("vertical_datum");
    output.material = text("material"); output.foundation = text("foundation");
    output.structuralReference = text("structural_reference"); output.geometrySource = text("geometry_source");
    output.notes = buildingNotes_->toPlainText();
    output.representation = representation_->currentData().toString();
    if (!ReadNumber(text("base_elevation"), output.baseElevation, error, tr("Base elevation")) ||
        !ReadNumber(text("height"), output.height, error, tr("Height")) ||
        !ReadOptional(text("floor_elevation"), output.floorElevation, error, tr("Floor elevation")) ||
        !ReadNumber(text("openings_fraction"), output.openingsFraction, error, tr("Openings fraction")) ||
        !ReadNumber(text("orientation_degrees"), output.orientationDegrees, error, tr("Orientation"))) return false;
    output.footprint.clear();
    const auto lines = footprint_->toPlainText().split(QLatin1Char('\n'));
    for (const auto& line : lines) {
        if (line.trimmed().isEmpty()) continue;
        const auto parts = line.trimmed().split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts);
        double x = 0, y = 0;
        if (parts.size() != 2) {
            if (error) *error = tr("Each footprint line must contain exactly X Y in metres.");
            return false;
        }
        if (!ReadNumber(parts.at(0), x, error, tr("Footprint X")) ||
            !ReadNumber(parts.at(1), y, error, tr("Footprint Y"))) return false;
        if (output.footprint.size() >= BuildingModel::MaximumVertices) {
            if (error) *error = tr("The footprint exceeds its vertex limit.");
            return false;
        }
        output.footprint.append(QPointF(x, y));
    }
    return output.validate(error);
}

bool BuildingEditor::captureRfProfile(RfDesignProfile& output, QString* error) const
{
    output = loadedRf_;
    auto text = [this](const QString& key) { return rfText_.value(key)->text().trimmed(); };
    output.profileId = text("profile_id"); output.profileVersion = text("profile_version");
    output.objectKind = rfObjectKind_->currentData().toString();
    if (rfObjectKind_->currentData(UnknownObjectKindRole).toBool()) {
        if (error) *error = tr("Unknown RF object kind: %1. Select a supported kind to apply profile changes.")
            .arg(output.objectKind);
        return false;
    }
    output.projectStage = text("project_stage"); output.projectDate = text("project_date");
    output.classificationSystem = text("classification_system"); output.objectClass = text("object_class");
    output.reviewedBy = text("reviewed_by"); output.reviewedOn = text("reviewed_on");
    output.applicationBasis = rfBasis_->toPlainText(); output.notes = rfNotes_->toPlainText();
    output.references.clear();
    for (int row = 0; row < references_->rowCount(); ++row) {
        RfNormativeReference reference;
        reference.id = Cell(references_, row, RefId); reference.designation = Cell(references_, row, RefDesignation);
        reference.edition = Cell(references_, row, RefEdition); reference.amendments = ListCell(references_, row, RefAmendments);
        reference.clauses = ListCell(references_, row, RefClauses); reference.sourceUrl = Cell(references_, row, RefSource);
        reference.sourceSha256 = Cell(references_, row, RefHash); reference.applicability = Cell(references_, row, RefApplicability);
        reference.justification = Cell(references_, row, RefJustification);
        output.references.append(reference);
    }
    output.cases.clear();
    for (int row = 0; row < cases_->rowCount(); ++row) {
        RfDesignCase designCase;
        designCase.id = Cell(cases_, row, CaseId); designCase.name = Cell(cases_, row, CaseName);
        designCase.description = Cell(cases_, row, CaseDescription);
        if (!ReadOptional(Cell(cases_, row, CaseDirection), designCase.directionDegrees, error, tr("Case direction")) ||
            !ReadOptional(Cell(cases_, row, CaseWaterLevel), designCase.waterLevel, error, tr("Case water level"))) return false;
        output.cases.append(designCase);
    }
    return output.validate(error);
}

bool BuildingEditor::commitPendingEdits(QString* error)
{
    if (error) error->clear();
    if(sharedAuthoringCommit_)return sharedAuthoringCommit_(error);
    if (!hasPendingEdits()) return true;
    if (!project_) return fail(error, tr("No project is attached."));
    ModelDraft candidate = project_->modelDraft();
    if (buildingPending_) {
        const auto* current = FindBuilding(candidate, selectedId_);
        if ((buildingExisted_ && (!current || current->toJson() != loadedBuilding_.toJson())) ||
            (!buildingExisted_ && current))
            return fail(error, tr("This building changed in another view. Local edits are retained. Discard them to load the current building, or copy the text before resolving the conflict."));
        BuildingModel building;
        QString reason;
        if (!captureBuilding(building, &reason)) return fail(error, reason);
        bool replaced = false;
        for (auto& existing : candidate.buildings) if (existing.id == selectedId_) { existing = building; replaced = true; break; }
        if (!replaced) candidate.buildings.append(building);
    }
    if (rfPending_) {
        if (candidate.rfProfile.toJson() != loadedRf_.toJson())
            return fail(error, tr("The RF profile changed in another view. Local edits are retained; discard them to load the current profile."));
        QString reason;
        if (!captureRfProfile(candidate.rfProfile, &reason)) return fail(error, reason);
    }
    QString reason;
    {
        const QScopedValueRollback<bool> publishing(publishing_, true);
        if (!project_->setModelDraft(candidate, &reason)) return fail(error, reason);
    }
    buildingPending_ = false; rfPending_ = false;
    rebuildCatalog();
    const auto* selected = FindBuilding(project_->modelDraft(), selectedId_);
    buildingExisted_ = selected != nullptr;
    loadBuilding(selected);
    loadRfProfile(project_->modelDraft().rfProfile);
    emit pendingEditsChanged(false);
    emit buildingsChanged();
    refreshStatus();
    return true;
}

void BuildingEditor::discardPendingEdits()
{
    const bool hadPending = hasPendingEdits();
    authoringOverride_.reset();authoringBaseline_.reset();noteAuthoringEdit();
    buildingPending_ = false; rfPending_ = false;
    if (project_) {
        const auto* current = FindBuilding(project_->modelDraft(), selectedId_);
        if (!current) selectedId_.clear();
        buildingExisted_ = current != nullptr;
        loadBuilding(current);
        loadRfProfile(project_->modelDraft().rfProfile);
    } else loadBuilding(nullptr);
    rebuildCatalog();
    if (hadPending) emit pendingEditsChanged(false);
    emit buildingSelectionChanged(selectedId_);
    refreshStatus();
}

bool BuildingEditor::selectBuilding(const QString& id, QString* error)
{
    if (!project_) return fail(error, tr("No project is attached."));
    if (id == selectedId_) return true;
    if (hasPendingEdits() && !commitPendingEdits(error)) return false;
    const auto* building = FindBuilding(project_->modelDraft(), id);
    if (!building) return fail(error, tr("The selected building is not in this project."));
    selectedId_ = id; buildingExisted_ = true;
    loadBuilding(building); rebuildCatalog();
    emit buildingSelectionChanged(selectedId_);
    return true;
}

bool BuildingEditor::addBuilding(const BuildingModel& building, QString* error)
{
    if (!project_) return fail(error, tr("No project is attached."));
    if (hasPendingEdits()) return fail(error, tr("Apply or discard local edits first."));
    ModelDraft candidate = project_->modelDraft();
    if (FindBuilding(candidate, building.id)) return fail(error, tr("Building IDs must be unique."));
    candidate.buildings.append(building);
    QString reason;
    if (!publishModelCandidate(candidate, &reason)) return fail(error, reason);
    selectedId_ = building.id; buildingExisted_ = true;
    loadBuilding(FindBuilding(project_->modelDraft(), selectedId_)); rebuildCatalog();
    emit buildingSelectionChanged(selectedId_);
    return true;
}

bool BuildingEditor::updateBuilding(const QString& id, const BuildingModel& building, QString* error)
{
    if (!project_) return fail(error, tr("No project is attached."));
    if (hasPendingEdits()) return fail(error, tr("Apply or discard local edits first."));
    if (id != building.id) return fail(error, tr("Editing a building cannot change its stable ID."));
    ModelDraft candidate = project_->modelDraft();
    bool found = false;
    for (auto& current : candidate.buildings) if (current.id == id) { current = building; found = true; break; }
    if (!found) return fail(error, tr("The building no longer exists."));
    QString reason;
    if (!publishModelCandidate(candidate, &reason)) return fail(error, reason);
    return true;
}

bool BuildingEditor::removeBuilding(const QString& id, QString* error)
{
    if (!project_) return fail(error, tr("No project is attached."));
    if (hasPendingEdits()) return fail(error, tr("Apply or discard local edits before removing a building."));
    ModelDraft candidate = project_->modelDraft();
    qsizetype index = -1;
    for (qsizetype i = 0; i < candidate.buildings.size(); ++i) if (candidate.buildings.at(i).id == id) { index = i; break; }
    if (index < 0) return fail(error, tr("The building no longer exists."));
    candidate.buildings.removeAt(index);
    QString reason;
    if (!publishModelCandidate(candidate, &reason)) return fail(error, reason);
    return true;
}

void BuildingEditor::newBuilding()
{
    QString error;
    if(!project_)return;
    if(sharedAuthoringCommit_) {
        if(hasPendingEdits()){fail(&error,tr("Apply or discard the current pending form before creating another building."));return;}
    } else if(!commitPendingEdits(&error))return;
    BuildingModel building;
    building.id = NewId(QStringLiteral("building-"));
    building.name = tr("Building %1").arg(project_->modelDraft().buildings.size() + 1);
    building.horizontalCrs = project_->modelDraft().domainPreparation.value("horizontal_crs").toString();
    building.verticalDatum = project_->modelDraft().domainPreparation.value("vertical_datum").toString();
    building.footprint = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
    selectedId_ = building.id; buildingExisted_ = false;
    loadBuilding(&building); rebuildCatalog();
    markBuildingEdited();
    emit buildingSelectionChanged(selectedId_);
}

void BuildingEditor::duplicateBuilding()
{
    QString error;
    if(!project_)return;
    if(sharedAuthoringCommit_) {
        if(hasPendingEdits()){fail(&error,tr("Apply or discard the current pending form before creating another building."));return;}
    } else if(!commitPendingEdits(&error))return;
    const auto* selected = FindBuilding(project_->modelDraft(), selectedId_);
    if (!selected) { fail(&error, tr("Select a building to duplicate.")); return; }
    BuildingModel copy = *selected;
    copy.id = NewId(QStringLiteral("building-"));
    copy.name += tr(" (copy)");
    addBuilding(copy, &error);
}

void BuildingEditor::addReferenceRow()
{
    if (references_->rowCount() >= RfDesignProfile::MaximumReferences) {
        fail(nullptr, tr("The RF profile reached its document limit.")); return;
    }
    {
        const QScopedValueRollback<bool> updating(updating_, true);
        const int row = references_->rowCount(); references_->insertRow(row);
        for (int column = 0; column < ReferenceColumns; ++column) SetCell(references_, row, column, {});
        SetCell(references_, row, RefId, NewId(QStringLiteral("reference-")));
        SetCell(references_, row, RefApplicability, QStringLiteral("needs_review"));
        references_->setCurrentCell(row, RefDesignation);
    }
    markRfEdited();
}

void BuildingEditor::addCaseRow()
{
    if (cases_->rowCount() >= RfDesignProfile::MaximumCases) {
        fail(nullptr, tr("The RF profile reached its case limit.")); return;
    }
    {
        const QScopedValueRollback<bool> updating(updating_, true);
        const int row = cases_->rowCount(); cases_->insertRow(row);
        for (int column = 0; column < CaseColumns; ++column) SetCell(cases_, row, column, {});
        SetCell(cases_, row, CaseId, NewId(QStringLiteral("case-")));
        SetCell(cases_, row, CaseName, tr("Design case %1").arg(row + 1));
        cases_->setCurrentCell(row, CaseName);
    }
    markRfEdited();
}

void BuildingEditor::noteAuthoringEdit()
{
    if(updating_ || !sharedAuthoringCommit_)return;
    if(authoringGeneration_!=std::numeric_limits<quint64>::max())++authoringGeneration_;
}
void BuildingEditor::setSharedAuthoringCommit(std::function<bool(QString*)> callback)
{
    sharedAuthoringCommit_=std::move(callback);
    if(sharedAuthoringCommit_ && hasPendingEdits() && !authoringBaseline_ && project_)authoringBaseline_=project_->modelDraft();
}
bool BuildingEditor::capturePendingModel(ModelDraft& base,ModelDraft& proposed,QString* error) const
{
    if(error)error->clear();
    if(!project_) { if(error)*error=tr("No project is attached.");return false; }
    if(authoringGeneration_==std::numeric_limits<quint64>::max()) {
        if(error)*error=tr("Authoring generation exhausted; reopen the editor.");return false;
    }
    auto baseline=hasPendingEdits() && authoringBaseline_ ? *authoringBaseline_ : project_->modelDraft();
    auto candidate=authoringOverride_ ? *authoringOverride_ : baseline;
    if(buildingPending_) {
        BuildingModel building;
        if(!captureBuilding(building,error))return false;
        bool found=false;
        for(auto& value:candidate.buildings)if(value.id==selectedId_){value=building;found=true;break;}
        if(!found) {
            if(authoringOverride_ && buildingExisted_) {
                if(error)*error=tr("The staged command removes this building. Resolve that command before editing its form.");return false;
            }
            candidate.buildings.append(building);
        }
    }
    if(rfPending_ && !captureRfProfile(candidate.rfProfile,error))return false;
    base=std::move(baseline);proposed=std::move(candidate);return true;
}
void BuildingEditor::acceptSharedModel(const ModelDraft& accepted)
{
    if(!sharedAuthoringCommit_)return;
    const QScopedValueRollback<bool> publishing(publishing_,true);
    authoringOverride_.reset();authoringBaseline_.reset();
    buildingPending_=false;rfPending_=false;
    const auto* selected=FindBuilding(accepted,selectedId_);
    if(!selected)selectedId_=accepted.buildings.isEmpty()?QString{}:accepted.buildings.first().id;
    selected=FindBuilding(accepted,selectedId_);buildingExisted_=selected!=nullptr;
    loadBuilding(selected);loadRfProfile(accepted.rfProfile);rebuildCatalog();
    noteAuthoringEdit();emit pendingEditsChanged(false);emit buildingsChanged();refreshStatus();
}
bool BuildingEditor::publishModelCandidate(const ModelDraft& candidate,QString* error)
{
    if(!sharedAuthoringCommit_)return project_ && project_->setModelDraft(candidate,error);
    if(!project_)return fail(error,tr("No project is attached."));
    if(!authoringBaseline_)authoringBaseline_=project_->modelDraft();
    authoringOverride_=candidate;noteAuthoringEdit();emit pendingEditsChanged(true);refreshStatus();
    // Failure intentionally retains the command and form. Only the coordinator's
    // successful accept hook or an explicit Discard clears this private draft.
    return sharedAuthoringCommit_(error);
}
