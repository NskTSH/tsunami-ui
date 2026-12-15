#pragma once

#include "ResultDataset.h"

#include <QPointF>
#include <cstdint>

class GridDataset;

namespace MarigramSeries {

struct Grid {
    double xll = 0, yll = 0, dx = 0, dy = 0;
    bool registered() const { return dx > 0 && dy > 0; }
    bool operator==(const Grid&) const = default;
};

struct Frame {
    TerminalResultDataset metadata;
    ResultDataset::FrameReadRequest eta;
    std::optional<ResultDataset::FrameReadRequest> wet;
    bool wetIsDepth = false;
};

struct Source {
    QString directory, runId, manifestSha256, crs, datum;
    Grid registration;
    int rows = 0, columns = 0;
    double noData = -9999.0;
    QList<Frame> frames;
    std::shared_ptr<const std::vector<std::uint8_t>> validMask;
    bool native = false;
    QPointF center(int row, int column) const;
};

enum class Method { Raster, Native, NativeAndRaster, Recorded };

struct Trace {
    QList<QPointF> samples; // physical seconds, eta in metres (NaN for a gap)
    Method method = Method::Raster;
    QString gaugeId;
    QPointF gaugePosition;
};

struct Outcome {
    Trace point;
    std::optional<Trace> recorded;
    QString error;
    QString warning;
};

// Snapshot the admitted package on the GUI thread. The worker needs no live
// QObject or graphics item, even if the user closes the map or project.
Source prepare(const ResultDataset& results, const QString& selectedId,
               const FrameData& current, const GridDataset* terrain);
Outcome read(const Source& source, int row, int column, bool terrainValid,
             const LoadControl& control = {});
std::optional<double> readCell(const ResultDataset::FrameReadRequest& request,
                              int row, int column, const LoadControl& control = {});

} // namespace MarigramSeries
