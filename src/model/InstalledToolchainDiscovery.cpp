#include "InstalledToolchainDiscovery.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace {

QString ExecutableName(const QString& stem)
{
#ifdef Q_OS_WIN
    return stem + QStringLiteral(".exe");
#else
    return stem;
#endif
}

QString FirstRegularFile(const QStringList& candidates)
{
    for (const QString& candidate : candidates) {
        const QFileInfo info(candidate);
        if (info.exists() && info.isFile() && !info.isSymLink())
            return info.absoluteFilePath();
    }
    return {};
}

QString DiscoverConsolidated(const QString& hint, const QString& applicationDirectory,
                            const QProcessEnvironment& environment,
                            const bool appLocalOnly = false)
{
    const QString executable = ExecutableName(QStringLiteral("tsunami-cpu"));
    const QDir app(applicationDirectory);
    QStringList candidates;
    if (!appLocalOnly && QFileInfo(hint).fileName().compare(executable, Qt::CaseInsensitive) == 0)
        candidates << hint;
    candidates << app.filePath(QStringLiteral("simulator/") + executable)
               << app.filePath(QStringLiteral("tools/") + executable)
               << app.filePath(executable);
    if (appLocalOnly) return FirstRegularFile(candidates);
    for (const auto& variable : {QStringLiteral("TSUNAMI_SIMULATOR_HOME"),
                                  QStringLiteral("TSUNAMI_TOOLCHAIN_HOME")}) {
        const QString home = environment.value(variable);
        if (home.isEmpty()) continue;
        const QDir root(home);
        candidates << root.filePath(executable)
                   << root.filePath(QStringLiteral("bin/") + executable)
                   << root.filePath(QStringLiteral("out/build/windows-msvc-x64/Release/") + executable);
    }
    QDir cursor(applicationDirectory);
    for (int up = 0; up < 7; ++up) {
        const QDir root(cursor.filePath(QStringLiteral("tsunami-simulator")));
        candidates << root.filePath(QStringLiteral("out/build/windows-msvc-x64/Release/") + executable);
        if (!cursor.cdUp()) break;
    }
    const QString found = FirstRegularFile(candidates);
    if (!found.isEmpty()) return found;
    const QString path = environment.value(QStringLiteral("PATH"));
    return path.isEmpty() ? QString() : QStandardPaths::findExecutable(
        executable, path.split(QDir::listSeparator(), Qt::SkipEmptyParts));
}

QString FindOnPath(const QString& executable,
                   const QProcessEnvironment& environment)
{
    const QString path = environment.value(QStringLiteral("PATH"));
    if (path.isEmpty()) return {};
    const QStringList searchPaths = path.split(
        QDir::listSeparator(), Qt::SkipEmptyParts);
    return QStandardPaths::findExecutable(executable, searchPaths);
}

void AppendProductionBackendBuilds(QStringList& candidates,
                                   const QString& simulatorRoot,
                                   const QString& executable)
{
    const QDir root(simulatorRoot);
    candidates << root.filePath(
        QStringLiteral("out/build/windows-msvc-x64/solver-maccormack-cpu/Release/") +
        executable);
}

void AppendToolBuilds(QStringList& candidates,
                      const QString& simulatorRoot,
                      const QString& componentDirectory,
                      const QString& executable)
{
    const QDir root(simulatorRoot);
    candidates << root.filePath(
        QStringLiteral("out/build/windows-msvc-x64/") + componentDirectory +
        QStringLiteral("/Release/") + executable);
    for (const QString& buildName : {
             QStringLiteral("build"), QStringLiteral("build-msvc")}) {
        const QDir build(root.filePath(buildName));
        candidates << build.filePath(componentDirectory + QLatin1Char('/') + executable)
                   << build.filePath(componentDirectory + QStringLiteral("/Release/") +
                                     executable);
    }
}

} // namespace

RunToolchain InstalledToolchainDiscovery::discoverAppLocal(
    const QString& applicationDirectory)
{
    const QDir app(applicationDirectory);
    RunToolchain result;
    const QString consolidated = DiscoverConsolidated({}, applicationDirectory, {}, true);
    if (!consolidated.isEmpty()) return {consolidated, consolidated, consolidated};
    result.backendExecutable = FirstRegularFile({
        app.filePath(QStringLiteral("simulator/") +
                     ExecutableName(QStringLiteral("MacCormackProduction"))),
        app.filePath(ExecutableName(QStringLiteral("MacCormackProduction"))),
    });
    result.configExecutable = FirstRegularFile({
        app.filePath(QStringLiteral("tools/") +
                     ExecutableName(QStringLiteral("tsunami-config"))),
        app.filePath(ExecutableName(QStringLiteral("tsunami-config"))),
    });
    result.runnerExecutable = FirstRegularFile({
        app.filePath(QStringLiteral("tools/") +
                     ExecutableName(QStringLiteral("tsunami-run"))),
        app.filePath(ExecutableName(QStringLiteral("tsunami-run"))),
    });
    return result;
}

RunToolchain InstalledToolchainDiscovery::discover(
    const QString& backendHint,
    const QString& applicationDirectory,
    const QProcessEnvironment& environment)
{
    RunToolchain result;
    const RunToolchain local = discoverAppLocal(applicationDirectory);
    if (!local.configExecutable.isEmpty() && !local.runnerExecutable.isEmpty() &&
        !local.backendExecutable.isEmpty() && (backendHint.trimmed().isEmpty() ||
            !QFileInfo(backendHint).isFile() ||
            QFileInfo(backendHint).absoluteFilePath() == local.backendExecutable)) return local;
    const QString consolidated = DiscoverConsolidated(backendHint, applicationDirectory, environment);
    if (!consolidated.isEmpty() && (backendHint.trimmed().isEmpty() || !QFileInfo(backendHint).isFile() ||
        QFileInfo(backendHint).absoluteFilePath() == consolidated))
        return {consolidated, consolidated, consolidated};
    result.backendExecutable = discoverBackend(
        backendHint, applicationDirectory, environment);
    result.configExecutable = discoverTool(
        ExecutableName(QStringLiteral("tsunami-config")),
        QStringLiteral("simulation-config"), applicationDirectory, environment);
    result.runnerExecutable = discoverTool(
        ExecutableName(QStringLiteral("tsunami-run")),
        QStringLiteral("simulation-cpu"), applicationDirectory, environment);
    return result;
}

QString InstalledToolchainDiscovery::discoverBackend(
    const QString& backendHint,
    const QString& applicationDirectory,
    const QProcessEnvironment& environment)
{
    const QString selected = FirstRegularFile({backendHint.trimmed()});
    if (!selected.isEmpty()) return selected;
    const QString installed = discoverAppLocal(applicationDirectory).backendExecutable;
    if (!installed.isEmpty()) return installed;
    const QString consolidated = DiscoverConsolidated(backendHint, applicationDirectory, environment);
    if (!consolidated.isEmpty() && (backendHint.trimmed().isEmpty() || !QFileInfo(backendHint).isFile() ||
        QFileInfo(backendHint).absoluteFilePath() == consolidated)) return consolidated;
    const QString executable = ExecutableName(
        QStringLiteral("MacCormackProduction"));
    QStringList candidates;
    if (!backendHint.trimmed().isEmpty())
        candidates << backendHint.trimmed();

    const QDir app(applicationDirectory);
    candidates << app.filePath(QStringLiteral("simulator/") + executable)
               << app.filePath(executable);

    const QString home = environment.value(
        QStringLiteral("TSUNAMI_SIMULATOR_HOME"));
    if (!home.isEmpty()) {
        const QDir root(home);
        candidates << root.filePath(executable)
                   << root.filePath(QStringLiteral("simulator/") + executable);
        AppendProductionBackendBuilds(candidates, root.absolutePath(), executable);
    }

    QDir cursor(applicationDirectory);
    for (int up = 0; up < 7; ++up) {
        const QString simulatorRoot = QDir(cursor.absolutePath()).filePath(
            QStringLiteral("tsunami-simulator"));
        AppendProductionBackendBuilds(candidates, simulatorRoot, executable);
        if (!cursor.cdUp()) break;
    }

    const QString discovered = FirstRegularFile(candidates);
    return discovered.isEmpty()
        ? FindOnPath(executable, environment)
        : discovered;
}

QString InstalledToolchainDiscovery::discoverTool(
    const QString& executable,
    const QString& componentDirectory,
    const QString& applicationDirectory,
    const QProcessEnvironment& environment)
{
    const QDir app(applicationDirectory);
    QStringList candidates{
        app.filePath(QStringLiteral("tools/") + executable),
        app.filePath(executable),
    };

    const QString toolchainHome = environment.value(
        QStringLiteral("TSUNAMI_TOOLCHAIN_HOME"));
    if (!toolchainHome.isEmpty()) {
        const QDir root(toolchainHome);
        candidates << root.filePath(componentDirectory + QLatin1Char('/') + executable)
                   << root.filePath(componentDirectory + QStringLiteral("/Release/") +
                                    executable)
                   << root.filePath(QStringLiteral("bin/") + executable)
                   << root.filePath(executable);
    }

    QDir cursor(applicationDirectory);
    for (int up = 0; up < 7; ++up) {
        const QString simulatorRoot = QDir(cursor.absolutePath()).filePath(
            QStringLiteral("tsunami-simulator"));
        AppendToolBuilds(
            candidates, simulatorRoot, componentDirectory, executable);
        if (!cursor.cdUp()) break;
    }

    const QString discovered = FirstRegularFile(candidates);
    return discovered.isEmpty()
        ? FindOnPath(executable, environment)
        : discovered;
}
