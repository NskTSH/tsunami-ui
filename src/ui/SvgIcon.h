#pragma once

#include <QIcon>
#include <QIconEngine>
#include <QPainter>
#include <QSvgRenderer>

// Render the compiled SVG at the size and device pixel ratio Qt requests.
// The offscreen test platform can use this without the SVG icon plugin.
class SvgIconEngine final : public QIconEngine
{
public:
    explicit SvgIconEngine(const QString& path) : path_(path), renderer_(path) {}
    SvgIconEngine* clone() const override { return new SvgIconEngine(path_); }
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
