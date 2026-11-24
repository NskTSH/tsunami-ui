#include "model/GridDataset.h"
#include "model/ProjectStorage.h"
#include "model/ResultDataset.h"
#include "model/TerminalResultIndex.h"
#include "model/TerminalRunManifest.h"

#include <QCoreApplication>
#include <QSet>
#include <QTextStream>

#include <cstdio>

namespace {

int InspectPackage(const QString& directory, const QString& runId,
                   QTextStream& output, QTextStream& errors)
{
    const TerminalRunManifest manifest =
        TerminalRunManifest::load(directory, runId);
    if (!manifest.isValid()) {
        errors << "terminal manifest rejected: " << manifest.error() << '\n';
        return 2;
    }
    output << "run_id=" << manifest.runId()
           << " status=" << manifest.status()
           << " code=" << manifest.code()
           << " exit=" << manifest.exitCode()
           << " artifacts=" << manifest.artifacts().size() << '\n';
    if (!manifest.succeeded())
        return 0;

    const TerminalResultIndex index = TerminalResultIndex::load(manifest);
    if (!index.isValid()) {
        errors << "result index rejected: " << index.error() << '\n';
        return 3;
    }
    ResultDataset results;
    QString resultError;
    if (!results.loadRunPackage(directory, runId, &resultError)) {
        errors << "result package rejected: " << resultError << '\n';
        return 4;
    }
    for (const int timestep : results.timesteps()) {
        if (results.frame(timestep) == nullptr) {
            errors << "numeric result rejected at timestep " << timestep << '\n';
            return 5;
        }
    }
    output << "result_index=v1 datasets=" << index.datasets().size()
           << " visual_frames=" << results.frameCount() << '\n';
    return 0;
}

int InspectProject(const QString& path, const QString& runId,
                   QTextStream& output, QTextStream& errors)
{
    ProjectStorageDocument project;
    QString error;
    if (!ProjectStorage::read(path, project, &error) || !project.document.validate(&error)) {
        errors << "project rejected: " << error << '\n';
        return 6;
    }
    QSet<QString> grids;
    QSet<QString> packages;
    const auto& execution = project.document.execution();
    if (!execution.bathymetryFile.isEmpty()) grids.insert(execution.bathymetryFile);
    if (!execution.resultDirectory.isEmpty()) packages.insert(execution.resultDirectory);
    for (const auto& layer : project.document.layers()) {
        if (layer.sourcePath.isEmpty()) continue;
        if (layer.kind == WorkspaceLayerKind::Bathymetry) grids.insert(layer.sourcePath);
        if (layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame)
            packages.insert(layer.sourcePath);
    }
    for (const auto& gridPath : grids) {
        GridDataset grid;
        if (!grid.loadFile(gridPath, &error)) {
            errors << "project grid rejected: " << error << '\n';
            return 7;
        }
        output << "grid_read=PASS rows=" << grid.rows() << " columns=" << grid.cols()
               << " first=" << grid.value(0, 0) << '\n';
    }
    for (const auto& directory : packages) {
        const int status = InspectPackage(directory, runId, output, errors);
        if (status != 0) return status;
    }
    output << "project_read=PASS mode=" << ProjectStorage::modeId(project.mode)
           << " grids=" << grids.size() << " result_packages=" << packages.size() << '\n';
    return 0;
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    QTextStream output(stdout);
    QTextStream errors(stderr);
    const QStringList arguments = application.arguments();
    if (arguments.size() == 3)
        return InspectPackage(arguments[1], arguments[2], output, errors);
    if (arguments.size() == 4 && arguments[1] == QStringLiteral("--project"))
        return InspectProject(arguments[2], arguments[3], output, errors);
    errors << "Usage: tsunami-ui-package-inspect PACKAGE_DIRECTORY RUN_ID\n"
           << "       tsunami-ui-package-inspect --project PROJECT_PATH RUN_ID\n";
    return 64;
}
