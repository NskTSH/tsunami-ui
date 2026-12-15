#pragma once

#include <QColor>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>
#include <optional>
#include <utility>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QToolButton;
class QTreeWidgetItem;
class Project;
class PropertyGrid;
struct WorkspaceLayerState;

// The property grid of the document layer selected in the layer tree, laid out
// like the PetroGM property grid: identity, display and colour scale. Every edit
// is written at once to the layer state of the bound view; the palette row offers
// the catalogue schemes with previews and a "..." button for the palette window.
class LayerPropertiesWidget : public QWidget
{
    Q_OBJECT

public:
    explicit LayerPropertiesWidget(QWidget* parent = nullptr);

    void bind(Project* project, const QString& viewId);
    // An empty or non-document id shows an empty grid.
    void setLayer(const QString& layerId);
    QString layerId() const { return layerId_; }
    // The value range and unit of a layer's data, when the map knows them.
    using DataRange = std::optional<std::pair<std::pair<double, double>, QString>>;
    void setDataRangeProvider(std::function<DataRange(const QString& layerId)> provider);
    // The colour and width the map draws a line overlay with when its style names none.
    void setLineDefaultsProvider(std::function<std::pair<QColor, double>(const QString& role)> provider)
    {
        lineDefaults_ = std::move(provider);
    }
    // Re-reads the layer state (editors keep their identity: never rebuilt).
    void refresh();

signals:
    void paletteWindowRequested(const QString& layerId);
    // One palette and range for this quantity in every map window.
    void commonScaleRequested(const QString& layerId);

private:
    QTreeWidgetItem* addCategory(const QString& title);
    QTreeWidgetItem* addRow(QTreeWidgetItem* category, const QString& name, QWidget* editor);
    void fillPalettes();
    bool change(const std::function<void(WorkspaceLayerState&)>& edit);
    void commitLimits();

    QPointer<Project> project_;
    QString viewId_;
    QString layerId_;
    std::function<DataRange(const QString&)> dataRange_;
    std::function<std::pair<QColor, double>(const QString&)> lineDefaults_;

    PropertyGrid* grid_ = nullptr;
    QLabel* empty_ = nullptr;
    QTreeWidgetItem* layerCategory_ = nullptr;
    QTreeWidgetItem* displayCategory_ = nullptr;
    QTreeWidgetItem* scaleCategory_ = nullptr;
    QLabel* name_ = nullptr;
    QLabel* kind_ = nullptr;
    QLabel* source_ = nullptr;
    QLabel* dataset_ = nullptr;
    QCheckBox* visible_ = nullptr;
    QDoubleSpinBox* opacity_ = nullptr;
    QComboBox* blend_ = nullptr;
    QComboBox* palette_ = nullptr;
    QToolButton* paletteWindow_ = nullptr;
    QComboBox* scale_ = nullptr;
    QLineEdit* minimum_ = nullptr;
    QLineEdit* maximum_ = nullptr;
    QLabel* dataRangeLabel_ = nullptr;
    QCheckBox* legend_ = nullptr;
    QComboBox* legendCorner_ = nullptr;
    QToolButton* commonScale_ = nullptr;
    QTreeWidgetItem* commonScaleRow_ = nullptr;
    QTreeWidgetItem* opacityRow_ = nullptr;
    QTreeWidgetItem* blendRow_ = nullptr;
    QTreeWidgetItem* linesCategory_ = nullptr;
    QToolButton* lineColour_ = nullptr;
    QDoubleSpinBox* lineWidth_ = nullptr;
    QTreeWidgetItem* isolinesCategory_ = nullptr;
    QCheckBox* isolines_ = nullptr;
    QSpinBox* isolineCount_ = nullptr;
    QToolButton* isolineColour_ = nullptr;
};
