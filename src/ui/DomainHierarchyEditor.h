#pragma once

#include <QJsonObject>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;
class QTreeWidgetItem;

class DomainHierarchyEditor : public QWidget
{
    Q_OBJECT
public:
    explicit DomainHierarchyEditor(QWidget* parent = nullptr);
    QJsonObject definition() const;
    bool setDefinition(const QJsonObject& definition, QString* error = nullptr);
    void setRootGrid(int rows, int columns);
    QString validationError() const;
    bool hasPreparationFeatures() const;
    bool addLevel(const QJsonObject& level, QString* error = nullptr);
    bool updateLevel(const QString& id, const QJsonObject& level, QString* error = nullptr);
    bool removeBranch(const QString& id, QString* error = nullptr);
    bool hasPendingEdits() const { return draftChanged_; }
    // Commit the selected region transactionally. Failure preserves the form
    // and the last admitted definition for project-save/close guards.
    bool commitPendingEdits(QString* error = nullptr);
    bool pendingDefinition(QJsonObject& output, QString* error = nullptr) const;
    QString selectedId() const;
    bool setSelectedId(const QString& id);

signals:
    void definitionChanged();
    void selectionChangeRequested(const QString& id, bool* allowed);
    void selectionChanged(const QString& id);

private:
    void rebuildTree(const QString& selected = {});
    void changeSelection();
    void loadSelection();
    void refreshValidation();
    void applySelected();
    void addChild();
    void adaptationEdited();
    QJsonObject editedLevel() const;
    QTreeWidgetItem* itemForId(const QString& id) const;
    bool publish(const QJsonObject& candidate, QString* error, const QString& selected = {});
    bool updatedDefinition(const QString& id, const QJsonObject& level, QJsonObject& output, QString* error, bool authoringOnly = false) const;

    QJsonObject definition_;
    int rootRows_ = 0, rootColumns_ = 0;
    bool updating_ = false;
    bool draftChanged_ = false;
    QString editingId_;
    QTreeWidget* tree_ = nullptr;
    QWidget* regionForm_ = nullptr;
    QLineEdit* id_ = nullptr;
    QComboBox* parent_ = nullptr;
    QSpinBox* row_ = nullptr;
    QSpinBox* column_ = nullptr;
    QSpinBox* rows_ = nullptr;
    QSpinBox* columns_ = nullptr;
    QSpinBox* ratio_ = nullptr;
    QCheckBox* adaptive_ = nullptr;
    QSpinBox* passes_ = nullptr;
    QSpinBox* triangles_ = nullptr;
    QDoubleSpinBox* coastBand_ = nullptr;
    QDoubleSpinBox* slope_ = nullptr;
    QDoubleSpinBox* target_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* remove_ = nullptr;
};
