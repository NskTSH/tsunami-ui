#include "DomainHierarchyEditor.h"
#include "DecimalSpinBox.h"

#include "model/DomainPreparationSpec.h"

#include <QCheckBox>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHash>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLocale>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace {
QSpinBox* Integer(const char* name, int minimum, int maximum, int initial)
{
    auto* edit = new QSpinBox;
    edit->setObjectName(QString::fromLatin1(name));
    edit->setKeyboardTracking(false);
    edit->setRange(minimum, maximum);
    edit->setValue(initial);
    return edit;
}
QDoubleSpinBox* Number(const char* name, double minimum, double maximum, double initial)
{
    auto* edit = new DecimalSpinBox;
    edit->setObjectName(QString::fromLatin1(name));
    edit->setKeyboardTracking(false);
    edit->setDecimals(6);
    edit->setRange(minimum, maximum);
    edit->setValue(initial);
    return edit;
}
bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}
QJsonArray ParentFirst(const QJsonArray& levels)
{
    QJsonArray sorted;
    QSet<QString> emitted{QStringLiteral("root")};
    for (qsizetype pass = 0; pass < levels.size(); ++pass) {
        for (const auto& value : levels) {
            const auto level = value.toObject();
            const QString id = level.value("id").toString();
            if (emitted.contains(id) || !emitted.contains(level.value("parent").toString())) continue;
            sorted.append(value);
            emitted.insert(id);
        }
    }
    return sorted.size() == levels.size() ? sorted : levels;
}
}

DomainHierarchyEditor::DomainHierarchyEditor(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("domainHierarchyEditor"));
    definition_ = {{"schema_version", 1}, {"levels", QJsonArray{}},
        {"adaptation", QJsonObject{{"enabled", false}, {"max_passes", 12}, {"max_triangles", 200000},
            {"coast_band_m", 0.0}, {"slope_threshold", 0.0}, {"target_size", 1.0}}}};
    auto* layout = new QVBoxLayout(this);
    auto* description = new QLabel(tr("Child regions use parent-cell indices, northern row first. Keep one parent cell around every region; siblings cannot overlap."));
    description->setWordWrap(true);
    layout->addWidget(description);
    tree_ = new QTreeWidget;
    tree_->setObjectName(QStringLiteral("domainHierarchyTree"));
    tree_->setHeaderLabels({tr("Region"), tr("Parent ROI / ratio")});
    tree_->setMinimumHeight(150);
    layout->addWidget(tree_);
    auto* actions = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add child"));
    add->setObjectName(QStringLiteral("domainHierarchyAdd"));
    remove_ = new QPushButton(tr("Remove branch"));
    remove_->setObjectName(QStringLiteral("domainHierarchyRemove"));
    actions->addWidget(add);
    actions->addWidget(remove_);
    layout->addLayout(actions);
    regionForm_ = new QWidget;
    auto* form = new QFormLayout(regionForm_);
    form->setContentsMargins(0, 0, 0, 0);
    id_ = new QLineEdit;
    id_->setObjectName(QStringLiteral("domainRegionId"));
    parent_ = new QComboBox;
    parent_->setObjectName(QStringLiteral("domainRegionParent"));
    row_ = Integer("domainRegionRow", 1, 1000000, 1);
    column_ = Integer("domainRegionColumn", 1, 1000000, 1);
    rows_ = Integer("domainRegionRows", 1, 1000000, 2);
    columns_ = Integer("domainRegionColumns", 1, 1000000, 2);
    ratio_ = Integer("domainRegionRatio", 2, 8, 2);
    form->addRow(tr("Region ID"), id_);
    form->addRow(tr("Parent"), parent_);
    form->addRow(tr("First row"), row_);
    form->addRow(tr("First column"), column_);
    form->addRow(tr("Row count in parent"), rows_);
    form->addRow(tr("Column count in parent"), columns_);
    form->addRow(tr("Refinement ratio"), ratio_);
    auto* apply = new QPushButton(tr("Apply region edits"));
    apply->setObjectName(QStringLiteral("domainHierarchyApply"));
    form->addRow(apply);
    layout->addWidget(regionForm_);
    auto* adaptation = new QFormLayout;
    adaptive_ = new QCheckBox(tr("Adapt mesh during preparation"));
    adaptive_->setObjectName(QStringLiteral("domainAdaptiveEnabled"));
    passes_ = Integer("domainAdaptivePasses", 1, 64, 12);
    triangles_ = Integer("domainAdaptiveTriangles", 2, 2000000, 200000);
    coastBand_ = Number("domainAdaptiveCoastBand", 0, 1e9, 0);
    slope_ = Number("domainAdaptiveSlope", 0, 1e6, 0);
    target_ = Number("domainAdaptiveTargetSize", 0.000001, 1e9, 1);
    adaptation->addRow(adaptive_);
    adaptation->addRow(tr("Maximum passes"), passes_);
    adaptation->addRow(tr("Maximum triangles"), triangles_);
    adaptation->addRow(tr("Coastal elevation band [m]"), coastBand_);
    adaptation->addRow(tr("Bed-slope threshold"), slope_);
    adaptation->addRow(tr("Target edge size [m]"), target_);
    layout->addLayout(adaptation);
    auto* adaptiveNote = new QLabel(tr("Zero disables a terrain criterion. Region target sizes follow their refinement ratios. Adaptation prepares the initial mesh; it does not change the mesh during a run."));
    adaptiveNote->setWordWrap(true);
    layout->addWidget(adaptiveNote);
    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("domainHierarchyStatus"));
    status_->setWordWrap(true);
    layout->addWidget(status_);
    connect(tree_, &QTreeWidget::currentItemChanged, this, &DomainHierarchyEditor::changeSelection);
    connect(add, &QPushButton::clicked, this, &DomainHierarchyEditor::addChild);
    connect(remove_, &QPushButton::clicked, this, [this] {
        QString error;
        if (!removeBranch(selectedId(), &error)) status_->setText(error);
    });
    connect(apply, &QPushButton::clicked, this, &DomainHierarchyEditor::applySelected);
    const auto dirty = [this] {
        if (updating_) return;
        draftChanged_ = true;
        refreshValidation();
        emit definitionChanged();
    };
    connect(id_, &QLineEdit::textEdited, this, dirty);
    connect(parent_, qOverload<int>(&QComboBox::currentIndexChanged), this, dirty);
    for (auto* edit : {row_, column_, rows_, columns_, ratio_})
        connect(edit, qOverload<int>(&QSpinBox::valueChanged), this, dirty);
    connect(adaptive_, &QCheckBox::toggled, this, &DomainHierarchyEditor::adaptationEdited);
    for (auto* edit : {passes_, triangles_})
        connect(edit, qOverload<int>(&QSpinBox::valueChanged), this, &DomainHierarchyEditor::adaptationEdited);
    for (auto* edit : {coastBand_, slope_, target_})
        connect(edit, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &DomainHierarchyEditor::adaptationEdited);
    rebuildTree();
    refreshValidation();
}

QJsonObject DomainHierarchyEditor::definition() const { return definition_; }

bool DomainHierarchyEditor::setDefinition(const QJsonObject& definition, QString* error)
{
    return publish(definition, error, selectedId());
}

void DomainHierarchyEditor::setRootGrid(int rows, int columns)
{
    rootRows_ = rows;
    rootColumns_ = columns;
    if (tree_->topLevelItemCount() > 0)
        tree_->topLevelItem(0)->setText(1, rows > 0 && columns > 0
            ? tr("%1 × %2 cells").arg(columns).arg(rows) : tr("Input dimensions not read yet"));
    refreshValidation();
}

QString DomainHierarchyEditor::validationError() const
{
    if (draftChanged_) return tr("Apply the edited region before preparing or saving the definition.");
    QString error;
    DomainPreparationSpec::validateDefinition(definition_, rootRows_, rootColumns_, &error);
    return error;
}

bool DomainHierarchyEditor::hasPreparationFeatures() const
{
    return !definition_.value("levels").toArray().isEmpty() ||
        definition_.value("adaptation").toObject().value("enabled").toBool();
}

bool DomainHierarchyEditor::publish(const QJsonObject& candidate, QString* error, const QString& selected)
{
    if (!DomainPreparationSpec::validateDefinition(candidate, rootRows_, rootColumns_, error)) return false;
    const QString previous = editingId_;
    definition_ = candidate;
    draftChanged_ = false;
    updating_ = true;
    const auto adaptation = definition_.value("adaptation").toObject();
    adaptive_->setChecked(adaptation.value("enabled").toBool());
    passes_->setValue(adaptation.value("max_passes").toInt(12));
    triangles_->setValue(adaptation.value("max_triangles").toInt(200000));
    coastBand_->setValue(adaptation.value("coast_band_m").toDouble());
    slope_->setValue(adaptation.value("slope_threshold").toDouble());
    target_->setValue(adaptation.value("target_size").toDouble(1.0));
    updating_ = false;
    rebuildTree(selected);
    refreshValidation();
    emit definitionChanged();
    if (selectedId() != previous) emit selectionChanged(selectedId());
    return true;
}

bool DomainHierarchyEditor::addLevel(const QJsonObject& level, QString* error)
{
    auto candidate = definition_;
    auto levels = candidate.value("levels").toArray();
    levels.append(level);
    candidate.insert("levels", ParentFirst(levels));
    return publish(candidate, error, level.value("id").toString());
}

bool DomainHierarchyEditor::updatedDefinition(const QString& id,const QJsonObject& level,QJsonObject& output,QString* error,bool authoringOnly) const
{
    auto candidate = definition_;
    auto levels = candidate.value("levels").toArray();
    bool found = false;
    for (qsizetype index = 0; index < levels.size(); ++index) {
        auto item = levels.at(index).toObject();
        if (item.value("id").toString() == id) { item = level; found = true; }
        else if (item.value("parent").toString() == id) item.insert("parent", level.value("id"));
        levels.replace(index, item);
    }
    if (!found) return Fail(error, tr("Select an existing child region."));
    candidate.insert("levels", ParentFirst(levels));
    if (!DomainPreparationSpec::validateDefinition(candidate,authoringOnly?0:rootRows_,authoringOnly?0:rootColumns_,error)) return false;
    output=candidate; if(error)error->clear(); return true;
}

bool DomainHierarchyEditor::updateLevel(const QString& id,const QJsonObject& level,QString* error)
{
    QJsonObject candidate;
    return updatedDefinition(id,level,candidate,error) && publish(candidate,error,level.value("id").toString());
}

bool DomainHierarchyEditor::pendingDefinition(QJsonObject& output,QString* error) const
{
    if(error)error->clear();
    for(auto* spin:findChildren<QAbstractSpinBox*>()) if(!spin->hasAcceptableInput())
        return Fail(error,tr("Complete the numeric field %1 before saving the hierarchy.").arg(spin->objectName()));
    auto candidate=definition_;
    if(!editingId_.isEmpty() && editingId_!=QStringLiteral("root")) {
        auto current=QJsonObject{};
        for(const auto& value:definition_.value("levels").toArray())
            if(value.toObject().value("id").toString()==editingId_)current=value.toObject();
        if(draftChanged_ || editedLevel()!=current) {
            if(!updatedDefinition(editingId_,editedLevel(),candidate,error,true))return false;
        }
    }
    auto adaptation=candidate.value("adaptation").toObject();
    const auto number=[](QDoubleSpinBox* edit) {
        bool ok=false;const double value=edit->locale().toDouble(edit->cleanText(),&ok);
        return ok?value:edit->value();
    };
    const auto integer=[](QSpinBox* edit) {
        bool ok=false;const int value=edit->locale().toInt(edit->cleanText(),&ok);
        return ok?value:edit->value();
    };
    // Keep exact admitted values until a field's visible number actually differs.
    if(integer(passes_)!=passes_->value())adaptation.insert("max_passes",integer(passes_));
    if(integer(triangles_)!=triangles_->value())adaptation.insert("max_triangles",integer(triangles_));
    if(number(coastBand_)!=coastBand_->value())adaptation.insert("coast_band_m",number(coastBand_));
    if(number(slope_)!=slope_->value())adaptation.insert("slope_threshold",number(slope_));
    if(number(target_)!=target_->value())adaptation.insert("target_size",number(target_));
    candidate.insert("adaptation",adaptation);
    // Authoring may precede source admission. Parent/child topology is checked
    // here; exact source/root extent is checked by the preparation worker.
    if(!DomainPreparationSpec::validateDefinition(candidate,0,0,error))return false;
    output=candidate;return true;
}

bool DomainHierarchyEditor::removeBranch(const QString& id, QString* error)
{
    if (id.isEmpty() || id == QStringLiteral("root")) return Fail(error, tr("The root grid cannot be removed."));
    const auto original = definition_.value("levels").toArray();
    QSet<QString> removed{id};
    for (qsizetype pass = 0; pass < original.size(); ++pass) {
        for (const auto& value : original) {
            const auto level = value.toObject();
            if (removed.contains(level.value("parent").toString())) removed.insert(level.value("id").toString());
        }
    }
    QJsonArray remaining;
    for (const auto& value : original)
        if (!removed.contains(value.toObject().value("id").toString())) remaining.append(value);
    if (remaining.size() == original.size()) return Fail(error, tr("Region does not exist."));
    auto candidate = definition_;
    candidate.insert("levels", remaining);
    return publish(candidate, error, QStringLiteral("root"));
}

QString DomainHierarchyEditor::selectedId() const
{
    return tree_->currentItem() ? tree_->currentItem()->data(0, Qt::UserRole).toString() : QStringLiteral("root");
}

QTreeWidgetItem* DomainHierarchyEditor::itemForId(const QString& id) const
{
    if (id == QLatin1String("root")) return tree_->topLevelItem(0);
    const auto items = tree_->findItems(id, Qt::MatchExactly | Qt::MatchRecursive);
    for (auto* item : items)
        if (item->data(0, Qt::UserRole).toString() == id) return item;
    return nullptr;
}

bool DomainHierarchyEditor::setSelectedId(const QString& id)
{
    auto* item = itemForId(id);
    if (!item) return false;
    tree_->setCurrentItem(item);
    if (selectedId() != id) return false;
    tree_->scrollToItem(tree_->currentItem());
    return true;
}

void DomainHierarchyEditor::rebuildTree(const QString& selected)
{
    updating_ = true;
    tree_->clear();
    auto* root = new QTreeWidgetItem(tree_, {tr("Root"), rootRows_ > 0 && rootColumns_ > 0
        ? tr("%1 × %2 cells").arg(rootColumns_).arg(rootRows_) : tr("Input dimensions not read yet")});
    root->setData(0, Qt::UserRole, QStringLiteral("root"));
    QHash<QString, QTreeWidgetItem*> items{{QStringLiteral("root"), root}};
    const auto levels = definition_.value("levels").toArray();
    for (qsizetype pass = 0; pass < levels.size(); ++pass) {
        for (const auto& value : levels) {
            const auto level = value.toObject();
            const QString id = level.value("id").toString();
            const QString parent = level.value("parent").toString();
            if (items.contains(id) || !items.contains(parent)) continue;
            const QString bounds = tr("r%1 c%2; %3 × %4; ×%5")
                .arg(level.value("row").toInt()).arg(level.value("column").toInt())
                .arg(level.value("columns").toInt()).arg(level.value("rows").toInt()).arg(level.value("ratio").toInt());
            auto* item = new QTreeWidgetItem(items.value(parent), {id, bounds});
            item->setData(0, Qt::UserRole, id);
            items.insert(id, item);
        }
    }
    tree_->expandAll();
    tree_->setCurrentItem(items.value(selected, root));
    updating_ = false;
    loadSelection();
}

void DomainHierarchyEditor::changeSelection()
{
    if (updating_) return;
    const QString requested = selectedId();
    if (requested == editingId_) return;
    const auto restoreSelection = [this] {
        const QSignalBlocker blocker(tree_);
        tree_->setCurrentItem(itemForId(editingId_));
    };
    bool allowed = true;
    emit selectionChangeRequested(requested, &allowed);
    if (!allowed) {
        restoreSelection();
        return;
    }
    if (draftChanged_) {
        QJsonObject candidate;
        QString error;
        if (!updatedDefinition(editingId_, editedLevel(), candidate, &error) ||
            !publish(candidate, &error, requested)) {
            restoreSelection();
            status_->setText(error);
        }
        return;
    }
    loadSelection();
    emit selectionChanged(selectedId());
}

void DomainHierarchyEditor::loadSelection()
{
    updating_ = true;
    draftChanged_ = false;
    const QString selected = selectedId();
    editingId_ = selected;
    const auto levels = definition_.value("levels").toArray();
    parent_->clear();
    parent_->addItem(tr("root"), QStringLiteral("root"));
    QJsonObject current;
    for (const auto& value : levels) {
        const auto level = value.toObject();
        if (level.value("id").toString() == selected) current = level;
        else parent_->addItem(level.value("id").toString(), level.value("id").toString());
    }
    regionForm_->setEnabled(!current.isEmpty());
    remove_->setEnabled(!current.isEmpty());
    if (!current.isEmpty()) {
        id_->setText(selected);
        parent_->setCurrentIndex(parent_->findData(current.value("parent").toString()));
        row_->setValue(current.value("row").toInt());
        column_->setValue(current.value("column").toInt());
        rows_->setValue(current.value("rows").toInt());
        columns_->setValue(current.value("columns").toInt());
        ratio_->setValue(current.value("ratio").toInt());
    }
    updating_ = false;
    refreshValidation();
}

QJsonObject DomainHierarchyEditor::editedLevel() const
{
    const auto integer=[](QSpinBox* edit) {
        bool ok=false;const int value=edit->locale().toInt(edit->cleanText(),&ok);
        return edit->hasAcceptableInput() && ok?value:edit->value();
    };
    return {{"id", id_->text().trimmed()}, {"parent", parent_->currentData().toString()},
        {"row", integer(row_)}, {"column", integer(column_)}, {"rows", integer(rows_)},
        {"columns", integer(columns_)}, {"ratio", integer(ratio_)}};
}

void DomainHierarchyEditor::applySelected()
{
    QString error;
    if (!commitPendingEdits(&error)) status_->setText(error);
}

bool DomainHierarchyEditor::commitPendingEdits(QString* error)
{
    if (error) error->clear();
    if (!draftChanged_) return true;
    return updateLevel(editingId_, editedLevel(), error);
}

void DomainHierarchyEditor::addChild()
{
    const QString parent = selectedId();
    const auto levels = definition_.value("levels").toArray();
    QSet<QString> ids;
    for (const auto& value : levels) ids.insert(value.toObject().value("id").toString());
    int suffix = 1;
    while (ids.contains(QStringLiteral("region_%1").arg(suffix))) ++suffix;
    const QString id = QStringLiteral("region_%1").arg(suffix);
    QString error;
    // Find a small free interior seed; the operator can then edit its bounds.
    for (int row = 1; row <= 16; ++row) {
        for (int column = 1; column <= 16; ++column) {
            const QJsonObject level{{"id", id}, {"parent", parent}, {"row", row}, {"column", column},
                {"rows", 2}, {"columns", 2}, {"ratio", 2}};
            if (addLevel(level, &error)) return;
        }
    }
    status_->setText(tr("Cannot add a 2 × 2 child here: %1").arg(error));
}

void DomainHierarchyEditor::adaptationEdited()
{
    if (updating_) return;
    // Preserve the admitted values of all other criteria, including values
    // with more precision than a spin box can display.
    auto adaptation = definition_.value("adaptation").toObject();
    if (sender() == adaptive_) adaptation.insert("enabled", adaptive_->isChecked());
    else if (sender() == passes_) adaptation.insert("max_passes", passes_->value());
    else if (sender() == triangles_) adaptation.insert("max_triangles", triangles_->value());
    else if (sender() == coastBand_) adaptation.insert("coast_band_m", coastBand_->value());
    else if (sender() == slope_) adaptation.insert("slope_threshold", slope_->value());
    else if (sender() == target_) adaptation.insert("target_size", target_->value());
    definition_.insert("adaptation", adaptation);
    refreshValidation();
    emit definitionChanged();
}

void DomainHierarchyEditor::refreshValidation()
{
    for (QWidget* control : QList<QWidget*>{passes_, triangles_, coastBand_, slope_, target_})
        control->setEnabled(adaptive_->isChecked());
    const QString error = validationError();
    status_->setText(error.isEmpty() ? tr("Definition valid: %1 child regions. Backend validates the final prepared geometry.")
        .arg(definition_.value("levels").toArray().size()) : error);
}
