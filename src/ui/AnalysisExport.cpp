#include "AnalysisExport.h"
#include "MapLegend.h"
#include "model/ProjectAssetPromotion.h"
#include "model/ProjectMountLease.h"

#include <QCoreApplication>
#include <QDir>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QFont>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QSaveFile>
#include <QSvgGenerator>
#include <QTemporaryDir>
#include <QXmlStreamWriter>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr int CanvasWidth = 1200;
constexpr int CanvasHeight = 900;
const QRectF ChartRect(100, 70, 1040, 530);

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

QString Number(double value)
{
    return std::isfinite(value) ? QString::number(value, 'g', 17) : QStringLiteral("unknown");
}

QString Csv(QString value)
{
    value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + value + QLatin1Char('"');
}

struct Bounds {
    double xMin = std::numeric_limits<double>::max();
    double xMax = std::numeric_limits<double>::lowest();
    double yMin = std::numeric_limits<double>::max();
    double yMax = std::numeric_limits<double>::lowest();
};

std::optional<Bounds> CurveBounds(const QVector<AnalysisCurve>& curves, QString* error)
{
    if (curves.isEmpty() || curves.size() > 1024) {
        Fail(error, QCoreApplication::translate("AnalysisExport", "Export requires 1..1024 nonempty curves."));
        return std::nullopt;
    }
    Bounds bounds;
    for (const auto& curve : curves) {
        if (curve.points.isEmpty()) {
            Fail(error, QCoreApplication::translate("AnalysisExport", "Cannot export an empty curve."));
            return std::nullopt;
        }
        for (const QPointF& p : curve.points) {
            if (!std::isfinite(p.x()) || !std::isfinite(p.y())) {
                Fail(error, QCoreApplication::translate("AnalysisExport", "Cannot export non-finite graph coordinates."));
                return std::nullopt;
            }
            bounds.xMin = std::min(bounds.xMin, p.x());
            bounds.xMax = std::max(bounds.xMax, p.x());
            bounds.yMin = std::min(bounds.yMin, p.y());
            bounds.yMax = std::max(bounds.yMax, p.y());
        }
    }
    if (bounds.xMin == bounds.xMax) {
        const double pad = std::max(1.0, std::abs(bounds.xMin) * 0.05);
        bounds.xMin -= pad;
        bounds.xMax += pad;
    }
    if (bounds.yMin == bounds.yMax) {
        const double pad = std::max(1.0, std::abs(bounds.yMin) * 0.05);
        bounds.yMin -= pad;
        bounds.yMax += pad;
    }
    if (!std::isfinite(bounds.xMax - bounds.xMin) || !std::isfinite(bounds.yMax - bounds.yMin)) {
        Fail(error, QCoreApplication::translate("AnalysisExport", "Graph range is too large to render."));
        return std::nullopt;
    }
    return bounds;
}

QPointF PlotPoint(const QPointF& point, const Bounds& b)
{
    return {ChartRect.left() + (point.x() - b.xMin) / (b.xMax - b.xMin) * ChartRect.width(),
            ChartRect.bottom() - (point.y() - b.yMin) / (b.yMax - b.yMin) * ChartRect.height()};
}

void DrawCaption(QPainter& painter, const QRectF& area, const AnalysisContext& context)
{
    painter.setPen(Qt::black);
    painter.setFont(QFont(QStringLiteral("Arial"), 10));
    painter.drawText(area, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, context.caption());
}

void DrawGraph(QPainter& painter, const QVector<AnalysisCurve>& curves,
               const Bounds& bounds, const QString& xLabel, const QString& xUnits,
               const AnalysisContext& context)
{
    painter.fillRect(QRect(0, 0, CanvasWidth, CanvasHeight), Qt::white);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(QFont(QStringLiteral("Arial"), 11));
    painter.setPen(Qt::black);
    painter.drawText(QRectF(100, 10, 1040, 45), Qt::AlignCenter,
                     context.field + QStringLiteral(" [") + context.units + QLatin1Char(']'));
    painter.drawLine(ChartRect.bottomLeft(), ChartRect.bottomRight());
    painter.drawLine(ChartRect.bottomLeft(), ChartRect.topLeft());
    painter.drawText(QRectF(100, 610, 1040, 30), Qt::AlignCenter,
                     xLabel + QStringLiteral(" [") + xUnits + QLatin1Char(']'));
    painter.drawText(QRectF(0, 60, 95, 30), Qt::AlignRight, Number(bounds.yMax));
    painter.drawText(QRectF(0, 578, 95, 30), Qt::AlignRight, Number(bounds.yMin));
    painter.drawText(QRectF(100, 604, 350, 30), Qt::AlignLeft, Number(bounds.xMin));
    painter.drawText(QRectF(790, 604, 350, 30), Qt::AlignRight, Number(bounds.xMax));
    for (qsizetype i = 0; i < curves.size(); ++i) {
        const auto& curve = curves.at(i);
        painter.save();
        painter.setClipRect(ChartRect.adjusted(-3, -3, 3, 3));
        painter.setPen(QPen(curve.color, 2.0));
        QPainterPath path;
        for (qsizetype j = 0; j < curve.points.size(); ++j) {
            const QPointF point = PlotPoint(curve.points.at(j), bounds);
            if (j == 0) path.moveTo(point);
            else path.lineTo(point);
        }
        if (curve.points.size() == 1) painter.drawEllipse(PlotPoint(curve.points.first(), bounds), 3, 3);
        else painter.drawPath(path);
        painter.restore();
        if (i >= 12) continue;
        const int column = static_cast<int>(i % 4);
        const int row = static_cast<int>(i / 4);
        painter.setPen(curve.color);
        painter.drawLine(QPointF(100 + column * 265, 658 + row * 26), QPointF(120 + column * 265, 658 + row * 26));
        painter.drawText(QRectF(125 + column * 265, 645 + row * 26, 230, 25),
                         painter.fontMetrics().elidedText(curve.name, Qt::ElideRight, 225));
    }
    if (curves.size() > 12) {
        painter.setPen(Qt::black);
        painter.drawText(100, 735, QCoreApplication::translate("AnalysisExport", "+ %1 additional components; all curves are drawn and included in CSV.").arg(curves.size() - 12));
    }
    DrawCaption(painter, QRectF(40, 748, 1120, 140), context);
}

bool WriteImage(const QString& path, QImage image, const AnalysisContext& context, QString* error)
{
    if (image.isNull()) return Fail(error, QCoreApplication::translate("AnalysisExport", "Could not allocate export image."));
    image.setText(QStringLiteral("AnalysisContext"),
                  QString::fromUtf8(QJsonDocument(context.toJson()).toJson(QJsonDocument::Compact)));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    if (!image.save(&file, "PNG")) return Fail(error, QCoreApplication::translate("AnalysisExport", "PNG encoding failed."));
    return file.commit() || Fail(error, file.errorString());
}

bool ValidSource(const QRectF& source)
{
    return std::isfinite(source.x()) && std::isfinite(source.y()) &&
        std::isfinite(source.width()) && std::isfinite(source.height()) &&
        source.width() > 0 && source.height() > 0;
}

void DrawMap(QPainter& painter, QGraphicsScene& scene, const QRectF& source,
             const QSize& size, const AnalysisContext& context)
{
    painter.fillRect(QRect(QPoint(0, 0), size), Qt::white);
    const QRectF target(20, 20, size.width() - 40, size.height() - 165);
    scene.render(&painter, target, source, Qt::KeepAspectRatio);

    // Each map window owns its scene and view. The legends live on the viewport.
    const auto views = scene.views();
    if (views.size() == 1) {
        const auto legends = views.front()->viewport()->findChildren<MapLegend*>(Qt::FindDirectChildrenOnly);
        const QRectF mapRect(target.topLeft(), source.size().scaled(target.size(), Qt::KeepAspectRatio));
        for (const MapLegend* legend : legends) legend->paintOnMap(painter, mapRect);
    }
    DrawCaption(painter, QRectF(20, size.height() - 130, size.width() - 40, 120), context);
}

bool WritePdf(const QString& path, const AnalysisContext& context,
              const std::function<void(QPainter&)>& draw, QString* error)
{
    if (!AnalysisExport::validateDestination(path, error)) return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    {
        QPdfWriter writer(&file);
        writer.setPageSize(QPageSize(QPageSize::A4));
        writer.setPageOrientation(QPageLayout::Landscape);
        writer.setResolution(144);
        writer.setTitle(context.caption() + QLatin1Char('\n') +
            QString::fromUtf8(QJsonDocument(context.toJson()).toJson(QJsonDocument::Compact)));
        writer.setCreator(QStringLiteral("TsunamiSimUI"));
        QPainter painter(&writer);
        if (!painter.isActive()) return Fail(error, QCoreApplication::translate("AnalysisExport", "PDF painter initialization failed."));
        painter.scale(static_cast<double>(writer.width()) / CanvasWidth,
                      static_cast<double>(writer.height()) / CanvasHeight);
        draw(painter);
        if (!painter.end()) return Fail(error, QCoreApplication::translate("AnalysisExport", "PDF rendering failed."));
    }
    return file.commit() || Fail(error, file.errorString());
}
}

bool AnalysisExport::validateDestination(const QString& path, QString* error)
{
    if (path.isEmpty()) return Fail(error, QCoreApplication::translate("AnalysisExport", "Choose an export destination."));
    const QString absolute = QFileInfo(path).absoluteFilePath();
    QString root;
    if (!ProjectAssetPromotion::validatePath(absolute, true, error) ||
        !ProjectMountStore::managedRoot(absolute, root, error)) return false;
    if (!root.isEmpty())
        return Fail(error, QCoreApplication::translate("AnalysisExport", "Choose an export destination outside the project's temporary workspace."));
    if (error) error->clear();
    return true;
}

bool AnalysisExport::writeComparisonReport(const QString& path, const AnalysisContext& context, QString* error)
{
    if (error) error->clear();
    if (context.comparisonNorms.value("schema_version") != QJsonValue(1) ||
        context.comparisonNorms.value("valid_samples").toString().toULongLong() == 0)
        return Fail(error, QCoreApplication::translate("AnalysisExport", "Calculate an admitted exact-grid comparison before exporting its report."));
    if (!validateDestination(path, error)) return false;
    const QJsonObject report{{"format", "nsktsh-analysis-report"}, {"schema_version", 1},
        {"scope", "exact_grid_raster_comparison"}, {"context", context.toJson()}};
    const auto bytes = QJsonDocument(report).toJson(QJsonDocument::Indented);
    if (bytes.size() > 1024 * 1024) return Fail(error, QCoreApplication::translate("AnalysisExport", "Analysis report exceeds its metadata budget."));
    QSaveFile file(path); file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) return Fail(error, file.errorString());
    return true;
}

bool AnalysisExport::writeMapPng(const QString& path, QGraphicsScene& scene,
                                  const QRectF& source, const QSize& imageSize,
                                  const QImage&, const AnalysisContext& context,
                                  QString* error)
{
    if (error) error->clear();
    if (!ValidSource(source) || imageSize.width() < 400 || imageSize.height() < 300 ||
        imageSize.width() > 16384 || imageSize.height() > 16384 ||
        static_cast<qint64>(imageSize.width()) * imageSize.height() > 64000000)
        return Fail(error, QCoreApplication::translate("AnalysisExport", "Invalid map extent or image size (maximum 64 million pixels)."));
    if (!validateDestination(path, error)) return false;
    QImage image(imageSize, QImage::Format_ARGB32);
    if (image.isNull()) return Fail(error, QCoreApplication::translate("AnalysisExport", "Could not allocate export image."));
    QPainter painter(&image);
    DrawMap(painter, scene, source, imageSize, context);
    painter.end();
    return WriteImage(path, std::move(image), context, error);
}

bool AnalysisExport::writeMapPdf(const QString& path, QGraphicsScene& scene,
                                  const QRectF& source, const QImage&,
                                  const AnalysisContext& context, QString* error)
{
    if (error) error->clear();
    if (!ValidSource(source)) return Fail(error, QCoreApplication::translate("AnalysisExport", "Invalid map extent."));
    return WritePdf(path, context, [&](QPainter& painter) {
        DrawMap(painter, scene, source, QSize(CanvasWidth, CanvasHeight), context);
    }, error);
}

bool AnalysisExport::writeMapSvg(const QString& path, QGraphicsScene& scene,
                                  const QRectF& source, const QImage&,
                                  const AnalysisContext& context, QString* error)
{
    if (error) error->clear();
    if (!ValidSource(source)) return Fail(error, QCoreApplication::translate("AnalysisExport", "Invalid map extent."));
    if (!validateDestination(path, error)) return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    {
        QSvgGenerator generator;
        generator.setOutputDevice(&file);
        generator.setSize(QSize(CanvasWidth, CanvasHeight));
        generator.setViewBox(QRect(0, 0, CanvasWidth, CanvasHeight));
        generator.setTitle(context.caption());
        generator.setDescription(QString::fromUtf8(QJsonDocument(context.toJson()).toJson(QJsonDocument::Compact)));
        QPainter painter(&generator);
        if (!painter.isActive()) return Fail(error, QCoreApplication::translate("AnalysisExport", "SVG painter initialization failed."));
        DrawMap(painter, scene, source, QSize(CanvasWidth, CanvasHeight), context);
        if (!painter.end()) return Fail(error, QCoreApplication::translate("AnalysisExport", "SVG map rendering failed."));
    }
    return file.commit() || Fail(error, file.errorString());
}

bool AnalysisExport::writeGraphPng(const QString& path, const QVector<AnalysisCurve>& curves,
                                    const QString& xLabel, const QString& xUnits,
                                    const AnalysisContext& context, QString* error)
{
    if (error) error->clear();
    const auto bounds = CurveBounds(curves, error);
    if (!bounds) return false;
    if (!validateDestination(path, error)) return false;
    QImage image(CanvasWidth, CanvasHeight, QImage::Format_ARGB32);
    if (image.isNull()) return Fail(error, QCoreApplication::translate("AnalysisExport", "Could not allocate export image."));
    QPainter painter(&image);
    DrawGraph(painter, curves, *bounds, xLabel, xUnits, context);
    painter.end();
    return WriteImage(path, std::move(image), context, error);
}

bool AnalysisExport::writeGraphPdf(const QString& path, const QVector<AnalysisCurve>& curves,
                                    const QString& xLabel, const QString& xUnits,
                                    const AnalysisContext& context, QString* error)
{
    if (error) error->clear();
    const auto bounds = CurveBounds(curves, error);
    if (!bounds) return false;
    return WritePdf(path, context, [&](QPainter& painter) {
        DrawGraph(painter, curves, *bounds, xLabel, xUnits, context);
    }, error);
}

bool AnalysisExport::writeGraphSvg(const QString& path, const QVector<AnalysisCurve>& curves,
                                    const QString& xLabel, const QString& xUnits,
                                    const AnalysisContext& context, QString* error)
{
    if (error) error->clear();
    const auto bounds = CurveBounds(curves, error);
    if (!bounds) return false;
    if (!validateDestination(path, error)) return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    QXmlStreamWriter xml(&file);
    xml.setAutoFormatting(true);
    xml.writeStartDocument();
    xml.writeStartElement(QStringLiteral("svg"));
    xml.writeDefaultNamespace(QStringLiteral("http://www.w3.org/2000/svg"));
    xml.writeAttribute(QStringLiteral("viewBox"), QStringLiteral("0 0 1200 900"));
    xml.writeTextElement(QStringLiteral("title"), context.caption());
    QJsonObject metadata = context.toJson();
    QJsonArray curveNames;
    for (const auto& curve : curves) curveNames.append(curve.name);
    metadata.insert(QStringLiteral("curves"), curveNames);
    xml.writeTextElement(QStringLiteral("metadata"),
        QString::fromUtf8(QJsonDocument(metadata).toJson(QJsonDocument::Compact)));
    xml.writeEmptyElement(QStringLiteral("rect"));
    xml.writeAttribute(QStringLiteral("width"), QStringLiteral("1200"));
    xml.writeAttribute(QStringLiteral("height"), QStringLiteral("900"));
    xml.writeAttribute(QStringLiteral("fill"), QStringLiteral("white"));
    const auto text = [&](double x, double y, const QString& value, const QString& color = QStringLiteral("black")) {
        xml.writeStartElement(QStringLiteral("text"));
        xml.writeAttribute(QStringLiteral("x"), Number(x));
        xml.writeAttribute(QStringLiteral("y"), Number(y));
        xml.writeAttribute(QStringLiteral("fill"), color);
        xml.writeAttribute(QStringLiteral("font-size"), QStringLiteral("14"));
        xml.writeCharacters(value);
        xml.writeEndElement();
    };
    xml.writeEmptyElement(QStringLiteral("path"));
    xml.writeAttribute(QStringLiteral("d"), QStringLiteral("M100 70 V600 H1140"));
    xml.writeAttribute(QStringLiteral("fill"), QStringLiteral("none"));
    xml.writeAttribute(QStringLiteral("stroke"), QStringLiteral("black"));
    text(100, 30, context.field + QStringLiteral(" [") + context.units + QLatin1Char(']'));
    text(100, 640, xLabel + QStringLiteral(" [") + xUnits + QLatin1Char(']'));
    text(10, 80, Number(bounds->yMax));
    text(10, 600, Number(bounds->yMin));
    text(100, 620, Number(bounds->xMin));
    text(1030, 620, Number(bounds->xMax));
    for (qsizetype i = 0; i < curves.size(); ++i) {
        const auto& curve = curves.at(i);
        if (curve.points.size() == 1) {
            const QPointF point = PlotPoint(curve.points.first(), *bounds);
            xml.writeEmptyElement(QStringLiteral("circle"));
            xml.writeAttribute(QStringLiteral("cx"), Number(point.x()));
            xml.writeAttribute(QStringLiteral("cy"), Number(point.y()));
            xml.writeAttribute(QStringLiteral("r"), QStringLiteral("3"));
            xml.writeAttribute(QStringLiteral("fill"), curve.color.name());
        } else {
            QStringList points;
            points.reserve(curve.points.size());
            for (const QPointF& value : curve.points) {
                const QPointF point = PlotPoint(value, *bounds);
                points.append(Number(point.x()) + QLatin1Char(',') + Number(point.y()));
            }
            xml.writeEmptyElement(QStringLiteral("polyline"));
            xml.writeAttribute(QStringLiteral("points"), points.join(QLatin1Char(' ')));
            xml.writeAttribute(QStringLiteral("fill"), QStringLiteral("none"));
            xml.writeAttribute(QStringLiteral("stroke"), curve.color.name());
            xml.writeAttribute(QStringLiteral("stroke-width"), QStringLiteral("2"));
        }
        if (i < 12) text(100 + static_cast<double>(i % 4) * 265, 665 + static_cast<double>(i / 4) * 26,
                        curve.name.left(30), curve.color.name());
    }
    if (curves.size() > 12)
        text(100, 735, QCoreApplication::translate("AnalysisExport", "+ %1 additional components; all curves are drawn and included in CSV.").arg(curves.size() - 12));
    // Separate provenance rows avoid an unbounded caption overflowing SVG.
    text(40, 765, QCoreApplication::translate("AnalysisExport", "Run: %1 | Reference: %2").arg(context.runId, context.referenceRunId));
    text(40, 790, QCoreApplication::translate("AnalysisExport", "Dataset: %1 | t=%2 s").arg(context.datasetId, Number(context.timeSeconds)));
    text(40, 815, QCoreApplication::translate("AnalysisExport", "Field: %1 [%2] | %3").arg(context.field, context.units, context.operation));
    text(40, 840, QCoreApplication::translate("AnalysisExport", "CRS: %1").arg(context.horizontalCrs));
    text(40, 865, QCoreApplication::translate("AnalysisExport", "Datum: %1").arg(context.verticalDatum));
    xml.writeEndElement();
    xml.writeEndDocument();
    if (xml.hasError()) return Fail(error, QCoreApplication::translate("AnalysisExport", "SVG XML writing failed."));
    return file.commit() || Fail(error, file.errorString());
}

bool AnalysisExport::writeGraphCsv(const QString& path, const QVector<AnalysisCurve>& curves,
                                    const QString& xLabel, const QString& xUnits,
                                    const AnalysisContext& context, QString* error)
{
    if (error) error->clear();
    if (!CurveBounds(curves, error)) return false;
    if (!validateDestination(path, error)) return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    const QByteArray header = "run_id,reference_run_id,dataset_id,field,time_seconds,value_units,horizontal_crs,vertical_datum,grid_identity,operation,series,index,x_label,x_units,x,value,analysis_context_sha256,analysis_context_json\r\n";
    if (file.write(header) != header.size()) return Fail(error, file.errorString());
    const QStringList prefix{Csv(context.runId), Csv(context.referenceRunId), Csv(context.datasetId),
        Csv(context.field), Number(context.timeSeconds), Csv(context.units), Csv(context.horizontalCrs),
        Csv(context.verticalDatum), Csv(context.gridIdentity), Csv(context.operation)};
    const auto metadata = QJsonDocument(context.toJson()).toJson(QJsonDocument::Compact);
    const auto metadataHash = QString::fromLatin1(QCryptographicHash::hash(metadata, QCryptographicHash::Sha256).toHex());
    bool first = true;
    for (const auto& curve : curves) {
        for (qsizetype i = 0; i < curve.points.size(); ++i) {
            QStringList row = prefix;
            row.append({Csv(curve.name), QString::number(i), Csv(xLabel), Csv(xUnits),
                        Number(curve.points.at(i).x()), Number(curve.points.at(i).y())});
            row.append({Csv(metadataHash), Csv(first ? QString::fromUtf8(metadata) : QString())});
            first = false;
            const QByteArray bytes = (row.join(QLatin1Char(',')) + QStringLiteral("\r\n")).toUtf8();
            if (file.write(bytes) != bytes.size()) return Fail(error, file.errorString());
        }
    }
    return file.commit() || Fail(error, file.errorString());
}

bool AnalysisExport::writeAnimationSequence(
    const QString& directory, const QVector<AnimationExportFrame>& frames,
    const AnalysisContext& context,
    const std::function<bool(const AnimationExportFrame&, QImage*, QString*)>& renderFrame,
    const std::function<bool()>& canceled, QString* error)
{
    if (error) error->clear();
    const QFileInfo destination(directory);
    if (frames.isEmpty() || !renderFrame || destination.exists() ||
        destination.fileName().isEmpty() || !destination.dir().exists())
        return Fail(error, QCoreApplication::translate("AnalysisExport", "Choose a new sequence directory under an existing parent."));
    if (!validateDestination(directory, error)) return false;
    double previous = -1.0;
    for (const auto& frame : frames) {
        if (frame.datasetId.isEmpty() || !std::isfinite(frame.timeSeconds) || frame.timeSeconds < 0.0 || frame.timeSeconds <= previous)
            return Fail(error, QCoreApplication::translate("AnalysisExport", "Animation requires strictly increasing indexed physical times."));
        previous = frame.timeSeconds;
    }
    QTemporaryDir staging(destination.dir().filePath(QStringLiteral(".tsunami-animation-XXXXXX")));
    if (!staging.isValid()) return Fail(error, staging.errorString());
    QJsonArray manifestFrames;
    for (qsizetype i = 0; i < frames.size(); ++i) {
        if (canceled && canceled()) return Fail(error, QCoreApplication::translate("AnalysisExport", "Animation export canceled."));
        QImage rendered;
        QString renderError;
        if (!renderFrame(frames.at(i), &rendered, &renderError) || rendered.isNull())
            return Fail(error, renderError.isEmpty() ? QCoreApplication::translate("AnalysisExport", "Animation frame rendering failed.") : renderError);
        if (rendered.width() > 16384 || rendered.height() > 16244 ||
            static_cast<qint64>(rendered.width()) * (rendered.height() + 140) > 64000000)
            return Fail(error, QCoreApplication::translate("AnalysisExport", "Animation frame exceeds the 64-million-pixel export limit."));
        AnalysisContext frameContext = context;
        frameContext.datasetId = frames.at(i).datasetId;
        frameContext.timeSeconds = frames.at(i).timeSeconds;
        QImage image(rendered.width(), rendered.height() + 140, QImage::Format_ARGB32);
        if (image.isNull()) return Fail(error, QCoreApplication::translate("AnalysisExport", "Could not allocate animation image."));
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.drawImage(0, 0, rendered);
        DrawCaption(painter, QRectF(20, rendered.height() + 10, image.width() - 40, 120), frameContext);
        painter.end();
        const QString name = QStringLiteral("frame_%1.png").arg(i, 6, 10, QLatin1Char('0'));
        if (!WriteImage(QDir(staging.path()).filePath(name), std::move(image), frameContext, error)) return false;
        manifestFrames.append(QJsonObject{{QStringLiteral("file"), name},
            {QStringLiteral("dataset_id"), frames.at(i).datasetId},
            {QStringLiteral("time_seconds"), frames.at(i).timeSeconds}});
    }
    if (canceled && canceled()) return Fail(error, QCoreApplication::translate("AnalysisExport", "Animation export canceled."));
    const QJsonObject manifest{{QStringLiteral("schema_version"), 1},
        {QStringLiteral("type"), QStringLiteral("png_sequence")},
        {QStringLiteral("context"), context.toJson()}, {QStringLiteral("frames"), manifestFrames}};
    QSaveFile manifestFile(QDir(staging.path()).filePath(QStringLiteral("manifest.json")));
    if (!manifestFile.open(QIODevice::WriteOnly)) return Fail(error, manifestFile.errorString());
    const QByteArray bytes = QJsonDocument(manifest).toJson(QJsonDocument::Indented);
    if (manifestFile.write(bytes) != bytes.size() || !manifestFile.commit()) return Fail(error, manifestFile.errorString());
    if (!QDir().rename(staging.path(), destination.absoluteFilePath()))
        return Fail(error, QCoreApplication::translate("AnalysisExport", "Could not publish sequence directory; destination may already exist."));
    staging.setAutoRemove(false);
    return true;
}
