#pragma once

#include <QString>
#include <QtGlobal>
#include <QCryptographicHash>
#include <QFile>

#include <functional>

struct LoadProgress
{
    QString phase;
    QString item;
    quint64 bytesCompleted = 0;
    quint64 bytesTotal = 0; // Zero until the complete amount of work is known.
    quint64 datasetsCompleted = 0;
    quint64 datasetsTotal = 0;
};

// Callbacks execute on the loading thread. A UI consumer must queue updates
// onto its owner thread. Cancellation is checked before/after bounded reads
// and during parsing; a callback must not mutate the dataset being loaded.
struct LoadControl
{
    std::function<bool()> cancelled;
    std::function<void(const LoadProgress&)> progress;

    bool isCancelled() const { return cancelled && cancelled(); }
    void report(const LoadProgress& value) const
    {
        if (progress) progress(value);
    }
};

namespace LoadIo {

inline constexpr qint64 ChunkBytes = 64LL * 1024LL;

inline void ReportFile(const LoadControl& control, const QString& phase,
                       const QFile& file)
{
    control.report({phase, file.fileName(), static_cast<quint64>(file.pos()),
                    static_cast<quint64>(qMax(qint64{0}, file.size())), 0, 0});
}

inline bool ReadDocument(QFile& file, const qint64 maximumBytes,
                         QByteArray& bytes, const LoadControl& control,
                         const QString& phase)
{
    bytes.clear();
    while (!file.atEnd() && bytes.size() <= maximumBytes) {
        if (control.isCancelled()) return false;
        const QByteArray block = file.read(qMin(ChunkBytes, maximumBytes + 1 - bytes.size()));
        if (block.isEmpty()) return false;
        bytes.append(block);
        ReportFile(control, phase, file);
        if (control.isCancelled()) return false;
    }
    return !control.isCancelled() && file.error() == QFile::NoError &&
        bytes.size() <= maximumBytes;
}

inline QString HashFile(QFile& file, const LoadControl& control, const QString& phase)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        if (control.isCancelled()) return {};
        const QByteArray block = file.read(ChunkBytes);
        if (block.isEmpty()) return {};
        hash.addData(block);
        ReportFile(control, phase, file);
        if (control.isCancelled()) return {};
    }
    if (control.isCancelled() || file.error() != QFile::NoError) return {};
    return QString::fromLatin1(hash.result().toHex());
}

} // namespace LoadIo
