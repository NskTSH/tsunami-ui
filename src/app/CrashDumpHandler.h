#pragma once

#include <QString>

class CrashDumpHandler
{
public:
    // Installs a process-wide unhandled-exception minidump writer on Windows.
    // The directory is created eagerly so the exception path performs only
    // bounded Win32 operations. Other platforms return true as a no-op.
    static bool install(const QString& directory, QString* error = nullptr);
};
