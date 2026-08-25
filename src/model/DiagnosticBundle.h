#pragma once

#include <QString>

class DiagnosticBundle
{
public:
    static constexpr int SchemaVersion = 2;

    // Writes one bounded JSON support artifact. Only known lifecycle/package
    // files are fingerprinted; arbitrary input files and secret locations are
    // never scanned.
    static bool write(
        const QString& applicationDataDirectory,
        const QString& destination,
        const QString& applicationVersion,
        QString* error = nullptr);
};
