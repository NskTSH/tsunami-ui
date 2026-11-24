#include "Project.h"
#include "ProjectRasterRuntime.h"
#include "QtThreadRetirementGroup.h"
#include "ParameterSet.h"

#include <QThread>
#include <QDir>
#include <limits>

bool Project::GridPublicationToken::isValid() const
{ return owner_ && gridGeneration_ != 0; }

Project::GridPublicationToken Project::captureGridPublication(quint64 generation) const
{
    GridPublicationToken token;
    if (QThread::currentThread() != thread() || !isCurrentGridLoad(generation) ||
        !ioRetirementGroup_ || !ioRetirementGroup_->isAdmissionOpen()) return token;
    const auto runtime = rasterRuntime_.toStrongRef();
    if (!runtime || !runtime->isAdmissionOpen()) return token;
    token.owner_ = const_cast<Project*>(this); token.runtime_ = runtime.data();
    token.gridGeneration_ = generation; token.sourceGeneration_ = runtime->generation();
    token.authoringRevision_ = authoringRevision_; token.parameterSnapshot_ = params_->toSnapshot();
    return token;
}

bool Project::isCurrentGridPublication(const GridPublicationToken& token) const
{
    if (QThread::currentThread() != thread() || token.owner_ != this ||
        !isCurrentGridLoad(token.gridGeneration_) || authoringRevisionExhausted_ ||
        token.authoringRevision_ != authoringRevision_ || token.parameterSnapshot_ != params_->toSnapshot() ||
        !ioRetirementGroup_ || !ioRetirementGroup_->isAdmissionOpen()) return false;
    const auto runtime = rasterRuntime_.toStrongRef();
    return runtime && token.runtime_ == runtime.data() && runtime->isAdmissionOpen() &&
        token.sourceGeneration_ == runtime->generation();
}

Project::GridPublicationToken Project::commitGridModelState(const QJsonObject& state,
    const GridPublicationToken& token, QString* error)
{
    if (!isCurrentGridPublication(token) || document_.scenarioDraft()) {
        if (error) *error = tr("Model repair was superseded or needs a shared authoring transaction."); return {};
    }
    auto expected = token;
    if (state != document_.modelDraft().domainPreparation) {
        if (expected.authoringRevision_ == std::numeric_limits<quint64>::max()) return {};
        ++expected.authoringRevision_;
    }
    if (!setDomainPreparationDraft(state, error)) return {};
    return isCurrentGridPublication(expected) ? expected : GridPublicationToken{};
}

Project::GridPublicationToken Project::commitGridParameters(const QJsonObject& snapshot,
    const GridPublicationToken& token, QString* error)
{
    if (!isCurrentGridPublication(token)) {
        if (error) *error = tr("Parameter restore was superseded by another project operation."); return {};
    }
    auto expected = token;
    // Project's parameterChanged receiver records exactly one revision when
    // this requested snapshot differs. Recursive newer edits cannot be
    // justified by recapturing their later revision or current snapshot.
    if (snapshot != document_.parameterSnapshot()) {
        if (expected.authoringRevision_ == std::numeric_limits<quint64>::max()) return {};
        ++expected.authoringRevision_;
    }
    expected.parameterSnapshot_ = snapshot;
    if (!params_->applySnapshot(snapshot, error)) return {};
    return isCurrentGridPublication(expected) ? expected : GridPublicationToken{};
}

RasterImportOptions Project::rasterImportOptionsForCapturedPath(const QString& path) const
{
    // New owner captures compare declared locator values only. They never
    // canonicalize/open a file or follow a filesystem alias on the GUI thread.
    const auto key = [](const QString& value) { return QDir::cleanPath(QDir::fromNativeSeparators(value)); };
    if (document_.scenarioDraft()) {
        for (const auto& input : document_.scenarioDraft()->rasterInputs) if (input.role == QStringLiteral("topobathymetry")) {
            const auto* layer = document_.layer(input.layerId);
            if (layer && !path.isEmpty() && key(layer->sourcePath) == key(path) && layer->rasterSource &&
                layer->rasterSource->quantity == WorkspaceInputQuantity::BedElevation && layer->rasterSource->terrain)
                return layer->rasterSource->terrain->metadata.importOptions;
        }
        return {}; // unfinished primary terrain is not inferred from another catalogue layer
    }
    if (!path.isEmpty()) for (const auto& layer : document_.layers())
        if (key(layer.sourcePath) == key(path) && layer.rasterSource && layer.rasterSource->terrain &&
            layer.rasterSource->quantity == WorkspaceInputQuantity::BedElevation)
            return layer.rasterSource->terrain->metadata.importOptions;
    RasterImportOptions options;
    const auto& domain = document_.modelDraft().domainPreparation;
    const QString declared = domain.value(QStringLiteral("source_path")).toString();
    if (!path.isEmpty() && !declared.isEmpty() && key(path) == key(declared))
        RasterImportOptions::fromJson(domain.value(QStringLiteral("raster_import")).toObject(), options);
    return options;
}

bool Project::installRuntimeOwners(const QSharedPointer<ProjectRasterRuntime>& raster,
    const QSharedPointer<QtThreadRetirementGroup>& io, QString* error)
{
    const auto reject = [error](const QString& text) { if (error) *error = text; return false; };
    if (QThread::currentThread() != thread() || !raster || !io || raster->projectOwner() != this ||
        io->projectOwner() != this || !raster->isAdmissionOpen() || !io->isAdmissionOpen())
        return reject(tr("Install the exact registered Project/runtime owners before admitting asynchronous source work."));
    if (ioRetirementGroup_ == io && rasterRuntime_.toStrongRef() == raster) return true;
    if (ioRetirementGroup_ || !rasterRuntime_.isNull() || !pendingResultPackages_.isEmpty() || !pendingResultFrames_.isEmpty())
        return reject(tr("A Project runtime owner cannot replace existing or unregistered pending I/O. Close the current operation first."));
    ioRetirementGroup_ = io; rasterRuntime_ = raster;
    connect(io.data(), &QtThreadRetirementGroup::capacityChanged, this, &Project::startPendingResultLoads,
        Qt::QueuedConnection);
    connect(io.data(), &QtThreadRetirementGroup::retirementBeginning, this, [this] {
        // Registry has already closed admission. Existing completion paths see
        // fresh epochs before any retained I/O QObject can be released.
        invalidateRasterSources();
    });
    return true;
}

void Project::invalidateRasterSources()
{
    if (gridLoadGeneration_ == std::numeric_limits<quint64>::max()) gridLoadGenerationExhausted_ = true;
    else ++gridLoadGeneration_;
    cancelAllResultPackages();
    if (ioRetirementGroup_) ioRetirementGroup_->retireKind(QtThreadRetirementGroup::Kind::Grid);
    if (const auto raster = rasterRuntime_.toStrongRef(); raster && raster->isAdmissionOpen()) raster->invalidateSources();
    const quint64 generation = gridLoadGeneration_;
    QMetaObject::invokeMethod(this, [this, generation] {
        if (generation == gridLoadGeneration_) emit rasterSourcesInvalidated(generation);
    }, Qt::QueuedConnection);
}
