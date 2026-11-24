#include "CanonicalScenarioCapture.h"
#include "CanonicalScenarioPaths_p.h"
#include "model/Project.h"
#include "model/ScenarioDocument.h"
#include "model/WorkspaceScenarioJson_p.h"
#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QRegularExpression>
#include <QThread>
#include <QUuid>

namespace {
QByteArray Sha(const QByteArray& bytes){return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();}
bool Fail(QString* e,const QString& message){if(e)*e=message;return false;}

}
std::shared_ptr<const CanonicalScenarioCapture> CanonicalScenarioCapture::capture(Project& project,QString* e)
{
    if(e)e->clear();
    if(QThread::currentThread()!=project.thread()){Fail(e,"Canonical authoring capture requires the Project owner thread.");return{};}
    return build(project.captureScenarioEdit(e),project.projectFilePath(),e);
}
std::shared_ptr<const CanonicalScenarioCapture> CanonicalScenarioCapture::fromAuthoring(const std::shared_ptr<const ProjectAuthoringCapture>& accepted,QString* e)
{if(e)e->clear();return build(accepted,{},e);}
std::shared_ptr<const CanonicalScenarioCapture> CanonicalScenarioCapture::build(const std::shared_ptr<const ProjectAuthoringCapture>& accepted,const QString& sourceContext,QString* e)
{
    if(!accepted||!accepted->revision()){Fail(e,"A private accepted Project authoring capture is required.");return{};}
    const auto reject=[&](const QString& message)->std::shared_ptr<const CanonicalScenarioCapture>{Fail(e,message);return{};};
    const auto& document=accepted->document();const auto& scenario=document.scenarioDraft();
    if(!scenario)return reject("A shared scenario draft is required; an external canonicalConfigPath is not another authority.");
    QVector<WorkspaceScenarioAsset> assets;
    for(const auto& layer:document.layers())if(layer.rasterSource)assets.append({layer.id,layer.sourcePath,*layer.rasterSource});
    QJsonObject canonical;if(!scenario->materialize(assets,canonical,e)||!CanonicalScenarioPaths::resolved(canonical,e))return{};
    const auto validation=ScenarioDocument::validateStructure(canonical);if(!validation.isEmpty())return reject(validation);
    const auto encoded=CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::AuthoringExport,canonical,e);if(!encoded)return{};
    auto result=std::shared_ptr<CanonicalScenarioCapture>(new CanonicalScenarioCapture);
    result->accepted_=accepted;result->captureId_=QUuid::createUuid().toString(QUuid::WithoutBraces);result->sourceProjectPath_=sourceContext;
    result->workspaceBytes_=document.encode(e);if(result->workspaceBytes_.isEmpty())return{};
    result->workspaceSha256_=Sha(result->workspaceBytes_);result->canonical_=canonical;result->canonicalBytes_=encoded->bytes();result->canonicalSha256_=encoded->sha256();
    return result;
}
bool CanonicalScenarioCapture::verifyIntegrity(QString* e)const
{
    if(!accepted_||!accepted_->revision()||captureId_.isEmpty()||workspaceBytes_.isEmpty()||Sha(workspaceBytes_)!=workspaceSha256_||accepted_->document().encode(e)!=workspaceBytes_)return Fail(e,"Immutable accepted workspace capture changed.");
    const auto encoded=CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::AuthoringExport,canonical_,e);
    return(encoded&&encoded->bytes()==canonicalBytes_&&encoded->sha256()==canonicalSha256_)||Fail(e,"Immutable canonical authoring capture changed.");
}
std::optional<CanonicalEnvelopeBytes> CanonicalScenarioCapture::cliConfiguration(const QString& runId,const QString& package,QString* e)const
{
    static const QRegularExpression id(QStringLiteral("\\A[a-z0-9][a-z0-9._-]{0,47}\\z"));
    if(!verifyIntegrity(e))return{};
    if(!id.match(runId).hasMatch()||!WorkspaceScenarioJson::Text(package,4096,false)||!QDir::isAbsolutePath(package)){Fail(e,"CLI capture requires the existing bounded run identity and absolute owned destination.");return{};}
    auto config=canonical_;auto output=config.value("output").toObject();output.insert("run_id",runId);output.insert("directory",package);config.insert("output",output);
    return CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::CliConfiguration,config,e);
}
