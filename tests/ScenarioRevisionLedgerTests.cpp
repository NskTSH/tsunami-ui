// AUTHORED CANDIDATE ONLY. No worker/native/test execution in this stage.
#include "model/CanonicalScenarioExport.h"
#include "ScenarioCaptureFixtures_p.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>
#include <future>
#include <chrono>
#include <type_traits>

static_assert(!std::is_default_constructible_v<CanonicalScenarioCapture>);
static_assert(!std::is_default_constructible_v<ScenarioDiskRevision>);
static_assert(!std::is_default_constructible_v<ScenarioExportTicket>);
static_assert(!std::is_default_constructible_v<ScenarioExportReceipt>);
using namespace ScenarioCaptureFixtures;
namespace {
std::shared_ptr<const ScenarioDiskRevision> Observe(const QString& path,QString& error,QByteArray* bytes=nullptr)
{return std::async(std::launch::async,[&]{return CanonicalScenarioExport::observeDestination(path,&error,{},bytes);}).get();}
std::shared_ptr<const ScenarioExportReceipt> Publish(const std::shared_ptr<const ScenarioExportTicket>& ticket,QString& error,const LoadControl& control={})
{return std::async(std::launch::async,[&]{return CanonicalScenarioExport::publish(ticket,&error,control);}).get();}
bool Setup(Project& project,const QString& root,QString& error)
{const auto path=QDir(root).filePath("terrain.asc");Edit edit;return Write(path,Terrain())&&Make(path,edit,&error)&&Apply(project,edit,error)&&Value(project,.1,&error);}
}
class ScenarioRevisionLedgerTests final:public QObject
{
    Q_OBJECT
private slots:
    void capturedBPublicationCannotAdoptCurrentProject_data();
    void capturedBPublicationCannotAdoptCurrentProject();
    void immutableCaptureSurvivesEditsAndClassifiesOnlyAuthoring();
    void coordinatorCaptureIsUsedWithoutRecapture();
    void externalRevisionConflictDoesNotAuthorizeOverwrite();
    void changedBeforeCommitRefusesAndKeepsExternalBytes();
    void changedAfterCommitIsUncertainNotClean();
    void cancellationAndReceiptReplayAreOneShot();
    void wrongLedgerCannotConsumeReceipt();
    void ownerNeverDoesDiskIoAndWorkerNeverPublishesLedger();
    void exactImportBytesAndRevisionArePaired();
    void destinationStringsNeverCaseOrUnicodeFold();
    void violatedCaptureCannotPublish();
    void cooperativeDestinationDirectorySerialization();
    void capturedBackingSurvivesProjectDestruction();
    void growingDestinationHashNeverChasesMovingEof();
};
void ScenarioRevisionLedgerTests::capturedBPublicationCannotAdoptCurrentProject_data()
{QTest::addColumn<bool>("undoToA");QTest::newRow("current-C")<<false;QTest::newRow("Undo-A")<<true;}
void ScenarioRevisionLedgerTests::capturedBPublicationCannotAdoptCurrentProject()
{
    QFETCH(bool,undoToA);QTemporaryDir temporary;QVERIFY(temporary.isValid());Project project;QString error;QVERIFY2(Setup(project,temporary.path(),error),qPrintable(error));
    const auto destination=temporary.filePath("scenario.json");ScenarioRevisionLedger ledger;const auto observed=Observe(destination,error);QVERIFY2(observed,qPrintable(error));QVERIFY(ledger.admitInitialObservation(observed,&error));
    const auto a=CanonicalScenarioCapture::capture(project,&error);QVERIFY(a);const auto first=ledger.beginExport(a,destination,&error);QVERIFY(first);const auto savedA=Publish(first,error);QVERIFY2(savedA,qPrintable(error));QCOMPARE(savedA->outcome(),ScenarioExportOutcome::Published);QVERIFY(ledger.complete(savedA,&error));
    QVERIFY(Value(project,.2,&error));const auto b=CanonicalScenarioCapture::capture(project,&error);QVERIFY(b);const auto ticketB=ledger.beginExport(b,destination,&error);QVERIFY(ticketB);
    QVERIFY(Value(project,.3,&error));if(undoToA){QVERIFY(project.undo());QVERIFY(project.undo());}
    const auto acceptedBefore=project.document().encode();const auto revisionBefore=project.authoringRevision();const bool dirtyBefore=project.isDirty();QVERIFY(dirtyBefore);QVERIFY(revisionBefore!=b->authoringRevision());
    const auto savedB=Publish(ticketB,error);QVERIFY2(savedB,qPrintable(error));QCOMPARE(savedB->outcome(),ScenarioExportOutcome::Published);QVERIFY(ledger.complete(savedB,&error));
    QCOMPARE(project.document().encode(),acceptedBefore);QCOMPARE(project.authoringRevision(),revisionBefore);QCOMPARE(project.isDirty(),dirtyBefore);
    const auto publication=ledger.lastPublication(destination);QVERIFY(publication);QCOMPARE(publication->captureId,b->captureId());QCOMPARE(publication->workspaceSha256,b->workspaceSha256());QCOMPARE(publication->revision->sha256(),Sha(Read(destination)));
    QCOMPARE(QJsonDocument::fromJson(Read(destination)).object().value("safety").toObject().value("max_cfl").toDouble(),.2);
    // The next export uses exact disk B, even when current accepted values are A.
    const auto current=CanonicalScenarioCapture::capture(project,&error);QVERIFY(current);const auto next=ledger.beginExport(current,destination,&error);QVERIFY(next);const auto savedCurrent=Publish(next,error);QVERIFY2(savedCurrent,qPrintable(error));QCOMPARE(savedCurrent->outcome(),ScenarioExportOutcome::Published);QVERIFY(ledger.complete(savedCurrent,&error));QCOMPARE(project.document().encode(),acceptedBefore);QCOMPARE(project.isDirty(),dirtyBefore);
}
void ScenarioRevisionLedgerTests::immutableCaptureSurvivesEditsAndClassifiesOnlyAuthoring()
{
    QTemporaryDir temporary;Project project;QString error;QVERIFY(Setup(project,temporary.path(),error));const auto capture=CanonicalScenarioCapture::capture(project,&error);QVERIFY(capture);const auto bytes=capture->canonicalBytes(),workspace=capture->workspaceBytes();
    QVERIFY(Value(project,.3,&error));QCOMPARE(capture->classification(),QStringLiteral("AUTHORING_CAPTURE_ONLY"));QCOMPARE(capture->canonicalBytes(),bytes);QCOMPARE(capture->workspaceBytes(),workspace);QVERIFY(capture->verifyIntegrity(&error));
    const auto cli=capture->cliConfiguration("captured-run",temporary.filePath("result"),&error);QVERIFY2(cli,qPrintable(error));const auto decoded=QJsonDocument::fromJson(cli->bytes()).object();QCOMPARE(decoded.value("safety").toObject().value("max_cfl").toDouble(),.1);QCOMPARE(decoded.value("unexposed_fixture"),capture->canonicalConfiguration().value("unexposed_fixture"));QCOMPARE(capture->canonicalBytes(),bytes);
}
void ScenarioRevisionLedgerTests::coordinatorCaptureIsUsedWithoutRecapture()
{
    QTemporaryDir temporary;Project project;QString error;QVERIFY(Setup(project,temporary.path(),error));const auto accepted=project.captureScenarioEdit(&error);QVERIFY(accepted);const auto capturedRevision=accepted->revision();QVERIFY(Value(project,.4,&error));
    const auto converted=std::async(std::launch::async,[&]{return CanonicalScenarioCapture::fromAuthoring(accepted,&error);}).get();QVERIFY2(converted,qPrintable(error));QCOMPARE(converted->authoringRevision(),capturedRevision);QVERIFY(project.authoringRevision()!=capturedRevision);QCOMPARE(converted->canonicalConfiguration().value("safety").toObject().value("max_cfl").toDouble(),.1);
}
void ScenarioRevisionLedgerTests::externalRevisionConflictDoesNotAuthorizeOverwrite()
{
    QTemporaryDir temporary;Project project;QString error;QVERIFY(Setup(project,temporary.path(),error));const auto destination=temporary.filePath("scenario.json");QVERIFY(Write(destination,"old-disk"));ScenarioRevisionLedger ledger;const auto old=Observe(destination,error);QVERIFY(old);QVERIFY(ledger.admitInitialObservation(old));const auto capture=CanonicalScenarioCapture::capture(project);const auto ticket=ledger.beginExport(capture,destination);QVERIFY(ticket);QVERIFY(Write(destination,"external-new"));
    const auto before=project.document().encode();const auto receipt=Publish(ticket,error);QVERIFY(receipt);QCOMPARE(receipt->outcome(),ScenarioExportOutcome::Conflict);QVERIFY(ledger.complete(receipt));QCOMPARE(Read(destination),QByteArray("external-new"));QVERIFY(ledger.requiresRefresh(destination));QVERIFY(!ledger.lastPublication(destination));QCOMPARE(project.document().encode(),before);QVERIFY(!ledger.beginExport(capture,destination));
    const auto actual=Observe(destination,error);QVERIFY(actual);QVERIFY(!ledger.admitInitialObservation(actual));QVERIFY(ledger.acknowledgeExternalObservation(actual,old,&error));QVERIFY(!ledger.requiresRefresh(destination));
}
void ScenarioRevisionLedgerTests::changedBeforeCommitRefusesAndKeepsExternalBytes()
{
    QTemporaryDir temporary;Project project;QString error;QVERIFY(Setup(project,temporary.path(),error));const auto destination=temporary.filePath("scenario.json");QVERIFY(Write(destination,"baseline"));ScenarioRevisionLedger ledger;QVERIFY(ledger.admitInitialObservation(Observe(destination,error)));const auto ticket=ledger.beginExport(CanonicalScenarioCapture::capture(project),destination);QVERIFY(ticket);
    LoadControl mutation;mutation.progress=[&](const LoadProgress& p){if(p.phase=="canonical_export_before_commit")Write(destination,"external-at-barrier");};const auto receipt=Publish(ticket,error,mutation);QVERIFY(receipt);QCOMPARE(receipt->outcome(),ScenarioExportOutcome::Conflict);QVERIFY(ledger.complete(receipt));QCOMPARE(Read(destination),QByteArray("external-at-barrier"));QVERIFY(ledger.requiresRefresh(destination));
}
void ScenarioRevisionLedgerTests::changedAfterCommitIsUncertainNotClean()
{
    QTemporaryDir temporary;Project project;QString error;QVERIFY(Setup(project,temporary.path(),error));const auto destination=temporary.filePath("scenario.json");ScenarioRevisionLedger ledger;QVERIFY(ledger.admitInitialObservation(Observe(destination,error)));const auto ticket=ledger.beginExport(CanonicalScenarioCapture::capture(project),destination);QVERIFY(ticket);const auto before=project.document().encode();const auto dirty=project.isDirty();
    LoadControl mutation;mutation.progress=[&](const LoadProgress& p){if(p.phase=="canonical_export_after_commit_attempt")Write(destination,"external-after-attempt");};const auto receipt=Publish(ticket,error,mutation);QVERIFY(receipt);QCOMPARE(receipt->outcome(),ScenarioExportOutcome::PublicationUncertain);QVERIFY(ledger.complete(receipt));QVERIFY(ledger.requiresRefresh(destination));QVERIFY(!ledger.lastPublication(destination));QCOMPARE(Read(destination),QByteArray("external-after-attempt"));QCOMPARE(project.document().encode(),before);QCOMPARE(project.isDirty(),dirty);
}
void ScenarioRevisionLedgerTests::cancellationAndReceiptReplayAreOneShot()
{
    QTemporaryDir temporary;Project project;QString error;QVERIFY(Setup(project,temporary.path(),error));const auto destination=temporary.filePath("scenario.json");ScenarioRevisionLedger ledger;QVERIFY(ledger.admitInitialObservation(Observe(destination,error)));const auto capture=CanonicalScenarioCapture::capture(project);const auto ticket=ledger.beginExport(capture,destination);QVERIFY(ticket);QVERIFY(!ledger.beginExport(capture,temporary.filePath("other.json")));
    const auto cancelled=CanonicalScenarioExport::cancelBeforeStart(ticket,&error);QVERIFY(cancelled);QVERIFY(!Publish(ticket,error));QVERIFY(ledger.complete(cancelled));QVERIFY(!ledger.complete(cancelled));QVERIFY(!ledger.hasPendingExport());QVERIFY(!QFileInfo::exists(destination));
    const auto second=ledger.beginExport(capture,destination);QVERIFY(second);LoadControl control;control.cancelled=[](){return true;};const auto receipt=Publish(second,error,control);QVERIFY(receipt);QCOMPARE(receipt->outcome(),ScenarioExportOutcome::Cancelled);QVERIFY(ledger.complete(receipt));QVERIFY(!QFileInfo::exists(destination));
}
void ScenarioRevisionLedgerTests::wrongLedgerCannotConsumeReceipt()
{
    QTemporaryDir temporary;Project project;QString error;QVERIFY(Setup(project,temporary.path(),error));const auto destination=temporary.filePath("scenario.json");ScenarioRevisionLedger first,second;const auto observed=Observe(destination,error);QVERIFY(first.admitInitialObservation(observed));QVERIFY(second.admitInitialObservation(observed));const auto capture=CanonicalScenarioCapture::capture(project);const auto a=first.beginExport(capture,destination),b=second.beginExport(capture,destination);QVERIFY(a);QVERIFY(b);const auto cancelled=CanonicalScenarioExport::cancelBeforeStart(a);QVERIFY(cancelled);QVERIFY(!second.complete(cancelled));QVERIFY(second.hasPendingExport());QVERIFY(first.complete(cancelled));QVERIFY(second.complete(CanonicalScenarioExport::cancelBeforeStart(b)));
}
void ScenarioRevisionLedgerTests::ownerNeverDoesDiskIoAndWorkerNeverPublishesLedger()
{
    QTemporaryDir temporary;QString error;QVERIFY(!CanonicalScenarioExport::observeDestination(temporary.filePath("never.json"),&error));QVERIFY(error.contains("worker"));ScenarioRevisionLedger ledger;
    const auto observation=Observe(temporary.filePath("never.json"),error);QVERIFY(observation);const auto wrong=std::async(std::launch::async,[&]{return ledger.admitInitialObservation(observation,&error);}).get();QVERIFY(!wrong);QVERIFY(error.contains("owner"));QVERIFY(ledger.admitInitialObservation(observation));
}
void ScenarioRevisionLedgerTests::exactImportBytesAndRevisionArePaired()
{
    QTemporaryDir temporary;const auto path=temporary.filePath("import.json");QVERIFY(Write(path,"captured-import-B"));QString error;QByteArray raw;const auto observation=Observe(path,error,&raw);QVERIFY(observation);QCOMPARE(raw,QByteArray("captured-import-B"));QCOMPARE(observation->sha256(),Sha(raw));QCOMPARE(observation->size(),static_cast<quint64>(raw.size()));QVERIFY(Write(path,"later-external-C"));QCOMPARE(observation->sha256(),Sha(raw));QVERIFY(observation->sha256()!=Sha(Read(path)));
}
void ScenarioRevisionLedgerTests::destinationStringsNeverCaseOrUnicodeFold()
{
    QTemporaryDir temporary;const auto upper=temporary.filePath("Case.json"),lower=temporary.filePath("case.json");QVERIFY(ScenarioRevisionLedger::normalizedDestination(upper)!=ScenarioRevisionLedger::normalizedDestination(lower));
    const auto sharp=temporary.filePath(QString::fromUtf8("Straße.json")),fold=temporary.filePath("STRASSE.json");QVERIFY(ScenarioRevisionLedger::normalizedDestination(sharp)!=ScenarioRevisionLedger::normalizedDestination(fold));
    QVERIFY(ScenarioRevisionLedger::normalizedDestination("relative.json").isEmpty());
}
void ScenarioRevisionLedgerTests::violatedCaptureCannotPublish()
{
    QTemporaryDir temporary;Project project;QString error;QVERIFY(Setup(project,temporary.path(),error));const auto destination=temporary.filePath("scenario.json");ScenarioRevisionLedger ledger;QVERIFY(ledger.admitInitialObservation(Observe(destination,error)));const auto capture=CanonicalScenarioCapture::capture(project);const auto ticket=ledger.beginExport(capture,destination);QVERIFY(ticket);
    const_cast<QJsonObject&>(capture->canonicalConfiguration()).insert("broken_immutable_contract",true);const auto receipt=Publish(ticket,error);QVERIFY(receipt);QCOMPARE(receipt->outcome(),ScenarioExportOutcome::Failed);QVERIFY(ledger.complete(receipt));QVERIFY(!QFileInfo::exists(destination));
}
void ScenarioRevisionLedgerTests::cooperativeDestinationDirectorySerialization()
{
    QTemporaryDir temporary;Project project;QString error;QVERIFY(Setup(project,temporary.path(),error));const auto a=temporary.filePath("Case.json"),b=temporary.filePath("case.json");ScenarioRevisionLedger first,second;QVERIFY(first.admitInitialObservation(Observe(a,error)));QVERIFY(second.admitInitialObservation(Observe(b,error)));const auto capture=CanonicalScenarioCapture::capture(project);const auto ticketA=first.beginExport(capture,a),ticketB=second.beginExport(capture,b);QVERIFY(ticketA);QVERIFY(ticketB);
    std::promise<void> entered,release;auto enteredFuture=entered.get_future();auto releaseFuture=release.get_future().share();
    LoadControl hold;hold.progress=[&](const LoadProgress& progress){if(progress.phase=="canonical_export_before_commit"){entered.set_value();releaseFuture.wait_for(std::chrono::seconds(5));}};
    QString firstError;auto work=std::async(std::launch::async,[&]{return CanonicalScenarioExport::publish(ticketA,&firstError,hold);});
    const auto enteredState=enteredFuture.wait_for(std::chrono::seconds(5));
    const auto competing=enteredState==std::future_status::ready?Publish(ticketB,error):std::shared_ptr<const ScenarioExportReceipt>{};release.set_value();const auto completed=work.get();
    QCOMPARE(enteredState,std::future_status::ready);QVERIFY2(competing,qPrintable(error));QCOMPARE(competing->outcome(),ScenarioExportOutcome::Failed);QVERIFY(competing->error().contains("owns this destination directory"));QVERIFY(second.complete(competing));QVERIFY2(completed,qPrintable(firstError));QCOMPARE(completed->outcome(),ScenarioExportOutcome::Published);QVERIFY(first.complete(completed));
}
void ScenarioRevisionLedgerTests::capturedBackingSurvivesProjectDestruction()
{
    QTemporaryDir temporary;QString error;ProjectMountLease lease;QString source;
    const auto created=std::async(std::launch::async,[&]{if(!ProjectMountStore::beginPrivate(temporary.filePath("cache"),QString(64,QLatin1Char('a')),123,4096,"hdf5",lease,&error))return false;source=QDir(lease->rootDirectory()).filePath("terrain.asc");return Write(source,Terrain())&&ProjectMountStore::publishVerified(lease,&error);}).get();QVERIFY2(created,qPrintable(error));
    std::shared_ptr<const CanonicalScenarioCapture> captured;
    {Project project;Edit edit;QVERIFY(Make(source,edit,&error));QVERIFY(Apply(project,edit,error));captured=CanonicalScenarioCapture::capture(project,&error);QVERIFY2(captured,qPrintable(error));}
    lease.reset();QVERIFY(QFileInfo::exists(source));const auto destination=temporary.filePath("external.json");ScenarioRevisionLedger ledger;QVERIFY(ledger.admitInitialObservation(Observe(destination,error)));const auto ticket=ledger.beginExport(captured,destination);QVERIFY(ticket);const auto publication=Publish(ticket,error);QVERIFY2(publication,qPrintable(error));QCOMPARE(publication->outcome(),ScenarioExportOutcome::Published);QVERIFY(ledger.complete(publication));
    const auto exported=QJsonDocument::fromJson(Read(destination)).object();const auto exportedPath=exported.value("inputs").toArray()[0].toObject().value("path").toString();QVERIFY(exportedPath!=source);QVERIFY(QFileInfo::exists(exportedPath));QCOMPARE(Read(exportedPath),Terrain());
}
void ScenarioRevisionLedgerTests::growingDestinationHashNeverChasesMovingEof()
{
    QTemporaryDir temporary;const auto path=temporary.filePath("growing.json");const QByteArray initial(2*LoadIo::ChunkBytes+17,'b');QVERIFY(Write(path,initial));QString error;ScenarioRevisionLedger ledger;const auto prior=Observe(path,error);QVERIFY(prior);QVERIFY(ledger.admitInitialObservation(prior));
    int callbacks=0;quint64 maximumObservedRead=0;bool appendSucceeded=true;LoadControl growth;
    growth.progress=[&](const LoadProgress& progress){if(progress.phase!="canonical_export_revision")return;++callbacks;maximumObservedRead=qMax(maximumObservedRead,progress.bytesCompleted);QFile file(path);appendSucceeded=appendSucceeded&&file.open(QIODevice::WriteOnly|QIODevice::Append)&&file.write(QByteArray(LoadIo::ChunkBytes,'g'))==LoadIo::ChunkBytes;};
    const auto observed=std::async(std::launch::async,[&]{return CanonicalScenarioExport::observeDestination(path,&error,growth);}).get();
    QVERIFY(!observed);QVERIFY(appendSucceeded);QVERIFY(error.contains("grew"));QCOMPARE(callbacks,3);QCOMPARE(maximumObservedRead,static_cast<quint64>(initial.size()));QVERIFY(QFileInfo(path).size()>initial.size());QCOMPARE(ledger.baseline(path)->sha256(),prior->sha256());QVERIFY(!ledger.hasPendingExport());QVERIFY(!ledger.lastPublication(path));
}
int main(int argc,char** argv)
{
    QCoreApplication app(argc,argv);const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);QCoreApplication::setOrganizationName("NskTSH-ScenarioCapture-"+id);QCoreApplication::setApplicationName("Ledger-"+id);QStandardPaths::setTestModeEnabled(true);QSettings::setDefaultFormat(QSettings::IniFormat);QTemporaryDir settings;QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());ScenarioRevisionLedgerTests test;return QTest::qExec(&test,argc,argv);
}
#include "ScenarioRevisionLedgerTests.moc"
