#include "model/PreparedDomainRelation.h"
#include "model/LocalDomainPreparation.h"
#include "model/PreparedDomain.h"
#include "model/Project.h"
#include "model/ProjectScenarioAdmission.h"
#include "model/ProjectStorage.h"
#include "model/RasterSource.h"
#include "model/ScenarioConfigurationView.h"
#include "ui/DomainBuilderWidget.h"
#include "ui/ScenarioAuthoringCoordinator.h"
#include "ui/ScenarioEditor.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <QtTest>
#include <future>
#include <type_traits>
#include <thread>
#include <utility>

// A relation can be issued only by its worker loader. It does not stand in for
// a prepared solver input, a provider/host or any physical computation.
static_assert(!std::is_default_constructible_v<VerifiedPreparedDomainRelation>);

namespace {
// These setup/read helpers own a real native thread. The join completes its
// native TLS teardown before consuming results or destroying HDF5 fixtures.
template<class Operation>
auto NativeJob(Operation&& operation)
{
    using Result=std::invoke_result_t<std::decay_t<Operation>>;
    std::packaged_task<Result()> task(std::forward<Operation>(operation));
    auto future=task.get_future();std::thread worker(std::move(task));
    worker.join();return future.get();
}
bool Write(const QString& path,const QByteArray& bytes,bool fresh=false)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | (fresh?QIODevice::NewOnly:QIODevice::Truncate)) &&
        file.write(bytes)==bytes.size() && file.flush();
}
QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly)?file.read(1024*1024):QByteArray{};
}
QString Sha(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()); }
QByteArray Terrain()
{
    QByteArray result="ncols 8\nnrows 8\nxllcorner 100\nyllcorner 200\ncellsize 10\nNODATA_value -9999\n";
    for(int row=0;row<8;++row)for(int column=0;column<8;++column)
        result+="-10"+QByteArray(column==7?"\n":" ");
    return result;
}
QJsonObject Definition(bool adaptive)
{
    return {{"schema_version",1},{"levels",QJsonArray{
        QJsonObject{{"id","bay"},{"parent","root"},{"row",1},{"column",1},{"rows",2},{"columns",2},{"ratio",2}},
        QJsonObject{{"id","harbour"},{"parent","bay"},{"row",1},{"column",1},{"rows",1},{"columns",1},{"ratio",2}}}},
        {"adaptation",QJsonObject{{"enabled",adaptive},{"max_passes",24},{"max_triangles",20000},
            {"coast_band_m",0.0},{"slope_threshold",0.0},{"target_size",0.0}}}};
}
QString InputPath(const QJsonObject& configuration,const QString& role)
{
    for(const auto& value:configuration.value("inputs").toArray())
        if(value.toObject().value("role").toString()==role)return value.toObject().value("path").toString();
    return {};
}
QJsonObject ReplaceInput(QJsonObject configuration,const QString& role,const QString& path,const QString& sha)
{
    auto inputs=configuration.value("inputs").toArray();
    for(qsizetype i=0;i<inputs.size();++i)if(inputs[i].toObject().value("role").toString()==role) {
        auto input=inputs[i].toObject();input.insert("path",path);input.insert("sha256",sha);inputs[i]=input;
    }
    configuration.insert("inputs",inputs);return configuration;
}
struct Fixture {
    QTemporaryDir root;
    QString assets,source,preparedDirectory,manifest,grid,mesh,canonicalPath;
    QByteArray originalBytes,manifestBytes;
    QJsonObject canonical;
    ModelDraft model;
    PreparedDomain prepared;
    bool make(bool adaptive,QString* error,bool legacy=false)
    {
        if(!root.isValid())return false;
        assets=root.filePath("owned-assets");if(!QDir().mkpath(assets))return false;
        source=QDir(assets).filePath("original.asc");originalBytes=Terrain();
        if(!Write(source,originalBytes,true))return false;
        LocalDomainPreparationOptions options;
        options.inputPath=source;options.outputDirectory=QDir(assets).filePath("prepared");
        options.horizontalCrs="LOCAL_METRES";options.verticalDatum="MSL";
        options.mesh=true;options.definition=legacy?QJsonObject{}:Definition(adaptive);
        struct Prepared {QString manifest,error;std::optional<PreparedDomain> domain;};
        auto result=NativeJob([options] {
            Prepared preparedResult;
            if(LocalDomainPreparation::prepare(options,&preparedResult.manifest,&preparedResult.error))
                preparedResult.domain=PreparedDomain::load(preparedResult.manifest,&preparedResult.error);
            return preparedResult;
        });
        if(!result.domain){if(error)*error=result.error;return false;}
        prepared=std::move(*result.domain);manifest=result.manifest;preparedDirectory=options.outputDirectory;
        grid=prepared.gridPath;mesh=prepared.meshPath;manifestBytes=Read(manifest);
        RunupScenarioOptions runup;runup.applicationOwnedOutput=true;
        runup.solverId=legacy?"coastal-legacy-fv-cpu":adaptive?"prepared-adaptive-dg-cpu":"prepared-hierarchy-fv-cpu";
        runup.hierarchyTimeStepping=legacy || adaptive?"synchronous":"local";
        runup.maxCfl=adaptive?0.2:0.4;runup.dynamicAdaptation=adaptive;
        auto generated=prepared.buildRunupConfiguration(runup,error);if(!generated)return false;
        canonical=*generated;canonicalPath=QDir(assets).filePath("canonical.json");
        if(!Write(canonicalPath,QJsonDocument(canonical).toJson(),true))return false;
        // Use the real builder's complete authoring schema, retaining the
        // ORIGINAL source instead of substituting the generated root raster.
        DomainBuilderWidget defaults;auto domain=defaults.draftState();
        domain.insert("source_path",source);domain.insert("output_directory",preparedDirectory);
        domain.insert("horizontal_crs",options.horizontalCrs);domain.insert("vertical_datum",options.verticalDatum);
        domain.insert("crop_enabled",false);domain.insert("crop_row",0);domain.insert("crop_column",0);
        domain.insert("crop_rows",8);domain.insert("crop_columns",8);domain.insert("refinement_ratio",1);
        domain.insert("build_mesh",true);domain.insert("definition_enabled",!legacy);
        if(!legacy)domain.insert("definition",options.definition);
        domain.insert("prepared_manifest_path",manifest);domain.insert("raster_import",options.rasterImport.toJson());
        auto authoredRunup=domain.value("runup").toObject();authoredRunup.insert("solver_id",runup.solverId);
        authoredRunup.insert("hierarchy_time_stepping",runup.hierarchyTimeStepping);authoredRunup.insert("dynamic_adaptation",adaptive);
        authoredRunup.insert("still_water_level",runup.stillWaterLevel);authoredRunup.insert("step_seconds",runup.stepSeconds);
        authoredRunup.insert("steps",runup.steps);authoredRunup.insert("max_cfl",runup.maxCfl);authoredRunup.insert("dry_depth",runup.dryDepth);
        authoredRunup.insert("adaptation_interval",runup.adaptationIntervalSteps);authoredRunup.insert("maximum_refinement_levels",runup.maximumRefinementLevels);
        authoredRunup.insert("maximum_elements",runup.maximumElements);authoredRunup.insert("refine_threshold",runup.refineThreshold);
        authoredRunup.insert("coarsen_threshold",runup.coarsenThreshold);authoredRunup.insert("refine_wet_front",runup.refineWetFront);
        domain.insert("runup",authoredRunup);model.domainPreparation=domain;
        return ModelDraft::validateDomainPreparation(domain,error);
    }
    bool writeCanonical(const QJsonObject& value) {return Write(canonicalPath,QJsonDocument(value).toJson());}
};
struct Runtime {
    QSharedPointer<Project> project=QSharedPointer<Project>::create();
    ApplicationRetirementCoordinator retirement{*qApp};
    RetirementProjectToken projectToken;
    RetirementViewToken viewToken;
    ScenarioAuthoringCoordinator* coordinator=nullptr;
    bool start(QString* error)
    {
        coordinator=ScenarioAuthoringCoordinator::forProject(project.data());
        return retirement.ensureProject(project.staticCast<QObject>(),projectToken,error) &&
            retirement.attachView(projectToken,viewToken,error) &&
            coordinator->attachRetirement(&retirement,projectToken,error);
    }
    bool seed(const Fixture& fixture,QString* error)
    {
        ProjectStorageDocument storage;
        if(!storage.document.setModelDraft(fixture.model,error))return false;
        storage.document.execution().bathymetryFile=fixture.source;
        WorkspaceLayerData original;original.id="original-terrain";original.name="Original authoring source";
        original.kind=WorkspaceLayerKind::Bathymetry;original.sourcePath=fixture.source;
        return storage.document.upsertLayer(original,error) &&
            project->adoptProjectDraft(std::move(storage),error,true);
    }
    ~Runtime()
    {
        if(viewToken.isValid())retirement.abandonView(viewToken);
        QElapsedTimer timeout;timeout.start();
        while(retirement.hasPendingRetirement() && timeout.elapsed()<5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents,10);QThread::msleep(1);
        }
    }
};
bool Materialize(const Project& project,QJsonObject& output,QString* error)
{
    return project.document().scenarioDraft() &&
        project.document().scenarioDraft()->materialize(project.document().scenarioAssets(),output,error);
}
std::shared_ptr<const VerifiedPreparedDomainRelation> Relation(const QJsonObject& canonical,QString* error)
{
    struct Loaded {std::shared_ptr<const VerifiedPreparedDomainRelation> relation;QString error;};
    const auto result=NativeJob([canonical] {
        Loaded value;value.relation=VerifiedPreparedDomainRelation::load(canonical,&value.error);return value;
    });if(error)*error=result.error;return result.relation;
}
bool Require(const QJsonObject& domain,const QJsonObject& canonical,const QString& selected,QString* error)
{
    struct Admitted {bool ok=false;QString error;};
    const auto result=NativeJob([domain,canonical,selected] {
        Admitted value;value.ok=VerifiedPreparedDomainRelation::requireCurrentAuthoring(domain,canonical,selected,&value.error);return value;
    });if(error)*error=result.error;return result.ok;
}
struct ModelView {
    QObject lifetime;
    ModelDraft base,proposed;
    quint64 generation=1;
    bool attach(Runtime& runtime,QString* error)
    {
        base=proposed=runtime.project->modelDraft();
        return runtime.coordinator->registerModelView(&lifetime,[this](ScenarioModelEdit& edit,QString*) {
            edit={base,proposed,generation};return true;
        },[this]{return generation;},[this](const ModelDraft& value){base=proposed=value;++generation;},error);
    }
};
}

class PreparedScenarioCoherenceTests final : public QObject
{
    Q_OBJECT
private slots:
    void hierarchyImportKeepsRealPreparedClosureAndOriginalAuthoringSource();
    void adaptiveDgImportIsOneUndoAndRedoRestoresCompleteClosure();
    void embeddedHdfColdOpenPreservesClosureWithOriginalAssetsWithheld();
    void sourceEditInvalidatesDerivedTerrainUntilRebuildAndUndoRestores();
    void geometryEditInvalidatesDerivedTerrainUntilRebuildAndUndoRestores();
    void missingBuilderArtifactCannotUseCanonicalOrLegacyFallback();
    void corruptIncomingPreparedArtifactsRejectAtomically();
    void samePathOriginalSourceChangeFailsFreshCheckGate();
    void ownerValueProofCannotReplacePreparedPorts();
    void coastalOnlyAliasRequiresActualVerifiedRootIdentity();
    void legacyV1RebuildReplacesInvalidatedRootThroughTypedBuilderManifest();
    void missingRawSourceWithoutBuilderKeepsLegacyBehavior();
};

void PreparedScenarioCoherenceTests::hierarchyImportKeepsRealPreparedClosureAndOriginalAuthoringSource()
{
    Fixture fixture;QString error;QVERIFY2(fixture.make(false,&error),qPrintable(error));
    QCOMPARE(fixture.prepared.schemaVersion,2);QCOMPARE(fixture.prepared.levels.size(),2);
    Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.seed(fixture,&error));
    ScenarioEditor editor;editor.bindSharedProject(runtime.coordinator);
    QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY2(runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error),qPrintable(error));
    QCOMPARE(history.count(),1);QVERIFY(!editor.isDirty());
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("source_path").toString(),fixture.source);
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("prepared_manifest_path").toString(),fixture.manifest);
    QCOMPARE(runtime.project->bathymetryPath(),fixture.grid);QVERIFY(runtime.project->bathymetryPath()!=fixture.source);
    QJsonObject canonical;QVERIFY2(Materialize(*runtime.project,canonical,&error),qPrintable(error));
    QCOMPARE(VerifiedPreparedDomainRelation::preparedPorts(canonical),VerifiedPreparedDomainRelation::preparedPorts(fixture.canonical));
    QCOMPARE(InputPath(canonical,"prepared_domain"),fixture.manifest);
    QCOMPARE(InputPath(canonical,"prepared_grid_bay"),fixture.prepared.levels[0].gridPath);
    QCOMPARE(InputPath(canonical,"prepared_grid_harbour"),fixture.prepared.levels[1].gridPath);
    QCOMPARE(InputPath(canonical,"prepared_mesh"),fixture.mesh);
    const auto relation=Relation(canonical,&error);QVERIFY2(relation,qPrintable(error));
    QVERIFY(relation->matchesConfiguration(canonical));
    QVERIFY2(Require(runtime.project->modelDraft().domainPreparation,canonical,fixture.grid,&error),qPrintable(error));
    QCOMPARE(Read(fixture.source),fixture.originalBytes);QCOMPARE(Read(fixture.manifest),fixture.manifestBytes);
}

void PreparedScenarioCoherenceTests::adaptiveDgImportIsOneUndoAndRedoRestoresCompleteClosure()
{
    Fixture fixture;QString error;QVERIFY2(fixture.make(true,&error),qPrintable(error));
    QVERIFY(fixture.prepared.adaptation.value("stats").toObject().value("split_edges").toInt()>0);
    QVERIFY(fixture.prepared.meshTriangles.size()>128);
    Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.seed(fixture,&error));
    const auto original=runtime.project->document().encode();QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY2(runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error),qPrintable(error));
    QCOMPARE(history.count(),1);const auto accepted=runtime.project->document().encode();
    QJsonObject canonical;QVERIFY(Materialize(*runtime.project,canonical,&error));
    QCOMPARE(canonical.value("solver").toObject().value("id").toString(),QString("prepared-adaptive-dg-cpu"));
    QCOMPARE(InputPath(canonical,"bathymetry"),fixture.grid);QCOMPARE(InputPath(canonical,"topobathymetry"),fixture.grid);
    QCOMPARE(InputPath(canonical,"prepared_mesh"),fixture.mesh);QVERIFY(Relation(canonical,&error));
    QVERIFY(runtime.project->undo());QCOMPARE(runtime.project->document().encode(),original);QVERIFY(!runtime.project->canUndo());
    QVERIFY(runtime.project->redo());QCOMPARE(runtime.project->document().encode(),accepted);
    QVERIFY(Materialize(*runtime.project,canonical,&error));QVERIFY(Relation(canonical,&error));
}

void PreparedScenarioCoherenceTests::embeddedHdfColdOpenPreservesClosureWithOriginalAssetsWithheld()
{
    Fixture fixture;QString error;QVERIFY2(fixture.make(true,&error),qPrintable(error));
    const auto destination=fixture.root.filePath("saved.tsunamiproj");
    {
        Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.seed(fixture,&error));
        QVERIFY2(runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error),qPrintable(error));
        WorkspaceDocument snapshot;QVERIFY(runtime.project->captureProjectSave(snapshot,&error));
        struct Saved {ProjectStoragePlan plan;ProjectFileRevision revision;QString error;bool ok=false;};
        auto saved=NativeJob([snapshot,destination] {
            Saved value;value.ok=ProjectStorage::prepare(snapshot,{},destination,ProjectStorageMode::Hdf5EmbeddedInputs,value.plan,&value.error) &&
                ProjectStorage::write(value.plan,destination,&value.error,{}, {},&value.revision);return value;
        });QVERIFY2(saved.ok,qPrintable(saved.error));
        QVERIFY2(runtime.project->publishProjectSave(snapshot,destination,ProjectStorageMode::Hdf5EmbeddedInputs,&error,
            saved.revision,&saved.plan.publishedDocument),qPrintable(error));
    }
    const auto withheld=fixture.root.filePath("originals-withheld");
    QVERIFY(QDir().rename(fixture.assets,withheld));QVERIFY(!QFileInfo::exists(fixture.assets));
    struct Opened {ProjectStorageDocument storage;QString error;bool ok=false;};
    auto opened=NativeJob([destination,cache=fixture.root.filePath("cold-cache")] {
        Opened value;value.ok=ProjectStorage::read(destination,value.storage,&value.error,{},cache);return value;
    });QVERIFY2(opened.ok,qPrintable(opened.error));
    Runtime cold;QVERIFY(cold.start(&error));
    QVERIFY2(cold.project->adoptProjectStorage(destination,std::move(opened.storage),&error,true),qPrintable(error));
    QJsonObject canonical;QVERIFY2(Materialize(*cold.project,canonical,&error),qPrintable(error));
    const auto mountedManifest=InputPath(canonical,"prepared_domain");
    QVERIFY(!mountedManifest.isEmpty());QVERIFY(mountedManifest!=fixture.manifest);
    QCOMPARE(Read(mountedManifest),fixture.manifestBytes); // Original manifest bytes are not rewritten.
    const auto mountedSource=cold.project->modelDraft().domainPreparation.value("source_path").toString();
    QVERIFY(mountedSource!=fixture.source);QCOMPARE(Read(mountedSource),fixture.originalBytes);
    QVERIFY2(Relation(canonical,&error),qPrintable(error));
    QVERIFY2(Require(cold.project->modelDraft().domainPreparation,canonical,cold.project->bathymetryPath(),&error),qPrintable(error));
    for(const auto& value:VerifiedPreparedDomainRelation::preparedPorts(canonical)) {
        const auto input=value.toObject();const auto path=input.value("path").toString();
        QVERIFY(!path.startsWith(fixture.assets+'/'));QVERIFY(!path.startsWith(withheld+'/'));
        QCOMPARE(Sha(Read(path)),input.value("sha256").toString());
    }
    QVERIFY(QFileInfo::exists(destination));QVERIFY(QFileInfo::exists(withheld));
}

void PreparedScenarioCoherenceTests::sourceEditInvalidatesDerivedTerrainUntilRebuildAndUndoRestores()
{
    Fixture fixture;QString error;QVERIFY(fixture.make(false,&error));Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.seed(fixture,&error));
    QVERIFY2(runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error),qPrintable(error));
    const auto accepted=runtime.project->document().encode();const auto replacement=QDir(fixture.assets).filePath("replacement.asc");
    QVERIFY(Write(replacement,fixture.originalBytes,true));ModelView view;QVERIFY(view.attach(runtime,&error));
    view.proposed.domainPreparation.insert("source_path",replacement);++view.generation;
    QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY2(runtime.coordinator->settleAndWait(nullptr,&error),qPrintable(error));QCOMPARE(history.count(),1);
    QVERIFY(runtime.project->modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty());
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("source_path").toString(),replacement);
    QVERIFY(!VerifiedPreparedDomainRelation::hasPreparedPorts(runtime.project->document().scenarioDraft()->configuration));
    QVERIFY(runtime.project->document().scenarioDraft()->rasterInputs.isEmpty());QVERIFY(runtime.project->bathymetryPath().isEmpty());
    QJsonObject canonical;QVERIFY(!Materialize(*runtime.project,canonical,&error));QVERIFY(!error.isEmpty());
    QVERIFY(runtime.project->undo());QCOMPARE(runtime.project->document().encode(),accepted);
    QVERIFY(Materialize(*runtime.project,canonical,&error));QVERIFY2(Relation(canonical,&error),qPrintable(error));
}

void PreparedScenarioCoherenceTests::geometryEditInvalidatesDerivedTerrainUntilRebuildAndUndoRestores()
{
    Fixture fixture;QString error;QVERIFY(fixture.make(true,&error));Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.seed(fixture,&error));
    QVERIFY2(runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error),qPrintable(error));
    const auto accepted=runtime.project->document().encode();ModelView view;QVERIFY(view.attach(runtime,&error));
    auto& domain=view.proposed.domainPreparation;domain.insert("crop_enabled",true);domain.insert("crop_row",1);domain.insert("crop_column",1);
    domain.insert("crop_rows",6);domain.insert("crop_columns",6);++view.generation;
    QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY2(runtime.coordinator->settleAndWait(nullptr,&error),qPrintable(error));QCOMPARE(history.count(),1);
    QVERIFY(runtime.project->modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty());
    QVERIFY(!VerifiedPreparedDomainRelation::hasPreparedPorts(runtime.project->document().scenarioDraft()->configuration));
    QVERIFY(runtime.project->document().scenarioDraft()->rasterInputs.isEmpty());QVERIFY(runtime.project->bathymetryPath().isEmpty());
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("source_path").toString(),fixture.source);
    QJsonObject canonical;QVERIFY(!Materialize(*runtime.project,canonical,&error));
    QVERIFY(runtime.project->undo());QCOMPARE(runtime.project->document().encode(),accepted);
    QVERIFY(Materialize(*runtime.project,canonical,&error));QVERIFY(Relation(canonical,&error));
}

void PreparedScenarioCoherenceTests::missingBuilderArtifactCannotUseCanonicalOrLegacyFallback()
{
    Fixture fixture;QString error;QVERIFY(fixture.make(false,&error));
    auto domain=fixture.model.domainPreparation;domain.insert("prepared_manifest_path",QString{});
    QVERIFY(!Require(domain,fixture.canonical,fixture.grid,&error));QVERIFY(error.contains("Rebuild",Qt::CaseInsensitive));
    QVERIFY(!Require(domain,{},fixture.grid,&error));QVERIFY(error.contains("fallback",Qt::CaseInsensitive));
    // A simple coastal config has no prepared ports and cannot disguise a
    // builder whose prepared-artifact evidence has been invalidated.
    QVERIFY(!Require(domain,ScenarioDocument::newCoastalConfiguration(),fixture.source,&error));
    QVERIFY(!error.isEmpty());
}

void PreparedScenarioCoherenceTests::corruptIncomingPreparedArtifactsRejectAtomically()
{
    for(const auto& damage:QStringList{"manifest","grid","mesh","declared_sha"}) {
        Fixture fixture;QString error;QVERIFY2(fixture.make(true,&error),qPrintable(error));
        Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.seed(fixture,&error));
        const auto before=runtime.project->document().encode();const auto revision=runtime.project->authoringRevision();
        const auto leases=runtime.project->sourceLifetime().size();
        QSignalSpy history(runtime.project.data(),&Project::historyChanged),changed(runtime.project.data(),&Project::projectChanged);
        if(damage=="manifest")QVERIFY(Write(fixture.manifest,"{invalid prepared manifest\n"));
        else if(damage=="grid")QVERIFY(Write(fixture.grid,"damaged root grid\n"));
        else if(damage=="mesh")QVERIFY(Write(fixture.mesh,"damaged mesh\n"));
        else {
            auto invalid=ReplaceInput(fixture.canonical,"prepared_grid_bay",fixture.prepared.levels[0].gridPath,QString(64,'0'));
            QVERIFY(fixture.writeCanonical(invalid));
        }
        QVERIFY2(!runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error),qPrintable(damage));
        QVERIFY2(!error.isEmpty(),qPrintable(damage));QCOMPARE(history.count(),0);QCOMPARE(changed.count(),0);
        QCOMPARE(runtime.project->authoringRevision(),revision);QCOMPARE(runtime.project->document().encode(),before);
        QCOMPARE(runtime.project->sourceLifetime().size(),leases);QVERIFY(!runtime.coordinator->isBusy());
        QCOMPARE(Read(fixture.source),fixture.originalBytes);
    }
}

void PreparedScenarioCoherenceTests::samePathOriginalSourceChangeFailsFreshCheckGate()
{
    Fixture fixture;QString error;QVERIFY(fixture.make(false,&error));Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.seed(fixture,&error));
    QVERIFY2(runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error),qPrintable(error));
    QJsonObject canonical;QVERIFY(Materialize(*runtime.project,canonical,&error));
    QVERIFY2(Require(runtime.project->modelDraft().domainPreparation,canonical,fixture.grid,&error),qPrintable(error));
    const auto accepted=runtime.project->document().encode();QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    const auto gridBefore=Read(fixture.grid),meshBefore=Read(fixture.mesh);
    auto changed=fixture.originalBytes;changed.replace("-10","-11");QCOMPARE(changed.size(),fixture.originalBytes.size());
    QVERIFY(Write(fixture.source,changed));
    struct Inspected {bool ok=false;RasterSourceMetadata metadata;QString error;};
    const auto inspection=NativeJob([source=fixture.source] {
        Inspected value;value.ok=RasterSource::inspect(source,value.metadata,&value.error);return value;
    });QVERIFY2(inspection.ok,qPrintable(inspection.error));QVERIFY(inspection.metadata.sourceSha256!=fixture.prepared.sourceSha256);
    QVERIFY(!Require(runtime.project->modelDraft().domainPreparation,canonical,fixture.grid,&error));QVERIFY(!error.isEmpty());
    QVERIFY(!Require(runtime.project->modelDraft().domainPreparation,{},fixture.grid,&error));QVERIFY(!error.isEmpty());
    QCOMPARE(runtime.project->document().encode(),accepted);QCOMPARE(history.count(),0); // Check is not an authoring mutation.
    QCOMPARE(Read(fixture.manifest),fixture.manifestBytes);QCOMPARE(Read(fixture.grid),gridBefore);QCOMPARE(Read(fixture.mesh),meshBefore);
}

void PreparedScenarioCoherenceTests::ownerValueProofCannotReplacePreparedPorts()
{
    Fixture fixture;QString error;QVERIFY(fixture.make(true,&error));Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.seed(fixture,&error));
    QVERIFY2(runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error),qPrintable(error));
    const auto accepted=runtime.project->document().encode();const auto revision=runtime.project->authoringRevision();
    auto replacement=*runtime.project->document().scenarioDraft();
    replacement.configuration=ReplaceInput(replacement.configuration,"prepared_mesh",fixture.mesh,QString(64,'0'));
    QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QVERIFY(!runtime.project->applyScenarioValues(replacement,runtime.project->modelDraft(),&error));QVERIFY(!error.isEmpty());
    QCOMPARE(runtime.project->document().encode(),accepted);QCOMPARE(runtime.project->authoringRevision(),revision);QCOMPARE(history.count(),0);
    QJsonObject canonical;QVERIFY(Materialize(*runtime.project,canonical,&error));
    const auto relation=Relation(canonical,&error);QVERIFY2(relation,qPrintable(error));
    QVERIFY(!relation->matchesConfiguration(ReplaceInput(canonical,"prepared_mesh",fixture.mesh,QString(64,'0'))));
    QVERIFY2(Require(runtime.project->modelDraft().domainPreparation,canonical,fixture.grid,&error),qPrintable(error));
}

void PreparedScenarioCoherenceTests::coastalOnlyAliasRequiresActualVerifiedRootIdentity()
{
    Fixture fixture;QString error;QVERIFY2(fixture.make(true,&error),qPrintable(error));
    auto coastalOnly=fixture.canonical;auto inputs=coastalOnly.value("inputs").toArray();
    for(qsizetype i=inputs.size();i>0;--i) {
        const auto role=inputs[i-1].toObject().value("role").toString();
        if(role=="bathymetry" || role=="topobathymetry")inputs.removeAt(i-1);
    }
    coastalOnly.insert("inputs",inputs);
    QVERIFY(InputPath(coastalOnly,"bathymetry").isEmpty());QVERIFY(InputPath(coastalOnly,"topobathymetry").isEmpty());
    QCOMPARE(InputPath(coastalOnly,"prepared_domain"),fixture.manifest);
    auto coastal=coastalOnly.value("coastal_data").toObject();auto raster=coastal.value("topobathymetry").toObject();
    auto alias=raster.value("asset").toObject();const auto rootBytes=Read(fixture.grid);
    QCOMPARE(alias.value("path").toString(),fixture.grid);QCOMPARE(alias.value("sha256").toString(),Sha(rootBytes));
    QVERIFY2(Relation(coastalOnly,&error),qPrintable(error));
    const auto separate=QDir(fixture.assets).filePath("separate-identical-root.asc");
    QVERIFY(QFile::copy(fixture.grid,separate));QVERIFY(separate!=fixture.grid);
    QCOMPARE(Read(separate),rootBytes);QCOMPARE(Sha(Read(separate)),fixture.prepared.gridSha256);
    alias.insert("path",separate);raster.insert("asset",alias);coastal.insert("topobathymetry",raster);
    auto invalid=coastalOnly;invalid.insert("coastal_data",coastal);
    // Equal content and geometry cannot replace the actual prepared root's
    // strict literal/canonical identity. The real numeric diagnostic is kept.
    const QString expected="Canonical coastal bathymetry alias or SHA-256 disagrees with the numeric root.";
    QVERIFY(!Relation(invalid,&error));QCOMPARE(error,expected);
    QCOMPARE(VerifiedPreparedDomainRelation::preparedPorts(invalid),VerifiedPreparedDomainRelation::preparedPorts(coastalOnly));
    Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.seed(fixture,&error));
    const auto before=runtime.project->document().encode();const auto revision=runtime.project->authoringRevision();
    const auto leases=runtime.project->sourceLifetime().size();
    QSignalSpy history(runtime.project.data(),&Project::historyChanged),changed(runtime.project.data(),&Project::projectChanged);
    QVERIFY(fixture.writeCanonical(invalid));
    QVERIFY(!runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error));QVERIFY(!error.isEmpty());
    QCOMPARE(runtime.project->document().encode(),before);QCOMPARE(runtime.project->authoringRevision(),revision);
    QCOMPARE(history.count(),0);QCOMPARE(changed.count(),0);QCOMPARE(runtime.project->sourceLifetime().size(),leases);
    QVERIFY(!runtime.coordinator->isBusy());QCOMPARE(Read(fixture.grid),rootBytes);QCOMPARE(Read(fixture.manifest),fixture.manifestBytes);
    QVERIFY(fixture.writeCanonical(coastalOnly));
    QVERIFY2(runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error),qPrintable(error));QCOMPARE(history.count(),1);
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("source_path").toString(),fixture.source);
    QJsonObject normalized;QVERIFY(Materialize(*runtime.project,normalized,&error));
    QCOMPARE(InputPath(normalized,"topobathymetry"),fixture.grid);QVERIFY2(Relation(normalized,&error),qPrintable(error));
}

void PreparedScenarioCoherenceTests::legacyV1RebuildReplacesInvalidatedRootThroughTypedBuilderManifest()
{
    Fixture fixture;QString error;QVERIFY2(fixture.make(false,&error,true),qPrintable(error));
    QCOMPARE(fixture.prepared.schemaVersion,1);QVERIFY(fixture.prepared.levels.isEmpty());
    QVERIFY(!fixture.model.domainPreparation.value("definition_enabled").toBool());
    QVERIFY(!VerifiedPreparedDomainRelation::hasPreparedPorts(fixture.canonical));
    Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.seed(fixture,&error));
    QVERIFY2(runtime.coordinator->importCanonical(fixture.canonicalPath,nullptr,&error),qPrintable(error));
    QJsonObject first;QVERIFY(Materialize(*runtime.project,first,&error));
    QCOMPARE(InputPath(first,"topobathymetry"),fixture.grid);
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("source_path").toString(),fixture.source);
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("prepared_manifest_path").toString(),fixture.manifest);
    QVERIFY2(Require(runtime.project->modelDraft().domainPreparation,first,fixture.grid,&error),qPrintable(error));

    // Choose the new destination in the same geometry edit. Publishing its
    // eventual matching manifest is then an artifact change, not a second
    // change of the authoring geometry or a forged second source catalog.
    const auto rebuiltDirectory=QDir(fixture.assets).filePath("rebuilt-v1");
    ModelView view;QVERIFY(view.attach(runtime,&error));auto& changedDomain=view.proposed.domainPreparation;
    changedDomain.insert("crop_enabled",true);changedDomain.insert("crop_row",1);changedDomain.insert("crop_column",1);
    changedDomain.insert("crop_rows",6);changedDomain.insert("crop_columns",6);changedDomain.insert("output_directory",rebuiltDirectory);
    ++view.generation;QVERIFY2(runtime.coordinator->settleAndWait(nullptr,&error),qPrintable(error));
    QVERIFY(runtime.project->modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty());
    QVERIFY(runtime.project->document().scenarioDraft()->rasterInputs.isEmpty());QVERIFY(runtime.project->bathymetryPath().isEmpty());
    QJsonObject unfinished;QVERIFY(!Materialize(*runtime.project,unfinished,&error));
    QVERIFY(!Require(runtime.project->modelDraft().domainPreparation,{},fixture.grid,&error));

    LocalDomainPreparationOptions options;options.inputPath=fixture.source;options.outputDirectory=rebuiltDirectory;
    options.horizontalCrs="LOCAL_METRES";options.verticalDatum="MSL";options.mesh=true;
    options.cropEnabled=true;options.cropRow=1;options.cropColumn=1;options.cropRows=6;options.cropColumns=6;
    QVERIFY(options.definition.isEmpty()); // Actual schema1 preparation, no hierarchy definition.
    struct Rebuilt {QString manifest,error;std::optional<PreparedDomain> domain;std::optional<QJsonObject> canonical;};
    auto rebuilt=NativeJob([options] {
        Rebuilt value;
        if(LocalDomainPreparation::prepare(options,&value.manifest,&value.error))
            value.domain=PreparedDomain::load(value.manifest,&value.error);
        if(value.domain) {
            RunupScenarioOptions runup;runup.solverId="coastal-legacy-fv-cpu";runup.applicationOwnedOutput=true;
            value.canonical=value.domain->buildRunupConfiguration(runup,&value.error);
        }
        return value;
    });
    QVERIFY2(rebuilt.domain && rebuilt.canonical,qPrintable(rebuilt.error));
    QCOMPARE(rebuilt.domain->schemaVersion,1);QVERIFY(rebuilt.domain->gridPath!=fixture.grid);
    QVERIFY(!VerifiedPreparedDomainRelation::hasPreparedPorts(*rebuilt.canonical));
    const auto rebuiltConfigPath=QDir(fixture.assets).filePath("rebuilt-v1.json");
    QVERIFY(Write(rebuiltConfigPath,QJsonDocument(*rebuilt.canonical).toJson(),true));

    // P2 numeric data cannot be admitted through the still-typed P1 artifact,
    // even though both configs intentionally have no prepared_* input ports.
    {
        Runtime mismatch;QVERIFY(mismatch.start(&error));QVERIFY(mismatch.seed(fixture,&error));
        const auto before=mismatch.project->document().encode();const auto revision=mismatch.project->authoringRevision();
        const auto leases=mismatch.project->sourceLifetime().size();
        QSignalSpy history(mismatch.project.data(),&Project::historyChanged),changed(mismatch.project.data(),&Project::projectChanged);
        QVERIFY(!mismatch.coordinator->importCanonical(rebuiltConfigPath,nullptr,&error));QVERIFY(!error.isEmpty());
        QCOMPARE(mismatch.project->document().encode(),before);QCOMPARE(mismatch.project->authoringRevision(),revision);
        QCOMPARE(history.count(),0);QCOMPARE(changed.count(),0);QCOMPARE(mismatch.project->sourceLifetime().size(),leases);
    }

    // Publish the complete matching builder artifact through one real worker
    // transaction. The scenario remains unfinished until explicit import.
    view.proposed=runtime.project->modelDraft();view.proposed.domainPreparation.insert("prepared_manifest_path",rebuilt.manifest);++view.generation;
    QSignalSpy publicationHistory(runtime.project.data(),&Project::historyChanged);
    QSignalSpy workerTransitions(runtime.coordinator,&ScenarioAuthoringCoordinator::busyChanged);
    QVERIFY2(runtime.coordinator->settleAndWait(nullptr,&error),qPrintable(error));
    QCOMPARE(publicationHistory.count(),1);QCOMPARE(workerTransitions.count(),2);
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("prepared_manifest_path").toString(),rebuilt.manifest);
    QVERIFY(runtime.project->document().scenarioDraft()->rasterInputs.isEmpty());QVERIFY(runtime.project->bathymetryPath().isEmpty());
    QVERIFY(!Materialize(*runtime.project,unfinished,&error));
    QVERIFY2(runtime.coordinator->importCanonical(rebuiltConfigPath,nullptr,&error),qPrintable(error));
    QCOMPARE(publicationHistory.count(),2);QJsonObject final;
    QVERIFY2(Materialize(*runtime.project,final,&error),qPrintable(error));
    QCOMPARE(InputPath(final,"topobathymetry"),rebuilt.domain->gridPath);
    QCOMPARE(runtime.project->bathymetryPath(),rebuilt.domain->gridPath);
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("source_path").toString(),fixture.source);
    QCOMPARE(runtime.project->modelDraft().domainPreparation.value("prepared_manifest_path").toString(),rebuilt.manifest);
    QVERIFY(!VerifiedPreparedDomainRelation::hasPreparedPorts(final));
    QVERIFY2(Require(runtime.project->modelDraft().domainPreparation,final,rebuilt.domain->gridPath,&error),qPrintable(error));
    QCOMPARE(Read(fixture.source),fixture.originalBytes);QCOMPARE(Read(fixture.manifest),fixture.manifestBytes);
}

void PreparedScenarioCoherenceTests::missingRawSourceWithoutBuilderKeepsLegacyBehavior()
{
    QTemporaryDir files;QVERIFY(files.isValid());const auto missing=files.filePath("not-present.asc");QString error;
    QVERIFY(Require({}, {},missing,&error));QVERIFY(error.isEmpty());
    QVERIFY(Require({},ScenarioDocument::newCoastalConfiguration(),missing,&error));QVERIFY(error.isEmpty());
    Runtime runtime;QVERIFY(runtime.start(&error));QVERIFY(runtime.project->modelDraft().domainPreparation.isEmpty());
    const auto before=runtime.project->document().encode();QSignalSpy history(runtime.project.data(),&Project::historyChanged);
    QCOMPARE(runtime.coordinator->settle(&error),ScenarioAuthoringCoordinator::StartResult::Completed);
    QCOMPARE(runtime.project->document().encode(),before);QCOMPARE(history.count(),0);
    QVERIFY(!QFileInfo::exists(missing));
}

int main(int argc,char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc,argv);application.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings;if(!settings.isValid())return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
    QSettings::setPath(QSettings::IniFormat,QSettings::SystemScope,settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName("PreparedScenarioCoherence-"+QUuid::createUuid().toString(QUuid::WithoutBraces));
    PreparedScenarioCoherenceTests tests;return QTest::qExec(&tests,argc,argv);
}
#include "PreparedScenarioCoherenceTests.moc"
