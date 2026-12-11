#pragma once

#include "ColorScheme.h"

#include <QWidget>

// Compact colour scale over a map. Construct with the map view's viewport as
// parent. The legend owns its geometry and follows that viewport's resize.
class MapLegend final : public QWidget
{
    Q_OBJECT

public:
    enum class Corner { TopLeft, TopRight, BottomLeft, BottomRight };
    Q_ENUM(Corner)

    explicit MapLegend(QWidget* viewport);

    // Use the same scheme and effective range as the map layer.
    void setScheme(const ColorScheme& scheme);
    // A constant range shows one tick. Invalid ranges leave the overlay empty.
    void setRange(double minimum, double maximum);
    // The full layer name is the tooltip when the displayed title is elided.
    void setTitle(const QString& title);
    // An empty unit omits the unit line.
    void setUnit(const QString& unit);
    // Default: bottom right, inset from the viewport edges.
    void setCorner(Corner corner);
    // Use QWidget::setVisible(bool), show() or hide() to toggle the legend.
    // The legend starts hidden and needs room for its entire panel to draw.

    // Draw this visible legend in the same corner of an exported map.
    void paintOnMap(QPainter& painter, const QRectF& map) const;

signals:
    // A left-button double click within the visible legend requests the palette window.
    void paletteWindowRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    friend class MapLegendTests;

    struct Tick
    {
        double value;
        QString text;
        QRect label;
    };

    void rebuildScale();
    void updateLayout();
    void placeInCorner();
    QPointF cornerOrigin(const QRectF& map, qreal scale) const;
    void paintPanel(QPainter& painter, const QFont& labelFont) const;
    void paintBar(QPainter& painter) const;

    ColorScheme scheme_;
    mutable ColorMapper mapper_;
    PaletteValueScale scale_{0.0, 1.0, false};
    double minimum_ = 0.0;
    double maximum_ = 1.0;
    QString title_;
    QString unit_;
    Corner corner_ = Corner::BottomRight;
    bool paletteReleasePending_ = false;

    QString elidedTitle_;
    QRect titleRect_;
    QRect unitRect_;
    QRect bar_;
    std::vector<Tick> ticks_;
    QSize panelSize_{0, 0};
    int margin_ = 0;
    int tickLength_ = 0;
    int checkerCell_ = 0;
};
