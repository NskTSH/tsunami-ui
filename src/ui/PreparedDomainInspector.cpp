#include "PreparedDomainInspector.h"

#include "model/DomainPreparationSpec.h"
#include "model/LocalDomainPreparation.h"
#include "model/PreparedDomain.h"
#include "model/CartesianCrsDeclaration.h"

#include <QFileInfo>
#include <QDir>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QMap>
#include <QSignalBlocker>
#include <QStringList>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <cmath>

namespace {
QString number(double value) { return QString::number(value, 'g', 12); }
QJsonObject levelRecord(const QString& id, const QString& parent, int ratio,
    qint64 rows, qint64 columns, double step, int row = 0, int column = 0,
    int cropRows = 0, int cropColumns = 0)
{
    return {{"id", id}, {"parent", parent}, {"ratio", ratio}, {"rows", static_cast<double>(rows)},
        {"columns", static_cast<double>(columns)}, {"cell_size", step}, {"row", row},
        {"column", column}, {"crop_rows", cropRows}, {"crop_columns", cropColumns}};
}
}

PreparedDomainInspector::PreparedDomainInspector(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("preparedDomainInspector"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    summary_ = new QLabel;
    summary_->setObjectName(QStringLiteral("domainInspectionReport"));
    summary_->setWordWrap(true);
    summary_->setTextFormat(Qt::PlainText);
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(summary_);
    levels_ = new QTreeWidget;
    levels_->setObjectName(QStringLiteral("domainInspectionLevels"));
    levels_->setHeaderLabels({tr("Level"), tr("Parent"), tr("Ratio"), tr("Step [m]"),
        tr("Parent crop (row, column; rows × columns)"), tr("Rows × columns"), tr("Cells")});
    levels_->setRootIsDecorated(true);
    levels_->setMinimumHeight(150);
    levels_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    levels_->header()->setStretchLastSection(true);
    layout->addWidget(levels_);
    mesh_ = new QLabel;
    mesh_->setObjectName(QStringLiteral("domainInspectionMesh"));
    mesh_->setWordWrap(true);
    mesh_->setTextFormat(Qt::PlainText);
    mesh_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(mesh_);
    connect(levels_, &QTreeWidget::currentItemChanged, this, [this] {
        emit selectedLevelChanged(selectedLevelId());
    });
    refresh();
}

void PreparedDomainInspector::setDraftState(const QJsonObject& value, const QString& error)
{
    if (draft_ == value && pendingError_ == error) return;
    draft_ = value;
    pendingError_ = error;
    refresh();
}

void PreparedDomainInspector::setSourceInspection(const QJsonObject& value)
{
    if (source_ == value) return;
    source_ = value;
    refresh();
}

void PreparedDomainInspector::setPreparedDomain(const PreparedDomain* domain)
{
    QJsonObject value;
    if (domain) {
        QJsonArray levels;
        levels.append(levelRecord("root", {}, 1, domain->rows, domain->columns, domain->cellSize));
        for (const auto& level : domain->levels)
            levels.append(levelRecord(level.id, level.parentId, level.ratio, level.rows, level.columns,
                level.cellSize, level.cropRow, level.cropColumn, level.cropRows, level.cropColumns));
        value = {{"levels", levels}, {"mesh", domain->manifest.value("mesh")},
            {"adaptation", domain->adaptation}, {"manifest_sha256", domain->manifestSha256},
            {"grid_sha256", domain->gridSha256}, {"crs", domain->horizontalCrs}, {"datum", domain->verticalDatum}};
    }
    if (prepared_ == value) return;
    prepared_ = value;
    refresh();
}

QString PreparedDomainInspector::reportText() const { return summary_->text(); }
QString PreparedDomainInspector::selectedLevelId() const
{
    return levels_->currentItem() ? levels_->currentItem()->data(0, Qt::UserRole).toString() : QString{};
}

bool PreparedDomainInspector::selectLevel(const QString& id)
{
    for (QTreeWidgetItemIterator it(levels_); *it; ++it) {
        if ((*it)->data(0, Qt::UserRole).toString() != id) continue;
        levels_->setCurrentItem(*it);
        levels_->scrollToItem(*it);
        return true;
    }
    return false;
}

void PreparedDomainInspector::refresh()
{
    QStringList lines, errors, notes;
    const bool checked = !source_.isEmpty() && source_.value("error").toString().isEmpty();
    const bool admitted = !prepared_.isEmpty();
    const bool cropped = draft_.value("crop_enabled").toBool();
    const qint64 selectedRows = cropped ? draft_.value("crop_rows").toInteger() : source_.value("rows").toInteger();
    const qint64 selectedColumns = cropped ? draft_.value("crop_columns").toInteger() : source_.value("columns").toInteger();
    const int ratio = draft_.value("refinement_ratio").toInt(1);
    const bool geographic = CartesianCrsDeclaration::isKnownGeographic(draft_.value("horizontal_crs").toString());
    const QString horizontalUnits = geographic ? tr("source units") : tr("declared m");
    const auto admittedLevels = prepared_.value("levels").toArray();
    const auto admittedRoot = admittedLevels.isEmpty() ? QJsonObject{} : admittedLevels.first().toObject();
    const qint64 rootRows = admitted ? admittedRoot.value("rows").toInteger() : selectedRows * ratio;
    const qint64 rootColumns = admitted ? admittedRoot.value("columns").toInteger() : selectedColumns * ratio;
    const double rootCells = static_cast<double>(rootRows) * static_cast<double>(rootColumns);
    const double step = geographic ? 0 : admitted ? admittedRoot.value("cell_size").toDouble()
        : checked ? source_.value("cell_size").toDouble() / ratio : 0;
    const bool known = rootRows > 0 && rootColumns > 0;
    const bool rootWithinBudget = known && rootRows <= 1000000 && rootColumns <= 1000000 && rootCells <= 1000000;
    if (!pendingError_.isEmpty()) errors << pendingError_;
    if (!source_.value("error").toString().isEmpty()) errors << source_.value("error").toString();
    if (draft_.value("source_path").toString().trimmed().isEmpty()) errors << tr("Choose a source raster.");
    else if (!QFileInfo(draft_.value("source_path").toString().trimmed()).isFile()) errors << tr("The source raster does not exist.");
    if (draft_.value("horizontal_crs").toString().trimmed().isEmpty() || draft_.value("vertical_datum").toString().trimmed().isEmpty())
        errors << tr("Declare the existing Cartesian CRS and vertical datum; no reprojection is performed.");
    QString crsError;
    if (!CartesianCrsDeclaration::validate(draft_.value("horizontal_crs").toString(), &crsError)) errors << crsError;
    if (checked) {
        lines << tr("Source snapshot: %1; %2 rows × %3 columns; spacing %4 %5; %6 invalid / NODATA cells in the whole input.")
            .arg(source_.value("format").toString()).arg(source_.value("rows").toInt())
            .arg(source_.value("columns").toInt()).arg(number(source_.value("cell_size").toDouble())).arg(horizontalUnits)
            .arg(source_.value("invalid_cells").toInteger());
        lines << tr("Source vertical values: %1 → elevations positive upward [m].")
            .arg(source_.value("vertical_convention").toString());
        if (!source_.value("georeferenced").toBool()) errors << tr("The source has no grid registration. Set lower-left coordinates and cell size.");
        if (!source_.value("crop_in_bounds").toBool()) errors << tr("Crop lies outside the checked source dimensions.");
        else if (source_.value("selected_invalid_cells").toInteger() > 0)
            errors << tr("Selected crop contains %1 invalid / NODATA cells; preparation requires every selected cell to be valid. First: row %2, column %3 (zero-based).")
                .arg(source_.value("selected_invalid_cells").toInteger()).arg(source_.value("first_invalid_row").toInt()).arg(source_.value("first_invalid_column").toInt());
        else lines << tr("Selected terrain quality: all %1 source cells valid; elevation %2 … %3 m.")
            .arg(static_cast<double>(selectedRows) * selectedColumns, 0, 'g', 12)
            .arg(number(source_.value("minimum_elevation").toDouble()), number(source_.value("maximum_elevation").toDouble()));
    } else notes << tr("Source dimensions, registration and selected NODATA are unchecked. Use Check source and inspect; no output files or solver are needed.");
    lines << (cropped ? tr("Crop: row %1, column %2; %3 rows × %4 columns (zero-based, northern row first).")
        .arg(draft_.value("crop_row").toInt()).arg(draft_.value("crop_column").toInt()).arg(selectedRows).arg(selectedColumns)
        : tr("Crop: complete source raster."));
    if (known) {
        lines << tr("Root estimate: %1 rows × %2 columns = %3 cells; refinement ×%4%5.")
            .arg(rootRows).arg(rootColumns).arg(number(rootCells)).arg(ratio)
            .arg(step > 0 ? tr("; spacing %1 m").arg(number(step)) : QString{});
        if (!rootWithinBudget) errors << tr("Prepared root exceeds the 1,000,000-cell budget.");
        if (checked && source_.value("georeferenced").toBool() && source_.value("crop_in_bounds").toBool()) {
            const double sourceStep = source_.value("cell_size").toDouble();
            const double west = source_.value("xll_corner").toDouble() + (cropped ? draft_.value("crop_column").toInt() : 0) * sourceStep;
            const double south = source_.value("yll_corner").toDouble() +
                (source_.value("rows").toInteger() - (cropped ? draft_.value("crop_row").toInt() : 0) - selectedRows) * sourceStep;
            lines << tr("Selected bounds: X %1 … %2; Y %3 … %4 [%5].")
                .arg(number(west), number(west + selectedColumns * sourceStep), number(south), number(south + selectedRows * sourceStep), horizontalUnits);
        }
    }
    QJsonArray levelRows;
    levelRows.append(levelRecord("root", {}, ratio, rootRows, rootColumns, step));
    double total = rootCells;
    QMap<QString, double> steps{{"root", step}};
    const bool definitionEnabled = draft_.value("definition_enabled").toBool();
    const auto definition = draft_.value("definition").toObject();
    QString definitionError;
    if (definitionEnabled && !DomainPreparationSpec::validateDefinition(definition,
        rootWithinBudget ? static_cast<int>(rootRows) : 0, rootWithinBudget ? static_cast<int>(rootColumns) : 0, &definitionError))
        errors << tr("Hierarchy / adaptation: %1").arg(definitionError);
    if (definitionEnabled) for (const auto& entry : definition.value("levels").toArray()) {
        const auto level = entry.toObject();
        const int refinement = level.value("ratio").toInt();
        const auto rows = level.value("rows").toInteger() * refinement;
        const auto columns = level.value("columns").toInteger() * refinement;
        const double spacing = refinement > 0 ? steps.value(level.value("parent").toString()) / refinement : 0;
        steps.insert(level.value("id").toString(), spacing);
        total += static_cast<double>(rows) * columns;
        levelRows.append(levelRecord(level.value("id").toString(), level.value("parent").toString(), refinement,
            rows, columns, spacing, level.value("row").toInt(), level.value("column").toInt(),
            level.value("rows").toInt(), level.value("columns").toInt()));
    }
    if (known) {
        lines << tr("Grid budget: %1 / 1,000,000 stored cells across %2 levels; elevation arrays about %3 MiB (excludes masks, parser, mesh and file buffers).")
            .arg(number(total)).arg(levelRows.size()).arg(number(total * sizeof(double) / (1024 * 1024)));
        if (total > 1000000) errors << tr("Root plus child grids exceeds the shared 1,000,000-cell budget.");
    }
    const bool wantsMesh = definitionEnabled || draft_.value("build_mesh").toBool();
    const bool adaptive = definitionEnabled && definition.value("adaptation").toObject().value("enabled").toBool();
    const auto adaptation = definition.value("adaptation").toObject();
    const int triangleLimit = adaptive ? adaptation.value("max_triangles").toInt(200000) : 2000000;
    if (wantsMesh && known) {
        lines << tr("Mesh budget: %1 initial triangles / %2 maximum%3.")
            .arg(number(rootCells * 2)).arg(triangleLimit)
            .arg(adaptive ? tr("; adaptive final count is established during generation (up to %1 passes)").arg(adaptation.value("max_passes").toInt(12)) : QString{});
        if (rootCells * 2 > triangleLimit) errors << tr("The initial mesh exceeds the triangle budget; reduce root refinement/crop or raise the adaptive limit.");
        lines << tr("Initial mesh vertices: %1; generator limits: 2,000,000 vertices and 256 MiB mesh file. Final adaptive size is data-dependent.")
            .arg(number((static_cast<double>(rootRows) + 1) * (static_cast<double>(rootColumns) + 1)));
    }
    if (ratio > 1 || levelRows.size() > 1) notes << tr("Grid refinement repeats parent-cell elevations; it adds no terrain measurements.");
    notes << tr("Source read limits: 256 MiB and 16,000,000 cells. Geometry inspection is independent of solver availability.");
    if (!admitted) {
        const QString output = draft_.value("output_directory").toString().trimmed();
        const QFileInfo destination(output);
        if (output.isEmpty() || destination.exists() || !destination.dir().exists()) errors << tr("Choose a new output folder inside an existing parent folder.");
        QString pathError;
        if (!output.isEmpty() && !draft_.value("source_path").toString().isEmpty() &&
            !LocalDomainPreparation::validatePaths(draft_.value("source_path").toString(), output, &pathError)) errors << pathError;
    }
    errors.removeDuplicates();
    report_ = {{"source_checked", checked}, {"prepared_verified", admitted}, {"root_rows", static_cast<double>(rootRows)},
        {"root_columns", static_cast<double>(rootColumns)}, {"root_cells", rootCells}, {"total_grid_cells", total},
        {"initial_mesh_triangles", wantsMesh ? rootCells * 2 : 0}, {"mesh_triangle_limit", triangleLimit},
        {"errors", QJsonArray::fromStringList(errors)}, {"warnings", QJsonArray::fromStringList(notes)},
        {"source", source_}, {"levels", admitted ? prepared_.value("levels") : QJsonValue(levelRows)}};
    if (admitted) lines.prepend(tr("Verified prepared package: grid / hierarchy / mesh bytes and geometry passed the shared readers. Select a level to highlight it."));
    else lines.prepend(errors.isEmpty() && checked ? tr("Geometry preflight passed for the checked source snapshot. Prepare performs all checks again before publishing.")
        : tr("Authoring estimates — preparation admission is still required."));
    for (const auto& error : errors) lines << tr("ERROR: %1").arg(error);
    for (const auto& note : notes) lines << tr("NOTE: %1").arg(note);
    summary_->setText(lines.join('\n'));

    const auto selected = selectedLevelId();
    const QSignalBlocker blocker(levels_);
    levels_->clear();
    QMap<QString, QTreeWidgetItem*> items;
    for (const auto& entry : report_.value("levels").toArray()) {
        const auto level = entry.toObject();
        const QString id = level.value("id").toString(), parent = level.value("parent").toString();
        const double rows = level.value("rows").toDouble(), columns = level.value("columns").toDouble();
        auto* item = new QTreeWidgetItem(QStringList{id, parent.isEmpty() ? QStringLiteral("—") : parent,
            QString::number(level.value("ratio").toInt()), level.value("cell_size").toDouble() > 0 ? number(level.value("cell_size").toDouble()) : tr("unchecked"),
            parent.isEmpty() ? tr("complete root") : tr("%1, %2; %3 × %4").arg(level.value("row").toInt()).arg(level.value("column").toInt())
                .arg(level.value("crop_rows").toInt()).arg(level.value("crop_columns").toInt()),
            rows > 0 && columns > 0 ? tr("%1 × %2").arg(number(rows), number(columns)) : tr("unchecked"),
            rows > 0 && columns > 0 ? number(rows * columns) : tr("unchecked")});
        item->setData(0, Qt::UserRole, id);
        item->setToolTip(0, admitted ? tr("Verified prepared grid") : tr("Authoring estimate; not generated yet"));
        if (items.contains(parent)) items.value(parent)->addChild(item); else levels_->addTopLevelItem(item);
        items.insert(id, item);
    }
    levels_->expandAll();
    if (items.contains(selected)) levels_->setCurrentItem(items.value(selected));
    else if (items.contains("root")) levels_->setCurrentItem(items.value("root"));
    const auto mesh = prepared_.value("mesh").toObject();
    if (admitted && !mesh.isEmpty()) {
        QString text = tr("Verified mesh: %1 vertices; %2 triangles; %3 outer boundary edges; minimum triangle area %4 m².\nDefined Gmsh tags: 1 bottom (south), 2 right (east), 3 top (north), 4 left (west); 5 domain (surface). These are geometry tags; the simulation profile selects the supported boundary condition.")
            .arg(mesh.value("node_count").toInteger()).arg(mesh.value("triangle_count").toInteger())
            .arg(mesh.value("boundary_edge_count").toInteger()).arg(number(mesh.value("min_area").toDouble()));
        const auto stats = prepared_.value("adaptation").toObject().value("stats").toObject();
        if (!stats.isEmpty()) text += tr("\nAdaptation: %1 passes; %2 marked elements; %3 split edges; requested targets satisfied: %4.")
            .arg(stats.value("passes").toInt()).arg(stats.value("marked_elements").toInteger())
            .arg(stats.value("split_edges").toInteger()).arg(stats.value("target_satisfied").toBool() ? tr("yes") : tr("no"));
        mesh_->setText(text);
        report_.insert("mesh", mesh);
    } else mesh_->setText(admitted ? tr("Verified package has no triangular mesh.")
        : tr("Mesh quality and boundary tags are displayed after preparation and shared-reader verification. Preview retains at most 100 × 100 terrain samples and 24,000 mesh edges."));
    emit selectedLevelChanged(selectedLevelId());
    emit reportChanged();
}
