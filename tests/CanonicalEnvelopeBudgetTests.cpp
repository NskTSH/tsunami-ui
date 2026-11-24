// CANDIDATE TEST SOURCE ONLY. NOT COMPILED / NOT EXECUTED.
#include "model/CanonicalEnvelopeBudget.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>

class CanonicalEnvelopeBudgetTests final:public QObject
{
    Q_OBJECT
private slots:
    void exactFinalBoundaryForEveryEnvelope();
    void utf8EscapesAndSurrogateChunkBoundariesAreExact();
    void wrapperOverheadCannotBeDropped();
    void authoringDoesNotRaiseRunLimitsOrTrimUnknownFields();
    void invalidDeepOrUnicodeValuesRefuseBeforeWriter();
};
void CanonicalEnvelopeBudgetTests::exactFinalBoundaryForEveryEnvelope()
{
    for(auto kind:{CanonicalEnvelopeKind::AuthoringExport,CanonicalEnvelopeKind::DllJobRequest,CanonicalEnvelopeKind::QueueRequest,CanonicalEnvelopeKind::HostRequest,CanonicalEnvelopeKind::CliConfiguration,CanonicalEnvelopeKind::SolverSettings}){
        const auto maximum=CanonicalEnvelopeBudget::maximum(kind);QJsonObject root{{"payload",""}};const auto overhead=QJsonDocument(root).toJson(QJsonDocument::Compact).size();root.insert("payload",QString(maximum-overhead,QLatin1Char('x')));QString error;
        const auto exact=CanonicalEnvelopeBudget::encode(kind,root,&error);QVERIFY2(exact,qPrintable(error));QCOMPARE(exact->bytes().size(),maximum);
        root.insert("payload",root.value("payload").toString()+QLatin1Char('x'));QVERIFY(!CanonicalEnvelopeBudget::encode(kind,root,&error));
        QVERIFY(CanonicalEnvelopeBudget::admitFinalBytes(kind,exact->bytes()));QVERIFY(!CanonicalEnvelopeBudget::admitFinalBytes(kind,exact->bytes()+"x"));
    }
}
void CanonicalEnvelopeBudgetTests::utf8EscapesAndSurrogateChunkBoundariesAreExact()
{
    const auto emoji=QString::fromUcs4(U"\U0001F600");const QString text=QString(255,QLatin1Char('a'))+emoji+QString(600,QChar(ushort(0x4e2d)))+QStringLiteral("\"\\\n\t\r");
    const QJsonObject root{{"ключ-"+emoji,text},{"array",QJsonArray{1.25,-0.0,true,false,QJsonValue(QJsonValue::Null),QJsonObject{{"end",text}}}}};
    const auto result=CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::HostRequest,root);QVERIFY(result);QCOMPARE(result->bytes(),QJsonDocument(root).toJson(QJsonDocument::Compact));
}
void CanonicalEnvelopeBudgetTests::wrapperOverheadCannotBeDropped()
{
    const auto maximum=CanonicalEnvelopeBudget::maximum(CanonicalEnvelopeKind::DllJobRequest);QJsonObject fragment{{"payload",QString(maximum-30,QLatin1Char('x'))}};QVERIFY(CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::DllJobRequest,fragment));
    QJsonObject full{{"format","nsktsh-solver-job"},{"run_id","run-with-overhead"},{"workspace",fragment},{"owner",QJsonObject{{"id","captured-owner"}}}};
    QVERIFY(!CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::DllJobRequest,full));QVERIFY(CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::HostRequest,full));
}
void CanonicalEnvelopeBudgetTests::authoringDoesNotRaiseRunLimitsOrTrimUnknownFields()
{
    QJsonObject object{{"unknown_extension",QString(2*1024*1024,QLatin1Char('x'))},{"path","not-an-IO-dependency"}};
    const auto authored=CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::AuthoringExport,object);QVERIFY(authored);QVERIFY(!CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::QueueRequest,object));QVERIFY(!CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::SolverSettings,object));
    const auto cli=CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::CliConfiguration,object);QVERIFY(cli);QCOMPARE(QJsonDocument::fromJson(cli->bytes()).object(),object);
}
void CanonicalEnvelopeBudgetTests::invalidDeepOrUnicodeValuesRefuseBeforeWriter()
{
    QJsonValue value=true;for(int i=0;i<70;++i)value=QJsonArray{value};QVERIFY(!CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::AuthoringExport,{{"deep",value}}));
    QVERIFY(!CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::HostRequest,{{"invalid",QString(1,QChar(ushort(0xd800)))}}));
    QVERIFY(!CanonicalEnvelopeBudget::encode(static_cast<CanonicalEnvelopeKind>(999),{}));
}
QTEST_APPLESS_MAIN(CanonicalEnvelopeBudgetTests)
#include "CanonicalEnvelopeBudgetTests.moc"
