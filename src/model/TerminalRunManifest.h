#pragma once

#include "VersionedDocumentAdmission.h"

#include <QList>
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
                                        ManifestVerification::VerifyArtifacts);

    bool isValid() const { return error_.isEmpty(); }
    VersionedDocumentAdmission admission() const { return admission_; }
    bool succeeded() const;
    QString error() const { return error_; }
    QString runId() const { return runId_; }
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
