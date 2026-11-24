#include "CanonicalEnvelopeBudget.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QVector>
#include <algorithm>
#include <cmath>

namespace {
bool Fail(QString* e,const QString& message){if(e)*e=message;return false;}
class Counter final
{
    qsizetype maximum_,used_=0,characters_=0,nodes_=0;
    QString* error_;
    bool take(qsizetype bytes){if(bytes<0||bytes>maximum_-used_)return Fail(error_,"Final UTF8 envelope exceeds its unchanged byte limit.");used_+=bytes;return true;}
    bool string(const QString& text)
    {
        if(text.size()>16*1024*1024-characters_)return Fail(error_,"Envelope text exceeds the structural budget.");characters_+=text.size();
        if(!take(2))return false;
        for(qsizetype at=0;at<text.size();){
            auto end=std::min<qsizetype>(text.size(),at+256);if(end<text.size()&&text[end-1].isHighSurrogate())--end;
            for(qsizetype i=at;i<end;++i){if(text[i].isLowSurrogate())return Fail(error_,"Unpaired UTF16 surrogate.");if(text[i].isHighSurrogate()){if(++i>=end||!text[i].isLowSurrogate())return Fail(error_,"Unpaired UTF16 surrogate.");}}
            // At most256 UTF16 units, keeping surrogate pairs intact. Qt's
            // own scalar writer gives exact escaping/UTF8 length, not an estimate.
            const auto scalar=QJsonDocument(QJsonArray{text.mid(at,end-at)}).toJson(QJsonDocument::Compact);
            if(!take(scalar.size()-4))return false;at=end;
        }
        return true;
    }
public:
    Counter(qsizetype maximum,QString* error):maximum_(maximum),error_(error){}
    bool count(const QJsonObject& root)
    {
        struct Pending{QJsonValue value;int depth;};QVector<Pending> pending{{root,0}};
        while(!pending.isEmpty()){
            const auto current=pending.takeLast();if(++nodes_>262144||current.depth>64)return Fail(error_,"Envelope exceeds structural depth/node limits.");
            const auto& v=current.value;
            if(v.isString()){if(!string(v.toString()))return false;}
            else if(v.isDouble()){if(!std::isfinite(v.toDouble()))return Fail(error_,"Nonfinite envelope number.");if(!take(QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact).size()-2))return false;}
            else if(v.isBool()){if(!take(v.toBool()?4:5))return false;}
            else if(v.isNull()){if(!take(4))return false;}
            else if(v.isArray()){
                const auto a=v.toArray();if(a.size()>262144-nodes_-pending.size())return Fail(error_,"Envelope pending-node limit exceeded.");
                if(!take(2+(a.isEmpty()?0:a.size()-1)))return false;for(const auto& child:a)pending.append({child,current.depth+1});
            }else if(v.isObject()){
                const auto o=v.toObject();if(o.size()>262144-nodes_-pending.size())return Fail(error_,"Envelope pending-node limit exceeded.");
                if(!take(2+(o.isEmpty()?0:o.size()-1)))return false;
                for(auto i=o.constBegin();i!=o.constEnd();++i){if(!string(i.key())||!take(1))return false;pending.append({i.value(),current.depth+1});}
            }else return Fail(error_,"Undefined envelope value.");
        }
        return true;
    }
    qsizetype bytes()const{return used_;}
};
}
QByteArray CanonicalEnvelopeBytes::sha256()const{return QCryptographicHash::hash(bytes_,QCryptographicHash::Sha256).toHex();}
qsizetype CanonicalEnvelopeBudget::maximum(CanonicalEnvelopeKind kind)
{switch(kind){case CanonicalEnvelopeKind::AuthoringExport:return 16*1024*1024;case CanonicalEnvelopeKind::DllJobRequest:case CanonicalEnvelopeKind::QueueRequest:case CanonicalEnvelopeKind::SolverSettings:return 1024*1024;case CanonicalEnvelopeKind::HostRequest:return 8*1024*1024;case CanonicalEnvelopeKind::CliConfiguration:return 4*1024*1024;}return 0;}
std::optional<CanonicalEnvelopeBytes> CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind kind,const QJsonObject& complete,QString* e)
{if(e)e->clear();const auto limit=maximum(kind);if(!limit){Fail(e,"Unknown envelope kind.");return{};}Counter counter(limit,e);if(!counter.count(complete))return{};CanonicalEnvelopeBytes result;result.kind_=kind;result.bytes_=QJsonDocument(complete).toJson(QJsonDocument::Compact);if(result.bytes_.size()!=counter.bytes()||!admitFinalBytes(kind,result.bytes_,e)){Fail(e,"Final writer length differs from exact admitted envelope count.");return{};}return result;}
bool CanonicalEnvelopeBudget::admitFinalBytes(CanonicalEnvelopeKind kind,const QByteArray& bytes,QString* e)
{const auto limit=maximum(kind);return(limit>0&&!bytes.isEmpty()&&bytes.size()<=limit)||Fail(e,"Final complete envelope exceeds its unchanged byte limit.");}
