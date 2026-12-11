#pragma once

#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>

class QListWidget;
class QToolButton;
class Project;

// The layers of the active map window (bottom left): one flat list of what the
// window draws, the top of the list drawn on top. The order is changed by drag
// and drop or by the buttons; Hide takes a layer off this window (the object
// tree shows it again). Objects dragged from the object tree are shown in this
// window at the place they are dropped.
class LayerListWidget final : public QWidget
{
    Q_OBJECT

public:
    explicit LayerListWidget(QWidget* parent = nullptr);

    // Shows project objects in this window right above the layer at the list
    // position `row` (0 = top; the list size = under all of them).
    bool showObjectsAt(const QStringList& ids, int row);

    void bind(Project* project, const QString& viewId);
    QString viewId() const { return viewId_; }
    QListWidget* list() const { return list_; }
    QString currentLayerId() const;
    void selectLayer(const QString& layerId);
    // Ids in the list from the top (drawn last) to the bottom.
    QStringList shownLayerIds() const;

    enum class Move { Top, Up, Down, Bottom };
    // Moves the selected layer; false when it cannot move that way.
    bool moveCurrent(Move move);
    // Moves a shown layer to a position among the shown layers (0 = top).
    bool moveTo(const QString& layerId, int position);

signals:
    void layerSelected(const QString& layerId);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    int dropRow(const QPoint& position) const;
    void rebuild();
    void applyOrder(const QStringList& topToBottom);
    void hideCurrent();
    void updateButtons();

    QPointer<Project> project_;
    QString viewId_;
    QListWidget* list_ = nullptr;
    QToolButton* top_ = nullptr;
    QToolButton* up_ = nullptr;
    QToolButton* down_ = nullptr;
    QToolButton* bottom_ = nullptr;
    QToolButton* hide_ = nullptr;
    bool syncing_ = false;
    bool rebuildQueued_ = false;
};
