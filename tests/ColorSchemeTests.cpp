#include "ui/ColorScaleWidget.h"
#include "ui/ColorScheme.h"
#include "ui/ColorSchemeCatalog.h"
#include "ui/ColorSchemeEditor.h"
#include "ui/GridScene.h"
#include "ui/HybridOverlay.h"
#include "ui/LayerPropertiesWidget.h"
#include "model/PaletteReference.h"
#include "model/Project.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QGraphicsPixmapItem>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

#include <cmath>
#include <limits>

namespace {

QRgb Rgb(int r, int g, int b) { return qRgb(r, g, b); }

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

int Hue(QRgb color) { return QColor::fromRgba(color).hsvHue(); }

} // namespace

class ColorSchemeTests final : public QObject
{
    Q_OBJECT

private slots:
    void standardSchemesKeepTheLegacyStops();
    void referencesRoundTripAndAreValidated();
    void hsvSolidAndTwoColourLevels();
    void levelEditsAreReversible();
    void discreteBandsAndLogarithmicScale();
    void sharedSchemesPersistInTheCatalogue();
    void editorWorkflowWithUndoLimitsAndSharing();
    void editorTypesNumbersOfASharedAutomaticScale();
    void editorRendersOffscreen();
    void sceneUsesInlinePaletteAndUndefinedColour();
    void hybridOverlayLoadsAndToggles();
    void reviewedEdgeCases();
    void layerPropertiesEditTheLayerState();
};

// The layer property grid writes every edit to the view's layer state.
void ColorSchemeTests::layerPropertiesEditTheLayerState()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString terrain = root.filePath(QStringLiteral("terrain.asc"));
    QVERIFY(Write(terrain, "ncols 2\nnrows 1\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n1 2\n"));
    Project project;
    project.setBathymetryPath(terrain);
    const QString viewId = project.views().front().id;
    QString layerId;
    for (const WorkspaceLayerData& layer : project.layers())
        if (layer.kind == WorkspaceLayerKind::Bathymetry) layerId = layer.id;
    QVERIFY(!layerId.isEmpty());
    const auto state = [&project, &viewId, &layerId] {
        for (const WorkspaceLayerState& candidate : project.view(viewId)->layers)
            if (candidate.layerId == layerId) return candidate;
        return WorkspaceLayerState{};
    };

    LayerPropertiesWidget properties;
    properties.bind(&project, viewId);
    properties.setDataRangeProvider([](const QString&) {
        return LayerPropertiesWidget::DataRange{{{0.0, 120.0}, QStringLiteral("m")}};
    });
    auto* palette = properties.findChild<QComboBox*>(QStringLiteral("layerPalette"));
    auto* scale = properties.findChild<QComboBox*>(QStringLiteral("layerScale"));
    auto* minimum = properties.findChild<QLineEdit*>(QStringLiteral("layerMinimum"));
    auto* maximum = properties.findChild<QLineEdit*>(QStringLiteral("layerMaximum"));
    auto* opacity = properties.findChild<QDoubleSpinBox*>(QStringLiteral("layerOpacity"));
    auto* window = properties.findChild<QToolButton*>(QStringLiteral("layerPaletteWindow"));
    QVERIFY(palette && scale && minimum && maximum && opacity && window);
    auto* empty = properties.findChild<QLabel*>(QStringLiteral("layerPropertiesEmpty"));
    QVERIFY(empty && !empty->isHidden());
    properties.setLayer(layerId);
    QVERIFY(empty->isHidden());
    QCOMPARE(palette->currentText(), QStringLiteral("ocean_blue"));
    QCOMPARE(scale->currentIndex(), 0);
    QCOMPARE(minimum->text(), QStringLiteral("0"));
    // The automatic limits are shown in boxes that take a number at once.
    QVERIFY(!minimum->isReadOnly() && !maximum->isReadOnly());
    emit minimum->editingFinished(); // left as shown: nothing changes
    QVERIFY(!state().rangeMinimum && !state().rangeMaximum);

    emit palette->activated(palette->findData(QStringLiteral("hot_r")));
    QCOMPARE(state().palette, QStringLiteral("hot_r"));
    opacity->setValue(0.4);
    QCOMPARE(state().opacity, 0.4);

    // Defined limits start from the shown range and accept a decimal comma.
    emit scale->activated(1);
    QCOMPARE(state().rangeMinimum, std::optional<double>(0.0));
    QCOMPARE(state().rangeMaximum, std::optional<double>(120.0));
    QTRY_COMPARE(scale->currentIndex(), 1);
    minimum->setText(QStringLiteral("5,5"));
    emit minimum->editingFinished();
    QCOMPARE(state().rangeMinimum, std::optional<double>(5.5));
    // An inverted scale is refused and the stored one shown again.
    maximum->setText(QStringLiteral("1"));
    emit maximum->editingFinished();
    QCOMPARE(state().rangeMaximum, std::optional<double>(120.0));
    QCOMPARE(maximum->text(), QStringLiteral("120"));
    emit scale->activated(0);
    QVERIFY(!state().rangeMinimum && !state().rangeMaximum);
    // A number typed over an automatic limit fixes the scale from what is shown.
    QTRY_COMPARE(scale->currentIndex(), 0);
    QCOMPARE(minimum->text(), QStringLiteral("0"));
    QCOMPARE(maximum->text(), QStringLiteral("120"));
    maximum->setText(QStringLiteral("80"));
    emit maximum->editingFinished();
    QCOMPARE(state().rangeMinimum, std::optional<double>(0.0));
    QCOMPARE(state().rangeMaximum, std::optional<double>(80.0));
    QTRY_COMPARE(scale->currentIndex(), 1);

    QSignalSpy requested(&properties, &LayerPropertiesWidget::paletteWindowRequested);
    window->click();
    QCOMPARE(requested.count(), 1);
    QCOMPARE(requested.front().front().toString(), layerId);
}

// Findings of the independent review of 2026-12-09.
void ColorSchemeTests::reviewedEdgeCases()
{
    // Band edges and narrow bands keep their places on a mapped scale.
    const auto topo = ColorScheme::standard(QStringLiteral("topo_bathy"));
    QVERIFY(topo);
    const ColorMapper topoMapper(*topo, 0.0, 1.0);
    QCOMPARE(topoMapper.map(0.49999), topo->evaluate(0.49999));
    QCOMPARE(topoMapper.map(0.50001), topo->evaluate(0.50001));
    ColorScheme narrow = ColorScheme::fromStops(QStringLiteral("n"),
        {{0.0, qRgb(0, 0, 0)}, {0.50004, qRgb(0, 0, 0)}, {0.50004, qRgb(255, 0, 0)},
         {0.50010, qRgb(255, 0, 0)}, {0.50010, qRgb(0, 0, 0)}, {1.0, qRgb(0, 0, 0)}});
    for (auto& interval : narrow.intervals) interval.solid = true;
    QCOMPARE(ColorMapper(narrow, 0.0, 1.0).map(0.50007), qRgb(255, 0, 0));
    // The RGB runs draw the same pixels as the palettes before (truncation).
    const auto hot = ColorScheme::standard(QStringLiteral("hot"));
    QCOMPARE(qRed(ColorMapper(*hot, 0.0, 1.0).map(0.001)), 0);
    // Degenerate and overflowing scales stay finite.
    ColorScheme gray = *ColorScheme::standard(QStringLiteral("gray"));
    gray.logarithmic = true;
    const double low = 1e100;
    const double high = std::nextafter(low, 2e100);
    QVERIFY(ColorMapper(gray, low, high).map(low) != 0u);
    QVERIFY(std::abs(PaletteValueScale(-std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), false)
                         .positionOf(0.0) - 0.5) < 1e-12);
    // A full scheme takes no more levels.
    ColorScheme full = ColorScheme::fromStops(QStringLiteral("f"), {{0.0, qRgb(0, 0, 0)}, {1.0, qRgb(255, 255, 255)}});
    for (int i = 1; i < PaletteReference::MaximumLevels - 1; ++i)
        full.insertLevel(static_cast<double>(i) / PaletteReference::MaximumLevels);
    QCOMPARE(static_cast<int>(full.levels.size()), PaletteReference::MaximumLevels);
    QCOMPARE(full.insertLevel(0.123456), -1);
    QVERIFY(PaletteReference::Validate(full.reference()));
    // A free shared name exists for any base, however long or reserved-looking.
    QTemporaryDir root;
    ColorSchemeCatalog catalogue(QDir(root.path()).filePath(QStringLiteral("schemes.json")));
    ColorScheme named = *ColorScheme::standard(QStringLiteral("jet"));
    named.name = QString(PaletteReference::MaximumNameLength, QLatin1Char('x'));
    QCOMPARE(catalogue.saveShared(named), ColorSchemeCatalog::SaveResult::Saved);
    const QString free = catalogue.freeSharedName(named.name);
    QVERIFY(!catalogue.exists(free) && !catalogue.isReservedName(free));
    const QString fromPrefix = catalogue.freeSharedName(QStringLiteral("scheme:x"));
    QVERIFY(!catalogue.isReservedName(fromPrefix));
}

void ColorSchemeTests::standardSchemesKeepTheLegacyStops()
{
    const auto diverging = ColorScheme::standard(QStringLiteral("diverging"));
    QVERIFY(diverging);
    QCOMPARE(diverging->evaluate(0.0), Rgb(0, 0, 200));
    QCOMPARE(diverging->evaluate(0.5), Rgb(255, 255, 255));
    QCOMPARE(diverging->evaluate(1.0), Rgb(200, 0, 0));
    const ColorMapper mapper(*diverging, -1.0, 1.0);
    QCOMPARE(mapper.map(-1.0), Rgb(0, 0, 200));
    QCOMPARE(mapper.map(0.0), Rgb(255, 255, 255));
    QCOMPARE(mapper.map(1.0), Rgb(200, 0, 0));
    QCOMPARE(mapper.map(std::numeric_limits<double>::quiet_NaN()), QRgb(0));
    const auto ocean = ColorScheme::standard(QStringLiteral("ocean"));
    QVERIFY(ocean);
    QCOMPARE(ocean->evaluate(0.3), Rgb(0, 0, 200));
    for (const QString& name : PaletteReference::StandardNames()) {
        const auto scheme = ColorScheme::standard(name);
        QVERIFY2(scheme, qPrintable(name));
        QCOMPARE(scheme->reference(), name);
        QVERIFY(PaletteReference::Validate(name));
    }
}

void ColorSchemeTests::referencesRoundTripAndAreValidated()
{
    ColorScheme scheme = *ColorScheme::standard(QStringLiteral("hot"));
    scheme.reverse();
    scheme.undefinedColor = qRgba(10, 20, 30, 128);
    const QString reference = scheme.reference();
    QVERIFY(PaletteReference::IsInline(reference));
    QString error;
    QVERIFY2(PaletteReference::Validate(reference, &error), qPrintable(error));
    bool ok = false;
    const ColorScheme back = ColorScheme::fromReference(reference, &ok);
    QVERIFY(ok);
    QVERIFY(back.sameColorsAs(scheme));
    QVERIFY(!PaletteReference::Validate(QStringLiteral("unknown-palette")));
    QVERIFY(!PaletteReference::Validate(QStringLiteral("scheme:{\"levels\":[]}")));
    QVERIFY(!PaletteReference::Validate(QStringLiteral("scheme:{\"levels\":[{\"p\":0,\"below\":\"#FF000000\",\"above\":\"#FF000000\"},"
                                                       "{\"p\":0.5,\"below\":\"#FF000000\",\"above\":\"#FF000000\"}]}")));
    QVERIFY(!PaletteReference::Validate(QStringLiteral("scheme:{\"levels\":[{\"p\":0,\"below\":\"red\",\"above\":\"#FF000000\"},"
                                                       "{\"p\":1,\"below\":\"#FF000000\",\"above\":\"#FF000000\"}]}")));
    ColorScheme::fromReference(QStringLiteral("not-a-scheme"), &ok);
    QVERIFY(!ok);
}

void ColorSchemeTests::hsvSolidAndTwoColourLevels()
{
    // Blue to red the long way: through cyan, green and yellow.
    const auto rainbow = ColorScheme::standard(QStringLiteral("rainbow"));
    QVERIFY(rainbow);
    QCOMPARE(Hue(rainbow->evaluate(0.5)), 120);
    ColorScheme shortWay = *rainbow;
    shortWay.intervalAt(0).interpolation = ColorInterpolation::HsvMin;
    QCOMPARE(Hue(shortWay.evaluate(0.5)), 300); // through magenta

    ColorScheme scheme = ColorScheme::fromStops(QStringLiteral("t"), {{0.0, Rgb(0, 0, 0)}, {1.0, Rgb(255, 255, 255)}});
    scheme.intervalAt(0).solid = true;
    QCOMPARE(scheme.evaluate(0.7), Rgb(0, 0, 0));
    // A band edge: two colours at one place.
    const ColorScheme band = ColorScheme::fromStops(QStringLiteral("b"),
        {{0.0, Rgb(0, 0, 255)}, {0.5, Rgb(0, 0, 255)}, {0.5, Rgb(255, 0, 0)}, {1.0, Rgb(255, 0, 0)}});
    QCOMPARE(band.levels.size(), std::size_t(3));
    QVERIFY(band.levels[1].isTwoColor());
    QCOMPARE(band.evaluate(0.49), Rgb(0, 0, 255));
    QCOMPARE(band.evaluate(0.51), Rgb(255, 0, 0));
    // Non-linear: the middle colour moves to the midpoint.
    ColorScheme gray = *ColorScheme::standard(QStringLiteral("gray"));
    gray.intervalAt(0).nonLinear = true;
    gray.intervalAt(0).midpoint = 0.25;
    QCOMPARE(qRed(gray.evaluate(0.25)), 127); // 127.5 truncated, as earlier versions drew
}

void ColorSchemeTests::levelEditsAreReversible()
{
    ColorScheme scheme = *ColorScheme::standard(QStringLiteral("turbo"));
    const ColorScheme original = scheme;
    const QRgb before = scheme.evaluate(0.37);
    const int inserted = scheme.insertLevel(0.37);
    QVERIFY(inserted > 0);
    QCOMPARE(scheme.evaluate(0.37), before);
    QVERIFY(scheme.removeLevel(inserted));
    QVERIFY(scheme.sameColorsAs(original));

    ColorScheme rainbow = *ColorScheme::standard(QStringLiteral("rainbow"));
    rainbow.insertLevel(0.5);
    const ColorScheme split = rainbow;
    rainbow.reverse();
    QCOMPARE(Hue(rainbow.evaluate(0.25)), Hue(split.evaluate(0.75)));
    rainbow.reverse();
    QVERIFY(rainbow.sameColorsAs(split));

    ColorScheme moved = *ColorScheme::standard(QStringLiteral("jet"));
    const QRgb movedColor = moved.levels[1].above;
    const int at = moved.moveLevel(1, 0.95);
    QVERIFY(at > 1);
    QCOMPARE(moved.levels[static_cast<std::size_t>(at)].above, movedColor);
    QVERIFY(!moved.removeLevel(0));
    QVERIFY(!moved.removeLevel(static_cast<int>(moved.levels.size()) - 1));
}

void ColorSchemeTests::discreteBandsAndLogarithmicScale()
{
    ColorScheme scheme = *ColorScheme::standard(QStringLiteral("viridis"));
    scheme.makeDiscrete({0.25, 0.5, 0.75});
    QCOMPARE(scheme.levels.size(), std::size_t(5));
    QCOMPARE(scheme.evaluate(0.01), scheme.evaluate(0.24));
    QVERIFY(scheme.evaluate(0.26) != scheme.evaluate(0.24));

    const PaletteValueScale log(1.0, 100.0, true);
    QVERIFY(log.isLogarithmic());
    QVERIFY(std::abs(log.positionOf(10.0) - 0.5) < 1e-12);
    QVERIFY(std::abs(log.valueAt(0.5) - 10.0) < 1e-9);
    QVERIFY(!PaletteValueScale(-1.0, 100.0, true).isLogarithmic());
    ColorScheme gray = *ColorScheme::standard(QStringLiteral("gray"));
    gray.logarithmic = true;
    const ColorMapper mapper(gray, 1.0, 100.0);
    QCOMPARE(qRed(mapper.map(10.0)), 127);
}

void ColorSchemeTests::sharedSchemesPersistInTheCatalogue()
{
    QTemporaryDir root;
    const QString storage = QDir(root.path()).filePath(QStringLiteral("schemes.json"));
    {
        ColorSchemeCatalog catalogue(storage);
        ColorScheme scheme = *ColorScheme::standard(QStringLiteral("seismic"));
        scheme.name = QStringLiteral("ocean");
        QCOMPARE(catalogue.saveShared(scheme), ColorSchemeCatalog::SaveResult::Refused);
        scheme.name = QStringLiteral("Tsunami amplitude");
        scheme.makeDiscrete({0.2, 0.4, 0.6, 0.8});
        QCOMPARE(catalogue.saveShared(scheme), ColorSchemeCatalog::SaveResult::Saved);
        QVERIFY(catalogue.isShared(QStringLiteral("Tsunami amplitude")));
        QCOMPARE(catalogue.names().front(), QStringLiteral("Tsunami amplitude"));
        QCOMPARE(catalogue.freeSharedName(QStringLiteral("Tsunami amplitude")), QStringLiteral("Tsunami amplitude (2)"));
    }
    ColorSchemeCatalog reopened(storage);
    const auto scheme = reopened.scheme(QStringLiteral("Tsunami amplitude"));
    QVERIFY(scheme);
    QCOMPARE(scheme->levels.size(), std::size_t(6));
    const QString reference = reopened.referenceOf(QStringLiteral("Tsunami amplitude"));
    QVERIFY(PaletteReference::IsInline(reference));
    QCOMPARE(reopened.nameOfReference(reference), QStringLiteral("Tsunami amplitude"));
    QCOMPARE(reopened.nameOfReference(QStringLiteral("hot")), QStringLiteral("hot"));
    QVERIFY(reopened.removeShared(QStringLiteral("Tsunami amplitude")));
    QVERIFY(reopened.nameOfReference(reference).isEmpty());
}

void ColorSchemeTests::editorWorkflowWithUndoLimitsAndSharing()
{
    QTemporaryDir root;
    ColorSchemeCatalog catalogue(QDir(root.path()).filePath(QStringLiteral("schemes.json")));
    QList<ColorSchemeChoice> applied;
    ColorSchemeEditContext context;
    context.propertyName = QStringLiteral("eta max");
    context.unit = QStringLiteral("m");
    context.dataLow = -1.0;
    context.dataHigh = 3.0;
    context.paletteReference = QStringLiteral("diverging");
    context.catalog = &catalogue;
    context.apply = [&applied](const ColorSchemeChoice& choice) { applied.push_back(choice); };
    ColorSchemeEditor editor(context);
    QVERIFY(!editor.isOwn());
    QCOMPARE(editor.choice().reference, QStringLiteral("diverging"));
    QVERIFY(!editor.choice().limits);

    editor.reverseScheme();
    QVERIFY(editor.isOwn());
    QVERIFY(PaletteReference::IsInline(editor.choice().reference));
    QCOMPARE(editor.editedScheme().evaluate(0.0), Rgb(200, 0, 0));
    editor.undo();
    QVERIFY(!editor.isOwn());
    QCOMPARE(editor.choice().reference, QStringLiteral("diverging"));
    editor.redo();
    QVERIFY(editor.isOwn());

    editor.setLimits(-2.0, 2.0);
    QVERIFY(editor.choice().limits);
    QCOMPARE(editor.choice().limits->first, -2.0);
    QCOMPARE(editor.choice().limits->second, 2.0);
    editor.makeDiscreteWithStep(1.0);
    QCOMPARE(editor.editedScheme().levels.size(), std::size_t(5)); // bands -2..-1..0..1..2
    QVERIFY(editor.table()->rowCount() == 5);

    editor.selectSharedScheme(QStringLiteral("viridis"));
    QVERIFY(!editor.isOwn());
    QCOMPARE(editor.choice().reference, QStringLiteral("viridis"));
    editor.makeOwn();
    editor.setLevelColor(0, Rgb(1, 2, 3));
    QVERIFY(editor.saveAsShared(QStringLiteral("Demo palette")));
    QVERIFY(catalogue.isShared(QStringLiteral("Demo palette")));
    QCOMPARE(editor.choice().sharedName, QStringLiteral("Demo palette"));
    QCOMPARE(catalogue.nameOfReference(editor.choice().reference), QStringLiteral("Demo palette"));

    editor.setLimitsDefined(false);
    QVERIFY(!editor.choice().limits);
    editor.applyNow();
    QCOMPARE(applied.size(), 1);
    QCOMPARE(applied.front().sharedName, QStringLiteral("Demo palette"));
    editor.resetToInitial();
    QCOMPARE(editor.choice().reference, QStringLiteral("diverging"));
}

// Owner 15.12: «Шкалу в палитре непонятно как изменить… цифры не даёт менять в
// таблице». A shared scheme on an automatic scale: every number is typed in place.
void ColorSchemeTests::editorTypesNumbersOfASharedAutomaticScale()
{
    QTemporaryDir root;
    ColorSchemeCatalog catalogue(QDir(root.path()).filePath(QStringLiteral("schemes.json")));
    ColorSchemeEditContext context;
    context.unit = QStringLiteral("m");
    context.dataLow = 0.0;
    context.dataHigh = 4.0;
    context.paletteReference = QStringLiteral("hot_r");
    context.catalog = &catalogue;
    ColorSchemeEditor editor(context);
    QVERIFY(!editor.isOwn() && !editor.choice().limits);
    auto* maxEdit = editor.findChild<QLineEdit*>(QStringLiteral("colorScaleMax"));
    QVERIFY(maxEdit && !maxEdit->isReadOnly());

    // Every value of the table can be typed, the ends included.
    QTableWidget* table = editor.table();
    const int rows = table->rowCount();
    QVERIFY(rows >= 3);
    for (int row = 0; row < rows; ++row)
        QVERIFY2(table->item(row, 0)->flags().testFlag(Qt::ItemIsEditable), qPrintable(QString::number(row)));

    // The top end (first row) typed: the limits are fixed at 0 .. 6.
    table->item(0, 0)->setText(QStringLiteral("6"));
    QTRY_VERIFY(editor.choice().limits.has_value());
    QCOMPARE(editor.choice().limits->first, 0.0);
    QCOMPARE(editor.choice().limits->second, 6.0);
    QVERIFY(!editor.isOwn()); // the colours are still the shared scheme's

    // An inner level typed: the layer gets its own copy of the scheme.
    const int inner = rows / 2;
    table->item(inner, 0)->setText(QStringLiteral("2,5"));
    QTRY_VERIFY(editor.isOwn());
    QVERIFY(PaletteReference::IsInline(editor.choice().reference));

    // The maximum box on an automatic scale fixes the limits as well.
    ColorSchemeEditor automatic(context);
    auto* box = automatic.findChild<QLineEdit*>(QStringLiteral("colorScaleMax"));
    QVERIFY(box && !box->isReadOnly());
    box->setText(QStringLiteral("5"));
    emit box->editingFinished();
    QVERIFY(automatic.choice().limits.has_value());
    QCOMPARE(automatic.choice().limits->second, 5.0);
    QCOMPARE(automatic.choice().limits->first, 0.0);
}

void ColorSchemeTests::editorRendersOffscreen()
{
    QTemporaryDir root;
    ColorSchemeCatalog catalogue(QDir(root.path()).filePath(QStringLiteral("schemes.json")));
    ColorSchemeEditContext context;
    context.propertyName = QStringLiteral("Hybrid MC|DG|MC: eta max");
    context.unit = QStringLiteral("m");
    context.dataLow = 0.0;
    context.dataHigh = 2.846;
    ColorScheme own = *ColorScheme::standard(QStringLiteral("hot_r"));
    own.name.clear();
    own.baseName = QStringLiteral("hot_r");
    own.insertLevel(0.1);
    own.levels[2].twoColor = true;
    context.paletteReference = own.reference();
    context.definedLimits = ValueRange{0.0, 3.0};
    context.catalog = &catalogue;
    ColorSchemeDialog dialog(context);
    dialog.resize(680, 760);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QVERIFY(dialog.editor()->isOwn());
    dialog.editor()->selectLevel(2);
    const QImage image = dialog.grab().toImage();
    QVERIFY(!image.isNull());
    QCOMPARE(image.width(), dialog.width() * image.devicePixelRatio());
    const QString target = qEnvironmentVariable("NSKTSH_COLOR_SCHEME_PNG");
    if (!target.isEmpty()) QVERIFY(image.save(target));
    // The scale paints the scheme: the bar is not one colour.
    auto* scale = dialog.editor()->scaleView();
    const QImage bar = scale->grab().toImage();
    const int x = 140;
    QVERIFY(bar.pixelColor(x, scale->barTop() + 2) != bar.pixelColor(x, scale->barBottom() - 2));
}

void ColorSchemeTests::sceneUsesInlinePaletteAndUndefinedColour()
{
    ColorScheme scheme = *ColorScheme::standard(QStringLiteral("gray"));
    scheme.undefinedColor = qRgba(255, 0, 255, 255);
    auto frame = std::make_shared<FrameData>();
    frame->rows = 1;
    frame->cols = 3;
    frame->values = {0.0, std::numeric_limits<double>::quiet_NaN(), 1.0};
    frame->minVal = 0.0;
    frame->maxVal = 1.0;
    WorkspaceRasterLayerPresentation layer;
    layer.id = QStringLiteral("inline");
    layer.frame = frame;
    layer.palette = scheme.reference();
    GridScene scene;
    QString error;
    QVERIFY2(scene.setWorkspaceRasterLayers({layer}, &error), qPrintable(error));
    QGraphicsPixmapItem* item = nullptr;
    for (auto* candidate : scene.items())
        if ((item = qgraphicsitem_cast<QGraphicsPixmapItem*>(candidate))) break;
    QVERIFY(item);
    const QImage pixels = item->pixmap().toImage();
    QCOMPARE(pixels.pixelColor(0, 0), QColor(0, 0, 0));
    QCOMPARE(pixels.pixelColor(1, 0), QColor(255, 0, 255));
    QCOMPARE(pixels.pixelColor(2, 0), QColor(255, 255, 255));
    layer.palette = QStringLiteral("no-such-palette");
    QVERIFY(!scene.setWorkspaceRasterLayers({layer}, &error));
}

void ColorSchemeTests::hybridOverlayLoadsAndToggles()
{
    QTemporaryDir root;
    const QDir dir(root.path());
    // 4 x 6 cells; a DG line over columns 2..3 with two triangles.
    QVERIFY(Write(dir.filePath("nodes.txt"), "20 0\n40 0\n40 30\n20 30\n"));
    QVERIFY(Write(dir.filePath("tris.txt"), "0 1 2\n0 2 3\n"));
    QVERIFY(Write(dir.filePath("emax.txt"), "0.1 0.5 0\n0.2 0.9 0\n"));
    const QJsonObject description{
        {"format", "nsktsh-hybrid-overlay"}, {"version", 1}, {"title", "test"},
        {"grid", QJsonObject{{"rows", 4}, {"columns", 6}, {"dx_m", 10.0}, {"dy_m", 10.0}}},
        {"strips", QJsonArray{QJsonObject{{"begin", 0}, {"end", 2}, {"method", "MC"}},
                              QJsonObject{{"begin", 2}, {"end", 4}, {"method", "DG"}},
                              QJsonObject{{"begin", 4}, {"end", 6}, {"method", "MC"}}}},
        {"mesh", QJsonObject{{"nodes", "nodes.txt"}, {"triangles", "tris.txt"}, {"element_values", "emax.txt"},
                             {"element_value_columns", 3}, {"element_value_column", 1},
                             {"element_value_label", "eta max"}, {"node_registration", "cell_center_y_from_south"}}}};
    QVERIFY(Write(dir.filePath("overlay.json"), QJsonDocument(description).toJson()));
    QString error;
    const auto overlay = LoadHybridOverlay(dir.filePath("overlay.json"), &error);
    QVERIFY2(overlay, qPrintable(error));
    const auto sameOverlay = LoadHybridOverlay(dir.filePath("overlay.json"), &error);
    QCOMPARE(overlay->strips.size(), 3);
    QCOMPARE(overlay->triangles.size(), 2);
    QCOMPARE(overlay->nodes.at(0), QPointF(2.5, 3.5));   // column 2 centre, southern row
    QCOMPARE(overlay->nodes.at(2), QPointF(4.5, 0.5));   // 3 rows up
    QCOMPARE(overlay->elementValueMaximum, 0.9);

    auto frame = std::make_shared<FrameData>();
    frame->rows = 4;
    frame->cols = 6;
    frame->values.assign(24, 0.5);
    frame->minVal = 0.0;
    frame->maxVal = 1.0;
    WorkspaceRasterLayerPresentation layer;
    layer.id = QStringLiteral("eta");
    layer.frame = frame;
    GridScene scene;
    QVERIFY(scene.setWorkspaceRasterLayers({layer}));
    const qsizetype base = scene.items().size();
    scene.setHybridOverlay(overlay);
    const quint64 edgesWhenHidden = scene.dgMeshEdgeBuilds();
    const qsizetype withStrips = scene.items().size();
    QVERIFY(withStrips > base);
    scene.setShowDgMesh(true);
    const quint64 edgesWhenShown = scene.dgMeshEdgeBuilds();
    scene.setShowCellGrid(true);
    scene.setShowDgField(true);
    QVERIFY(scene.items().size() > withStrips);
    scene.setShowStrips(false);
    scene.setShowDgMesh(false);
    scene.setShowCellGrid(false);
    scene.setShowDgField(false);
    QCOMPARE(scene.items().size(), base);
    scene.setShowDgMesh(true);
    const quint64 edgesWhenShownAgain = scene.dgMeshEdgeBuilds();
    qInfo() << "Shared parsed overlay:" << (sameOverlay == overlay)
            << "DG edge builds, hidden/shown/shown again:" << edgesWhenHidden << edgesWhenShown << edgesWhenShownAgain;
    QCOMPARE(edgesWhenHidden, 0ULL);
    QCOMPARE(edgesWhenShown, 1ULL);
    QCOMPARE(edgesWhenShownAgain, 1ULL);
    QCOMPARE(sameOverlay.get(), overlay.get());

    // Broken descriptions are rejected with a reason.
    QJsonObject gap = description;
    gap.insert("strips", QJsonArray{QJsonObject{{"begin", 0}, {"end", 2}, {"method", "MC"}},
                                    QJsonObject{{"begin", 3}, {"end", 6}, {"method", "DG"}}});
    QVERIFY(Write(dir.filePath("gap.json"), QJsonDocument(gap).toJson()));
    QVERIFY(!LoadHybridOverlay(dir.filePath("gap.json"), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(Write(dir.filePath("tris.txt"), "0 1 7\n0 2 3\n"));
    QVERIFY(!LoadHybridOverlay(dir.filePath("overlay.json"), &error));
}

QTEST_MAIN(ColorSchemeTests)
#include "ColorSchemeTests.moc"
