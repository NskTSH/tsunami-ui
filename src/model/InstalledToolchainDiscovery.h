#pragma once

#include "RunRequest.h"

#include <QProcessEnvironment>
#include <QString>

// Pure discovery boundary shared by the UI and release tests. Production
// package layout is preferred before environment/workspace/PATH fallbacks, so
// an installed release never depends on ambient developer tools.
class InstalledToolchainDiscovery final
{
public:
    // Strict installed-package boundary: no saved hint, environment, workspace
    // or PATH fallbacks are permitted.
    static RunToolchain discoverAppLocal(
        const QString& applicationDirectory);

    static RunToolchain discover(
        const QString& backendHint,
        const QString& applicationDirectory,
        const QProcessEnvironment& environment =
            QProcessEnvironment::systemEnvironment());

    static QString discoverBackend(
        const QString& backendHint,
        const QString& applicationDirectory,
        const QProcessEnvironment& environment =
            QProcessEnvironment::systemEnvironment());

private:
    static QString discoverTool(
        const QString& executable,
        const QString& componentDirectory,
        const QString& applicationDirectory,
        const QProcessEnvironment& environment);
};
