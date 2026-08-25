#pragma once

#include <QList>
#include <QString>

class TerminalRunManifest;

struct TerminalResultDataset
{
    QString id;
    QString artifactId;
    QString datasetType;
    quint64 timestep = 0;
    double timeSeconds = 0.0;
    quint64 rows = 0;
    quint64 columns = 0;
    QString orientation;
    QString dtype;
    QString units;
    QString horizontalCrs;
    QString verticalDatum;
    QString sha256;
};

class TerminalResultIndex
{
public:
    static constexpr int SchemaVersion = 1;
    static constexpr qint64 MaximumDocumentBytes = 4LL * 1024LL * 1024LL;

    static TerminalResultIndex load(const TerminalRunManifest& manifest);

    bool isValid() const { return error_.isEmpty(); }
    QString error() const { return error_; }
    QString runId() const { return runId_; }
    QList<TerminalResultDataset> datasets() const { return datasets_; }

private:
    QString runId_;
    QList<TerminalResultDataset> datasets_;
    QString error_;
};
