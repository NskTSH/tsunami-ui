#pragma once
// TASK-ONLY CORE CANDIDATE. NOT COMPILED / NOT EXECUTED.
#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <optional>

enum class CanonicalEnvelopeKind { AuthoringExport, DllJobRequest, QueueRequest, HostRequest, CliConfiguration, SolverSettings };
class CanonicalEnvelopeBytes final
{
public:
    CanonicalEnvelopeBytes(const CanonicalEnvelopeBytes&)=default;
    CanonicalEnvelopeBytes(CanonicalEnvelopeBytes&&)=default;
    CanonicalEnvelopeBytes& operator=(const CanonicalEnvelopeBytes&)=default;
    CanonicalEnvelopeBytes& operator=(CanonicalEnvelopeBytes&&)=default;
    const QByteArray& bytes()const{return bytes_;}
    CanonicalEnvelopeKind kind()const{return kind_;}
    QByteArray sha256()const;
private:
    friend class CanonicalEnvelopeBudget;
    CanonicalEnvelopeBytes()=default;
    QByteArray bytes_;
    CanonicalEnvelopeKind kind_=CanonicalEnvelopeKind::AuthoringExport;
};
class CanonicalEnvelopeBudget final
{
public:
    static qsizetype maximum(CanonicalEnvelopeKind);
    // FINAL envelope object, not a fragment. No schema or numerical-readiness
    // authority is granted. Unknown fields are counted and preserved exactly.
    static std::optional<CanonicalEnvelopeBytes> encode(CanonicalEnvelopeKind,
        const QJsonObject& completeEnvelope,QString* error=nullptr);
    static bool admitFinalBytes(CanonicalEnvelopeKind,const QByteArray&,QString* error=nullptr);
};
