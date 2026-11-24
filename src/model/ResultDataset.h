#pragma once

#include "TerminalResultIndex.h"
#include "RunDiagnostics.h"
#include "ProjectMountLease.h"

#include <QObject>
#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QStringList>
#include <QMap>
#include <vector>
#include <memory>
#include <optional>

struct FrameData {
    int timestep = 0;
    int rows = 0;
    int cols = 0;
    std::vector<double> values; // row-major
    double minVal = 0.0;
    double maxVal = 0.0;

    double value(int r, int c) const {
        if (r < 0 || r >= rows || c < 0 || c >= cols) return 0.0;
        return values[static_cast<std::size_t>(r) * static_cast<std::size_t>(cols) +
                      static_cast<std::size_t>(c)];
    }
};

struct ResultLoadStatistics
{
    quint64 bytesRead = 0;
    quint64 decodedDatasets = 0;
    quint64 peakFrameBytes = 0;
    // Decoded raster payload retained by staging plus the frame being parsed.
    // Excludes the old live cache, caller-owned frames, metadata and fixed I/O
    // buffers. Decoder uses one 64 KiB read buffer and a <=128-byte token.
    quint64 peakDecodedBytes = 0;
    quint64 retainedCacheBytes = 0;
};

class PreparedResultGeometry;
class PreparedResultGeometryTimeline;
class NativeResultIndex;
class BuildingLoadSeries;
class SolverGridProvenance;

class ResultDataset : public QObject
{
    Q_OBJECT

public:
    struct FrameReadRequest {
        QString datasetId;
        QString path;
        int manifestRows = 0;
        int manifestColumns = 0;
        qint64 sizeBytes = -1;
        QString sha256;
        int timestep = 0;
        int expectedRows = 0;
        int expectedColumns = 0;
        quint64 maximumFrameBytes = 0;
        quint64 generation = 0;
        bool transposeToRowMajor = false;
        bool flipRows = false;
        ProjectMountLeaseSet sourceLifetime = {};
    };

    explicit ResultDataset(QObject* parent = nullptr);

    // Load only artifacts admitted by the versioned terminal run manifest.
    // An empty expectedRunId is reserved for an explicit operator-open action;
    // live runs always bind the package back to their immutable request id.
    bool loadRunPackage(const QString& dirPath,
                        const QString& expectedRunId = {},
                        QString* error = nullptr,
                        const LoadControl& control = {},
                        const QString& expectedManifestSha256 = {});

    // Load a single result file as frame 0
    bool loadSingleFile(const QString& filePath, const LoadControl& control = {});

    // Locked: loadRunPackage()/clear() rewrite the indexes under mutex_, and
    // these are read while background scans or multiple workspace windows may
    // be resolving frames.
    bool isLoaded() const { QMutexLocker lock(&mutex_); return !datasetIndex_.isEmpty(); }
    int frameCount() const { QMutexLocker lock(&mutex_); return frameIndex_.size(); }
    QList<int> timesteps() const { QMutexLocker lock(&mutex_); return frameIndex_.keys(); }

    // Every manifest-indexed float64 raster is addressable by its immutable
    // result-index dataset id (state_eta, state_eta_max, state_u, ...). The
    // legacy timestep API above remains the water-surface animation view.
    int datasetCount() const { QMutexLocker lock(&mutex_); return datasetIndex_.size(); }
    QStringList datasetIds() const;
    QString defaultDatasetId() const;
    // Standalone files have unknown physical time (NaN) and units; a timestep
    // index must never be presented as elapsed seconds for those files.
    std::optional<TerminalResultDataset> datasetMetadata(const QString& datasetId) const;
    QStringList seriesDatasetIds(const QString& datasetId) const;
    std::shared_ptr<const PreparedResultGeometry> preparedGeometry() const
    { QMutexLocker lock(&mutex_); return preparedGeometry_; }
    std::shared_ptr<const PreparedResultGeometry> preparedGeometryForTimestep(quint64 timestep) const;
    std::shared_ptr<const PreparedResultGeometryTimeline> preparedGeometryTimeline() const
    { QMutexLocker lock(&mutex_); return preparedGeometryTimeline_; }
    std::shared_ptr<const NativeResultIndex> nativeResults() const
    { QMutexLocker lock(&mutex_); return nativeResults_; }
    std::shared_ptr<const BuildingLoadSeries> buildingLoads() const
    { QMutexLocker lock(&mutex_); return buildingLoads_; }
    // Verified numerical root geometry and immutable north-first validity mask.
    // May be absent for older/standalone results; never infers georeferencing.
    std::shared_ptr<const SolverGridProvenance> gridProvenance() const
    { QMutexLocker lock(&mutex_); return gridProvenance_; }

    // Get frame (loads from disk or cache)
    std::shared_ptr<FrameData> frame(int timestep);
    std::shared_ptr<FrameData> frame(const QString& datasetId);
    // Worker-safe decode of an immutable request; only publishFrame mutates
    // live cache state, on the owning thread after a generation check.
    std::shared_ptr<FrameData> cachedFrame(const QString& datasetId) const;
    std::optional<FrameReadRequest> frameReadRequest(const QString& datasetId) const;
    static std::shared_ptr<FrameData> readFrame(const FrameReadRequest& request,
                                               const LoadControl& control = {});
    bool publishFrame(const FrameReadRequest& request,
                       const std::shared_ptr<FrameData>& frame,
                       QString* error = nullptr);

    // One LRU cache shared by both frame APIs, bounded by both frame count and
    // decoded bytes. Callers can retain shared frames after cache eviction.
    // Admission has its own bounded staging cache while preserving live data.
    int cacheCapacity() const { QMutexLocker lock(&mutex_); return cacheCapacity_; }
    void setCacheCapacity(int n);
    quint64 cacheByteBudget() const { QMutexLocker lock(&mutex_); return cacheByteBudget_; }
    void setCacheByteBudget(quint64 bytes);
    quint64 cachedBytes() const { QMutexLocker lock(&mutex_); return cachedBytes_; }
    quint64 maximumFrameBytes() const { QMutexLocker lock(&mutex_); return maximumFrameBytes_; }
    void setMaximumFrameBytes(quint64 bytes);
    ResultLoadStatistics loadStatistics() const { QMutexLocker lock(&mutex_); return loadStatistics_; }

    // Call on this object's owner thread after source admission has finished.
    // Moves data only, preserving both QObject identities/thread ownership.
    // The source must be quiescent until this operation returns.
    bool moveAdmittedDataFrom(ResultDataset& source, QString* error = nullptr);

    QString directory() const { QMutexLocker lock(&mutex_); return dirPath_; }
    QString runId() const { QMutexLocker lock(&mutex_); return runId_; }
    QString manifestSha256() const { QMutexLocker lock(&mutex_); return manifestSha256_; }
    ProjectMountLeaseSet sourceLifetime() const { QMutexLocker lock(&mutex_); return sourceLifetime_; }
    RunDiagnostics runDiagnostics() const { QMutexLocker lock(&mutex_); return runDiagnostics_; }

    // If simulator writes results transposed (nx-major), set expected grid dims
    // so loadFrame can auto-transpose when needed
    void setExpectedGridDims(int gridRows, int gridCols);
    bool needsTranspose() const { return transposeResults_; }

    // Clear all loaded data
    void clear();

signals:
    void directoryScanned(int frameCount);
    void frameLoaded(int timestep);

private:
    struct FrameIndexEntry {
        QString path;
        int manifestRows = 0;
        int manifestCols = 0;
        qint64 sizeBytes = -1;
        QString sha256;
        // Manifest x_rows_y_columns is authoritative even for square grids
        // and when no bathymetry is open. A verified prepared-geometry
        // descriptor may explicitly normalize south-first output to north-first.
        bool transposeToRowMajor = false;
        bool flipRows = false;
    };

    struct DatasetIndexEntry {
        TerminalResultDataset metadata;
        FrameIndexEntry frame;
    };

    // Pure: the transpose dimensions are passed in, snapshotted under mutex_ by
    // the caller, because this runs with the lock released.
    static std::shared_ptr<FrameData> loadFrame(const FrameIndexEntry& entry,
                                         int timestep,
                                         int expectedRows,
                                         int expectedCols,
                                         quint64 maximumFrameBytes,
                                         const LoadControl& control = {});
    std::shared_ptr<FrameData> frameImpl(const QString& datasetId,
                                        std::optional<int> timestep);
    void evictDatasetCache(quint64 incomingBytes = 0);

    mutable QMutex mutex_;
    QString dirPath_;
    QString runId_;
    QString manifestSha256_;
    ProjectMountLeaseSet sourceLifetime_;
    QMap<int, QString> frameIndex_; // water-surface timestep -> dataset id
    QMap<QString, DatasetIndexEntry> datasetIndex_; // result-index id -> frame
    QMap<QString, std::shared_ptr<FrameData>> datasetCache_;
    QStringList datasetCacheOrder_;
    int cacheCapacity_ = 50;
    quint64 cacheByteBudget_ = 128ULL * 1024ULL * 1024ULL;
    quint64 maximumFrameBytes_ = 512ULL * 1024ULL * 1024ULL;
    quint64 cachedBytes_ = 0;
    ResultLoadStatistics loadStatistics_;
    RunDiagnostics runDiagnostics_;
    std::shared_ptr<const PreparedResultGeometry> preparedGeometry_;
    std::shared_ptr<const PreparedResultGeometryTimeline> preparedGeometryTimeline_;
    std::shared_ptr<const NativeResultIndex> nativeResults_;
    std::shared_ptr<const BuildingLoadSeries> buildingLoads_;
    std::shared_ptr<const SolverGridProvenance> gridProvenance_;
    bool transposeResults_ = false;
    int expectedGridRows_ = 0;
    int expectedGridCols_ = 0;

    // Bumped whenever what a frame means changes (re-index, clear, new transpose
    // dimensions). frame() parses with the lock released, so it re-checks this
    // before caching: without it a frame decoded under the old interpretation
    // lands in a cache that was just invalidated, and is served from then on.
    quint64 generation_ = 0;
};
