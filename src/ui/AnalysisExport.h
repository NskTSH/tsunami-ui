#pragma once

#include "model/ResultComparison.h"

#include <QColor>
#include <QImage>
#include <QRectF>
#include <QSize>
#include <functional>

class QGraphicsScene;

struct AnalysisCurve {
    QString name;
    QVector<QPointF> points;
    QColor color = QColor(0, 80, 180);
};

struct AnimationExportFrame {
    QString datasetId;
    double timeSeconds = 0.0;
};

// UI-thread exports. Graph SVG is XML vector geometry; map SVG uses QtSvg
// QSvgGenerator and PDF uses QtGui QPdfWriter. Maps include the view's visible
// legends and provenance; scene SVG/PDF rendering preserves vector overlays. Every single
// file is committed atomically. Error/cancellation keeps existing destinations.
class AnalysisExport {
public:
    // User exports must outlive the private working copy of the project.
    static bool validateDestination(const QString& path, QString* error = nullptr);
    static bool writeComparisonReport(const QString& path, const AnalysisContext& context, QString* error = nullptr);

    // The image argument preserves compatibility with the active-result presenter.
    static bool writeMapPng(const QString& path, QGraphicsScene& scene,
                            const QRectF& source, const QSize& imageSize,
                            const QImage& legend, const AnalysisContext& context,
                            QString* error = nullptr);
    static bool writeMapPdf(const QString& path, QGraphicsScene& scene,
                            const QRectF& source, const QImage& legend,
                            const AnalysisContext& context, QString* error = nullptr);
    static bool writeMapSvg(const QString& path, QGraphicsScene& scene,
                            const QRectF& source, const QImage& legend,
                            const AnalysisContext& context, QString* error = nullptr);

    // All curves must use the same x and value units. Values are exported in
    // physical coordinates, without resampling, smoothing or extra zeroes.
    // Up to 1024 curves are retained in geometry/CSV. The visual legend shows
    // the first 12 and explicitly reports the remaining component count.
    // CSV appends a context SHA on every row and the full JSON context on its
    // first data row, without multiplying a large saved recipe by sample count.
    static bool writeGraphSvg(const QString& path, const QVector<AnalysisCurve>& curves,
                              const QString& xLabel, const QString& xUnits,
                              const AnalysisContext& context, QString* error = nullptr);
    static bool writeGraphPdf(const QString& path, const QVector<AnalysisCurve>& curves,
                              const QString& xLabel, const QString& xUnits,
                              const AnalysisContext& context, QString* error = nullptr);
    static bool writeGraphPng(const QString& path, const QVector<AnalysisCurve>& curves,
                              const QString& xLabel, const QString& xUnits,
                              const AnalysisContext& context, QString* error = nullptr);
    static bool writeGraphCsv(const QString& path, const QVector<AnalysisCurve>& curves,
                              const QString& xLabel, const QString& xUnits,
                              const AnalysisContext& context, QString* error = nullptr);

    // Bounded-memory PNG sequence, one rendered image at a time. Destination
    // must not exist; staging is renamed only after every frame and manifest
    // succeeds. Frames require strictly increasing actual physical times.
    // The renderer supplies map+legend; this helper adds per-frame provenance.
    // Returns a PNG sequence, never claims to encode video. A separate encoder
    // can use manifest.json's actual times to preserve nonuniform cadence.
    static bool writeAnimationSequence(
        const QString& directory, const QVector<AnimationExportFrame>& frames,
        const AnalysisContext& context,
        const std::function<bool(const AnimationExportFrame&, QImage*, QString*)>& renderFrame,
        const std::function<bool()>& canceled = {}, QString* error = nullptr);
};
