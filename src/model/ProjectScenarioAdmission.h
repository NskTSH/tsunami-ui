#pragma once

#include "LoadControl.h"
#include "ProjectMountLease.h"
#include "WorkspaceDocument.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QThread>
#include <memory>

class Project;
class ProjectScenarioAdmission;
class VerifiedPreparedDomainRelation;

// Lightweight private source-retention evidence. Per-locator managed root
// indices are established on the worker; GUI reuse can only filter them.
class ProjectRetainedScenarioSources final
{
private:
    friend class Project;
    friend class ProjectScenarioAdmission;
    ProjectRetainedScenarioSources() = default;
    QString instanceId_, sourceProjectPath_;
    QStringList locators_;
    QVector<int> locatorRootIndices_; // -1 for ordinary external paths.
    QStringList roots_;
    ProjectMountLeaseSet leases_;
    QJsonObject sourceBindings_, sourceInterpretation_;
    QJsonValue rasterReferences_;
};

// Constructed only by Project's owner-thread value capture. The private identity
// and revision cannot be supplied by a document or a raw caller flag.
class ProjectAuthoringCapture final
{
public:
    const WorkspaceDocument& document() const { return document_; }
    quint64 revision() const { return revision_; }
private:
    friend class Project;
    friend class ProjectScenarioAdmission;
    ProjectAuthoringCapture() = default;
    QString instanceId_;
    quint64 revision_ = 0;
    Qt::HANDLE ownerThreadId_ = nullptr;
    QString sourceProjectPath_;
    WorkspaceDocument document_;
    QByteArray fingerprint_;
    ProjectMountLeaseSet sourceLifetime_;
    std::shared_ptr<const ProjectRetainedScenarioSources> retainedSources_;
};

// Immutable retention proof for this EXACT document/locator set. It proves
// managed-root lifetime admission, NOT fresh external bytes, source validation,
// terrain sampling, numeric preparation or provider capabilities.
class ProjectScenarioCandidate final
{
public:
    const WorkspaceDocument& document() const { return document_; }
    quint64 capturedRevision() const { return revision_; }
    bool terrainChanged() const { return terrainChanged_; }
    bool preparationInvalidated() const { return preparationInvalidated_; }
private:
    friend class Project;
    friend class ProjectScenarioAdmission;
    ProjectScenarioCandidate() = default;
    QString instanceId_;
    quint64 revision_ = 0;
    QString sourceProjectPath_;
    QByteArray baseFingerprint_;
    WorkspaceDocument document_;
    QByteArray candidateFingerprint_;
    QStringList locators_;
    std::shared_ptr<const ProjectRetainedScenarioSources> retainedSources_;
    bool terrainChanged_ = false;
    bool preparationInvalidated_ = false;
};

class ProjectScenarioAdmission final
{
public:
    // Worker ONLY: performs registered source retention after pure validation.
    // Existing ordinary external locators are expected bindings, not fresh
    // content proof; Check/Run/Repair still independently verify them.
    static std::shared_ptr<const ProjectScenarioCandidate> prepare(
        const std::shared_ptr<const ProjectAuthoringCapture>& capture,
        const std::optional<WorkspaceScenarioDraft>& scenario,
        const QVector<WorkspaceLayerData>& sourceUpdates,
        const ModelDraft& requestedModel,
        QString* error = nullptr, const LoadControl& control = {});

private:
    friend class Project;
    static bool locators(const WorkspaceDocument& document, QStringList& output, QString* error);
    static QByteArray fingerprint(const WorkspaceDocument& document, QString* error);
    static QByteArray terrainIdentity(const WorkspaceDocument& document);
    static std::shared_ptr<ProjectScenarioCandidate> build(
        const std::shared_ptr<const ProjectAuthoringCapture>& capture,
        const std::optional<WorkspaceScenarioDraft>& scenario,
        const QVector<WorkspaceLayerData>& sourceUpdates, const ModelDraft& model,
        QString* error, const std::shared_ptr<const VerifiedPreparedDomainRelation>& replacement = {});
    static std::shared_ptr<const ProjectScenarioCandidate> valuesOnly(
        const std::shared_ptr<const ProjectAuthoringCapture>& capture,
        const std::optional<WorkspaceScenarioDraft>& scenario, const ModelDraft& model,
        const std::shared_ptr<const ProjectRetainedScenarioSources>& retained,
        QString* error);
};
