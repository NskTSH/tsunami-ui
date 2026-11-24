#pragma once

#include "VersionedDocumentAdmission.h"
#include "LoadControl.h"

#include <QList>
#include <QJsonObject>
#include <QString>

struct TerminalArtifact
{
    QString id;
    QString relativePath;
    QString mediaType;
    QString sha256;
    QList<quint64> shape;
    QString dtype;
    qint64 sizeBytes = 0;
    bool required = false;
};

enum class ManifestVerification { ContractOnly, VerifyArtifacts };

class TerminalRunManifest
{
public:
    static constexpr int SchemaVersion = 1;
    static constexpr qint64 MaximumDocumentBytes = 4LL * 1024LL * 1024LL;

    static TerminalRunManifest load(const QString& packageDirectory,
                                    const QString& expectedRunId,
                                    ManifestVerification verification =
                                        ManifestVerification::VerifyArtifacts,
                                    const LoadControl& control = {});

    bool isValid() const { return error_.isEmpty(); }
    VersionedDocumentAdmission admission() const { return admission_; }
    bool succeeded() const;
    QString error() const { return error_; }
    QString runId() const { return runId_; }
    // Digest of the exact bounded document bytes parsed by this admission.
    QString manifestSha256() const { return manifestSha256_; }
    QJsonObject effectiveConfig() const { return effectiveConfig_; }
    QString status() const { return status_; }
    QString code() const { return code_; }
    QString message() const { return message_; }
    int exitCode() const { return exitCode_; }
    bool artifactsVerified() const { return artifactsVerified_; }
    const QList<TerminalArtifact>& artifacts() const { return artifacts_; }
    QString artifactPath(const QString& id) const;

private:
    QString packageDirectory_;
    QString runId_;
    QString manifestSha256_;
    QJsonObject effectiveConfig_;
    QString status_;
    QString code_;
    QString message_;
    int exitCode_ = -1;
    QList<TerminalArtifact> artifacts_;
    bool artifactsVerified_ = false;
    VersionedDocumentAdmission admission_ =
        VersionedDocumentAdmission::Corrupt;
    QString error_;
};
