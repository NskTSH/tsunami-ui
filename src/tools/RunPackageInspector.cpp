#include "model/ResultDataset.h"
#include "model/TerminalResultIndex.h"
#include "model/TerminalRunManifest.h"

#include <QCoreApplication>
#include <QTextStream>

#include <cstdio>

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    QTextStream output(stdout);
    QTextStream errors(stderr);
    const QStringList arguments = application.arguments();
    if (arguments.size() != 3) {
        errors << "Usage: tsunami-ui-package-inspect PACKAGE_DIRECTORY RUN_ID\n";
        return 64;
    }

    const TerminalRunManifest manifest =
        TerminalRunManifest::load(arguments[1], arguments[2]);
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
    if (!results.loadRunPackage(arguments[1], arguments[2], &resultError)) {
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
