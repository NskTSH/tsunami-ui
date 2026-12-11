#pragma once

#include <QObject>
#include <QPointer>
#include <QRect>
#include <QRectF>
#include <QVector>
#include <optional>
#include <utility>

class GridDataset;
class QGraphicsView;
class QGraphicsScene;
class QGraphicsObject;
class QToolBar;
class QLabel;
class QComboBox;
class QAction;
class QWidget;
class QPainter;
class DomainMapOverlay;

// View-only gestures. Rectangles are integer parent-grid cells, never solver
// state; the controller owns admission and optimistic document publication.
class DomainMapTools final : public QObject
{
    Q_OBJECT
public:
    enum class Mode { Navigate, Draw, Move, Resize };
    Q_ENUM(Mode)
    struct Region {
        QString id, parent;
        QRect cells;
        QRectF parentSceneRect;
        double parentCellSize = 1;
        int parentRows = 0, parentColumns = 0;
    };
    explicit DomainMapTools(QGraphicsView*, QGraphicsScene*, QObject* parent = nullptr);
    ~DomainMapTools() override;
    QWidget* toolsWidget() const;
    void setContext(GridDataset*, const QVector<Region>&, bool editable, bool preservePending = false);
    bool editingAvailable() const;
    bool setSelectedId(const QString&, QString* error = nullptr);
    QString selectedId() const { return selectedId_; }
    bool setMode(Mode, QString* error = nullptr);
    Mode mode() const { return mode_; }
    bool hasPendingInteraction() const { return original_.has_value(); }
    std::optional<QRect> pendingRectangle() const { return proposal_; }
    QString statusText() const;
    void setDiagnostic(const QString&);
    bool beginInteraction(const QPointF&, QString* error = nullptr);
    bool updateInteraction(const QPointF&, QString* error = nullptr);
    bool finishInteraction(QString* error = nullptr);
    bool capturePendingRegion(Region& original, QRect& proposed, QString* error = nullptr) const;
    void cancelInteraction();
    void refreshOverlay();
    // The active tool, as shown by the map's tool hint (Finish/Cancel).
    bool toolActive() const { return mode_ != Mode::Navigate || hasPendingInteraction(); }
    bool canFinishTool() const { return hasPendingInteraction(); }
    void setMapInputPaused(bool paused) { mapInputPaused_ = paused; }
    bool mapInputPaused() const { return mapInputPaused_; }
signals:
    void toolStateChanged();
    void interactionStarted(bool* allowed);
    void interactionChanged(bool pending);
    void proposalEdited();
    void regionChangeRequested(QString id, QRect expected, QRect proposed);
    void validationFailed(const QString&);
    void selectionChanged(const QString&);
protected:
    bool eventFilter(QObject*, QEvent*) override;
private:
    friend class DomainMapOverlay;
    const Region* selected() const;
    bool fail(QString*, const QString&);
    void setStatus(const QString&);
    bool activate(QString*);
    void updateActions();
    void paintOverlay(QPainter*);
    QRectF sceneRect(const Region&, const QRect&) const;
    QPoint parentPosition(const Region&, const QPointF&) const;
    QPointer<QGraphicsView> view_;
    QPointer<QGraphicsScene> scene_;
    QPointer<GridDataset> grid_;
    QPointer<QGraphicsObject> overlay_;
    QPointer<QToolBar> toolbar_;
    QPointer<QLabel> status_;
    QPointer<QComboBox> targets_;
    QAction* targetAction_ = nullptr;
    QVector<std::pair<QPointer<QAction>, Mode>> modeActions_;
    QVector<QPointer<QAction>> actions_;
    QVector<Region> regions_;
    QString selectedId_ = QStringLiteral("root");
    Mode mode_ = Mode::Navigate;
    std::optional<Region> original_;
    std::optional<QRect> proposal_;
    QPoint anchor_, fixedCorner_;
    bool editable_ = false, dragging_ = false, suspended_ = false, destroying_ = false;
    bool mapInputPaused_ = false;
};
