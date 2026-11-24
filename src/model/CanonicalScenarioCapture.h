#pragma once
// TASK-ONLY AUTHORING CAPTURE. Not provider/numerical readiness.
#include "CanonicalEnvelopeBudget.h"
#include "model/ProjectScenarioAdmission.h"
#include <memory>
class Project;

class CanonicalScenarioCapture final
{
public:
    static std::shared_ptr<const CanonicalScenarioCapture> capture(Project&,QString* error=nullptr);
    // Settlement seam: retains THIS accepted value, never recaptures Project.
    // Pure materialization/expected metadata only; no source/native admission.
    // Conversion/encoding may be16MiB; use the worker seam for large captures.
    static std::shared_ptr<const CanonicalScenarioCapture> fromAuthoring(
        const std::shared_ptr<const ProjectAuthoringCapture>&,QString* error=nullptr);
    QString classification()const{return QStringLiteral("AUTHORING_CAPTURE_ONLY");}
    const QString& captureId()const{return captureId_;}
    quint64 authoringRevision()const{return accepted_->revision();}
    const WorkspaceDocument& workspace()const{return accepted_->document();}
    const QByteArray& workspaceBytes()const{return workspaceBytes_;}
    const QByteArray& workspaceSha256()const{return workspaceSha256_;}
    const QJsonObject& canonicalConfiguration()const{return canonical_;}
    const QByteArray& canonicalBytes()const{return canonicalBytes_;}
    const QByteArray& canonicalSha256()const{return canonicalSha256_;}
    const QString& sourceProjectPath()const{return sourceProjectPath_;}
    // Pure integrity check, never a fresh source/provider validation.
    bool verifyIntegrity(QString* error=nullptr)const;
    // Captured object only. Existing CLI4MiB remains a separate final boundary.
    std::optional<CanonicalEnvelopeBytes> cliConfiguration(const QString& runId,
        const QString& ownedPackageDirectory,QString* error=nullptr)const;
private:
    CanonicalScenarioCapture()=default;
    static std::shared_ptr<const CanonicalScenarioCapture> build(
        const std::shared_ptr<const ProjectAuthoringCapture>&,const QString& sourceContext,QString* error);
    std::shared_ptr<const ProjectAuthoringCapture> accepted_; // Retains exact old backing.
    QString captureId_,sourceProjectPath_;
    QByteArray workspaceBytes_,workspaceSha256_,canonicalBytes_,canonicalSha256_;
    QJsonObject canonical_;
};
