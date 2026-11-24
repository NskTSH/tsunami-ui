#pragma once
// Authored fixtures only. No test in this stage has been executed.
#include "model/Project.h"
#include "model/ProjectScenarioAdmission.h"
#include "model/ScenarioDocument.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <future>

namespace ScenarioCaptureFixtures {
inline QByteArray Terrain(){return "ncols 3\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -4 -8\n-16 -32 -64\n";}
inline QString Sha(const QByteArray& bytes){return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());}
inline bool Write(const QString& path,const QByteArray& bytes){QFile file(path);return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size();}
inline QByteArray Read(const QString& path){QFile file(path);return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray{};}
struct Edit {WorkspaceScenarioDraft scenario;WorkspaceLayerData layer;QJsonObject canonical;};
inline bool Make(const QString& path,Edit& out,QString* error=nullptr)
{
    WorkspaceSourceBinding binding;binding.sourceSha256=Sha(Terrain());binding.encodedBytes=static_cast<quint64>(Terrain().size());binding.format="asc";
    WorkspaceTerrainSource terrain;auto& metadata=terrain.metadata;metadata.rows=2;metadata.columns=3;metadata.georeferenced=true;metadata.xllCorner=100;metadata.yllCorner=200;metadata.cellSize=5;metadata.hasNoData=true;metadata.noDataValue=-9999;metadata.format="asc";metadata.sourceConvention="positive_up";metadata.sourceSha256=binding.sourceSha256;terrain.horizontalCrs="LOCAL_METRES";terrain.verticalDatum="MSL";binding.terrain=terrain;
    WorkspaceLayerData layer;layer.id="terrain";layer.name="Terrain";layer.kind=WorkspaceLayerKind::Bathymetry;layer.sourcePath=path;layer.rasterSource=binding;
    auto config=ScenarioDocument::newCoastalConfiguration();auto grid=config.value("grid").toObject();grid.insert("rows",2);grid.insert("columns",3);grid.insert("x",QJsonObject{{"spacing_model","constant"},{"step",5.0}});grid.insert("y",QJsonObject{{"spacing_model","constant"},{"step",5.0}});grid.insert("registration",QJsonObject{{"model","axis_aligned_north_to_south_cell_center_v1"},{"first_cell_center_x",102.5},{"first_cell_center_y",207.5}});config.insert("grid",grid);
    const QJsonObject asset{{"role","topobathymetry"},{"path",path},{"sha256",binding.sourceSha256}};config.insert("inputs",QJsonArray{asset});auto coastal=config.value("coastal_data").toObject();coastal.insert("horizontal_crs","LOCAL_METRES");coastal.insert("vertical_datum","MSL");auto raster=coastal.value("topobathymetry").toObject();raster.insert("asset",asset);raster.insert("resolution_x",5.0);raster.insert("resolution_y",5.0);coastal.insert("topobathymetry",raster);config.insert("coastal_data",coastal);
    config.insert("unexposed_fixture",QJsonObject{{"path","not-a-dependency"},{"values",QJsonArray{true,4,QJsonValue(QJsonValue::Null)}}});
    WorkspaceScenarioDraft scenario;if(!WorkspaceScenarioDraft::adoptCanonical("scenario",config,{{"topobathymetry",layer.id}},{{layer.id,path,binding}},scenario,error))return false;out={scenario,layer,config};return true;
}
inline bool Apply(Project& project,const Edit& edit,QString& error)
{
    const auto capture=project.captureScenarioEdit(&error);if(!capture)return false;
    const auto candidate=std::async(std::launch::async,[capture,edit,&error]{return ProjectScenarioAdmission::prepare(capture,edit.scenario,{edit.layer},capture->document().modelDraft(),&error);}).get();
    return candidate&&project.applyScenarioEdit(candidate,&error);
}
inline bool Value(Project& project,double cfl,QString* error=nullptr)
{auto scenario=project.document().scenarioDraft();if(!scenario)return false;auto safety=scenario->configuration.value("safety").toObject();safety.insert("max_cfl",cfl);scenario->configuration.insert("safety",safety);return project.applyScenarioValues(scenario,project.modelDraft(),error);}
}
