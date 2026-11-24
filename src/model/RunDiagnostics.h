#pragma once

#include "LoadControl.h"

#include <QJsonObject>
#include <QString>
#include <optional>

class TerminalRunManifest;

// Immutable summary admitted with the result package, never read on a paint
// or timeline event. Missing measurements remain absent rather than zero.
struct RunDiagnostics
{
    static constexpr qint64 MaximumBytes = 1024 * 1024;

    QString artifactId;
    QString unavailableReason;
    QJsonObject values;

    bool available() const { return !values.isEmpty(); }
    std::optional<double> number(const QString& key) const;
    QString text(const QString& key) const;

    static bool load(const TerminalRunManifest& manifest, RunDiagnostics& output,
                     QString* error = nullptr, const LoadControl& control = {});
};
