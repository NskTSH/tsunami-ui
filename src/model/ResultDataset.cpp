#include "ResultDataset.h"
#include "TerminalResultIndex.h"
#include "TerminalRunManifest.h"

#include <QCryptographicHash>
#include <QDir>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QFile>
#include <QTextStream>
#include <limits>
#include <cmath>

namespace {

QString HashFile(QFile& file)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        const QByteArray block = file.read(1024 * 1024);
        if (block.isEmpty() && file.error() != QFile::NoError)
            return {};
        hash.addData(block);
    }
    return QString::fromLatin1(hash.result().toHex());
}

} // namespace

ResultDataset::ResultDataset(QObject* parent)
    : QObject(parent)
{
}

bool ResultDataset::loadRunPackage(const QString& dirPath,
                                   const QString& expectedRunId,
                                   QString* error)
{
    const TerminalRunManifest manifest =
        TerminalRunManifest::load(dirPath, expectedRunId);
    if (!manifest.isValid()) {
        if (error) *error = manifest.error();
        return false;
    }
    if (!manifest.succeeded()) {
        if (error) {
            *error = QStringLiteral("result package is not completed: %1 (%2)")
                .arg(manifest.status(), manifest.code());
        }
        return false;
    }

    const TerminalResultIndex resultIndex = TerminalResultIndex::load(manifest);
    if (!resultIndex.isValid()) {
        if (error) *error = resultIndex.error();
        return false;
    }
    QMap<int, FrameIndexEntry> index;
    QMap<QString, DatasetIndexEntry> datasetIndex;
    for (const TerminalResultDataset& dataset : resultIndex.datasets()) {
        // Non-raster datasets (currently strict point-gauge CSV) remain part
        // of the admitted result index but are consumed by their dedicated
        // vector/timeseries tools, not decoded as raster frames here.
        if (dataset.orientation != QStringLiteral("x_rows_y_columns") ||
            dataset.dtype != QStringLiteral("float64")) {
            continue;
        }
        if (dataset.timestep > static_cast<quint64>(std::numeric_limits<int>::max()) ||
            dataset.rows > static_cast<quint64>(std::numeric_limits<int>::max()) ||
            dataset.columns > static_cast<quint64>(std::numeric_limits<int>::max()) ||
            datasetIndex.contains(dataset.id)) {
            if (error) *error = QStringLiteral("result artifact index or matrix shape is invalid");
            return false;
        }
        const TerminalArtifact* artifact = nullptr;
        for (const TerminalArtifact& candidate : manifest.artifacts()) {
            if (candidate.id == dataset.artifactId) {
                artifact = &candidate;
                break;
            }
        }
        if (artifact == nullptr) {
            if (error) *error = QStringLiteral("result artifact disappeared from terminal ledger");
            return false;
        }
        const FrameIndexEntry entry{
            manifest.artifactPath(dataset.artifactId),
            static_cast<int>(dataset.rows),
            static_cast<int>(dataset.columns),
            artifact->sizeBytes,
            dataset.sha256};
        const int timestep = static_cast<int>(dataset.timestep);
        datasetIndex.insert(dataset.id, {timestep, entry});
        if (dataset.datasetType == QStringLiteral("water_surface_elevation")) {
            if (index.contains(timestep)) {
                if (error) {
                    *error = QStringLiteral(
                        "water-surface animation contains duplicate timestep %1")
                        .arg(timestep);
                }
                return false;
            }
            index.insert(timestep, entry);
        }
    }
    if (index.isEmpty()) {
        if (error) *error = QStringLiteral("completed package has no indexed state_eta artifacts");
        return false;
    }

    // Package admission is transactional. A hash-valid text artifact can still
    // contain malformed, non-finite, ragged, or shape-inconsistent numeric
    // data. Decode every visual frame before publishing any part of the new
    // index so callers never observe a half-admitted result layer.
    int expectedRows = 0;
    int expectedCols = 0;
    quint64 admissionGeneration = 0;
    {
        QMutexLocker lock(&mutex_);
        expectedRows = expectedGridRows_;
        expectedCols = expectedGridCols_;
        admissionGeneration = generation_;
    }
    QMap<QString, std::shared_ptr<FrameData>> verifiedDatasets;
    for (auto iterator = datasetIndex.cbegin(); iterator != datasetIndex.cend(); ++iterator) {
        auto frame = loadFrame(
            iterator.value().frame, iterator.value().timestep,
            expectedRows, expectedCols);
        if (!frame) {
            if (error) {
                *error = QStringLiteral(
                    "indexed visualization dataset %1 failed numeric or shape validation")
                    .arg(iterator.key());
            }
            return false;
        }
        verifiedDatasets.insert(iterator.key(), std::move(frame));
    }
    QMap<int, std::shared_ptr<FrameData>> verifiedFrames;
    for (auto iterator = datasetIndex.cbegin(); iterator != datasetIndex.cend(); ++iterator) {
        if (index.contains(iterator.value().timestep) &&
            index.value(iterator.value().timestep).path == iterator.value().frame.path) {
            verifiedFrames.insert(
                iterator.value().timestep, verifiedDatasets.value(iterator.key()));
        }
    }

    QMutexLocker lock(&mutex_);
    if (generation_ != admissionGeneration) {
        if (error) {
            *error = QStringLiteral(
                "result grid interpretation changed during package validation");
        }
        return false;
    }
    frameIndex_ = std::move(index);
    cache_ = std::move(verifiedFrames);
    cacheOrder_ = cache_.keys();
    while (cacheOrder_.size() > cacheCapacity_) {
        cache_.remove(cacheOrder_.takeFirst());
    }
    datasetIndex_ = std::move(datasetIndex);
    datasetCache_ = std::move(verifiedDatasets);
    datasetCacheOrder_ = datasetCache_.keys();
    while (datasetCacheOrder_.size() > cacheCapacity_) {
        datasetCache_.remove(datasetCacheOrder_.takeFirst());
    }
    ++generation_;
    dirPath_ = QFileInfo(dirPath).absoluteFilePath();
    runId_ = resultIndex.runId();
    const int count = frameIndex_.size();
    lock.unlock();
    emit directoryScanned(count);
    return true;
}

bool ResultDataset::loadSingleFile(const QString& filePath)
{
    const QFileInfo info(filePath);
    if (!info.exists() || !info.isFile() || info.isSymLink())
        return false;
    QMutexLocker lock(&mutex_);

    frameIndex_.clear();
    cache_.clear();
    cacheOrder_.clear();
    datasetIndex_.clear();
    datasetCache_.clear();
    datasetCacheOrder_.clear();
    ++generation_;
    dirPath_ = QFileInfo(filePath).absolutePath();
    runId_.clear();

    const FrameIndexEntry entry{info.absoluteFilePath(), 0, 0, -1, {}};
    frameIndex_[0] = entry;
    datasetIndex_.insert(QStringLiteral("single-file"), {0, entry});

    int count = 1;
    lock.unlock();
    emit directoryScanned(count);
    return true;
}

std::shared_ptr<FrameData> ResultDataset::frame(int timestep)
{
    QMutexLocker lock(&mutex_);

    // Check cache
    if (cache_.contains(timestep)) {
        cacheOrder_.removeOne(timestep);
        cacheOrder_.append(timestep);
        return cache_[timestep];
    }

    // Check index
    if (!frameIndex_.contains(timestep))
        return nullptr;

    const FrameIndexEntry entry = frameIndex_[timestep];

    // Snapshot the transpose dimensions here: loadFrame runs with the lock
    // released, and setExpectedGridDims can rewrite them from the GUI thread
    // while a worker is mid-read.
    const int expectedRows = expectedGridRows_;
    const int expectedCols = expectedGridCols_;
    const quint64 generation = generation_;

    // Release lock during disk I/O (loadFrame is pure)
    lock.unlock();
    auto f = loadFrame(entry, timestep, expectedRows, expectedCols);
    if (!f)
        return nullptr;

    // Re-acquire to update cache
    lock.relock();

    // The interpretation may have changed while the lock was released. Caching
    // now would publish a frame decoded under the old dimensions or from a path
    // that is no longer indexed, and an invalidated cache makes that insertion
    // look valid. Hand the frame back to this caller but do not keep it.
    if (generation != generation_) {
        return f;
    }

    // Another thread may have loaded this frame while we were reading
    if (cache_.contains(timestep))
        return cache_[timestep];

    evictCache();
    cache_[timestep] = f;
    cacheOrder_.append(timestep);

    lock.unlock();
    emit frameLoaded(timestep);
    return f;
}

QStringList ResultDataset::datasetIds() const
{
    QMutexLocker lock(&mutex_);
    return datasetIndex_.keys();
}

QString ResultDataset::defaultDatasetId() const
{
    QMutexLocker lock(&mutex_);
    if (datasetIndex_.contains(QStringLiteral("state_eta"))) {
        return QStringLiteral("state_eta");
    }
    return datasetIndex_.isEmpty() ? QString() : datasetIndex_.firstKey();
}

std::shared_ptr<FrameData> ResultDataset::frame(const QString& datasetId)
{
    QMutexLocker lock(&mutex_);
    QString resolvedId = datasetId;
    if (resolvedId.isEmpty()) {
        resolvedId = datasetIndex_.contains(QStringLiteral("state_eta"))
            ? QStringLiteral("state_eta")
            : (datasetIndex_.isEmpty() ? QString() : datasetIndex_.firstKey());
    }
    if (resolvedId.isEmpty() || !datasetIndex_.contains(resolvedId)) {
        return nullptr;
    }
    if (datasetCache_.contains(resolvedId)) {
        datasetCacheOrder_.removeOne(resolvedId);
        datasetCacheOrder_.append(resolvedId);
        return datasetCache_.value(resolvedId);
    }

    const DatasetIndexEntry entry = datasetIndex_.value(resolvedId);
    const int expectedRows = expectedGridRows_;
    const int expectedCols = expectedGridCols_;
    const quint64 generation = generation_;
    lock.unlock();
    auto loaded = loadFrame(
        entry.frame, entry.timestep, expectedRows, expectedCols);
    if (!loaded) return nullptr;
    lock.relock();
    if (generation != generation_) return loaded;
    if (datasetCache_.contains(resolvedId)) {
        return datasetCache_.value(resolvedId);
    }
    evictDatasetCache();
    datasetCache_.insert(resolvedId, loaded);
    datasetCacheOrder_.append(resolvedId);
    return loaded;
}

void ResultDataset::setCacheCapacity(const int n)
{
    QMutexLocker lock(&mutex_);
    cacheCapacity_ = std::max(1, n);
    while (cache_.size() > cacheCapacity_ && !cacheOrder_.isEmpty()) {
        cache_.remove(cacheOrder_.takeFirst());
    }
    while (datasetCache_.size() > cacheCapacity_ && !datasetCacheOrder_.isEmpty()) {
        datasetCache_.remove(datasetCacheOrder_.takeFirst());
    }
}

void ResultDataset::setExpectedGridDims(int gridRows, int gridCols)
{
    // Held across the whole update: the dimensions and the cache they govern
    // have to change together, or a frame read under the old dimensions can land
    // in the cache after it was invalidated.
    QMutexLocker lock(&mutex_);

    if (expectedGridRows_ == gridRows && expectedGridCols_ == gridCols) {
        return;
    }

    expectedGridRows_ = gridRows;
    expectedGridCols_ = gridCols;
    // Invalidate cache — frames need re-reading with new transpose logic
    cache_.clear();
    cacheOrder_.clear();
    datasetCache_.clear();
    datasetCacheOrder_.clear();
    ++generation_;
}

void ResultDataset::clear()
{
    QMutexLocker lock(&mutex_);
    frameIndex_.clear();
    cache_.clear();
    cacheOrder_.clear();
    datasetIndex_.clear();
    datasetCache_.clear();
    datasetCacheOrder_.clear();
    ++generation_;
    dirPath_.clear();
    runId_.clear();
    expectedGridRows_ = 0;
    expectedGridCols_ = 0;
}

std::shared_ptr<FrameData> ResultDataset::loadFrame(
    const FrameIndexEntry& entry,
    const int timestep,
    const int expectedRows,
    const int expectedCols)
{
    const QFileInfo info(entry.path);
    if (!info.exists() || !info.isFile() || info.isSymLink() ||
        (entry.sizeBytes >= 0 && info.size() != entry.sizeBytes)) {
        return nullptr;
    }
    QFile file(entry.path);
    // Hash the exact durable bytes first. QIODevice::Text would normalize CRLF
    // on Windows and make a correct manifest checksum look corrupt.
    if (!file.open(QIODevice::ReadOnly))
        return nullptr;
    if (!entry.sha256.isEmpty()) {
        if (HashFile(file) != entry.sha256 || !file.seek(0))
            return nullptr;
    }

    QTextStream in(&file);
    std::vector<std::vector<double>> rows;

    while (!in.atEnd()) {
        QString line = in.readLine().trimmed();
        if (line.isEmpty()) continue;

        QStringList parts = line.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
        if (parts.isEmpty() ||
            parts.size() > static_cast<qsizetype>(std::numeric_limits<int>::max())) {
            return nullptr;
        }
        std::vector<double> row;
        row.reserve(parts.size());
        for (const QString& p : parts) {
            bool ok = false;
            const double value = p.toDouble(&ok);
            if (!ok || !std::isfinite(value))
                return nullptr;
            row.push_back(value);
        }
        if (!rows.empty() && row.size() != rows.front().size())
            return nullptr;
        rows.push_back(std::move(row));
        if (rows.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
            return nullptr;
    }

    if (rows.empty())
        return nullptr;

    int fileRows = static_cast<int>(rows.size());
    int fileCols = static_cast<int>(rows[0].size());
    if ((entry.manifestRows > 0 && fileRows != entry.manifestRows) ||
        (entry.manifestCols > 0 && fileCols != entry.manifestCols)) {
        return nullptr;
    }
    const auto cellCount = static_cast<std::size_t>(fileRows) *
        static_cast<std::size_t>(fileCols);
    if (fileRows <= 0 || fileCols <= 0 ||
        cellCount > std::vector<double>().max_size()) {
        return nullptr;
    }

    // Auto-detect if result needs transposing:
    // Simulator writes eta(i,j) where i=nx(=ASC cols), j=ny(=ASC rows)
    // So file has nx rows × ny cols, but grid expects nrows × ncols
    bool doTranspose = false;
    if (expectedRows > 0 && expectedCols > 0) {
        bool matchesDirect = (fileRows == expectedRows) &&
                             (fileCols == expectedCols || fileCols == expectedCols + 1);
        bool matchesTransposed = (fileRows == expectedCols || fileRows == expectedCols + 1) &&
                                 (fileCols == expectedRows || fileCols == expectedRows + 1);
        if (!matchesDirect && !matchesTransposed)
            return nullptr;
        if (!matchesDirect && matchesTransposed)
            doTranspose = true;
    }

    auto f = std::make_shared<FrameData>();
    f->timestep = timestep;

    if (doTranspose) {
        // Transpose: swap rows↔cols
        f->rows = fileCols;
        f->cols = fileRows;
        f->values.resize(cellCount, 0.0);
        f->minVal = std::numeric_limits<double>::max();
        f->maxVal = std::numeric_limits<double>::lowest();

        for (int r = 0; r < fileRows; ++r) {
            for (int c = 0; c < fileCols; ++c) {
                double v = rows[r][c];
                f->values[c * f->cols + r] = v;
                if (v < f->minVal) f->minVal = v;
                if (v > f->maxVal) f->maxVal = v;
            }
        }
    } else {
        f->rows = fileRows;
        f->cols = fileCols;
        f->values.resize(cellCount, 0.0);
        f->minVal = std::numeric_limits<double>::max();
        f->maxVal = std::numeric_limits<double>::lowest();

        for (int r = 0; r < fileRows; ++r) {
            for (int c = 0; c < fileCols; ++c) {
                double v = rows[r][c];
                f->values[r * f->cols + c] = v;
                if (v < f->minVal) f->minVal = v;
                if (v > f->maxVal) f->maxVal = v;
            }
        }
    }

    if (f->minVal > f->maxVal) {
        f->minVal = 0.0;
        f->maxVal = 0.0;
    }

    return f;
}

void ResultDataset::evictCache()
{
    // Called with mutex held
    while (static_cast<int>(cache_.size()) >= cacheCapacity_ && !cacheOrder_.isEmpty()) {
        int oldest = cacheOrder_.takeFirst();
        cache_.remove(oldest);
    }
}

void ResultDataset::evictDatasetCache()
{
    // Called with mutex held.
    while (static_cast<int>(datasetCache_.size()) >= cacheCapacity_ &&
           !datasetCacheOrder_.isEmpty()) {
        datasetCache_.remove(datasetCacheOrder_.takeFirst());
    }
}
