#include "ScenarioRevisionLedger.h"
#include "model/WorkspaceScenarioJson_p.h"
#include <QDir>
#include <QUuid>
#include <limits>

namespace {
bool Fail(QString* e,const QString& message){if(e)*e=message;return false;}
bool Same(const ScenarioDiskRevision& a,const ScenarioDiskRevision& b){return a.path()==b.path()&&a.exists()==b.exists()&&a.size()==b.size()&&a.sha256()==b.sha256();}
}
ScenarioRevisionLedger::ScenarioRevisionLedger():ownerThreadId_(QThread::currentThreadId()),ledgerId_(QUuid::createUuid().toString(QUuid::WithoutBraces)){}
bool ScenarioRevisionLedger::owner(QString* e)const{return QThread::currentThreadId()==ownerThreadId_||Fail(e,"Scenario disk ledger requires its owner thread.");}
QString ScenarioRevisionLedger::normalizedDestination(const QString& path,QString* e)
{if(!WorkspaceScenarioJson::Text(path,4096,false)||!QDir::isAbsolutePath(path)){Fail(e,"Canonical destination must be explicit absolute bounded text.");return{};}return QDir::cleanPath(QDir::fromNativeSeparators(path));}
bool ScenarioRevisionLedger::admitInitialObservation(const std::shared_ptr<const ScenarioDiskRevision>& revision,QString* e)
{
    if(e)e->clear();if(!owner(e))return false;if(!revision)return Fail(e,"A private worker disk observation is required.");
    const auto key=normalizedDestination(revision->path(),e);if(key.isEmpty()||key!=revision->path())return false;
    if(pending_)return Fail(e,"An export is already pending; disk baseline cannot be changed.");
    const auto found=entries_.constFind(key);if(found!=entries_.constEnd())return Same(*found->baseline,*revision)&&!found->requiresRefresh?true:Fail(e,"External disk revision differs; explicit repair/reopen or another destination is required.");
    if(entries_.size()>=1024)return Fail(e,"Runtime scenario ledger exceeds1024 destinations.");
    Entry entry;entry.baseline=revision;entries_.insert(key,entry);return true;
}
bool ScenarioRevisionLedger::acknowledgeExternalObservation(const std::shared_ptr<const ScenarioDiskRevision>& observed,const std::shared_ptr<const ScenarioDiskRevision>& prior,QString* e)
{
    if(e)e->clear();if(!owner(e))return false;if(!observed||!prior||pending_)return Fail(e,"Explicit baseline repair requires owner evidence and no pending export.");
    const auto key=normalizedDestination(observed->path(),e);auto entry=entries_.find(key);
    if(key.isEmpty()||entry==entries_.end()||!entry->requiresRefresh||!Same(*entry->baseline,*prior))return Fail(e,"Baseline repair decision is stale or not required.");
    entry->baseline=observed;entry->requiresRefresh=false;return true;
}
std::shared_ptr<const ScenarioExportTicket> ScenarioRevisionLedger::beginExport(const std::shared_ptr<const CanonicalScenarioCapture>& capture,const QString& path,QString* e)
{
    if(e)e->clear();if(!owner(e))return{};if(!capture||capture->captureId().isEmpty()){Fail(e,"An immutable authoring capture is required.");return{};}
    // No multi-MiB re-encoding on the owner. Private capture construction and
    // immutable intent are retained here; the worker verifies full integrity
    // before any publication and rejects a violated value contract.
    if(pending_){Fail(e,"One canonical export is already pending for this runtime ledger.");return{};}
    const auto key=normalizedDestination(path,e);if(key.isEmpty())return{};const auto entry=entries_.constFind(key);
    if(entry==entries_.constEnd()||entry->requiresRefresh){Fail(e,"Destination needs a worker-observed baseline before export.");return{};}
    if(sequence_==std::numeric_limits<quint64>::max()){Fail(e,"Scenario export sequence exhausted.");return{};}
    auto ticket=std::shared_ptr<ScenarioExportTicket>(new ScenarioExportTicket);ticket->ledgerId_=ledgerId_;ticket->operationId_=QUuid::createUuid().toString(QUuid::WithoutBraces);ticket->sequence_=++sequence_;ticket->destination_=key;ticket->ownerThreadId_=ownerThreadId_;ticket->capture_=capture;ticket->expected_=entry->baseline;pending_=ticket;return ticket;
}
bool ScenarioRevisionLedger::complete(const std::shared_ptr<const ScenarioExportReceipt>& receipt,QString* e)
{
    if(e)e->clear();if(!owner(e))return false;if(!receipt||!pending_)return Fail(e,"No matching pending export receipt.");
    if(receipt->ledgerId_!=ledgerId_||receipt->operationId_!=pending_->operationId_||receipt->sequence_!=pending_->sequence_||receipt->destination_!=pending_->destination_||receipt->captureId_!=pending_->capture_->captureId())return Fail(e,"Export receipt belongs to another operation/ledger/capture.");
    auto entry=entries_.find(receipt->destination_);if(entry==entries_.end())return Fail(e,"Export destination baseline disappeared.");
    if(receipt->outcome_==ScenarioExportOutcome::Published){
        if(!receipt->written_||!receipt->written_->exists()||receipt->written_->path()!=receipt->destination_)return Fail(e,"Published receipt lacks its exact worker-written revision.");
        entry->baseline=receipt->written_;entry->last=ScenarioLastPublication{receipt->written_,receipt->captureId_,receipt->authoringRevision_,receipt->workspaceSha256_,receipt->canonicalSha256_};entry->requiresRefresh=false;
    }else if(receipt->outcome_==ScenarioExportOutcome::Conflict||receipt->outcome_==ScenarioExportOutcome::PublicationUncertain)entry->requiresRefresh=true;
    pending_.reset();return true; // No Project access, adoption, Undo or clean action.
}
std::optional<ScenarioLastPublication> ScenarioRevisionLedger::lastPublication(const QString& path)const
{if(!owner(nullptr))return{};const auto i=entries_.constFind(normalizedDestination(path));return i==entries_.constEnd()?std::optional<ScenarioLastPublication>{}:i->last;}
std::shared_ptr<const ScenarioDiskRevision> ScenarioRevisionLedger::baseline(const QString& path)const
{if(!owner(nullptr))return{};const auto i=entries_.constFind(normalizedDestination(path));return i==entries_.constEnd()?std::shared_ptr<const ScenarioDiskRevision>{}:i->baseline;}
bool ScenarioRevisionLedger::requiresRefresh(const QString& path)const
{if(!owner(nullptr))return true;const auto i=entries_.constFind(normalizedDestination(path));return i==entries_.constEnd()||i->requiresRefresh;}
