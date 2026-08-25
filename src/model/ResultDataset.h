#pragma once

#include <QObject>
#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QStringList>
#include <QMap>
#include <vector>
#include <memory>

struct FrameData {
    int timestep = 0;
    int rows = 0;
    int cols = 0;
    std::vector<double> values; // row-major
    double minVal = 0.0;
    double maxVal = 0.0;

    double value(int r, int c) const {
        if (r < 0 || r >= rows || c < 0 || c >= cols) return 0.0;
        return values[r * cols + c];
    }
};

class ResultDataset : public QObject
{
    Q_OBJECT

public:
    explicit ResultDataset(QObject* parent = nullptr);

    // Load only artifacts admitted by the versioned terminal run manifest.
    // An empty expectedRunId is reserved for an explicit operator-open action;
    // live runs always bind the package back to their immutable request id.
    bool loadRunPackage(const QString& dirPath,
                        const QString& expectedRunId = {},
                        QString* error = nullptr);

    // Load a single result file as frame 0
    bool loadSingleFile(const QString& filePath);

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

    // Get frame (loads from disk or cache)
    std::shared_ptr<FrameData> frame(int timestep);
    std::shared_ptr<FrameData> frame(const QString& datasetId);

    // LRU cache config
    int cacheCapacity() const { QMutexLocker lock(&mutex_); return cacheCapacity_; }
    void setCacheCapacity(int n);

    QString directory() const { QMutexLocker lock(&mutex_); return dirPath_; }
    QString runId() const { QMutexLocker lock(&mutex_); return runId_; }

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
    };

    struct DatasetIndexEntry {
        int timestep = 0;
        FrameIndexEntry frame;
    };

    // Pure: the transpose dimensions are passed in, snapshotted under mutex_ by
    // the caller, because this runs with the lock released.
    std::shared_ptr<FrameData> loadFrame(const FrameIndexEntry& entry,
                                         int timestep,
                                         int expectedRows,
                                         int expectedCols);
    void evictCache();
    void evictDatasetCache();

    mutable QMutex mutex_;
    QString dirPath_;
    QString runId_;
    QMap<int, FrameIndexEntry> frameIndex_; // timestep -> manifest-backed file
    QMap<int, std::shared_ptr<FrameData>> cache_;
    QList<int> cacheOrder_; // LRU order (most recent at back)
    QMap<QString, DatasetIndexEntry> datasetIndex_; // result-index id -> frame
    QMap<QString, std::shared_ptr<FrameData>> datasetCache_;
    QStringList datasetCacheOrder_;
    int cacheCapacity_ = 50;
    bool transposeResults_ = false;
    int expectedGridRows_ = 0;
    int expectedGridCols_ = 0;

    // Bumped whenever what a frame means changes (re-index, clear, new transpose
    // dimensions). frame() parses with the lock released, so it re-checks this
    // before caching: without it a frame decoded under the old interpretation
    // lands in a cache that was just invalidated, and is served from then on.
    quint64 generation_ = 0;
};
