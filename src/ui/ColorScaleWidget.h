#pragma once

#include "ColorScheme.h"

#include <QToolButton>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

// A colour box: a button showing a colour over a chequerboard; a click picks
// another colour (with its transparency).
class ColorSwatchButton : public QToolButton
{
    Q_OBJECT

public:
    explicit ColorSwatchButton(QWidget* parent = nullptr);
    QRgb color() const { return color_; }
    void setColor(QRgb color);
    // No colour: the box shows a crossed frame (e.g. "undefined colour not set").
    void setEmpty(bool empty);
    bool isEmpty() const { return empty_; }

    // Test hook: replaces the colour dialog (nullptr restores it).
    static void setPicker(std::function<bool(QRgb current, QRgb* picked)> picker);

signals:
    void colorPicked(QRgb color);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void pick();
    QRgb color_ = 0xff000000;
    bool empty_ = false;
};

// The scale of the colour scheme window: the colour bar with the maximum on top,
// a level marked by a pair of arrows at the edges of the bar (dragged to move
// it, a click left of the bar adds one), the colour of a level picked in the box
// at the end of its leader, and the values of the levels on the right. A click
// on the bar selects the interval there. A port of PetroGM's ColorScaleControl.
class ColorScaleWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ColorScaleWidget(QWidget* parent = nullptr);

    // The scheme drawn and edited in place (owned by the editor).
    void setScheme(ColorScheme* scheme);
    ColorScheme* scheme() const { return scheme_; }

    void setReadOnly(bool readOnly) { readOnly_ = readOnly; layoutSwatches(); update(); }
    bool isReadOnly() const { return readOnly_; }

    int selectedLevel() const { return selectedLevel_; }
    void setSelectedLevel(int level) { selectedLevel_ = level; }
    int selectedInterval() const { return selectedInterval_; }
    void setSelectedInterval(int interval) { selectedInterval_ = interval; }

    void setValueText(std::function<QString(double)> text) { valueText_ = std::move(text); }
    void setEndValuesInBoxes(bool inBoxes) { endValuesInBoxes_ = inBoxes; }

    int barTop() const { return 16; }
    int barBottom() const { return std::max(barTop() + 10, height() - 16); }
    // Where the values of the levels start, on the right of the bar.
    int valuesLeft() const { return barRight() + thumbWidth() + 6; }
    int yOf(double position) const;
    double positionAt(int y) const;

    bool removeSelectedLevel();
    bool toggleTwoColor();
    void layoutSwatches();

    QSize minimumSizeHint() const override { return {300, 220}; }

signals:
    void levelMenuRequested(const QPoint& globalPosition);
    void selectionChanged();
    // A marker or the middle line is being dragged: repaint, nothing to keep yet.
    void changing();
    // A change of the scheme is finished: a step to undo.
    void changed();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    static int swatchLeft() { return 4; }
    static int swatchWidth() { return 50; }
    static int swatchHeight() { return 20; }
    static int leaderStart() { return swatchLeft() + swatchWidth() + 2; }
    static int barLeft() { return 122; }
    static int barWidth() { return 36; }
    static int barRight() { return barLeft() + barWidth(); }
    static int thumbWidth() { return 7; }
    static int thumbHalfHeight() { return 5; }
    static int thumbsLeft() { return barLeft() - 1 - thumbWidth(); }

    void selectLevel(int level);
    void afterChange(bool finished);
    std::vector<int> swatchOrder() const;
    ColorSwatchButton* swatch(int index);
    int levelAt(const QPoint& point) const;
    bool inRuler(int x) const { return x >= thumbsLeft() - 4 && x < barLeft(); }
    bool onMidpoint(const QPoint& point) const;
    int midpointY() const;
    std::pair<double, double> intervalEnds(int interval) const;
    int intervalAt(double position) const;
    void drawBar(QPainter& painter);
    void drawMidpoint(QPainter& painter);
    void drawLevels(QPainter& painter);
    void drawValues(QPainter& painter);

    ColorScheme* scheme_ = nullptr;
    bool readOnly_ = false;
    int selectedLevel_ = -1;
    int selectedInterval_ = 0;
    std::function<QString(double)> valueText_;
    bool endValuesInBoxes_ = false;
    std::vector<ColorSwatchButton*> swatches_;
    int dragLevel_ = -1;
    bool dragMidpoint_ = false;
    bool moved_ = false;
    bool updatingSwatches_ = false;
};
