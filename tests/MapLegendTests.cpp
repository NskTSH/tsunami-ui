#include "ui/MapLegend.h"

#include <QDir>
#include <QFontMetrics>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHelpEvent>
#include <QImage>
#include <QLocale>
#include <QMouseEvent>
#include <QScrollBar>
#include <QTextDocument>
#include <QToolTip>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

enum class PaletteMode { Continuous, Logarithmic, Discrete, Transparent };

ColorScheme TestScheme(const PaletteMode mode)
{
    const QRgb low = mode == PaletteMode::Transparent ? qRgba(15, 58, 124, 0) : qRgb(15, 58, 124);
    const QRgb firstOpaque = mode == PaletteMode::Transparent ? low : qRgb(66, 146, 198);
    ColorScheme scheme = ColorScheme::fromStops(QStringLiteral("Test palette"), {
        {0.0, low}, {0.16, firstOpaque}, {0.37, qRgb(127, 205, 187)},
        {0.67, qRgb(255, 237, 160)}, {1.0, qRgb(189, 33, 40)}
    });
    scheme.logarithmic = mode == PaletteMode::Logarithmic;
    if (mode == PaletteMode::Discrete) scheme.makeDiscrete({0.18, 0.42, 0.83});
    return scheme;
}

QPalette TestPalette(const bool dark)
{
    QPalette palette;
    palette.setColor(QPalette::Window, dark ? QColor(35, 40, 45) : QColor(247, 248, 249));
    palette.setColor(QPalette::WindowText, dark ? QColor(237, 241, 245) : QColor(24, 29, 34));
    palette.setColor(QPalette::Mid, dark ? QColor(120, 132, 143) : QColor(136, 146, 154));
    return palette;
}

int ColorDistance(const QRgb a, const QRgb b)
{
    return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                     std::abs(qBlue(a) - qBlue(b))});
}

class RecordingView final : public QGraphicsView
{
public:
    int presses = 0;
    int releases = 0;
    int doubleClicks = 0;

protected:
    bool viewportEvent(QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::MouseButtonPress: ++presses; break;
        case QEvent::MouseButtonRelease: ++releases; break;
        case QEvent::MouseButtonDblClick: ++doubleClicks; break;
        default: break;
        }
        return QGraphicsView::viewportEvent(event);
    }
};

} // namespace

Q_DECLARE_METATYPE(PaletteMode)

class MapLegendTests final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void rendersScale_data();
    void rendersScale();
    void preservesBarEndsAtFractionalDpi();
    void adaptsToFontAndLabelWidth();
    void keepsCornerOnViewportResize();
    void passesClicksThroughAndRequestsPalette();
};

void MapLegendTests::initTestCase()
{
    QLocale::setDefault(QLocale(QLocale::Russian, QLocale::Russia));
#ifdef Q_OS_WIN
    // Use the Windows UI font for captures from the offscreen platform.
    QApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
#endif
}

void MapLegendTests::rendersScale_data()
{
    QTest::addColumn<double>("minimum");
    QTest::addColumn<double>("maximum");
    QTest::addColumn<PaletteMode>("mode");
    QTest::addColumn<bool>("dark");

    QTest::newRow("fractional") << 0.0 << 2.846398 << PaletteMode::Continuous << false;
    QTest::newRow("signed") << -120.0 << 30.0 << PaletteMode::Continuous << true;
    QTest::newRow("logarithmic") << 0.001 << 1000.0 << PaletteMode::Logarithmic << false;
    QTest::newRow("discrete") << -20.0 << 60.0 << PaletteMode::Discrete << true;
    QTest::newRow("transparent") << 0.0 << 10.0 << PaletteMode::Transparent << false;
}

void MapLegendTests::rendersScale()
{
    QFETCH(double, minimum);
    QFETCH(double, maximum);
    QFETCH(PaletteMode, mode);
    QFETCH(bool, dark);

    const ColorScheme scheme = TestScheme(mode);
    QGraphicsView view;
    view.resize(500, 300);
    MapLegend legend(view.viewport());
    legend.setPalette(TestPalette(dark));
    legend.setTitle(QStringLiteral("Maximum water surface elevation in the Japan Sea"));
    legend.setUnit(QStringLiteral("m"));
    legend.setScheme(scheme);
    legend.setRange(minimum, maximum);
    view.show();
    legend.show();
    QCoreApplication::processEvents();

    const QPixmap capture = legend.grab();
    const qreal dpr = capture.devicePixelRatio();
    QCOMPARE(dpr, qEnvironmentVariable("QT_SCALE_FACTOR", QStringLiteral("1")).toDouble());
    QVERIFY(!capture.isNull());

    const QString capturePath = qEnvironmentVariable("NSKTSH_MAP_LEGEND_CAPTURES");
    if (!capturePath.isEmpty()) {
        const QDir output(capturePath);
        QVERIFY(QDir().mkpath(output.absolutePath()));
        const QString fileName = QStringLiteral("legend-%1-dpr%2.png")
            .arg(QString::fromLatin1(QTest::currentDataTag()), QString::number(dpr, 'f', 1));
        QVERIFY(capture.save(output.filePath(fileName)));
    }

    QVERIFY(!legend.elidedTitle_.isEmpty());
    QVERIFY(legend.elidedTitle_.size() < legend.title_.size());
    QVERIFY(legend.rect().contains(legend.titleRect_));
    QVERIFY(legend.rect().contains(legend.unitRect_));
    QVERIFY(legend.rect().contains(legend.bar_));
    QVERIFY(legend.ticks_.size() >= 4u && legend.ticks_.size() <= 6u);
    QVERIFY(legend.ticks_.front().value == maximum);
    QVERIFY(legend.ticks_.back().value == minimum);

    const QImage image = capture.toImage();
    const QLocale locale;
    const QFontMetrics metrics(legend.fontMetrics());
    const PaletteValueScale values(minimum, maximum, scheme.logarithmic);
    QRect previousLabel;
    double previousValue = std::numeric_limits<double>::infinity();
    for (const MapLegend::Tick& tick : legend.ticks_) {
        QVERIFY(tick.value < previousValue);
        QVERIFY(!tick.label.intersects(previousLabel));
        QVERIFY(legend.rect().adjusted(1, 1, -1, -1).contains(tick.label));
        QVERIFY(!tick.label.intersects(legend.unitRect_));
        QVERIFY(tick.label.left() > legend.bar_.right());
        QVERIFY(tick.label.height() >= metrics.height());
        QVERIFY(tick.label.width() >= metrics.horizontalAdvance(tick.text));
        bool ok = false;
        const double displayed = locale.toDouble(tick.text, &ok);
        QVERIFY2(ok, qPrintable(tick.text));
        if (tick.value == maximum || tick.value == minimum) {
            QVERIFY2(displayed == tick.value, qPrintable(tick.text));
        } else {
            QCOMPARE(displayed, tick.value);
        }
        const double expectedY = legend.bar_.top()
            + (1.0 - values.positionOf(tick.value)) * (legend.bar_.height() - 1);
        const int tickY = tick.label.top() + tick.label.height() / 2;
        QVERIFY(std::abs(tickY - expectedY) <= 0.51);

        const QRect pixels(qRound(tick.label.x() * dpr), qRound(tick.label.y() * dpr),
                           qRound(tick.label.width() * dpr), qRound(tick.label.height() * dpr));
        int inkPixels = 0;
        for (int y = pixels.top(); y <= pixels.bottom(); ++y) {
            for (int x = pixels.left(); x <= pixels.right(); ++x) {
                const int gray = qGray(image.pixel(x, y));
                if (dark ? gray > 160 : gray < 120) ++inkPixels;
            }
        }
        QVERIFY2(inkPixels > 5, qPrintable(tick.text));
        previousLabel = tick.label;
        previousValue = tick.value;
    }
    if (mode == PaletteMode::Logarithmic) {
        for (const MapLegend::Tick& tick : legend.ticks_) {
            const double exponent = std::log10(tick.value);
            QVERIFY(std::abs(exponent - std::round(exponent)) < 1e-10);
        }
    }

    const ColorMapper mapper(scheme, minimum, maximum);
    const QRect bar = legend.bar_;
    const int center = qRound(bar.center().x() * dpr);
    const int top = qRound(bar.top() * dpr);
    const int bottom = qRound((bar.bottom() + 1) * dpr) - 1;
    QCOMPARE(image.pixel(center, top), mapper.map(maximum));
    if (mode == PaletteMode::Transparent) {
        QCOMPARE(qAlpha(mapper.map(minimum)), 0);
        const int first = qRound((bar.left() + legend.checkerCell_ / 2.0) * dpr);
        const int second = qRound((bar.left() + legend.checkerCell_ * 1.5) * dpr);
        const QRgb a = image.pixel(first, bottom);
        const QRgb b = image.pixel(second, bottom);
        QVERIFY(a != b);
        for (const QRgb square : {a, b}) {
            QVERIFY(qGray(square) >= 180);
            QCOMPARE(qRed(square), qGreen(square));
            QCOMPARE(qGreen(square), qBlue(square));
        }
    } else {
        QCOMPARE(image.pixel(center, bottom), mapper.map(minimum));
    }
    for (const double position : {0.39, 0.53, 0.72}) {
        const int y = qRound(bottom - position * (bottom - top));
        const double pixelPosition = static_cast<double>(bottom - y) / (bottom - top);
        const QRgb expected = mapper.map(values.valueAt(pixelPosition));
        const int difference = ColorDistance(image.pixel(center, y), expected);
        QVERIFY2(difference <= 3, qPrintable(QStringLiteral("position %1: colour distance %2")
            .arg(pixelPosition).arg(difference)));
    }
}

void MapLegendTests::preservesBarEndsAtFractionalDpi()
{
    const ColorScheme scheme = ColorScheme::fromStops(QStringLiteral("Distinct endpoints"), {
        {0.0, qRgb(15, 58, 124)}, {0.005, qRgb(84, 139, 77)},
        {0.995, qRgb(84, 139, 77)}, {1.0, qRgb(189, 33, 40)}
    });
    QGraphicsView view;
    view.resize(600, 650);
    MapLegend legend(view.viewport());
    legend.setScheme(scheme);
    legend.setTitle(QStringLiteral("Depth"));
    view.show();
    legend.show();
    QCoreApplication::processEvents();

    // At 150%, an odd top and odd height round to a different physical row
    // count than rounding the scaled height alone. Font metrics vary by host.
    const auto fractionalEdges = [&legend] {
        return legend.bar_.height() % 2 == 1 && legend.bar_.top() % 2 == 1;
    };
    QFont font = legend.font();
    for (int pixels = 12; pixels <= 36 && !fractionalEdges(); ++pixels) {
        font.setPixelSize(pixels);
        legend.setFont(font);
        legend.setUnit(QStringLiteral("m"));
        if (!fractionalEdges()) legend.setUnit(QString());
    }
    QVERIFY2(fractionalEdges(), "Expected an odd bar top and height with the installed fonts");
    const QPixmap capture = legend.grab();
    const qreal dpr = capture.devicePixelRatio();
    const QImage image = capture.toImage();
    const QRect bar = legend.bar_;
    const int center = qRound(bar.center().x() * dpr);
    const int top = qRound(bar.top() * dpr);
    const int bottom = qRound((bar.bottom() + 1) * dpr) - 1;
    const ColorMapper mapper(scheme, 0.0, 1.0);
    QCOMPARE(image.pixel(center, top), mapper.map(1.0));
    QCOMPARE(image.pixel(center, bottom), mapper.map(0.0));
    QVERIFY(image.pixel(center, top - 1) != mapper.map(1.0));
    QVERIFY(image.pixel(center, bottom + 1) != mapper.map(0.0));
}

void MapLegendTests::adaptsToFontAndLabelWidth()
{
    QGraphicsView view;
    view.resize(800, 600);
    MapLegend legend(view.viewport());
    legend.setTitle(QStringLiteral("Elevation"));
    view.show();
    legend.show();
    QCoreApplication::processEvents();
    QCOMPARE(legend.elidedTitle_, legend.title_);
    const int shortWidth = legend.width();
    const QSize barSize = legend.bar_.size();

    legend.setRange(0.0, 123456789.12345678);
    QVERIFY(legend.width() > shortWidth);
    QVERIFY(QLocale().toDouble(legend.ticks_.front().text) == 123456789.12345678);

    QFont larger = legend.font();
    larger.setPixelSize(legend.fontMetrics().height() + 8);
    legend.setFont(larger);
    QVERIFY(legend.bar_.size().width() > barSize.width());
    QVERIFY(legend.bar_.size().height() > barSize.height());
    for (const MapLegend::Tick& tick : legend.ticks_) {
        QVERIFY(legend.rect().contains(tick.label));
        QVERIFY(tick.label.height() >= legend.fontMetrics().height());
    }

    legend.setRange(4.5, 4.5);
    QCOMPARE(legend.ticks_.size(), std::size_t{1});
    QCOMPARE(QLocale().toDouble(legend.ticks_.front().text), 4.5);
    legend.setRange(5.0, 4.0);
    QVERIFY(legend.size().isEmpty());
    legend.setRange(4.0, 5.0);
    QVERIFY(!legend.size().isEmpty());
}

void MapLegendTests::keepsCornerOnViewportResize()
{
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 1600, 1200);
    QGraphicsView view(&scene);
    view.resize(480, 340);
    MapLegend legend(view.viewport());
    view.show();
    QVERIFY(legend.isHidden());
    legend.setVisible(true);
    QCoreApplication::processEvents();
    QVERIFY(legend.isVisible());

    using Corner = MapLegend::Corner;
    for (const auto corner : {Corner::TopLeft, Corner::TopRight, Corner::BottomLeft, Corner::BottomRight}) {
        legend.setCorner(corner);
        const bool right = corner == Corner::TopRight || corner == Corner::BottomRight;
        const bool bottom = corner == Corner::BottomLeft || corner == Corner::BottomRight;
        for (const QSize size : {QSize(480, 340), QSize(560, 410)}) {
            view.resize(size);
            QCoreApplication::processEvents();
            const QRect viewport = view.viewport()->rect();
            QVERIFY(viewport.contains(legend.geometry()));
            QCOMPARE(right ? viewport.right() - legend.geometry().right() : legend.x(), legend.margin_);
            QCOMPARE(bottom ? viewport.bottom() - legend.geometry().bottom() : legend.y(), legend.margin_);
        }
    }
    const QRect anchored = legend.geometry();
    for (QScrollBar* bar : {view.horizontalScrollBar(), view.verticalScrollBar()}) {
        constexpr int delta = 17;
        const int before = bar->value();
        bar->setValue(before + (bar->maximum() - before >= delta ? delta : -delta));
        QCOMPARE(std::abs(bar->value() - before), delta);
    }
    QCoreApplication::processEvents();
    QCOMPARE(legend.geometry(), anchored);

    view.resize(80, 80);
    QCoreApplication::processEvents();
    QVERIFY(legend.size().isEmpty());
    view.resize(480, 340);
    QCoreApplication::processEvents();
    QVERIFY(!legend.size().isEmpty());
    QVERIFY(legend.isVisible());
    legend.setVisible(false);
    QVERIFY(!legend.isVisible());
}

void MapLegendTests::passesClicksThroughAndRequestsPalette()
{
    RecordingView view;
    view.resize(480, 340);
    MapLegend legend(view.viewport());
    const QString title = QStringLiteral("Maximum water surface elevation in the Japan Sea");
    legend.setTitle(title);
    view.show();
    legend.show();
    QCoreApplication::processEvents();
    const QPoint inside = legend.geometry().center();
    QVERIFY(view.viewport()->childAt(inside) == nullptr);
    QSignalSpy requested(&legend, &MapLegend::paletteWindowRequested);

    const auto singleClick = [&view, &inside] {
        QTest::mouseClick(view.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                          view.viewport()->mapTo(&view, inside));
    };
    singleClick();
    QCOMPARE(view.presses, 1);
    QCOMPARE(view.releases, 1);
    QCOMPARE(requested.count(), 0);

    const auto sendButtonEvent = [&view](const QEvent::Type type, const QPoint& position,
                                        const Qt::MouseButton button) {
        const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : button;
        QMouseEvent event(type, position, view.viewport()->mapToGlobal(position),
                          button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(view.viewport(), &event);
    };
    sendButtonEvent(QEvent::MouseButtonDblClick, inside, Qt::RightButton);
    sendButtonEvent(QEvent::MouseButtonDblClick, QPoint(2, 2), Qt::LeftButton);
    QCOMPARE(view.doubleClicks, 2);
    QCOMPARE(requested.count(), 0);
    sendButtonEvent(QEvent::MouseButtonDblClick, inside, Qt::LeftButton);
    QCOMPARE(view.doubleClicks, 2);
    QCOMPARE(requested.count(), 1);
    sendButtonEvent(QEvent::MouseButtonRelease, inside, Qt::LeftButton);
    QCOMPARE(view.releases, 1);
    singleClick();
    QCOMPARE(view.presses, 2);
    QCOMPARE(view.releases, 2);

    // A modal palette window can receive the paired release after the signal.
    sendButtonEvent(QEvent::MouseButtonDblClick, inside, Qt::LeftButton);
    QCOMPARE(requested.count(), 2);
    singleClick();
    QCOMPARE(view.presses, 3);
    QCOMPARE(view.releases, 3);

    const QPoint titlePosition = legend.pos() + legend.titleRect_.center();
    QHelpEvent tooltip(QEvent::ToolTip, titlePosition, view.viewport()->mapToGlobal(titlePosition));
    QCoreApplication::sendEvent(view.viewport(), &tooltip);
    QTextDocument shownTooltip;
    shownTooltip.setHtml(QToolTip::text());
    QCOMPARE(shownTooltip.toPlainText(), title);
    QToolTip::hideText();

    legend.hide();
    sendButtonEvent(QEvent::MouseButtonDblClick, inside, Qt::LeftButton);
    QCOMPARE(view.doubleClicks, 3);
    QCOMPARE(requested.count(), 2);
}

QTEST_MAIN(MapLegendTests)
#include "MapLegendTests.moc"
