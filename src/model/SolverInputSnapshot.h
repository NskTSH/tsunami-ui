#pragma once

#include "LoadControl.h"
#include "nsktsh_solver_api_v3.h"

#include <QJsonObject>
#include <QString>
#include <memory>

// Durable application-owned C-ABI input. Array blobs have explicit little-
// endian dtypes/shapes and SHA-256; no pointer or C++ layout is serialized.
// The new destination directory is published atomically and contains the fixed
// manifest.json, settings.json and generated *.bin array payloads. Floating
// registration/time values are stored as exact LE bits; uint64 counters use
// canonical decimal strings. Load owns all ABI arrays without open file handles.
class SolverInputSnapshot final
{
public:
    static constexpr quint64 DefaultMaximumBytes = 512ULL * 1024 * 1024;
    static bool write(const QString& directory, const nsktsh_solver_input_v1& input,
                      const QJsonObject& coordinates, QString* error = nullptr,
                      const LoadControl& control = {}, quint64 maximumBytes = DefaultMaximumBytes);
    static bool writeV2(const QString& directory, const nsktsh_solver_input_v2& input,
                        const QJsonObject& coordinates, QString* error = nullptr,
                        const LoadControl& control = {}, quint64 maximumBytes = DefaultMaximumBytes);
    static bool writeV3(const QString& directory, const nsktsh_solver_input_v3& input,
                        const QJsonObject& coordinates, QString* error = nullptr,
                        const LoadControl& control = {}, quint64 maximumBytes = DefaultMaximumBytes);
    static std::shared_ptr<SolverInputSnapshot> load(
        const QString& directory, QString* error = nullptr,
        const LoadControl& control = {}, quint64 maximumBytes = DefaultMaximumBytes);
    static bool verify(const QString& directory, QJsonObject& manifest,
                       QString* error = nullptr, const LoadControl& control = {},
                       quint64 maximumBytes = DefaultMaximumBytes);
    ~SolverInputSnapshot();
    SolverInputSnapshot(const SolverInputSnapshot&) = delete;
    SolverInputSnapshot& operator=(const SolverInputSnapshot&) = delete;
    const nsktsh_solver_input_v1& abi() const;
    // Null for schema 1. Schema 3 also exposes its unchanged nested v2 input.
    const nsktsh_solver_input_v2* abiV2() const;
    const nsktsh_solver_input_v3* abiV3() const;
    QJsonObject coordinates() const;
    QJsonObject manifest() const;
    QString manifestSha256() const;

private:
    SolverInputSnapshot();
    struct Storage;
    std::unique_ptr<Storage> storage_;
};
