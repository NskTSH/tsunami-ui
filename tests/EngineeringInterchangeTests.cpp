// STAGED QTEST CANDIDATE. NOT COMPILED / NOT EXECUTED. No provider loaded.
#include "model/EngineeringInterchange.h"
#include "model/EngineeringOwnedDirectory_p.h"
#include "model/StrictEngineeringJson.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>
#include <bit>

namespace {
QByteArray json(const QJsonObject& o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
QString sha(const QByteArray& b){return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex());}
QString hash(char c){return QString(64,QLatin1Char(c));}
#ifdef Q_OS_WIN
struct NativeTestHandle {
    HANDLE value=INVALID_HANDLE_VALUE;
    ~NativeTestHandle(){close();}NativeTestHandle()=default;NativeTestHandle(const NativeTestHandle&)=delete;
    void close(){if(value!=INVALID_HANDLE_VALUE&&value!=nullptr)CloseHandle(value);value=INVALID_HANDLE_VALUE;}
    bool valid()const{return value!=INVALID_HANDLE_VALUE&&value!=nullptr;}
    bool openParent(const QString& path){const auto native=QStringLiteral("\\\\?\\")+QDir::toNativeSeparators(path);value=CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),FILE_READ_ATTRIBUTES|FILE_TRAVERSE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);return valid();}
};
#endif
struct Fixture {EngineeringRequest request;EngineeringPackageBytes packet;EngineeringLoadSnapshot snapshot;QString error;bool ok=false;};
Fixture fixture(bool unknownMass=false,const QString& applicability="applicable",int checks=1)
{
    Fixture f;BuildingModel b;b.id="house";b.horizontalCrs="EPSG:32654";b.verticalDatum="MSL";b.footprint={{0,0},{4,0},{4,3},{0,3}};
    RfDesignProfile rf;rf.references.clear();RfDesignCase designCase;designCase.id="wave";rf.cases={designCase};
    StructuralModelAsset body;body.modelId="model";body.modelRevision="1";body.objectId=b.id;body.authoringGeometrySha256=QString::fromLatin1(engineeringGeometrySha256(b));body.horizontalCrs=b.horizontalCrs;body.verticalDatum=b.verticalDatum;body.supportPolygonXyM=b.footprint;body.supportZM=0;if(!unknownMass)body.properties.massKg=100;
    const auto modelBytes=json(body.toJson());StructuralModelAssetRef ref;ref.assetId="asset";ref.modelId=body.modelId;ref.modelRevision=body.modelRevision;ref.asset={"original-not-present/model.json",sha(modelBytes),static_cast<quint64>(modelBytes.size())};
    auto& source=f.snapshot.source;source.runId="original-not-present-run";source.runManifestSha256=hash('a');source.datasetId="building-loads";source.objectId=b.id;source.geometrySha256=hash('b');source.rootBindingSha256=hash('c');source.geometryArtifactSha256=hash('d');source.loadsArtifactSha256=hash('e');source.authoringGeometrySha256=body.authoringGeometrySha256;source.horizontalCrs=b.horizontalCrs;source.verticalDatum=b.verticalDatum;source.referenceXyzM={2,1.5,0};source.timeGridSha256=QString::fromLatin1(engineeringTimeGridSha256({0,1},{0,.25}));source.sampleCount=2;source.firstCompletedStep=0;source.lastCompletedStep=1;source.firstTimeS=0;source.lastTimeS=.25;
    f.snapshot.samples={{0,0,{1,2,0,4,5,6}},{1,.25,{11,12,0,14,15,16}}};const auto selectedBytes=f.snapshot.encode(&f.error);if(selectedBytes.isEmpty())return f;
    EngineeringCaseBinding selected;selected.id="recorded";selected.rfCaseId="wave";selected.kind="recorded_object_loads";selected.actionId="hydro";selected.basis="ARTIFICIAL explicit test history, not a physical run.";selected.recorded=source;selected.loadSnapshot=EngineeringAssetLocator{"original-not-present/selected.bin",sha(selectedBytes),static_cast<quint64>(selectedBytes.size())};
    EngineeringCombinationTerm term;term.caseBindingId=selected.id;term.coefficient=1;term.purpose="ARTIFICIAL explicit coefficient";
    EngineeringCombination combination;combination.id="combination";combination.name="ARTIFICIAL";combination.terms={term};
    EngineeringObjectPlan plan;plan.objectId=b.id;plan.modelAssetId=ref.assetId;plan.caseBindings={selected};plan.combinations={combination};
    for(int i=0;i<checks;++i){EngineeringRequestedCheck check;check.checkId=QStringLiteral("check-%1").arg(i);check.combinationIds={combination.id};check.methodId="artificial.method";check.methodVersion="1";check.basisKind="artificial_contract_test";check.applicability=applicability;check.justification="ARTIFICIAL external contract fixture; no norm conclusion.";check.requiredPropertyIds={"mass_kg"};plan.requestedChecks.append(check);}
    EngineeringDraft draft;draft.models={ref};draft.plans={plan};f.ok=EngineeringRequest::capture("request","2026-11-07T00:00:00.000Z",b,rf,draft,modelBytes,{{selected.id,f.snapshot}},f.request,f.packet,&f.error);return f;
}
EngineeringResult response(const Fixture& f,EngineeringCheckStatus status=EngineeringCheckStatus::Pass,int count=1)
{
    EngineeringResult r;r.resultId="result";r.requestId=f.request.requestId;r.requestManifestSha256=f.packet.manifestSha256();r.providerId="artificial-external";r.providerName="ARTIFICIAL declared provenance; no execution";r.providerVersion="1";r.declaredProviderBinarySha256=hash('f');r.coverageStatus="complete";
    for(int i=0;i<count;++i){const auto& check=f.request.design.plans[0].requestedChecks[i];EngineeringResultRow row;row.objectId=f.request.building.id;row.combinationId="combination";row.checkId=check.checkId;row.methodId=check.methodId;row.methodVersion=check.methodVersion;row.inputBindingSha256=QString::fromLatin1(f.request.rowInputBindingSha256(row.combinationId,row.checkId));row.status=status;row.reason="ARTIFICIAL externally supplied response, not an engineering result.";
        if(status==EngineeringCheckStatus::Pass||status==EngineeringCheckStatus::Fail){row.demand=EngineeringQuantity{100,"N"};row.resistance=EngineeringQuantity{200,"N"};row.reportedUtilization=.5;row.governing=EngineeringGoverningSample{"recorded",1,1,.25};}
        if(status==EngineeringCheckStatus::NeedsInput)row.missingInputIds={"mass_kg"};r.rows.append(row);}
    return r;
}
EngineeringPackageBytes packet(const EngineeringResult& r){EngineeringPackageBytes p;p.manifest=json(r.toJson());return p;}
bool write(const QString& path,const QByteArray& bytes){QFile file(path);return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size();}
}
class EngineeringInterchangeTests final:public QObject
{
    Q_OBJECT
private slots:
    void snapshotBinaryGoldenAndTransactionalDecode();
    void snapshotRejectsInteriorTimeAndNonfiniteLoads();
    void captureRejectsWrongModelAndSourceBindings();
    void fiveStatusesAndIndependentCompleteness();
    void partialRowsNeverBecomeAggregatePass();
    void completeDeclarationCannotHideRows();
    void duplicateUnrequestedAndWrongRequestRowsRejected();
    void governingSampleMustExistExactly();
    void unknownPropertiesCannotBecomeZeroOrPass();
    void noGlobalComplianceOrExecutionClaimFields();
    void artifactTamperTraversalAndUnlistedPayloadRejected();
    void coldExportImportNeedsNoOriginalSource();
    void destinationCollisionAndCancellationPreserveState();
    void typedManifestBudgetPrecedesWholeSerialization();
    void nativeCreateCollisionNeverAdoptsDirectory();
    void nativeCleanupRetainsUnknownChild();
    void fixedLocalDriveBoundary();
};
void EngineeringInterchangeTests::snapshotBinaryGoldenAndTransactionalDecode()
{
    const auto f=fixture();QVERIFY2(f.ok,qPrintable(f.error));const auto bytes=f.snapshot.encode();EngineeringLoadSnapshot decoded;QString error;
    QVERIFY(EngineeringLoadSnapshot::decode(bytes,decoded,&error));QCOMPARE(decoded.samples[1].loads[5],16.0);QCOMPARE(decoded.encode(),bytes);
    // Independent fixed scalar byte constants: U64LE(1), F64LE(.25), then
    // whole vector(11,12,0,14,15,16). No struct layout/Qt writer involved.
    QCOMPARE(bytes.right(64).toHex(),QByteArray("0100000000000000000000000000d03f0000000000002640000000000000284000000000000000000000000000002c400000000000002e400000000000003040"));
    const auto before=decoded.encode();auto bad=bytes;bad.append('x');QVERIFY(!EngineeringLoadSnapshot::decode(bad,decoded,&error));QCOMPARE(decoded.encode(),before);
    bad=bytes;bad[0]='X';QVERIFY(!EngineeringLoadSnapshot::decode(bad,decoded,&error));
}
void EngineeringInterchangeTests::snapshotRejectsInteriorTimeAndNonfiniteLoads()
{
    auto f=fixture();QVERIFY2(f.ok,qPrintable(f.error));auto bad=f.snapshot;bad.samples[1].timeS=.5;QVERIFY(!bad.validate());bad=f.snapshot;bad.samples[1].loads[2]=std::numeric_limits<double>::infinity();QVERIFY(bad.encode().isEmpty());
    auto three=f.snapshot;three.samples[1].completedStep=2;three.samples.insert(1,EngineeringLoadSample{1,.125,{7,8,0,10,11,12}});
    three.source.sampleCount=3;three.source.lastCompletedStep=2;three.source.timeGridSha256=QString::fromLatin1(engineeringTimeGridSha256({0,1,2},{0,.125,.25}));
    QVERIFY(three.validate());const auto original=three.encode();QVERIFY(original.size()>=3*64+24);auto bytes=original;const auto rowsAt=bytes.size()-3*64;
    qToLittleEndian<quint64>(std::bit_cast<quint64>(.126),bytes.data()+rowsAt+64+8);
    QCOMPARE(bytes.first(rowsAt),original.first(rowsAt));QCOMPARE(bytes.mid(rowsAt,64),original.mid(rowsAt,64));QCOMPARE(bytes.right(64),original.right(64));
    EngineeringLoadSnapshot out;QString error;QVERIFY(!EngineeringLoadSnapshot::decode(bytes,out,&error));QVERIFY(error.contains("grid/endpoints"));
}
void EngineeringInterchangeTests::captureRejectsWrongModelAndSourceBindings()
{
    const auto f=fixture();QVERIFY2(f.ok,qPrintable(f.error));auto p=f.packet;auto model=p.artifacts["structural-model.json"];model.append(' ');p.artifacts["structural-model.json"]=model;QVERIFY(!f.request.validate(p));
    auto snapshots=QMap<QString,EngineeringLoadSnapshot>{{"recorded",f.snapshot}};snapshots["recorded"].source.runManifestSha256=hash('9');EngineeringRequest r;EngineeringPackageBytes out;QString error;
    QVERIFY(!EngineeringRequest::capture("request","2026-11-07T00:00:00.000Z",f.request.building,f.request.rfProfile,f.request.design,f.packet.artifacts.value("structural-model.json"),snapshots,r,out,&error));
}
void EngineeringInterchangeTests::fiveStatusesAndIndependentCompleteness()
{
    for(auto status:{EngineeringCheckStatus::Pass,EngineeringCheckStatus::Fail,EngineeringCheckStatus::NeedsInput,EngineeringCheckStatus::NotExecuted,EngineeringCheckStatus::NotApplicable}){
        const auto f=fixture(status==EngineeringCheckStatus::NeedsInput,status==EngineeringCheckStatus::NotApplicable?"not_applicable":"applicable");QVERIFY2(f.ok,qPrintable(f.error));auto r=response(f,status);EngineeringResult admitted;EngineeringCompleteness c;QString error;
        QVERIFY2(EngineeringResultAdmission::admit(packet(r),f.packet,admitted,c,&error),qPrintable(error));
        QCOMPARE(c.hasFailures,status==EngineeringCheckStatus::Fail);QCOMPARE(c.isComplete,status==EngineeringCheckStatus::Pass||status==EngineeringCheckStatus::Fail||status==EngineeringCheckStatus::NotApplicable);QCOMPARE(c.allRequestedApplicablePassed,status==EngineeringCheckStatus::Pass);
        QCOMPARE(c.failed.testBit(0),status==EngineeringCheckStatus::Fail);QCOMPARE(c.needsInput.testBit(0),status==EngineeringCheckStatus::NeedsInput);QCOMPARE(c.notExecuted.testBit(0),status==EngineeringCheckStatus::NotExecuted);QCOMPARE(c.notApplicable.testBit(0),status==EngineeringCheckStatus::NotApplicable);
    }
}
void EngineeringInterchangeTests::partialRowsNeverBecomeAggregatePass()
{
    const auto f=fixture(false,"applicable",2);QVERIFY2(f.ok,qPrintable(f.error));auto r=response(f);r.coverageStatus="partial";EngineeringResult out;EngineeringCompleteness c;QString error;
    QVERIFY2(EngineeringResultAdmission::admit(packet(r),f.packet,out,c,&error),qPrintable(error));QVERIFY(!c.isComplete);QVERIFY(!c.allRequestedApplicablePassed);QCOMPARE(c.notExecuted.count(true),1);
    r=response(f,EngineeringCheckStatus::Pass,2);r.coverageStatus="partial";QVERIFY(EngineeringResultAdmission::admit(packet(r),f.packet,out,c,&error));QVERIFY(!c.isComplete);QVERIFY(!c.allRequestedApplicablePassed);
    r=response(f,EngineeringCheckStatus::Fail);r.coverageStatus="partial";QVERIFY(EngineeringResultAdmission::admit(packet(r),f.packet,out,c,&error));QVERIFY(c.hasFailures);QVERIFY(!c.isComplete);
}
void EngineeringInterchangeTests::completeDeclarationCannotHideRows()
{
    const auto f=fixture(false,"applicable",2);QVERIFY(f.ok);EngineeringResult out;out.resultId="retained";EngineeringCompleteness c;c.rowKeys={"retained"};
    QVERIFY(!EngineeringResultAdmission::admit(packet(response(f)),f.packet,out,c));QCOMPARE(out.resultId,QStringLiteral("retained"));QCOMPARE(c.rowKeys,QStringList{"retained"});
}
void EngineeringInterchangeTests::duplicateUnrequestedAndWrongRequestRowsRejected()
{
    const auto f=fixture();QVERIFY(f.ok);EngineeringResult out;EngineeringCompleteness c;auto r=response(f);r.rows.append(r.rows.first());QVERIFY(!EngineeringResultAdmission::admit(packet(r),f.packet,out,c));
    r=response(f);r.rows[0].checkId="unrequested";QVERIFY(!EngineeringResultAdmission::admit(packet(r),f.packet,out,c));r=response(f);r.requestManifestSha256=hash('9');QVERIFY(!EngineeringResultAdmission::admit(packet(r),f.packet,out,c));r=response(f);r.rows[0].inputBindingSha256=hash('8');QVERIFY(!EngineeringResultAdmission::admit(packet(r),f.packet,out,c));
    r=response(f);r.rows[0].objectId="other";QVERIFY(!EngineeringResultAdmission::admit(packet(r),f.packet,out,c));
}
void EngineeringInterchangeTests::governingSampleMustExistExactly()
{
    const auto f=fixture();QVERIFY(f.ok);EngineeringResult out;EngineeringCompleteness c;auto r=response(f);r.rows[0].governing->timeS=.2500000001;QVERIFY(!EngineeringResultAdmission::admit(packet(r),f.packet,out,c));r=response(f);r.rows[0].governing->index=2;QVERIFY(!EngineeringResultAdmission::admit(packet(r),f.packet,out,c));r=response(f);r.rows[0].governing->completedStep=0;QVERIFY(!EngineeringResultAdmission::admit(packet(r),f.packet,out,c));
}
void EngineeringInterchangeTests::unknownPropertiesCannotBecomeZeroOrPass()
{
    const auto f=fixture(true);QVERIFY2(f.ok,qPrintable(f.error));EngineeringResult out;EngineeringCompleteness c;auto r=response(f);QVERIFY(!EngineeringResultAdmission::admit(packet(r),f.packet,out,c));r=response(f,EngineeringCheckStatus::NeedsInput);QVERIFY(EngineeringResultAdmission::admit(packet(r),f.packet,out,c));QVERIFY(!c.isComplete);r.rows[0].missingInputIds={"bearing_limit_pa"};QVERIFY(!EngineeringResultAdmission::admit(packet(r),f.packet,out,c));
    const auto unsettled=fixture(false,"needs_review");QVERIFY(unsettled.ok);QVERIFY(EngineeringResultAdmission::admit(packet(response(unsettled)),unsettled.packet,out,c));QVERIFY(!c.isComplete);QVERIFY(!c.allRequestedApplicablePassed);
}
void EngineeringInterchangeTests::noGlobalComplianceOrExecutionClaimFields()
{
    const auto f=fixture();QVERIFY(f.ok);auto p=packet(response(f));auto o=response(f).toJson();o.insert("rf_compliant",true);p.manifest=json(o);EngineeringResult out;EngineeringCompleteness c;QVERIFY(!EngineeringResultAdmission::admit(p,f.packet,out,c));
    o=response(f).toJson();auto provider=o.value("provider").toObject();provider.insert("executed_by_ui",true);o.insert("provider",provider);p.manifest=json(o);QVERIFY(!EngineeringResultAdmission::admit(p,f.packet,out,c));
    p=packet(response(f));p.manifest.replace("\"coverage_status\":\"complete\"","\"coverage_status\":\"partial\",\"coverage_status\":\"complete\"");QVERIFY(!EngineeringResultAdmission::admit(p,f.packet,out,c));
}
void EngineeringInterchangeTests::artifactTamperTraversalAndUnlistedPayloadRejected()
{
    const auto f=fixture();QVERIFY(f.ok);auto p=f.packet;p.artifacts["unlisted.txt"]="x";QVERIFY(!p.validateEnvelope());p=f.packet;p.artifacts.begin().value()[0]='x';QVERIFY(!p.validateEnvelope());
    for(const auto& relative:{"../escape.bin","a/b.bin","a\\b.bin","C:evil.bin","/absolute.bin","con.txt","a..bin"}){
        QJsonObject incoming;QVERIFY(StrictEngineeringJson::parseObject(f.packet.manifest,EngineeringPackageBytes::MaximumManifestBytes,incoming));
        auto artifacts=incoming.value("artifacts").toArray();auto artifact=artifacts[0].toObject();artifact.insert("relative_path",QString::fromLatin1(relative));artifacts[0]=artifact;incoming.insert("artifacts",artifacts);
        p=f.packet;p.manifest=json(incoming);QVERIFY(p.manifest!="{}");QVERIFY(!p.validateEnvelope());
    }
}
void EngineeringInterchangeTests::coldExportImportNeedsNoOriginalSource()
{
#ifndef Q_OS_WIN
    QSKIP("Windows local-drive directory IO candidate only.");
#else
    auto f=fixture();QVERIFY2(f.ok,qPrintable(f.error));QTemporaryDir temporary;QVERIFY(temporary.isValid());QString error;const auto directory=temporary.filePath("request");
    const auto originalModel=temporary.filePath("original-model.json"),originalSnapshot=temporary.filePath("original-selected.bin");
    const auto modelBytes=f.packet.artifacts.value("structural-model.json");QVERIFY(write(originalModel,modelBytes));QVERIFY(write(originalSnapshot,f.snapshot.encode()));
    auto draft=f.request.design;draft.models[0].asset.path=originalModel;draft.plans[0].caseBindings[0].loadSnapshot->path=originalSnapshot;
    QVERIFY(EngineeringRequest::capture("request",f.request.createdUtc,f.request.building,f.request.rfProfile,draft,modelBytes,{{"recorded",f.snapshot}},f.request,f.packet,&error));
    QVERIFY(QFile::remove(originalModel));QVERIFY(QFile::remove(originalSnapshot));QVERIFY(!QFileInfo::exists(originalModel));QVERIFY(!QFileInfo::exists(originalSnapshot));
    QVERIFY2(EngineeringDirectoryPackage::writeNew(directory,f.packet,&error),qPrintable(error));EngineeringPackageBytes cold;QVERIFY2(EngineeringDirectoryPackage::read(directory,cold,&error),qPrintable(error));QCOMPARE(cold.manifest,f.packet.manifest);QCOMPARE(cold.artifacts,f.packet.artifacts);
    auto external=response(f);const QByteArray evidence("ARTIFICIAL independent evidence, not execution proof.");
    external.artifacts.append({"evidence","evidence","evidence.txt",sha(evidence),static_cast<quint64>(evidence.size())});external.rows[0].evidenceArtifactIds={"evidence"};
    auto responseBytes=packet(external);responseBytes.artifacts.insert("evidence.txt",evidence);const auto responseDirectory=temporary.filePath("response");
    QVERIFY2(EngineeringDirectoryPackage::writeNew(responseDirectory,responseBytes,&error),qPrintable(error));EngineeringPackageBytes coldResponse;
    QVERIFY2(EngineeringDirectoryPackage::read(responseDirectory,coldResponse,&error),qPrintable(error));
    EngineeringResult out;EngineeringCompleteness c;QVERIFY2(EngineeringResultAdmission::admit(coldResponse,cold,out,c,&error),qPrintable(error));QVERIFY(c.allRequestedApplicablePassed);
    QVERIFY(write(QDir(responseDirectory).filePath("evidence.txt"),"tampered"));QVERIFY(!EngineeringDirectoryPackage::read(responseDirectory,coldResponse,&error));
    QVERIFY(write(QDir(directory).filePath("unexpected.txt"),"unlisted"));QVERIFY(!EngineeringDirectoryPackage::read(directory,cold,&error));
#endif
}
void EngineeringInterchangeTests::destinationCollisionAndCancellationPreserveState()
{
#ifndef Q_OS_WIN
    QSKIP("Windows local-drive directory IO candidate only.");
#else
    const auto f=fixture();QVERIFY(f.ok);QTemporaryDir temporary;QVERIFY(temporary.isValid());const auto directory=temporary.filePath("request");QString error;QVERIFY(EngineeringDirectoryPackage::writeNew(directory,f.packet,&error));
    QVERIFY(!EngineeringDirectoryPackage::writeNew(directory,f.packet,&error));EngineeringPackageBytes retained;QVERIFY(EngineeringDirectoryPackage::read(directory,retained,&error));QCOMPARE(retained.manifest,f.packet.manifest);
    LoadControl cancel;cancel.cancelled=[](){return true;};const auto aborted=temporary.filePath("cancelled");QVERIFY(!EngineeringDirectoryPackage::writeNew(aborted,f.packet,&error,cancel));QVERIFY(!QFileInfo::exists(aborted));QCOMPARE(QDir(temporary.path()).entryList({".nsktsh-engineering-*"},QDir::Dirs|QDir::Hidden|QDir::NoDotAndDotDot).size(),0);
    int polls=0;cancel.cancelled=[&](){return ++polls>=3;};
    QVERIFY(!EngineeringDirectoryPackage::writeNew(aborted,f.packet,&error,cancel));QVERIFY(polls>=3);QVERIFY(!QFileInfo::exists(aborted));
    QCOMPARE(QDir(temporary.path()).entryList({".nsktsh-engineering-*"},QDir::Dirs|QDir::Hidden|QDir::NoDotAndDotDot).size(),0);
#endif
}
void EngineeringInterchangeTests::typedManifestBudgetPrecedesWholeSerialization()
{
    const auto f=fixture();QVERIFY(f.ok);auto large=response(f);auto row=large.rows[0];row.limitations.clear();
    for(int i=0;i<32;++i)row.limitations.append(QString::number(i)+QString(4090,QLatin1Char('x')));
    large.rows.clear();for(int i=0;i<512;++i){auto copy=row;copy.checkId=QStringLiteral("check-%1").arg(i);large.rows.append(copy);}
    QVERIFY(large.toJson().isEmpty()); // Never write the >64MiB logical DTO to compare an output sentinel.
    auto request=f.request;request.rfProfile.references.clear();
    for(int i=0;i<64;++i){RfNormativeReference reference;reference.id=QStringLiteral("fixture-%1").arg(i);reference.designation="ARTIFICIAL";for(int k=0;k<128;++k)reference.clauses.append(QString::number(k)+QString(1018,QLatin1Char('x')));request.rfProfile.references.append(reference);}
    QVERIFY(request.rfProfile.validate());QVERIFY(request.toJson().isEmpty());EngineeringRequest output;EngineeringPackageBytes bytes;
    QVERIFY(!EngineeringRequest::capture("request",request.createdUtc,request.building,request.rfProfile,request.design,f.packet.artifacts.value("structural-model.json"),{{"recorded",f.snapshot}},output,bytes));
    QVERIFY(!f.request.toJson().isEmpty());QVERIFY(!response(f).toJson().isEmpty());
}
void EngineeringInterchangeTests::nativeCreateCollisionNeverAdoptsDirectory()
{
#ifndef Q_OS_WIN
    QSKIP("Windows native directory ownership candidate only.");
#else
    QTemporaryDir temporary;QVERIFY(temporary.isValid());QVERIFY(QDir(temporary.path()).mkdir("collision"));
    const auto sentinel=temporary.filePath("collision/keep.bin");QVERIFY(write(sentinel,"unrelated"));NativeTestHandle parent,created;QVERIFY(parent.openParent(temporary.path()));QString error;
    QVERIFY(!EngineeringOwnedDirectory::createOnly(parent.value,"collision",created.value,&error));QVERIFY(!created.valid());QVERIFY(QFileInfo::exists(temporary.filePath("collision")));
    QFile file(sentinel);QVERIFY(file.open(QIODevice::ReadOnly));QCOMPARE(file.readAll(),QByteArray("unrelated"));
#endif
}
void EngineeringInterchangeTests::nativeCleanupRetainsUnknownChild()
{
#ifndef Q_OS_WIN
    QSKIP("Windows native directory ownership candidate only.");
#else
    QTemporaryDir temporary;QVERIFY(temporary.isValid());NativeTestHandle parent,owned,empty;QVERIFY(parent.openParent(temporary.path()));QString error;
    QVERIFY2(EngineeringOwnedDirectory::createOnly(parent.value,"owned",owned.value,&error),qPrintable(error));
    const auto unknown=temporary.filePath("owned/unknown.bin");QVERIFY(write(unknown,"unknown-child"));
    QVERIFY(!EngineeringOwnedDirectory::markEmptyForDeletion(owned.value,&error));QVERIFY(QFileInfo::exists(unknown));
    QFile file(unknown);QVERIFY(file.open(QIODevice::ReadOnly));QCOMPARE(file.readAll(),QByteArray("unknown-child"));file.close();
    QVERIFY(EngineeringOwnedDirectory::createOnly(parent.value,"empty",empty.value,&error));
    QVERIFY2(EngineeringOwnedDirectory::markEmptyForDeletion(empty.value,&error),qPrintable(error));empty.close();QVERIFY(!QFileInfo::exists(temporary.filePath("empty")));
    QVERIFY(QFileInfo::exists(unknown));
#endif
}
void EngineeringInterchangeTests::fixedLocalDriveBoundary()
{
#ifndef Q_OS_WIN
    QSKIP("Windows native drive classification candidate only.");
#else
    QVERIFY(EngineeringOwnedDirectory::admittedDriveType(DRIVE_FIXED));
    for(UINT type:{UINT(DRIVE_REMOTE),UINT(DRIVE_UNKNOWN),UINT(DRIVE_NO_ROOT_DIR),UINT(DRIVE_REMOVABLE),UINT(DRIVE_CDROM),UINT(DRIVE_RAMDISK),UINT(9999)})QVERIFY(!EngineeringOwnedDirectory::admittedDriveType(type));
#endif
}
QTEST_GUILESS_MAIN(EngineeringInterchangeTests)
#include "EngineeringInterchangeTests.moc"
