#include "EngineeringInterchange.h"
#include "model/StrictEngineeringJson.h"
#include "model/BuildingLoadSeries.h"
#include "solver/PreparedBuildingGeometry.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QtEndian>
#include <bit>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace {
bool fail(QString* e, const QString& s) { if(e)*e=s; return false; }
QString sha(const QByteArray& b) { return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex()); }
QByteArray json(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }
bool stableId(const QString& s) { static const QRegularExpression r(QStringLiteral("\\A[a-z0-9][a-z0-9._-]{0,127}\\z")); return r.match(s).hasMatch(); }
bool digest(const QString& s) { static const QRegularExpression r(QStringLiteral("\\A[0-9a-f]{64}\\z")); return r.match(s).hasMatch(); }
bool text(const QString& s, qsizetype n, bool empty=false) { if(!StrictEngineeringJson::wellFormedUtf16(s)||s.size()>n||(!empty&&s.trimmed().isEmpty()))return false; for(auto c:s)if(c.unicode()<32||c.unicode()==127)return false; return true; }
bool object(const QJsonValue& v,QJsonObject& o,std::initializer_list<const char*> keys,QString* e)
{ if(!v.isObject())return fail(e,"Object required.");o=v.toObject();if(o.size()!=static_cast<qsizetype>(keys.size()))return fail(e,"Missing/unknown fields.");for(auto k:keys)if(!o.contains(QLatin1String(k)))return fail(e,"Missing/unknown fields.");return true; }
bool s(const QJsonObject& o,const char* k,QString& out,QString* e) { auto v=o.value(QLatin1String(k));if(!v.isString())return fail(e,"String required.");out=v.toString();return true; }
bool u(const QJsonObject& o,const char* k,quint64& out,QString* e)
{ const auto v=o.value(QLatin1String(k));static const QRegularExpression r(QStringLiteral("\\A(?:0|[1-9][0-9]{0,19})\\z"));bool ok=false;if(!v.isString()||!r.match(v.toString()).hasMatch())return fail(e,"Canonical decimal string required.");out=v.toString().toULongLong(&ok);return ok||fail(e,"Integer overflow."); }
bool d(const QJsonObject& o,const char* k,double& out,QString* e) {const auto v=o.value(QLatin1String(k));if(!v.isDouble()||!std::isfinite(v.toDouble()))return fail(e,"Finite number required.");out=v.toDouble();return true;}
QJsonArray strings(const QStringList& a) {QJsonArray o;for(const auto& x:a)o.append(x);return o;}
bool list(const QJsonValue& v,QStringList& out,qsizetype max,QString* e,bool ids=false)
{if(!v.isArray()||v.toArray().size()>max)return fail(e,"List bound/type invalid.");QStringList c;for(const auto& x:v.toArray()){if(!x.isString()||!(ids?stableId(x.toString()):text(x.toString(),4096))||c.contains(x.toString()))return fail(e,"Invalid/duplicate list item.");c.append(x.toString());}out=std::move(c);return true;}
template<class T> QJsonArray objects(const QVector<T>& a) {QJsonArray o;for(const auto& x:a)o.append(x.toJson());return o;}
template<class T> bool items(const QJsonValue& v,QVector<T>& out,qsizetype max,QString* e)
{if(!v.isArray()||v.toArray().size()>max)return fail(e,"Object list bound/type invalid.");QVector<T> c;for(const auto& x:v.toArray()){T item;if(!T::fromJson(x,item,e))return false;c.append(std::move(item));}out=std::move(c);return true;}
bool version(const QJsonObject& o,const QString& format,QString* e)
{return(o.value("schema_version")==QJsonValue(1)&&o.value("format")==QJsonValue(format))||fail(e,"Unsupported format/schema.");}
bool path(const QString& p)
{static const QRegularExpression r(QStringLiteral("\\A[a-z0-9][a-z0-9._-]{0,199}\\z"));if(!r.match(p).hasMatch()||p=="manifest.json"||p.endsWith('.')||p.contains(".."))return false;const auto stem=p.section('.',0,0).toUpper();static const QRegularExpression dev(QStringLiteral("\\A(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])\\z"));return !dev.match(stem).hasMatch();}
QJsonObject frame(const BuildingModel& b) {return{{"horizontal_crs",b.horizontalCrs},{"vertical_datum",b.verticalDatum},{"coordinate_system","right_handed_world_xyz_z_up_metres"},{"force_units","N"},{"moment_units","N*m"},{"time_units","s"},{"moment_reference","fixed_object_reference_xyz"}};}
QJsonObject designJson(const BuildingModel& b,const RfDesignProfile& rf,const EngineeringDraft& draft,bool noPaths)
{return{{"building",b.toJson()},{"rf_profile",rf.toJson()},{"engineering",noPaths?draft.contentIdentityJson():draft.toJson()}};}
const EngineeringArtifact* find(const QVector<EngineeringArtifact>& a,const QString& key)
{for(const auto& x:a)if(x.id==key)return &x;return nullptr;}
bool ledger(const QVector<EngineeringArtifact>& a,const EngineeringPackageBytes& p,QString* e)
{if(a.size()>64||p.artifacts.size()!=a.size())return fail(e,"Artifact list/map bound differs.");QSet<QString> ids,paths;quint64 total=static_cast<quint64>(p.manifest.size());for(const auto& x:a){if(!x.validate(e)||ids.contains(x.id)||paths.contains(x.relativePath.toCaseFolded()))return fail(e,"Invalid/colliding artifact.");ids.insert(x.id);paths.insert(x.relativePath.toCaseFolded());auto i=p.artifacts.constFind(x.relativePath);if(i==p.artifacts.constEnd()||static_cast<quint64>(i->size())!=x.bytes||sha(*i)!=x.sha256)return fail(e,"Artifact exact size/SHA mismatch.");if(x.bytes>EngineeringPackageBytes::MaximumPackageBytes-total)return fail(e,"Package exceeds128 MiB.");total+=x.bytes;}return true;}
void putU(QByteArray& b,quint64 n){const auto le=qToLittleEndian(n);b.append(reinterpret_cast<const char*>(&le),8);}
void putD(QByteArray& b,double n){putU(b,std::bit_cast<quint64>(n==0?0.0:n));}
quint64 getU(const QByteArray& b,qsizetype& offset){const auto v=qFromLittleEndian<quint64>(reinterpret_cast<const uchar*>(b.constData()+offset));offset+=8;return v;}
double getD(const QByteArray& b,qsizetype& offset){return std::bit_cast<double>(getU(b,offset));}
QString rowKey(const QString& combination,const QString& check){return combination+QLatin1Char('/')+check;}
bool lengths(qsizetype& used,qsizetype add){if(add<0||add>EngineeringPackageBytes::MaximumManifestBytes-used)return false;used+=add;return true;}
qsizetype rfBytes(const RfDesignProfile& p)
{
    if(!p.validate())return -1;
    QJsonObject shell{{"schema_version",1},{"status","draft"},{"profile_id",p.profileId},{"profile_version",p.profileVersion},{"jurisdiction",p.jurisdiction},{"object_kind",p.objectKind},{"project_stage",p.projectStage},{"project_date",p.projectDate},{"application_basis",p.applicationBasis},{"classification_system",p.classificationSystem},{"object_class",p.objectClass},{"reviewed_by",p.reviewedBy},{"reviewed_on",p.reviewedOn},{"catalog_checked_on",p.catalogCheckedOn},{"notes",p.notes},{"references",QJsonArray{}},{"cases",QJsonArray{}}};
    qsizetype n=json(shell).size();for(qsizetype i=0;i<p.references.size();++i)if(!lengths(n,(i?1:0)+json(p.references[i].toJson()).size()))return -1;for(qsizetype i=0;i<p.cases.size();++i)if(!lengths(n,(i?1:0)+json(p.cases[i].toJson()).size()))return -1;return n;
}
bool safeList(const QStringList& values,qsizetype maximum,bool ids=false)
{if(values.size()>maximum)return false;for(const auto& value:values)if(!(ids?stableId(value):text(value,4096)))return false;return true;}
bool safeRow(const EngineeringResultRow& r)
{
    if(!stableId(r.objectId)||!stableId(r.combinationId)||!stableId(r.checkId)||!stableId(r.methodId)||!text(r.methodVersion,64)||!digest(r.inputBindingSha256)||(!r.basisReferenceId.isEmpty()&&!stableId(r.basisReferenceId))||!text(r.reason,4096)||!safeList(r.clauses,64)||!safeList(r.limitations,32)||!safeList(r.missingInputIds,5,true)||!safeList(r.evidenceArtifactIds,64,true)||engineeringStatusName(r.status).isEmpty())return false;
    for(const auto* q:{&r.demand,&r.resistance})if(*q&&(!std::isfinite((*q)->value)||!QStringList{"N","N*m","Pa","m","kg","1"}.contains((*q)->units)))return false;
    if(r.reportedUtilization&&(!std::isfinite(*r.reportedUtilization)||*r.reportedUtilization<0))return false;
    return !r.governing||(stableId(r.governing->caseBindingId)&&std::isfinite(r.governing->timeS)&&r.governing->timeS>=0);
}
}

bool EngineeringArtifact::validate(QString* e) const
{return(stableId(id)&&path(relativePath)&&digest(sha256)&&bytes>0&&bytes<=EngineeringPackageBytes::MaximumPackageBytes&&QStringList{"structural_model","selected_load_snapshot","evidence"}.contains(role))||fail(e,"Invalid artifact identity/path/role/size/SHA.");}
QJsonObject EngineeringArtifact::toJson()const{return{{"id",id},{"role",role},{"relative_path",relativePath},{"bytes",QString::number(bytes)},{"sha256",sha256}};}
bool EngineeringArtifact::fromJson(const QJsonValue& v,EngineeringArtifact& out,QString* e)
{EngineeringArtifact c;QJsonObject o;if(!object(v,o,{"id","role","relative_path","bytes","sha256"},e)||!s(o,"id",c.id,e)||!s(o,"role",c.role,e)||!s(o,"relative_path",c.relativePath,e)||!u(o,"bytes",c.bytes,e)||!s(o,"sha256",c.sha256,e)||!c.validate(e))return false;out=std::move(c);return true;}
QString EngineeringPackageBytes::manifestSha256()const{return sha(manifest);}
bool EngineeringPackageBytes::validateEnvelope(QString* e)const
{QJsonObject o;if(!StrictEngineeringJson::parseObject(manifest,MaximumManifestBytes,o,e)||!QStringList{"nsktsh-engineering-request","nsktsh-engineering-result"}.contains(o.value("format").toString()))return fail(e,"Invalid package manifest.");QVector<EngineeringArtifact>a;return items(o.value("artifacts"),a,64,e)&&ledger(a,*this,e);}

bool EngineeringLoadSnapshot::validate(QString* e)const
{
    if(!source.validate(e)||samples.size()!=static_cast<qsizetype>(source.sampleCount))return fail(e,"Snapshot sample count mismatch.");
    QList<quint64> steps;QList<double> times;
    for(const auto& row:samples){steps.append(row.completedStep);times.append(row.timeS);for(auto value:row.loads)if(!std::isfinite(value))return fail(e,"Nonfinite load sample.");}
    const auto grid=engineeringTimeGridSha256(steps,times,e);
    return(!grid.isEmpty()&&QString::fromLatin1(grid)==source.timeGridSha256&&steps.first()==source.firstCompletedStep&&steps.last()==source.lastCompletedStep&&times.first()==source.firstTimeS&&times.last()==source.lastTimeS)||fail(e,"Snapshot exact grid/endpoints differ from captured source.");
}
bool EngineeringLoadSnapshot::capture(const BuildingLoadSeries& series,const QString& objectId,const QString& geometry,const QString& loads,EngineeringLoadSnapshot& out,QString* e)
{
    EngineeringLoadSnapshot c;if(!EngineeringRecordedLoadSource::fromSeries(series,objectId,geometry,loads,c.source,e))return false;
    const std::array<BuildingLoadComponent,6> components{BuildingLoadComponent::ForceX,BuildingLoadComponent::ForceY,BuildingLoadComponent::ForceZ,BuildingLoadComponent::MomentX,BuildingLoadComponent::MomentY,BuildingLoadComponent::MomentZ};
    std::array<QList<double>,6> values;for(std::size_t k=0;k<6;++k)values[k]=series.values(objectId,components[k]);
    for(qsizetype i=0;i<series.timeSeconds().size();++i){EngineeringLoadSample sample;sample.completedStep=series.completedSteps()[i];sample.timeS=series.timeSeconds()[i];for(std::size_t k=0;k<6;++k)sample.loads[k]=values[k][i];c.samples.append(sample);}
    if(!c.validate(e))return false;out=std::move(c);return true;
}
QByteArray EngineeringLoadSnapshot::encode(QString* e)const
{if(!validate(e))return{};const auto header=json(source.toJson());if(header.size()>65536){fail(e,"Snapshot header exceeds64 KiB.");return{};}QByteArray b("NSKELD1\0",8);putU(b,static_cast<quint64>(header.size()));b.append(header);putU(b,static_cast<quint64>(samples.size()));for(const auto& r:samples){putU(b,r.completedStep);putD(b,r.timeS);for(auto v:r.loads)putD(b,v);}return b;}
bool EngineeringLoadSnapshot::decode(const QByteArray& b,EngineeringLoadSnapshot& out,QString* e)
{
    if(b.size()<24||b.size()>65536+24+100000*64||b.first(8)!=QByteArray("NSKELD1\0",8))return fail(e,"Invalid snapshot size/magic.");qsizetype at=8;const auto n=getU(b,at);if(!n||n>65536||n>static_cast<quint64>(b.size()-at-8))return fail(e,"Invalid snapshot header length.");
    QJsonObject o;EngineeringLoadSnapshot c;if(!StrictEngineeringJson::parseObject(b.mid(at,static_cast<qsizetype>(n)),65536,o,e)||!EngineeringRecordedLoadSource::fromJson(o,c.source,e))return false;at+=static_cast<qsizetype>(n);const auto count=getU(b,at);
    if(!count||count>100000||count!=c.source.sampleCount||static_cast<quint64>(b.size()-at)!=count*64)return fail(e,"Snapshot binary dimensions/trailing bytes invalid.");
    c.samples.reserve(static_cast<qsizetype>(count));for(quint64 i=0;i<count;++i){EngineeringLoadSample row;row.completedStep=getU(b,at);row.timeS=getD(b,at);for(auto& v:row.loads)v=getD(b,at);c.samples.append(row);}if(!c.validate(e))return false;out=std::move(c);return true;
}

QJsonObject EngineeringRequest::toJson()const
{
    if(!stableId(requestId)||!text(createdUtc,64)||!digest(designSnapshotSha256)||!digest(planBindingSha256)||!stableId(structuralArtifactId)||!building.validate()||!design.crossValidate({building},rfProfile)||caseArtifactIds.size()>16||artifacts.size()>64)return{};
    const auto rfLength=rfBytes(rfProfile);if(rfLength<0)return{};const auto engineering=design.toJson();if(engineering.isEmpty())return{};
    QJsonObject bindings;for(auto i=caseArtifactIds.constBegin();i!=caseArtifactIds.constEnd();++i){if(!stableId(i.key())||!stableId(i.value()))return{};bindings.insert(i.key(),i.value());}
    QJsonObject o{{"format","nsktsh-engineering-request"},{"schema_version",1},{"request_id",requestId},{"created_utc",createdUtc},{"object_id",building.id},{"authoring_geometry_sha256",QString::fromLatin1(engineeringGeometrySha256(building))},{"design_snapshot",QJsonObject{}},{"design_snapshot_sha256",designSnapshotSha256},{"plan_binding_sha256",planBindingSha256},{"frame",frame(building)},{"action_policy","supplied_terms_only"},{"structural_model_artifact_id",structuralArtifactId},{"case_artifact_ids",bindings},{"artifacts",QJsonArray{}}};
    qsizetype total=json(o).size();qsizetype designLength=json({{"building",QJsonObject{}},{"rf_profile",QJsonObject{}},{"engineering",QJsonObject{}}}).size();
    if(!lengths(designLength,json(building.toJson()).size()-2)||!lengths(designLength,rfLength-2)||!lengths(designLength,json(engineering).size()-2)||!lengths(total,designLength-2))return{};
    for(qsizetype i=0;i<artifacts.size();++i)if(!artifacts[i].validate()||!lengths(total,(i?1:0)+json(artifacts[i].toJson()).size()))return{};
    o.insert("design_snapshot",designJson(building,rfProfile,design,false));o.insert("artifacts",objects(artifacts));return o;
}
bool EngineeringRequest::fromJson(const QJsonValue& v,EngineeringRequest& out,QString* e)
{
    EngineeringRequest c;QJsonObject o,ds;
    if(!object(v,o,{"format","schema_version","request_id","created_utc","object_id","authoring_geometry_sha256","design_snapshot","design_snapshot_sha256","plan_binding_sha256","frame","action_policy","structural_model_artifact_id","case_artifact_ids","artifacts"},e)||!version(o,"nsktsh-engineering-request",e)||!s(o,"request_id",c.requestId,e)||!stableId(c.requestId)||!s(o,"created_utc",c.createdUtc,e)||!c.createdUtc.endsWith('Z')||!QDateTime::fromString(c.createdUtc,Qt::ISODateWithMs).isValid()||!s(o,"design_snapshot_sha256",c.designSnapshotSha256,e)||!s(o,"plan_binding_sha256",c.planBindingSha256,e)||!object(o.value("design_snapshot"),ds,{"building","rf_profile","engineering"},e)||!BuildingModel::fromJson(ds.value("building"),c.building,e)||!RfDesignProfile::fromJson(ds.value("rf_profile"),c.rfProfile,e)||!EngineeringDraft::fromJson(ds.value("engineering"),c.design,e)||!s(o,"structural_model_artifact_id",c.structuralArtifactId,e)||!stableId(c.structuralArtifactId)||!items(o.value("artifacts"),c.artifacts,64,e)||!o.value("case_artifact_ids").isObject())return fail(e,"Request schema invalid.");
    const auto bindings=o.value("case_artifact_ids").toObject();if(bindings.size()>16)return fail(e,"Too many selected cases.");for(auto i=bindings.constBegin();i!=bindings.constEnd();++i){if(!stableId(i.key())||!i.value().isString()||!stableId(i.value().toString()))return fail(e,"Invalid case artifact binding.");c.caseArtifactIds.insert(i.key(),i.value().toString());}
    if(!digest(c.designSnapshotSha256)||!digest(c.planBindingSha256)||c.toJson()!=o)return fail(e,"Request redundant identity/frame/policy/hash fields differ.");out=std::move(c);return true;
}
bool EngineeringRequest::validate(const EngineeringPackageBytes& p,QString* e)const
{
    if(!PreparedBuildingGeometry::metricCrsSupported(building.horizontalCrs)||building.verticalDatum.isEmpty()||building.verticalDatum=="simulation_input_unspecified")return fail(e,"Engineering request requires the current building method's explicit supported metric CRS/datum; no transform/default is inferred.");
    if(!p.validateEnvelope(e))return false;QJsonObject raw;EngineeringRequest parsed;
    if(!StrictEngineeringJson::parseObject(p.manifest,EngineeringPackageBytes::MaximumManifestBytes,raw,e)||!fromJson(raw,parsed,e)||parsed.toJson()!=toJson())return fail(e,"Request differs from exact manifest.");
    if(design.models.size()!=1||design.plans.size()!=1||design.plans[0].objectId!=building.id||!design.crossValidate({building},rfProfile,e)||design.plans[0].combinations.isEmpty()||design.plans[0].requestedChecks.isEmpty()||designSnapshotSha256!=sha(json(designJson(building,rfProfile,design,false)))||planBindingSha256!=sha(json(designJson(building,rfProfile,design,true))))return fail(e,"Single-object request/design binding invalid or unfinished.");
    if(!ledger(artifacts,p,e))return false;const auto* model=find(artifacts,structuralArtifactId);StructuralModelAsset body;
    if(!model||model->role!="structural_model"||!StructuralModelAsset::fromJsonBytes(p.artifacts.value(model->relativePath),body,e)||!body.validateBasis(rfProfile,e)||!design.models[0].validateAgainst(body,building,model->sha256,model->bytes,e))return fail(e,"Structural model artifact does not match captured input.");
    QSet<QString> used{model->id};qsizetype recordedCount=0;
    for(const auto& c:design.plans[0].caseBindings)if(c.recorded){++recordedCount;const auto* a=find(artifacts,caseArtifactIds.value(c.id));EngineeringLoadSnapshot snapshot;if(!a||a->role!="selected_load_snapshot"||used.contains(a->id)||!EngineeringLoadSnapshot::decode(p.artifacts.value(a->relativePath),snapshot,e)||snapshot.source.toJson()!=c.recorded->toJson()||a->sha256!=c.loadSnapshot->expectedSha256||a->bytes!=c.loadSnapshot->sizeBytes)return fail(e,"Selected snapshot differs from case source/bytes.");used.insert(a->id);}
    return(recordedCount>0&&recordedCount==caseArtifactIds.size()&&used.size()==artifacts.size())||fail(e,"Missing/unsolicited request artifacts.");
}
bool EngineeringRequest::capture(const QString& requestId,const QString& utc,const BuildingModel& b,const RfDesignProfile& rf,const EngineeringDraft& draft,const QByteArray& modelBytes,const QMap<QString,EngineeringLoadSnapshot>& snapshots,EngineeringRequest& out,EngineeringPackageBytes& bytes,QString* e)
{
    if(snapshots.size()>16||modelBytes.size()>static_cast<qsizetype>(StructuralModelAsset::MaximumBytes))return fail(e,"Capture input buffers exceed authoring/package bounds.");
    EngineeringRequest c;EngineeringPackageBytes p;c.requestId=requestId;c.createdUtc=utc;c.building=b;c.rfProfile=rf;c.design=draft;c.structuralArtifactId="model";
    if(draft.models.size()!=1||draft.plans.size()!=1||!draft.crossValidate({b},rf,e))return fail(e,"Capture requires one selected object/model.");
    const auto rfLength=rfBytes(rf);qsizetype designLength=json({{"building",QJsonObject{}},{"rf_profile",QJsonObject{}},{"engineering",QJsonObject{}}}).size();
    if(rfLength<0||!lengths(designLength,rfLength-2)||!lengths(designLength,json(b.toJson()).size()-2)||!lengths(designLength,json(draft.toJson()).size()-2))return fail(e,"Captured aggregate design exceeds4 MiB before whole-tree serialization.");
    c.artifacts.append({"model","structural_model","structural-model.json",sha(modelBytes),static_cast<quint64>(modelBytes.size())});p.artifacts.insert("structural-model.json",modelBytes);
    for(auto i=snapshots.constBegin();i!=snapshots.constEnd();++i){const auto data=i.value().encode(e);if(data.isEmpty())return false;const auto artifactId="load-"+i.key();const auto relative=artifactId+".bin";c.caseArtifactIds.insert(i.key(),artifactId);c.artifacts.append({artifactId,"selected_load_snapshot",relative,sha(data),static_cast<quint64>(data.size())});p.artifacts.insert(relative,data);}
    c.designSnapshotSha256=sha(json(designJson(b,rf,draft,false)));c.planBindingSha256=sha(json(designJson(b,rf,draft,true)));p.manifest=json(c.toJson());if(!c.validate(p,e))return false;out=std::move(c);bytes=std::move(p);return true;
}
QByteArray EngineeringRequest::rowInputBindingSha256(const QString& combo,const QString& check)const
{return QCryptographicHash::hash(json({{"format","nsktsh-engineering-row-binding-v1"},{"plan_binding_sha256",planBindingSha256},{"combination_id",combo},{"check_id",check}}),QCryptographicHash::Sha256).toHex();}

QJsonObject EngineeringQuantity::toJson()const{return{{"value",value},{"units",units}};}
bool EngineeringQuantity::fromJson(const QJsonValue& v,EngineeringQuantity& out,QString* e)
{EngineeringQuantity c;QJsonObject o;if(!object(v,o,{"value","units"},e)||!d(o,"value",c.value,e)||!s(o,"units",c.units,e)||!QStringList{"N","N*m","Pa","m","kg","1"}.contains(c.units))return fail(e,"Unsupported typed observation.");out=std::move(c);return true;}
QJsonObject EngineeringGoverningSample::toJson()const{return{{"case_binding_id",caseBindingId},{"index",QString::number(index)},{"completed_step",QString::number(completedStep)},{"time_s",timeS}};}
bool EngineeringGoverningSample::fromJson(const QJsonValue& v,EngineeringGoverningSample& out,QString* e)
{EngineeringGoverningSample c;QJsonObject o;if(!object(v,o,{"case_binding_id","index","completed_step","time_s"},e)||!s(o,"case_binding_id",c.caseBindingId,e)||!stableId(c.caseBindingId)||!u(o,"index",c.index,e)||!u(o,"completed_step",c.completedStep,e)||!d(o,"time_s",c.timeS,e)||c.timeS<0)return false;out=std::move(c);return true;}
QString engineeringStatusName(EngineeringCheckStatus status)
{switch(status){case EngineeringCheckStatus::Pass:return"PASS";case EngineeringCheckStatus::Fail:return"FAIL";case EngineeringCheckStatus::NeedsInput:return"NEEDS_INPUT";case EngineeringCheckStatus::NotExecuted:return"NOT_EXECUTED";case EngineeringCheckStatus::NotApplicable:return"NOT_APPLICABLE";}return{};}
QJsonObject EngineeringResultRow::toJson()const
{if(!safeRow(*this))return{};return{{"object_id",objectId},{"combination_id",combinationId},{"check_id",checkId},{"method_id",methodId},{"method_version",methodVersion},{"input_binding_sha256",inputBindingSha256},{"basis_reference_id",basisReferenceId},{"clauses",strings(clauses)},{"status",engineeringStatusName(status)},{"demand",demand?QJsonValue(demand->toJson()):QJsonValue(QJsonValue::Null)},{"resistance",resistance?QJsonValue(resistance->toJson()):QJsonValue(QJsonValue::Null)},{"reported_utilization",reportedUtilization?QJsonValue(*reportedUtilization):QJsonValue(QJsonValue::Null)},{"governing_source_sample",governing?QJsonValue(governing->toJson()):QJsonValue(QJsonValue::Null)},{"missing_input_ids",strings(missingInputIds)},{"reason",reason},{"limitations",strings(limitations)},{"evidence_artifact_ids",strings(evidenceArtifactIds)}};}
bool EngineeringResultRow::fromJson(const QJsonValue& v,EngineeringResultRow& out,QString* e)
{
    EngineeringResultRow c;QJsonObject o;QString status;
    if(!object(v,o,{"object_id","combination_id","check_id","method_id","method_version","input_binding_sha256","basis_reference_id","clauses","status","demand","resistance","reported_utilization","governing_source_sample","missing_input_ids","reason","limitations","evidence_artifact_ids"},e)||!s(o,"object_id",c.objectId,e)||!stableId(c.objectId)||!s(o,"combination_id",c.combinationId,e)||!stableId(c.combinationId)||!s(o,"check_id",c.checkId,e)||!stableId(c.checkId)||!s(o,"method_id",c.methodId,e)||!stableId(c.methodId)||!s(o,"method_version",c.methodVersion,e)||!text(c.methodVersion,64)||!s(o,"input_binding_sha256",c.inputBindingSha256,e)||!digest(c.inputBindingSha256)||!s(o,"basis_reference_id",c.basisReferenceId,e)||(!c.basisReferenceId.isEmpty()&&!stableId(c.basisReferenceId))||!list(o.value("clauses"),c.clauses,64,e)||!s(o,"status",status,e)||!s(o,"reason",c.reason,e)||!text(c.reason,4096)||!list(o.value("missing_input_ids"),c.missingInputIds,5,e,true)||!list(o.value("limitations"),c.limitations,32,e)||!list(o.value("evidence_artifact_ids"),c.evidenceArtifactIds,64,e,true))return fail(e,"Result row schema invalid.");
    bool known=false;for(auto item:{EngineeringCheckStatus::Pass,EngineeringCheckStatus::Fail,EngineeringCheckStatus::NeedsInput,EngineeringCheckStatus::NotExecuted,EngineeringCheckStatus::NotApplicable})if(engineeringStatusName(item)==status){c.status=item;known=true;}if(!known)return fail(e,"Unknown result status.");
    for(auto field:{"demand","resistance"})if(!o.value(QLatin1String(field)).isNull()){EngineeringQuantity q;if(!EngineeringQuantity::fromJson(o.value(QLatin1String(field)),q,e))return false;if(QByteArray(field)=="demand")c.demand=q;else c.resistance=q;}
    if(!o.value("reported_utilization").isNull()){double value=0;if(!d(o,"reported_utilization",value,e)||value<0)return fail(e,"Invalid reported utilization.");c.reportedUtilization=value;}
    if(!o.value("governing_source_sample").isNull()){EngineeringGoverningSample sample;if(!EngineeringGoverningSample::fromJson(o.value("governing_source_sample"),sample,e))return false;c.governing=sample;}
    if(c.demand&&c.resistance&&c.demand->units!=c.resistance->units)return fail(e,"Observation dimensions differ.");out=std::move(c);return true;
}
QJsonObject EngineeringResult::toJson()const
{
    if(!stableId(resultId)||!stableId(requestId)||!digest(requestManifestSha256)||!stableId(providerId)||!text(providerName,256)||!text(providerVersion,64)||(declaredProviderBinarySha256&&!digest(*declaredProviderBinarySha256))||!QStringList{"partial","complete"}.contains(coverageStatus)||rows.size()>512||artifacts.size()>64)return{};
    QJsonObject o{{"format","nsktsh-engineering-result"},{"schema_version",1},{"result_id",resultId},{"request_id",requestId},{"request_manifest_sha256",requestManifestSha256},{"provider",QJsonObject{{"id",providerId},{"name",providerName},{"version",providerVersion},{"declared_binary_sha256",declaredProviderBinarySha256?QJsonValue(*declaredProviderBinarySha256):QJsonValue(QJsonValue::Null)},{"binary_sha256_meaning","declared_provenance_only"}}},{"coverage_status",coverageStatus},{"results",QJsonArray{}},{"artifacts",QJsonArray{}}};
    qsizetype total=json(o).size();for(qsizetype i=0;i<rows.size();++i){if(!safeRow(rows[i]))return{};if(!lengths(total,(i?1:0)+json(rows[i].toJson()).size()))return{};}for(qsizetype i=0;i<artifacts.size();++i)if(!artifacts[i].validate()||!lengths(total,(i?1:0)+json(artifacts[i].toJson()).size()))return{};
    o.insert("results",objects(rows));o.insert("artifacts",objects(artifacts));return o;
}
bool EngineeringResult::fromJson(const QJsonValue& v,EngineeringResult& out,QString* e)
{EngineeringResult c;QJsonObject o,p;if(!object(v,o,{"format","schema_version","result_id","request_id","request_manifest_sha256","provider","coverage_status","results","artifacts"},e)||!version(o,"nsktsh-engineering-result",e)||!s(o,"result_id",c.resultId,e)||!stableId(c.resultId)||!s(o,"request_id",c.requestId,e)||!stableId(c.requestId)||!s(o,"request_manifest_sha256",c.requestManifestSha256,e)||!digest(c.requestManifestSha256)||!object(o.value("provider"),p,{"id","name","version","declared_binary_sha256","binary_sha256_meaning"},e)||!s(p,"id",c.providerId,e)||!stableId(c.providerId)||!s(p,"name",c.providerName,e)||!text(c.providerName,256)||!s(p,"version",c.providerVersion,e)||!text(c.providerVersion,64)||p.value("binary_sha256_meaning")!=QJsonValue("declared_provenance_only")||!s(o,"coverage_status",c.coverageStatus,e)||!QStringList{"partial","complete"}.contains(c.coverageStatus)||!items(o.value("results"),c.rows,512,e)||!items(o.value("artifacts"),c.artifacts,64,e))return fail(e,"Result schema invalid.");if(!p.value("declared_binary_sha256").isNull()){QString h;if(!s(p,"declared_binary_sha256",h,e)||!digest(h))return fail(e,"Invalid declared provider SHA.");c.declaredProviderBinarySha256=h;}if(c.toJson().isEmpty())return fail(e,"Result aggregate metadata exceeds bounds before whole-tree serialization.");out=std::move(c);return true;}

bool EngineeringResultAdmission::admit(const EngineeringPackageBytes& response,const EngineeringPackageBytes& exactRequest,EngineeringResult& out,EngineeringCompleteness& summary,QString* e)
{
    EngineeringRequest request;EngineeringResult result;QJsonObject raw;
    if(!StrictEngineeringJson::parseObject(exactRequest.manifest,EngineeringPackageBytes::MaximumManifestBytes,raw,e)||!EngineeringRequest::fromJson(raw,request,e)||!request.validate(exactRequest,e)||!response.validateEnvelope(e)||!StrictEngineeringJson::parseObject(response.manifest,EngineeringPackageBytes::MaximumManifestBytes,raw,e)||!EngineeringResult::fromJson(raw,result,e)||result.requestId!=request.requestId||result.requestManifestSha256!=exactRequest.manifestSha256())return fail(e,"Response/exact request binding admission failed.");
    const auto& plan=request.design.plans[0];QMap<QString,const EngineeringRequestedCheck*> expected;QMap<QString,const EngineeringCombination*> combinations;
    EngineeringCompleteness c;for(const auto& combo:plan.combinations)combinations.insert(combo.id,&combo);
    for(const auto& check:plan.requestedChecks)for(const auto& combo:check.combinationIds){const auto key=rowKey(combo,check.checkId);expected.insert(key,&check);c.rowKeys.append(key);}
    const auto count=c.rowKeys.size();c.passed.resize(count);c.failed.resize(count);c.needsInput.resize(count);c.notExecuted.fill(true,count);c.notApplicable.resize(count);
    StructuralModelAsset model;const auto* modelArtifact=find(request.artifacts,request.structuralArtifactId);if(!modelArtifact||!StructuralModelAsset::fromJsonBytes(exactRequest.artifacts.value(modelArtifact->relativePath),model,e))return false;
    QMap<QString,EngineeringLoadSnapshot> snapshots;
    for(auto i=request.caseArtifactIds.constBegin();i!=request.caseArtifactIds.constEnd();++i){const auto* artifact=find(request.artifacts,i.value());EngineeringLoadSnapshot snapshot;if(!artifact||!EngineeringLoadSnapshot::decode(exactRequest.artifacts.value(artifact->relativePath),snapshot,e))return false;snapshots.insert(i.key(),std::move(snapshot));}
    QSet<QString> seen,evidenceUsed;bool settled=true;
    for(const auto& row:result.rows){const auto key=rowKey(row.combinationId,row.checkId);auto at=expected.constFind(key);if(at==expected.constEnd()||seen.contains(key)||row.objectId!=request.building.id)return fail(e,"Duplicate/unrequested result row.");seen.insert(key);const auto& check=*at.value();const auto index=c.rowKeys.indexOf(key);
        if(row.methodId!=check.methodId||row.methodVersion!=check.methodVersion||row.inputBindingSha256!=QString::fromLatin1(request.rowInputBindingSha256(row.combinationId,row.checkId))||row.basisReferenceId!=check.referenceId||row.clauses!=check.clauses)return fail(e,"Row method/input/reference binding differs.");
        for(const auto& artifactId:row.evidenceArtifactIds){const auto* artifact=find(result.artifacts,artifactId);if(!artifact||artifact->role!="evidence")return fail(e,"Unknown evidence artifact.");evidenceUsed.insert(artifactId);}
        const auto missing=check.missingProperties(model.properties);const bool observed=row.demand||row.resistance||row.reportedUtilization;
        switch(row.status){
        case EngineeringCheckStatus::Pass:case EngineeringCheckStatus::Fail:
            if(check.applicability=="not_applicable"||!observed||!missing.isEmpty()||!row.missingInputIds.isEmpty())return fail(e,"Executed row lacks required known inputs/observation or is excluded.");
            if(row.status==EngineeringCheckStatus::Pass)c.passed.setBit(index);else c.failed.setBit(index);break;
        case EngineeringCheckStatus::NeedsInput:
            if(row.missingInputIds.isEmpty()||observed||row.governing)return fail(e,"NEEDS_INPUT must identify unknown inputs without executed observations.");
            for(const auto& property:row.missingInputIds)if(!missing.contains(property))return fail(e,"Missing input is not an actually unknown requested property.");c.needsInput.setBit(index);break;
        case EngineeringCheckStatus::NotExecuted:
            if(observed||row.governing||!row.missingInputIds.isEmpty())return fail(e,"NOT_EXECUTED contains executed observations.");break;
        case EngineeringCheckStatus::NotApplicable:
            if(check.applicability!="not_applicable"||check.justification.trimmed().isEmpty()||observed||row.governing||!row.missingInputIds.isEmpty())return fail(e,"NOT_APPLICABLE was not explicitly justified in request.");c.notApplicable.setBit(index);break;
        }
        if(row.status!=EngineeringCheckStatus::NotExecuted)c.notExecuted.clearBit(index);
        if(check.applicability=="needs_review")settled=false;
        if(row.governing){const auto& g=*row.governing;const auto* combo=combinations.value(row.combinationId);bool included=false;for(const auto& term:combo->terms)if(term.caseBindingId==g.caseBindingId)included=true;const auto snapshot=snapshots.constFind(g.caseBindingId);if(!included||snapshot==snapshots.constEnd()||g.index>=static_cast<quint64>(snapshot->samples.size()))return fail(e,"Governing sample is outside its requested recorded history.");const auto& sample=snapshot->samples[static_cast<qsizetype>(g.index)];if(g.completedStep!=sample.completedStep||g.timeS!=sample.timeS)return fail(e,"Governing exact step/time changed.");}
    }
    for(const auto& check:plan.requestedChecks)if(check.applicability=="needs_review")settled=false;
    if(result.coverageStatus=="complete"&&seen.size()!=expected.size())return fail(e,"Complete coverage declaration omits requested rows.");
    if(evidenceUsed.size()!=result.artifacts.size())return fail(e,"Unreferenced evidence/unsolicited artifact.");
    c.hasFailures=c.failed.count(true)>0;c.isComplete=result.coverageStatus=="complete"&&settled&&c.notExecuted.count(true)==0&&c.needsInput.count(true)==0&&seen.size()==expected.size();c.allRequestedApplicablePassed=c.isComplete&&!c.hasFailures&&c.passed.count(true)>0;
    out=std::move(result);summary=std::move(c);return true;
}
