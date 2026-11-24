// AUTHORED CANDIDATE ONLY. No preparation/provider/test was executed here.
#include "solver/PreparedSolverInput.h"
#include "model/CanonicalEnvelopeBudget.h"
#include "model/ScenarioDocument.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>
#include <future>

namespace {
const QByteArray Terrain("ncols 2\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -4\n-8 -16\n");
bool Write(const QString& path,const QByteArray& bytes){QFile file(path);return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size();}
QString Sha(const QByteArray& bytes){return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());}
QJsonObject Config(const QString& path)
{
    auto c=ScenarioDocument::newCoastalConfiguration();const QJsonObject asset{{"role","topobathymetry"},{"path",path},{"sha256",Sha(Terrain)}};c.insert("inputs",QJsonArray{asset});auto grid=c.value("grid").toObject();grid.insert("rows",2);grid.insert("columns",2);grid.insert("x",QJsonObject{{"spacing_model","constant"},{"step",5.0}});grid.insert("y",QJsonObject{{"spacing_model","constant"},{"step",5.0}});c.insert("grid",grid);auto coastal=c.value("coastal_data").toObject();coastal.insert("horizontal_crs","LOCAL_METRES");coastal.insert("vertical_datum","MSL");auto topography=coastal.value("topobathymetry").toObject();topography.insert("asset",asset);coastal.insert("topobathymetry",topography);c.insert("coastal_data",coastal);return c;
}
QByteArray Settings(const PreparedSolverInput& input){const auto s=input.abi().settings_json;return QByteArray(s.data,static_cast<qsizetype>(s.size));}
}
class PreparedCanonicalObjectTests final:public QObject
{
    Q_OBJECT
private slots:
    void sameExistingNumericPathWithoutOriginReread();
    void changedExternalSourceFailsFreshHashes();
    void relativeCapturedPortsNeverUseProcessWorkingDirectory();
    void settingsOneMiBLimitRemainsIndependent();
};
void PreparedCanonicalObjectTests::sameExistingNumericPathWithoutOriginReread()
{
    QTemporaryDir temporary;QVERIFY(temporary.isValid());const auto terrain=temporary.filePath("terrain.asc"),origin=temporary.filePath("origin.json");QVERIFY(Write(terrain,Terrain));auto config=Config(terrain);QVERIFY(Write(origin,QJsonDocument(config).toJson()));QString error;
    const auto fileBased=std::async(std::launch::async,[&]{return PreparedSolverInput::prepare({}, {},origin,&error);}).get();QVERIFY2(fileBased,qPrintable(error));QVERIFY(QFile::remove(origin));
    const auto captured=std::async(std::launch::async,[&]{return PreparedSolverInput::prepareCanonicalObject(config,&error);}).get();QVERIFY2(captured,qPrintable(error));QVERIFY(captured->isCanonical());QCOMPARE(Settings(*captured),Settings(*fileBased));QCOMPARE(captured->canonicalOutput(),fileBased->canonicalOutput());
    const auto& a=captured->abi();const auto& b=fileBased->abi();QCOMPARE(a.steps,b.steps);QCOMPARE(a.step_seconds,b.step_seconds);QCOMPARE(a.grid_count,b.grid_count);QCOMPARE(a.grids[0].value_count,b.grids[0].value_count);for(quint64 i=0;i<a.grids[0].value_count;++i){QCOMPARE(a.grids[0].depth[i],b.grids[0].depth[i]);QCOMPARE(a.grids[0].valid[i],b.grids[0].valid[i]);}
    config.insert("time",QJsonObject{{"steps",1},{"step_seconds",9.0}});QVERIFY(QFile::remove(terrain));QCOMPARE(captured->abi().steps,quint64(200));QCOMPARE(captured->abi().grids[0].depth[0],2.0); // Owned existing numeric snapshot, not provider readiness.
}
void PreparedCanonicalObjectTests::changedExternalSourceFailsFreshHashes()
{
    QTemporaryDir temporary;const auto path=temporary.filePath("terrain.asc");QVERIFY(Write(path,Terrain));const auto config=Config(path);auto altered=Terrain;altered.replace("-2 -4","-3 -4");QVERIFY(Write(path,altered));QString error;
    const auto input=std::async(std::launch::async,[&]{return PreparedSolverInput::prepareCanonicalObject(config,&error);}).get();QVERIFY(!input);QVERIFY(error.contains("SHA-256"));
}
void PreparedCanonicalObjectTests::relativeCapturedPortsNeverUseProcessWorkingDirectory()
{
    auto config=Config("relative-terrain.asc");QString error;const auto input=PreparedSolverInput::prepareCanonicalObject(config,&error);QVERIFY(!input);QVERIFY(error.contains("resolved absolute"));
}
void PreparedCanonicalObjectTests::settingsOneMiBLimitRemainsIndependent()
{
    QTemporaryDir temporary;const auto path=temporary.filePath("terrain.asc");QVERIFY(Write(path,Terrain));auto config=Config(path);auto solver=config.value("solver").toObject();auto options=solver.value("options").toObject();options.insert("unexposed_payload",QString(1024*1024,QLatin1Char('x')));solver.insert("options",options);config.insert("solver",solver);QVERIFY(CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::AuthoringExport,config));QString error;
    const auto input=std::async(std::launch::async,[&]{return PreparedSolverInput::prepareCanonicalObject(config,&error);}).get();QVERIFY(!input);QVERIFY(error.contains("byte")||error.contains("envelope"));
}
QTEST_GUILESS_MAIN(PreparedCanonicalObjectTests)
#include "PreparedCanonicalObjectTests.moc"
