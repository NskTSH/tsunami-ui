#pragma once

#include <QTreeWidget>

// A two-column property grid in the manner of the PetroGM property grid: bold
// collapsible categories, a name column and an editor column. Editors are
// ordinary widgets owned by the grid; rows never rebuild them.
class PropertyGrid : public QTreeWidget
{
    Q_OBJECT

public:
    explicit PropertyGrid(QWidget* parent = nullptr);

    QTreeWidgetItem* addCategory(const QString& title);
    QTreeWidgetItem* addRow(QTreeWidgetItem* category, const QString& name, QWidget* editor,
                            const QString& toolTip = {});
    // A row whose widget spans both columns (notes, collections).
    QTreeWidgetItem* addSpanningRow(QTreeWidgetItem* category, QWidget* widget);

protected:
    // The wheel scrolls the grid; it changes a spin box or a list only after a click.
    bool eventFilter(QObject* watched, QEvent* event) override;
    bool viewportEvent(QEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void guardWheel(QWidget* editor);
    void scheduleColumnFit();
    void fitNameColumn();
    bool columnFitPending_ = false;
    bool fittingNameColumn_ = false;
    int userNameWidth_ = 0;
};
