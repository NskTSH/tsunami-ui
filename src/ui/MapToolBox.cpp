#include "MapToolBox.h"

#include <QAction>
#include <QEvent>
#include <QFrame>
#include <QIcon>
#include <QIconEngine>
#include <QKeySequence>
#include <QPainter>
#include <QScrollBar>
#include <QSvgRenderer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
class SvgMapIcon final : public QIconEngine
{
public:
    explicit SvgMapIcon(const QString& path) : path_(path), renderer_(path) {}
    SvgMapIcon* clone() const override { return new SvgMapIcon(path_); }
    bool isNull() override { return !renderer_.isValid(); }

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State) override
    {
        painter->save();
        if (mode == QIcon::Disabled) painter->setOpacity(0.42 * painter->opacity());
        renderer_.render(painter, rect);
        painter->restore();
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override
    {
        QPixmap pixels(size * scale);
        if (pixels.isNull() || isNull()) return {};
        pixels.setDevicePixelRatio(scale);
        pixels.fill(Qt::transparent);
        QPainter painter(&pixels);
        paint(&painter, QRect(QPoint(), size), mode, state);
        painter.end();
        return pixels;
    }

private:
    QString path_;
    QSvgRenderer renderer_;
};

QFrame* AddSeparator(QVBoxLayout* sections)
{
    auto* line = new QFrame;
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    sections->insertWidget(sections->count() - 1, line);
    return line;
}
}

MapToolBox::MapToolBox(QWidget* map)
    : QScrollArea(map), map_(map), sections_(new QVBoxLayout)
{
    Q_INIT_RESOURCE(map_tool_icons);
    setObjectName(QStringLiteral("mapToolBox"));
    setAccessibleName(tr("Map tools"));
    setFrameShape(QFrame::NoFrame);
    setWidgetResizable(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFocusPolicy(Qt::NoFocus);
    auto* body = new QWidget;
    body->setLayout(sections_);
    sections_->setContentsMargins(2, 2, 2, 2);
    sections_->setSpacing(1);
    sections_->setSizeConstraint(QLayout::SetMinAndMaxSize);
    sections_->addStretch();
    setWidget(body);
    setStyleSheet(QStringLiteral(
        "QToolBar { border: none; padding: 1px; spacing: 1px; }"
        "QToolButton { border: 1px solid transparent; border-radius: 4px; padding: 4px; }"
        "QToolButton:hover { border-color: palette(mid); background: palette(alternate-base); }"
        "QToolButton:checked { border-color: palette(highlight); background: palette(alternate-base); }"));
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this] { fitWidth(); });
    fitWidth();
}

void MapToolBox::fitWidth()
{
    const int content = widget() ? widget()->sizeHint().width() : 0;
    const int scrollBar = verticalScrollBar()->maximum() > 0 ? verticalScrollBar()->sizeHint().width() : 0;
    const int width = content + scrollBar + 2 * frameWidth();
    if (width != this->width() || minimumWidth() != width) setFixedWidth(width);
}

bool MapToolBox::event(QEvent* event)
{
    const bool handled = QScrollArea::event(event);
    // Style, font or DPI changes resize the buttons.
    if (event->type() == QEvent::StyleChange || event->type() == QEvent::FontChange ||
        event->type() == QEvent::LayoutRequest || event->type() == QEvent::Polish)
        fitWidth();
    return handled;
}

void MapToolBox::addSection(QToolBar* section, bool separated)
{
    if (separated) AddSeparator(sections_);
    section->setOrientation(Qt::Vertical);
    section->setToolButtonStyle(Qt::ToolButtonIconOnly);
    section->setIconSize(QSize(21, 21));
    for (auto* button : section->findChildren<QToolButton*>(QString(), Qt::FindDirectChildrenOnly))
        button->setIconSize(section->iconSize());
    section->setMovable(false);
    section->setFloatable(false);
    section->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    sections_->insertWidget(sections_->count() - 1, section, 0, Qt::AlignHCenter);
    fitWidth();
}

void MapToolBox::setModelToolbars(QToolBar* domain, QToolBar* buildings)
{
    modelSeparator_ = AddSeparator(sections_);
    domain_ = domain;
    buildings_ = buildings;
    addSection(domain_, false);
    addSection(buildings_, false);
}

void MapToolBox::setModelSections(bool domainVisible, bool buildingsVisible)
{
    modelSeparator_->setVisible(domainVisible || buildingsVisible);
    for (QAction* action : domain_->actions()) action->setVisible(domainVisible);
    for (QAction* action : buildings_->actions()) action->setVisible(buildingsVisible);
    domain_->setVisible(domainVisible);
    buildings_->setVisible(buildingsVisible);
    fitWidth();
}

void MapToolBox::configureAction(QAction* action, const QString& iconName, const QKeySequence& shortcut)
{
    const QString detail = action->toolTip();
    action->setIcon(icon(iconName));
    action->setShortcut(shortcut);
    setActionHint(action, detail);
    action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    map_->addAction(action);
}

void MapToolBox::setActionHint(QAction* action, const QString& detail)
{
    const QString title = tr("%1 (%2)").arg(action->text(), action->shortcut().toString(QKeySequence::NativeText));
    action->setToolTip(detail.isEmpty() || detail == action->text() ? title : title + QLatin1Char('\n') + detail);
}

QIcon MapToolBox::icon(const QString& name)
{
    // The toolbox also runs with the headless Qt platform's minimal plugin set.
    // Render the compiled SVG at the size and device pixel ratio Qt requests.
    return QIcon(new SvgMapIcon(QStringLiteral(":/map-tools/") + name + QStringLiteral(".svg")));
}
