#pragma once

#include "RasterSource.h"

#include <memory>

// Private integration seam implemented in RasterSource.cpp. It reuses that
// translation unit's normalizer/parser; callers cannot supply a trusted pin.
// All construction, reads and destruction belong to RasterSourceWorker.
class RasterSessionBackend final
{
public:
    ~RasterSessionBackend();
    RasterSessionBackend(const RasterSessionBackend&) = delete;
    RasterSessionBackend& operator=(const RasterSessionBackend&) = delete;

    static std::unique_ptr<RasterSessionBackend> open(const QString& path,
        const RasterImportOptions& options, const LoadControl& control,
        QString* error = nullptr);
    const RasterSourceMetadata& metadata() const;
    quint64 encodedBytes() const;
    bool verify(QString* error = nullptr) const;
    bool readWindow(int row, int column, int rows, int columns,
        NormalizedRasterWindow& output, const LoadControl& control,
        QString* error = nullptr);

private:
    struct State;
    explicit RasterSessionBackend(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};
