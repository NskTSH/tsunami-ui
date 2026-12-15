#include "ScenarioEditor.h"
#include "model/NativeFilePath.h"
#include "ScenarioAuthoringCoordinator.h"
#include "model/Project.h"
#include <QUuid>
#include <QSignalBlocker>
#include "AsyncScenarioSave.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>
#include <limits>

namespace {

const QStringList sourceKeys = {"id", "role", "version", "license", "uri", "horizontal_crs",
    "axis_order", "vertical_datum", "vertical_units", "vertical_value_convention"};

class GeometryPreview final : public QWidget
{
    Q_DECLARE_TR_FUNCTIONS(GeometryPreview)

public:
    explicit GeometryPreview(QWidget* parent) : QWidget(parent) { setMinimumSize(240, 190); }
    ScenarioGeometry geometry;
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().base());
        if (!geometry.available) {
            painter.setPen(palette().text().color());
            painter.drawText(rect().adjusted(12, 12, -12, -12), Qt::AlignCenter | Qt::TextWordWrap,
                             tr("Grid geometry preview"));
            return;
        }
        QRectF bounds = QRectF(rect()).adjusted(24, 28, -24, -28);
        const double aspect = (geometry.east - geometry.west) / (geometry.north - geometry.south);
        if (std::isfinite(aspect) && aspect > 0) {
            if (bounds.width() / bounds.height() > aspect) {
                const double width = std::max(2.0, bounds.height() * aspect);
                bounds.adjust((bounds.width() - width) / 2, 0, -(bounds.width() - width) / 2, 0);
            } else {
                const double height = std::max(2.0, bounds.width() / aspect);
                bounds.adjust(0, (bounds.height() - height) / 2, 0, -(bounds.height() - height) / 2);
            }
        }
        painter.fillRect(bounds, QColor(194, 223, 239));
        if (geometry.interfaceColumn > 0 && geometry.interfaceColumn < geometry.columns) {
            const double x = bounds.left() + bounds.width() * geometry.interfaceColumn / geometry.columns;
            painter.fillRect(QRectF(x, bounds.top(), bounds.right() - x, bounds.height()), QColor(227, 216, 170));
            painter.setPen(QPen(QColor(155, 76, 34), 2));
            painter.drawLine(QPointF(x, bounds.top()), QPointF(x, bounds.bottom()));
            painter.drawText(QPointF(x + 4, bounds.top() - 7), tr("FV patch"));
        }
        painter.setPen(QPen(QColor(90, 120, 140, 110), 1));
        const int columns = static_cast<int>(std::min(geometry.columns, 32.0));
        const int rows = static_cast<int>(std::min(geometry.rows, 24.0));
        for (int column = 1; column < columns; ++column) {
            const double x = bounds.left() + bounds.width() * column / columns;
            painter.drawLine(QPointF(x, bounds.top()), QPointF(x, bounds.bottom()));
        }
        for (int row = 1; row < rows; ++row) {
            const double y = bounds.top() + bounds.height() * row / rows;
            painter.drawLine(QPointF(bounds.left(), y), QPointF(bounds.right(), y));
        }
        painter.setPen(palette().text().color());
        painter.drawRect(bounds);
        painter.drawText(QPointF(bounds.left(), bounds.bottom() + 18), tr("X / easting ->"));
        painter.drawText(QPointF(bounds.left(), bounds.top() - 9), tr("North / Y"));
    }
};

QString sectionPath(const QString& section)
{
    if (section == "Coastal data") return QStringLiteral("coastal_data");
    if (section == "Nested patch") return QStringLiteral("coastal_patch");
    if (section == "Urban drag") return QStringLiteral("urban_porous_drag");
    if (section == "roughness" || section == "structures") return "coastal_data." + section;
    return {};
}

} // namespace

ScenarioEditor::ScenarioEditor(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("scenarioEditor"));
    auto* layout = new QVBoxLayout(this);
    auto* documentButtons = new QHBoxLayout;
    auto* newButton = new QPushButton(tr("New coastal scenario"), this);
    newButton->setObjectName("scenarioNewButton");
    auto* openButton = new QPushButton(tr("Open RunConfig..."), this);
    auto* saveButton = new QPushButton(tr("Save"), this);
    auto* saveAsButton = new QPushButton(tr("Save as..."), this);
    saveButton_ = saveButton; saveAsButton_ = saveAsButton;
    documentButtons->addWidget(newButton);
    documentButtons->addWidget(openButton);
    documentButtons->addStretch();
    layout->addLayout(documentButtons);
    auto* saveButtons = new QHBoxLayout;
    saveButtons->addWidget(saveButton);
    saveButtons->addWidget(saveAsButton);
    saveButtons->addStretch();
    layout->addLayout(saveButtons);
    path_ = new QLabel(this);
    path_->setWordWrap(true);
    path_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(path_);
    auto* splitter = new QSplitter(Qt::Vertical, this);
    auto* tabs = new QTabWidget(splitter);
    tabs->setUsesScrollButtons(true);
    auto* side = new QWidget(splitter);
    auto* sideLayout = new QVBoxLayout(side);
    preview_ = new GeometryPreview(side);
    geometry_ = new QLabel(side);
    geometry_->setWordWrap(true);
    geometry_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    sideLayout->addWidget(preview_);
    sideLayout->addWidget(geometry_);
    auto* capability = new QLabel(tr(
        "Canonical runner profiles use CPU devices. Coastal profiles use Cartesian float64 grids. "
        "Nested patches and porous drag require the matching backend profile. "
        "Prepared hierarchies and DG meshes are created in the domain builder. "
        "Their versioned assets remain bound to this scenario. P2 DG requires fully wet terrain; "
        "adaptive P1 DG supports wetting/drying and mesh changes during a run. "
        "GeoTIFF is interpreted by the configured backend with the declared CRS and vertical datum. "
        "Save the scenario, then use the runner's preflight validation before launch."), side);
    capability->setWordWrap(true);
    sideLayout->addWidget(capability);
    sideLayout->addStretch();
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 1);
    layout->addWidget(splitter, 1);
    status_ = new QLabel(this);
    status_->setWordWrap(true);
    layout->addWidget(status_);

    QStringList sectionNames;
    for (const auto& field : ScenarioDocument::fields())
        if (!sectionNames.contains(field.section)) sectionNames.push_back(field.section);
    for (const auto& section : sectionNames) {
        auto* scroll = new QScrollArea(tabs);
        scroll->setWidgetResizable(true);
        auto* page = new QWidget(scroll);
        auto* pageLayout = new QVBoxLayout(page);
        const QString sectionLabel = tr(qPrintable(section));
        const QString optionalSection = sectionPath(section);
        if (!optionalSection.isEmpty()) {
            auto* enabled = new QCheckBox(tr("Enable %1").arg(sectionLabel), page);
            enabled->setObjectName(optionalSection + QStringLiteral(".enabled"));
            sections_.insert(optionalSection, enabled);
            pageLayout->addWidget(enabled);
            connect(enabled, &QCheckBox::toggled, this, [this, optionalSection](bool checked) {
                if (updating_) return;
                commitPendingEdits();
                QString error;
                if (!editSection(optionalSection, checked, &error)) {
                    QMessageBox::warning(this, tr("Scenario section"), error);
                }
                refresh();
            });
        }
        auto* form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        for (const auto& field : ScenarioDocument::fields()) {
            if (field.section != section) continue;
            QWidget* widget = nullptr;
            if (field.kind == ScenarioField::Kind::Boolean) {
                auto* flag = new QCheckBox(page);
                connect(flag, &QCheckBox::toggled, this, [this, path = field.path]() { fieldEdited(path); });
                widget = flag;
            } else if (!field.choices.isEmpty()) {
                auto* choice = new QComboBox(page);
                choice->setEditable(true);
                choice->addItems(field.choices);
                connect(choice, &QComboBox::currentTextChanged, this, [this, path = field.path]() { fieldEdited(path); });
                widget = choice;
            } else {
                auto* text = new QLineEdit(page);
                connect(text, &QLineEdit::editingFinished, this, [this, path = field.path]() { fieldEdited(path); });
                connect(text, &QLineEdit::textChanged, this, [this,path=field.path]() {
                    if (shared_ && !updating_) { rawTextEdits_.insert(path); changedShared(); }
                });
                widget = text;
            }
            widget->setObjectName(field.path);
            widget->setToolTip(field.path);
            editors_.insert(field.path, widget);
            form->addRow(tr(qPrintable(field.label)), widget);
        }
        pageLayout->addLayout(form);
        if (QStringList{"topobathymetry", "roughness", "structures"}.contains(section)) {
            auto* assetButtons = new QHBoxLayout;
            auto* browse = new QPushButton(tr("Choose raster..."), page);
            auto* fingerprint = new QPushButton(tr("Calculate asset SHA-256"), page);
            assetButtons->addWidget(browse); assetButtons->addWidget(fingerprint);
            pageLayout->addLayout(assetButtons);
            connect(browse, &QPushButton::clicked, this, [this, section]() { browseRaster(section); });
            connect(fingerprint, &QPushButton::clicked, this, [this, section]() { fingerprintRaster(section); });
            auto* provenance = new QLabel(tr("Source provenance (all source rows are retained)"), page);
            provenance->setWordWrap(true);
            pageLayout->addWidget(provenance);
            auto* table = new QTableWidget(0, static_cast<int>(sourceKeys.size()), page);
            table->setObjectName(QStringLiteral("%1Provenance").arg(section));
            table->setHorizontalHeaderLabels({tr("ID"), tr("Role"), tr("Version"),
                tr("License"), tr("URI"), tr("Horizontal CRS"), tr("Axis order"),
                tr("Vertical datum"), tr("Vertical units"), tr("Vertical values")});
            table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
            table->setMinimumHeight(160);
            sourceTables_.insert(section, table);
            pageLayout->addWidget(table);
            connect(table, &QTableWidget::itemChanged, this, [this, section]() { sourceTableEdited(section); });
            auto* sourceButtons = new QVBoxLayout;
            sourceButtons->setAlignment(Qt::AlignLeft);
            auto* add = new QPushButton(tr("Add source"), page);
            auto* remove = new QPushButton(tr("Remove selected source"), page);
            sourceButtons->addWidget(add); sourceButtons->addWidget(remove);
            pageLayout->addLayout(sourceButtons);
            connect(add, &QPushButton::clicked, this, [this, section]() {
                const QString key = QStringLiteral("coastal_data.%1.provenance.sources").arg(section);
                if (!document().value("coastal_data." + section).isObject()) return;
                auto sources = document().value(key).toArray();
                QJsonObject source{{"id", ""}, {"role", section == "topobathymetry" ? "seamless_topobathymetry" : section},
                    {"version", ""}, {"license", ""}, {"uri", ""}};
                for (const char* name : {"horizontal_crs", "axis_order", "vertical_datum", "vertical_units", "vertical_value_convention"})
                    source.insert(QLatin1String(name), document().value(QStringLiteral("coastal_data.") + QLatin1String(name)));
                sources.append(source);
                QString error;
                if (!editValue(key, sources, &error)) QMessageBox::warning(this, tr("Source"), error);
                refresh();
            });
            connect(remove, &QPushButton::clicked, this, [this, section, table]() {
                const QString key = QStringLiteral("coastal_data.%1.provenance.sources").arg(section);
                auto sources = document().value(key).toArray();
                const int row = table->currentRow();
                if (row < 0 || row >= sources.size()) return;
                sources.removeAt(row);
                QString error;
                if (!editValue(key, sources, &error)) QMessageBox::warning(this, tr("Source"), error);
                refresh();
            });
        }
        pageLayout->addStretch();
        scroll->setWidget(page);
        tabs->addTab(scroll, sectionLabel);
    }
    connect(newButton, &QPushButton::clicked, this, [this]() {
        if (!confirmDiscard()) return;
        if (shared_) {
            baseEnvelope_ = ScenarioAuthoringCoordinator::envelope(shared_->project()->document());
            proposedEnvelope_ = {{"scenario_id", QStringLiteral("scenario-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))},
                {"configuration", ScenarioDocument::newCoastalConfiguration()}, {"sources", QJsonObject{}}};
            fieldErrors_.clear(); changedShared(); refresh(); return;
        }
        document_ = ScenarioDocument{};
        document_.setConfiguration(ScenarioDocument::newCoastalConfiguration());
        fieldErrors_.clear(); refresh(); emit configChanged({});
    });
    connect(openButton, &QPushButton::clicked, this, [this]() {
        if (!confirmDiscard()) return;
        const QString path = QFileDialog::getOpenFileName(this, tr("Open canonical RunConfig"), configPath(), tr("RunConfig (*.json)"));
        if (path.isEmpty()) return;
        QString error;
        if (!openConfig(path, &error)) QMessageBox::warning(this, tr("Open scenario"), error);
    });
    connect(saveButton, &QPushButton::clicked, this, [this]() { saveFromDialog(false); });
    connect(saveAsButton, &QPushButton::clicked, this, [this]() { saveFromDialog(true); });
    refresh();
}

bool ScenarioEditor::openConfig(const QString& path, QString* error)
{
    if (shared_) return shared_->importCanonical(path, this, error);
    if (saveInProgress_) {
        if (error) *error = tr("Wait for the current scenario save to finish.");
        return false;
    }
    if (!document_.load(path, error)) return false;
    fieldErrors_.clear(); refresh(); emit configChanged(document_.filePath()); return true;
}

ScenarioEditor::~ScenarioEditor() { if(shared_)shared_->detach(this); }

bool ScenarioEditor::saveConfig(const QString& path, QString* error)
{
    if (shared_) { if (error) *error = tr("Use the separate canonical export workflow; applying a draft saves it in the project."); return false; }
    bool cancelled = false;
    return saveConfigWithProgress(path, error, cancelled);
}

bool ScenarioEditor::saveConfigWithProgress(const QString& path, QString* error, bool& cancelled)
{
    cancelled = false;
    if (saveInProgress_) {
        if (error) *error = tr("Wait for the current scenario save to finish.");
        return false;
    }
    const QPointer<ScenarioEditor> self(this);
    saveInProgress_ = true;
    commitPendingEdits();
    if (!self) return false;
    if (!fieldErrors_.isEmpty()) {
        saveInProgress_ = false;
        if (error) *error = tr("Correct the highlighted values before saving the scenario.");
        return false;
    }
    const ScenarioDocument captured = document_;
    auto result = RunScenarioSave(this, captured, path);
    cancelled = result.cancelled;
    if (error) *error = result.error;
    if (!self) return result.saved.has_value();
    if (!result.saved) {
        saveInProgress_ = false;
        if (cancelled) status_->setText(tr("Scenario save cancelled."));
        return false;
    }

    // The event loop may have delivered a newer edit or focus change while
    // the snapshot was written. Only a matching draft may become clean.
    commitPendingEdits();
    if (!self) return true;
    saveInProgress_ = false;
    if (!fieldErrors_.isEmpty() || document_.filePath() != captured.filePath() ||
        document_.configuration() != captured.configuration()) {
        document_.noteSavedRevision(captured, *result.saved);
        refreshStatus();
        if (self) status_->setText(tr("Saved captured scenario to %1. Newer edits remain in the editor.")
            .arg(result.saved->filePath()));
        return true;
    }
    document_ = std::move(*result.saved);
    refresh();
    if (self) emit configChanged(document_.filePath());
    return true;
}

void ScenarioEditor::refresh()
{
    updating_ = true;
    for (auto iterator = sections_.begin(); iterator != sections_.end(); ++iterator) {
        iterator.value()->setChecked(document().value(iterator.key()).isObject());
        iterator.value()->setEnabled(document().isLoaded());
    }
    for (const auto& field : ScenarioDocument::fields()) {
        auto* widget = editors_.value(field.path);
        const auto value = document().value(field.path);
        const QString requiredSection = field.path.startsWith("coastal_data.")
            ? (QStringList{"topobathymetry", "roughness", "structures"}.contains(field.section)
                ? "coastal_data." + field.section : QStringLiteral("coastal_data"))
            : field.path.startsWith("coastal_patch.") ? QStringLiteral("coastal_patch")
            : field.path.startsWith("urban_porous_drag.") ? QStringLiteral("urban_porous_drag") : QString{};
        widget->setEnabled(document().isLoaded() && (requiredSection.isEmpty() || document().value(requiredSection).isObject()));
        if (auto* flag = qobject_cast<QCheckBox*>(widget)) flag->setChecked(value.toBool());
        else if (!fieldErrors_.contains(field.path)) {
            const QString text = value.isDouble() ? QString::number(value.toDouble(), 'g', 17) : value.toString();
            if (auto* choice = qobject_cast<QComboBox*>(widget)) choice->setCurrentText(text);
            else qobject_cast<QLineEdit*>(widget)->setText(text);
        }
        widget->setStyleSheet(fieldErrors_.contains(field.path) ? QStringLiteral("border: 1px solid #b3261e;") : QString{});
    }
    for (auto iterator = sourceTables_.begin(); iterator != sourceTables_.end(); ++iterator) {
        auto* table = iterator.value();
        const auto sources = document().value(QStringLiteral("coastal_data.%1.provenance.sources").arg(iterator.key())).toArray();
        table->setEnabled(document().value("coastal_data." + iterator.key()).isObject());
        table->setRowCount(static_cast<int>(sources.size()));
        for (int row = 0; row < table->rowCount(); ++row) {
            const auto source = sources.at(row).toObject();
            for (int column = 0; column < sourceKeys.size(); ++column)
                table->setItem(row, column, new QTableWidgetItem(source.value(sourceKeys.at(column)).toString()));
        }
    }
    updating_ = false;
    refreshStatus();
}

void ScenarioEditor::refreshStatus()
{
    path_->setText(shared_ ? tr("Shared project scenario")
        : document_.filePath().isEmpty() ? tr("No saved scenario") : document_.filePath());
    const auto geometry = document().geometry();
    geometry_->setText(geometry.summary);
    static_cast<GeometryPreview*>(preview_)->geometry = geometry;
    preview_->update();
    status_->setText(!fieldErrors_.isEmpty() ? fieldErrors_.cbegin().value()
        : shared_ ? (isDirty() ? tr("Pending edits in this view. Apply, Save Project, Undo or Run settles all project views together.")
            : tr("Accepted project draft. Fresh source and solver admission are required for execution."))
        : document_.isDirty() ? tr("Unsaved scenario changes. Backend preflight is required after saving.")
        : document().isLoaded() ? tr("Scenario loaded. Backend preflight determines whether this configuration can run.")
        : tr("Open an existing canonical RunConfig or create a coastal scenario."));
    emit dirtyChanged(isDirty());
}

void ScenarioEditor::fieldEdited(const QString& path)
{
    if (updating_ || !document().isLoaded()) return;
    if(shared_)changedShared(); // Invalid choice text also invalidates a pending worker.
    const auto found = std::find_if(ScenarioDocument::fields().cbegin(), ScenarioDocument::fields().cend(),
                                   [&](const ScenarioField& field) { return field.path == path; });
    if (found == ScenarioDocument::fields().cend()) return;
    auto* widget = editors_.value(path);
    QJsonValue value;
    bool valid = true;
    bool remove = false;
    if (auto* flag = qobject_cast<QCheckBox*>(widget)) value = flag->isChecked();
    else {
        const QString text = qobject_cast<QComboBox*>(widget) ? qobject_cast<QComboBox*>(widget)->currentText()
                                                             : qobject_cast<QLineEdit*>(widget)->text();
        remove = (found->optional || document().value(path).isUndefined()) && text.trimmed().isEmpty();
        if (found->kind == ScenarioField::Kind::Text) value = text;
        else if (!remove && found->kind == ScenarioField::Kind::Integer) {
            const auto integer = text.toULongLong(&valid);
            valid = valid && integer <= 9007199254740991ULL;
            value = static_cast<qint64>(integer <= 9007199254740991ULL ? integer : 0);
        } else if (!remove) {
            const double number = QLocale::c().toDouble(text, &valid);
            valid = valid && std::isfinite(number);
            value = number;
        }
    }
    QString error;
    if (!valid) error = tr("%1 needs a complete finite %2.").arg(tr(qPrintable(found->label)),
        found->kind == ScenarioField::Kind::Integer ? tr("non-negative integer") : tr("number"));
    else if (path.startsWith("coastal_data.") && (path.endsWith(".asset.path") || path.endsWith(".asset.sha256"))) {
        const QString role = path.section('.', 1, 1);
        const QString prefix = QStringLiteral("coastal_data.%1.asset.").arg(role);
        const QString assetPath = path.endsWith(".path") ? value.toString() : document().value(prefix + "path").toString();
        const QString sha256 = path.endsWith(".sha256") ? value.toString()
            : assetPath == document().value(prefix + "path").toString() ? document().value(prefix + "sha256").toString() : QString{};
        editRaster(role, assetPath, sha256, &error);
        if(shared_ && error.isEmpty() && path.endsWith(".path") && !rawTextEdits_.contains(prefix+"sha256")) {
            if(auto* sha=qobject_cast<QLineEdit*>(editors_.value(prefix+"sha256"))){
                const QSignalBlocker block(sha);sha->setText(sha256);
            }
        }
    } else if (remove) removeValue(path, &error);
    else editValue(path, value, &error);
    if (error.isEmpty()) {
        fieldErrors_.remove(path);
        rawTextEdits_.remove(path);
        if (path == "coastal_data.topobathymetry.format") editValue("bathymetry.format", value);
    } else fieldErrors_.insert(path, error);
    widget->setStyleSheet(error.isEmpty() ? QString{} : QStringLiteral("border: 1px solid #b3261e;"));
    refreshStatus();
}

void ScenarioEditor::commitPendingEdits()
{
    if (updating_ || !document().isLoaded()) return;
    // launch() and project saving can be invoked without a focus change, so
    // editingFinished alone cannot define the current scenario snapshot.
    for (const auto& field : ScenarioDocument::fields()) {
        auto* text = qobject_cast<QLineEdit*>(editors_.value(field.path));
        if (!text || !text->isEnabled()) continue;
        const auto value = document().value(field.path);
        const QString savedText = value.isDouble() ? QString::number(value.toDouble(), 'g', 17) : value.toString();
        if (text->text() != savedText || fieldErrors_.contains(field.path)) fieldEdited(field.path);
    }
}

void ScenarioEditor::sourceTableEdited(const QString& raster)
{
    if (updating_) return;
    const QString path = QStringLiteral("coastal_data.%1.provenance.sources").arg(raster);
    auto sources = document().value(path).toArray();
    auto* table = sourceTables_.value(raster);
    for (int row = 0; row < table->rowCount(); ++row) {
        auto source = row < sources.size() ? sources.at(row).toObject() : QJsonObject{};
        for (int column = 0; column < sourceKeys.size(); ++column) {
            if (const auto* item = table->item(row, column)) {
                const auto& key = sourceKeys.at(column);
                if (!item->text().isEmpty() || source.contains(key)) source.insert(key, item->text());
            }
        }
        if (row < sources.size()) sources.replace(row, source); else sources.append(source);
    }
    QString error;
    if (editValue(path, sources, &error)) fieldErrors_.remove(path);
    else fieldErrors_.insert(path, error);
    refreshStatus();
}

void ScenarioEditor::browseRaster(const QString& raster)
{
    const QString prefix = QStringLiteral("coastal_data.%1").arg(raster);
    if (!document().value(prefix).isObject()) return;
    const QString path = QFileDialog::getOpenFileName(this, tr("Choose raster"),
        document().value(prefix + ".asset.path").toString(), tr("Raster inputs (*.asc *.tif *.tiff);;All files (*)"));
    if (path.isEmpty()) return;
    QString error;
    if (!editRaster(raster, WithoutUserLinks(path), {}, &error)) QMessageBox::warning(this, tr("Raster"), error);
    else { fieldErrors_.remove(prefix + ".asset.path"); fieldErrors_.remove(prefix + ".asset.sha256"); }
    refresh();
}

void ScenarioEditor::fingerprintRaster(const QString& raster)
{
    if (shared_) {
        // Re-admit the selected source in the one compound worker operation.
        auto sources = proposedEnvelope_.value("sources").toObject();
        auto slot = sources.value(raster).toObject();
        slot.insert("refresh", true); sources.insert(raster, slot);
        proposedEnvelope_.insert("sources", sources); changedShared();
        QString error;
        if (!shared_->settleAndWait(this, &error)) QMessageBox::warning(this, tr("Source admission"), error);
        return;
    }
    const QString key = QStringLiteral("coastal_data.%1.asset.path").arg(raster);
    const QString storedPath = document().value(key).toString();
    if (storedPath.isEmpty()) return;
    const QString absolute = QFileInfo(storedPath).isAbsolute() ? storedPath
        : QFileInfo(document_.filePath()).absoluteDir().absoluteFilePath(storedPath);
    QFile file(absolute);
    if (!file.open(QIODevice::ReadOnly)) { QMessageBox::warning(this, tr("SHA-256"), file.errorString()); return; }
    QProgressDialog progress(tr("Calculating asset SHA-256..."), tr("Cancel"), 0, 100, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const qint64 total = file.size();
    qint64 read = 0;
    while (!file.atEnd()) {
        const auto block = file.read(1024 * 1024);
        if (file.error() != QFileDevice::NoError) { QMessageBox::warning(this, tr("SHA-256"), file.errorString()); return; }
        hash.addData(block); read += block.size();
        progress.setValue(total > 0 ? static_cast<int>(100.0 * static_cast<double>(read) / static_cast<double>(total)) : 100);
        QCoreApplication::processEvents();
        if (progress.wasCanceled()) return;
    }
    QString error;
    if (!editRaster(raster, storedPath, QString::fromLatin1(hash.result().toHex()), &error))
        QMessageBox::warning(this, tr("SHA-256"), error);
    refresh();
}

bool ScenarioEditor::confirmDiscard()
{
    if (shared_) {
        commitPendingEdits();
        if (!isDirty()) return true;
        const auto answer = QMessageBox::question(this, tr("Pending project scenario"),
            tr("Apply all project scenario edits, or discard pending edits in this view?"),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        if (answer == QMessageBox::Discard) { discardSharedPending(); return true; }
        QString error;
        if (answer != QMessageBox::Save) return false;
        const bool ok = shared_->settleAndWait(this, &error);
        if (!ok) QMessageBox::warning(this, tr("Scenario edits"), error);
        return ok;
    }
    if (saveInProgress_) return false;
    const QPointer<ScenarioEditor> self(this);
    commitPendingEdits();
    if (!self) return false;
    if (!isDirty()) return true;
    const auto answer = QMessageBox::question(this, tr("Unsaved scenario"), tr("Save changes to this scenario?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (!self) return false;
    if (answer == QMessageBox::Save) return saveFromDialog(false);
    return answer == QMessageBox::Discard;
}

bool ScenarioEditor::prepareForProjectSave()
{
    if (shared_) { QString error; return shared_->settleAndWait(this, &error); }
    if (saveInProgress_) return false;
    const QPointer<ScenarioEditor> self(this);
    commitPendingEdits();
    if (!self) return false;
    if (!isDirty()) return true;
    const auto answer = QMessageBox::question(this, tr("Unsaved scenario"),
        tr("Save the scenario changes before saving the project? "
           "The project must include the saved scenario and its input files."),
        QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Save);
    return answer == QMessageBox::Save && self && saveFromDialog(false);
}

bool ScenarioEditor::prepareForRun()
{
    if (shared_) { QString error; return shared_->settleAndWait(this, &error); }
    if (saveInProgress_) return false;
    const QPointer<ScenarioEditor> self(this);
    commitPendingEdits();
    if (!self) return false;
    if (!document().isLoaded()) return true;
    if (!hasValidEdits()) {
        QMessageBox::warning(this, tr("Cannot run scenario"),
            tr("Correct the highlighted scenario values before starting a calculation.\n%1")
                .arg(fieldErrors_.cbegin().value()));
        return false;
    }
    if (isDirty()) {
        const auto answer = QMessageBox::question(this, tr("Unsaved scenario"),
            tr("Save the current scenario changes before starting the calculation?"),
            QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Save);
        if (answer != QMessageBox::Save || !self || !saveFromDialog(false)) return false;
    }
    // The selected file may have changed outside this editor. Load it again so
    // validation and the displayed configuration refer to what the job reads.
    QString error;
    if (!openConfig(configPath(), &error)) {
        QMessageBox::warning(this, tr("Cannot run scenario"), error);
        return false;
    }
    return true;
}

bool ScenarioEditor::saveFromDialog(bool saveAs)
{
    if (shared_) {
        QString error;
        if (!shared_->settleAndWait(this, &error)) { QMessageBox::warning(this, tr("Scenario edits"), error); return false; }
        if (saveAs) emit exportRequested();
        return true;
    }
    if (saveInProgress_) return false;
    const QPointer<ScenarioEditor> self(this);
    QString path = document_.filePath();
    if (saveAs || path.isEmpty()) path = QFileDialog::getSaveFileName(this, tr("Save canonical RunConfig"), path, tr("RunConfig (*.json)"));
    if (!self || path.isEmpty()) return false;
    QString error;
    bool cancelled = false;
    if (saveConfigWithProgress(path, &error, cancelled)) return !self.isNull() && !isDirty();
    if (self && !cancelled) QMessageBox::warning(this, tr("Save scenario"), error);
    return false;
}


ScenarioEditor::DocumentView ScenarioEditor::document() const
{
    return shared_ ? DocumentView{proposedEnvelope_.value("configuration").toObject(), {}, isDirty(), proposedEnvelope_.value("sources").toObject()}
                   : DocumentView{document_.configuration(), document_.filePath(), document_.isDirty(), {}};
}
bool ScenarioEditor::isDirty() const
{
    return shared_ ? rawDirty_ || proposedEnvelope_ != baseEnvelope_ || !fieldErrors_.isEmpty()
                   : document_.isDirty() || !fieldErrors_.isEmpty();
}
void ScenarioEditor::bindSharedProject(ScenarioAuthoringCoordinator* coordinator)
{
    if (shared_ == coordinator) return;
    if (shared_) shared_->detach(this);
    shared_ = coordinator;
    if (shared_) {
        shared_->attach(this);
        saveButton_->setText(tr("Apply to project"));
        saveAsButton_->setText(tr("Export canonical..."));
        adoptSharedAccepted(shared_->project()->document(), true);
    }
}
void ScenarioEditor::changedShared()
{
    if (!shared_ || updating_) return;
    rawDirty_ = true;
    if (generation_ != std::numeric_limits<quint64>::max()) ++generation_;
    shared_->noteViewEdit();
    emit pendingEdited();
}
bool ScenarioEditor::capturePending(QJsonObject& base, QJsonObject& proposed, QString* error)
{
    if (!shared_) { if (error) *error = tr("Editor is not bound to a shared project."); return false; }
    commitPendingEdits();
    if (!fieldErrors_.isEmpty()) { if (error) *error = fieldErrors_.cbegin().value(); return false; }
    base = baseEnvelope_; proposed = proposedEnvelope_;
    if (error) error->clear();
    return true;
}
void ScenarioEditor::adoptSharedAccepted(const WorkspaceDocument& document, bool force)
{
    if (!shared_ || (!force && isDirty())) return;
    baseEnvelope_ = proposedEnvelope_ = ScenarioAuthoringCoordinator::envelope(document);
    fieldErrors_.clear(); rawTextEdits_.clear(); rawDirty_ = false;
    if (generation_ != std::numeric_limits<quint64>::max()) ++generation_;
    refresh();
}
void ScenarioEditor::discardSharedPending()
{
    if (!shared_ || !shared_->project()) return;
    adoptSharedAccepted(shared_->project()->document(), true);
    shared_->noteViewEdit();
}
bool ScenarioEditor::editValue(const QString& path, const QJsonValue& value, QString* error)
{
    if (!shared_) return document_.setValue(path, value, error);
    auto configuration = proposedEnvelope_.value("configuration").toObject();
    if (!ScenarioConfigurationView::setValue(configuration, path, value, error)) return false;
    proposedEnvelope_.insert("configuration", configuration); changedShared(); return true;
}
bool ScenarioEditor::removeValue(const QString& path, QString* error)
{
    if (!shared_) return document_.removeValue(path, error);
    auto configuration = proposedEnvelope_.value("configuration").toObject();
    if (!ScenarioConfigurationView::removeValue(configuration, path, error)) return false;
    proposedEnvelope_.insert("configuration", configuration); changedShared(); return true;
}
bool ScenarioEditor::editSection(const QString& section, bool enabled, QString* error)
{
    if (!shared_) return document_.setSectionEnabled(section, enabled, error);
    auto configuration = proposedEnvelope_.value("configuration").toObject();
    const auto oldStructures = ScenarioConfigurationView::value(configuration,"coastal_data.structures.value_semantics");
    if (!ScenarioConfigurationView::setSectionEnabled(configuration, section, enabled, error)) return false;
    auto sources = proposedEnvelope_.value("sources").toObject();
    for (const auto* role : {"topobathymetry", "roughness", "structures"}) {
        if (!ScenarioConfigurationView::value(configuration,QStringLiteral("coastal_data.%1").arg(role)).isObject()) sources.remove(role);
    }
    if (oldStructures != ScenarioConfigurationView::value(configuration,"coastal_data.structures.value_semantics")) sources.remove("structures");
    proposedEnvelope_.insert("sources", sources);
    proposedEnvelope_.insert("configuration", configuration); changedShared(); return true;
}
bool ScenarioEditor::editRaster(const QString& role, const QString& path, const QString& sha, QString* error)
{
    if (!shared_) return document_.bindRasterInput(role, path, sha, error);
    auto sources = proposedEnvelope_.value("sources").toObject();
    auto slot = sources.value(role).toObject();
    slot.insert("path", path); slot.insert("expected_sha256", sha);
    if (!slot.contains("import_options")) slot.insert("import_options", RasterImportOptions{}.toJson());
    sources.insert(role, slot); proposedEnvelope_.insert("sources", sources);
    changedShared(); if (error) error->clear(); return true;
}
bool ScenarioEditor::stageSource(const QString& role, const QString& path,
                                 const RasterImportOptions& options, QString* error)
{
    if (!shared_ || !QStringList{"topobathymetry","roughness","structures"}.contains(role) || !options.validate(error)) {
        if (error && error->isEmpty()) *error = tr("A shared, typed raster role is required.");
        return false;
    }
    if (role != "topobathymetry" && options != RasterImportOptions{}) {
        if (error) *error = tr("Auxiliary scalar/structure assets do not accept terrain sign or registration overrides.");
        return false;
    }
    if (!editRaster(role, path, {}, error)) return false;
    auto sources = proposedEnvelope_.value("sources").toObject();
    auto slot = sources.value(role).toObject(); slot.insert("import_options", options.toJson());
    sources.insert(role, slot); proposedEnvelope_.insert("sources", sources);
    changedShared(); refresh(); return true;
}
