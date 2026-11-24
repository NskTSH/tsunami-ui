#pragma once

#include "model/LocalDomainPreparation.h"
#include "model/ParameterSnapshot.h"
#include "model/PreparedDomain.h"
#include "model/ProjectStorage.h"
#include "model/ScenarioDocument.h"
#include "model/TerminalRunManifest.h"
#include "model/WorkspaceScenarioDraft.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <stdexcept>

namespace SharedScenarioStorageFixtures {

inline QString Sha(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }

inline bool Write(const QString& path, const QByteArray& bytes, bool fresh = true)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly | (fresh ? QIODevice::NewOnly : QIODevice::Truncate)) &&
        file.write(bytes) == bytes.size() && file.flush();
}

inline QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.read(1024 * 1024) : QByteArray();
}

struct Root
{
    QTemporaryDir directory;
    bool preserved = false;
    Root()
    {
        if (!directory.isValid()) throw std::runtime_error("Cannot allocate an owned storage fixture directory.");
        directory.setAutoRemove(false);
    }
    void preserve() { preserved = true; }
    ~Root()
    {
        if (preserved) { qWarning("Owned storage fixture preserved for unfinished worker: %s", qPrintable(directory.path())); return; }
        if (ProjectMountStore::waitForCleanup(10000)) directory.remove();
        else qWarning("Owned storage fixture retained because mount cleanup did not finish: %s", qPrintable(directory.path()));
    }
    QString path(const QString& relative = {}) const { return directory.filePath(relative); }
};

struct Fixture
{
    WorkspaceDocument document;
    QString root, original, roughness, faces, report, prepared, preparedGrid, preparedMesh, results;
    QByteArray originalBytes, roughnessBytes, facesBytes, reportBytes, preparedBytes, meshBytes, resultBytes, buildingBytes;
    QHash<QString, WorkspaceSourceBinding> bindings;
};

inline bool ResultPackage(const QString& root, Fixture& fixture)
{
    fixture.results = QDir(root).filePath(QStringLiteral("results"));
    fixture.resultBytes = "1 2\n3 4\n";
    fixture.buildingBytes = "{\"object_id\":\"building-fixture\",\"captured\":true,\"fixture_only\":true}\n";
    if (!Write(QDir(fixture.results).filePath("fields/eta.txt"), fixture.resultBytes) ||
        !Write(QDir(fixture.results).filePath("buildings/captured.json"), fixture.buildingBytes)) return false;
    const auto artifact = [](const QString& id, const QString& path, const QString& media,
        const QString& dtype, const QByteArray& bytes, const QJsonArray& shape) {
        return QJsonObject{{"id", id}, {"path", path}, {"media_type", media}, {"dtype", dtype},
            {"required", true}, {"shape", shape}, {"size_bytes", bytes.size()}, {"sha256", Sha(bytes)}};
    };
    const QJsonArray artifacts{
        artifact("state_eta", "fields/eta.txt", "text/plain", "float64-text-matrix", fixture.resultBytes, QJsonArray{2, 2}),
        artifact("building_fixture", "buildings/captured.json", "application/json", "json", fixture.buildingBytes, QJsonArray{1})};
    const QJsonObject manifest{{"schema_version", 1}, {"run_id", "shared-storage-fixture"},
        {"artifacts", artifacts}, {"build", QJsonObject{}}, {"runtime", QJsonObject{}},
        {"effective_config", QJsonObject{}}, {"started_at_utc", "2026-11-07T00:00:00Z"},
        {"finished_at_utc", "2026-11-07T00:00:01Z"},
        {"terminal_outcome", QJsonObject{{"status", "completed"}, {"code", "completed"}, {"exit_code", 0},
            {"message", "Artificial storage fixture; no numerical or structural computation"}, {"details", QJsonArray{}}}}};
    return Write(QDir(fixture.results).filePath("run_manifest.json"), QJsonDocument(manifest).toJson()) &&
        TerminalRunManifest::load(fixture.results, "shared-storage-fixture").isValid();
}

inline bool Create(const QString& root, Fixture& fixture, QString* error, bool includePackages = true)
{
    fixture.root = root;
    fixture.original = QDir(root).filePath("inputs/source.asc");
    fixture.roughness = QDir(root).filePath("inputs/manning.opaque");
    fixture.faces = QDir(root).filePath("inputs/faces.opaque");
    fixture.report = QDir(root).filePath("reports/datum.json");
    fixture.originalBytes = "ncols 4\nnrows 4\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n"
        "-1 -2 -3 -4\n-5 -6 -7 -8\n-9 -10 -11 -12\n-13 -14 -15 -16\n";
    fixture.roughnessBytes = QByteArray::fromHex("00ff1020") + "not terrain; nan inf -9999; Manning bytes\n";
    fixture.facesBytes = QByteArray::fromHex("010200ff00") + "opaque direction bitmask; not a raster decoder fixture\n";
    fixture.reportBytes = "{\"fixture_only\":true,\"note\":\"declared report; no datum conversion performed\"}\n";
    if (!Write(fixture.original, fixture.originalBytes) || !Write(fixture.roughness, fixture.roughnessBytes) ||
        !Write(fixture.faces, fixture.facesBytes) || !Write(fixture.report, fixture.reportBytes)) return false;
    RasterSourceMetadata metadata;
    if (!RasterSource::inspect(fixture.original, metadata, error)) return false;
    WorkspaceSourceBinding terrain;
    terrain.quantity = WorkspaceInputQuantity::BedElevation; terrain.format = metadata.format;
    terrain.sourceSha256 = metadata.sourceSha256; terrain.encodedBytes = static_cast<quint64>(fixture.originalBytes.size());
    terrain.terrain = WorkspaceTerrainSource{metadata, "LOCAL_METRES", "Declared local datum"};
    WorkspaceSourceBinding roughness;
    roughness.quantity = WorkspaceInputQuantity::ManningCoefficient; roughness.format = "opaque_scalar_fixture_v1";
    roughness.sourceSha256 = Sha(fixture.roughnessBytes); roughness.encodedBytes = static_cast<quint64>(fixture.roughnessBytes.size());
    WorkspaceSourceBinding faces;
    faces.quantity = WorkspaceInputQuantity::ImpermeableFaceMask; faces.format = "opaque_faces_fixture_v1";
    faces.sourceSha256 = Sha(fixture.facesBytes); faces.encodedBytes = static_cast<quint64>(fixture.facesBytes.size());
    fixture.bindings = {{"terrain", terrain}, {"roughness", roughness}, {"faces", faces}};
    QVector<WorkspaceLayerData> layers;
    const QVector<QString> ids{"terrain", "roughness", "faces"};
    const QVector<QString> paths{fixture.original, fixture.roughness, fixture.faces};
    const QVector<QString> roles{"topobathymetry", "roughness", "structures"};
    QVector<WorkspaceScenarioRasterInput> references;
    QVector<WorkspaceScenarioAsset> assets;
    QJsonArray inputs;
    auto configuration = ScenarioDocument::newCoastalConfiguration();
    auto coastal = configuration.value("coastal_data").toObject();
    for (qsizetype index = 0; index < ids.size(); ++index) {
        const auto binding = fixture.bindings.value(ids[index]);
        WorkspaceLayerData layer;
        layer.id = ids[index]; layer.name = ids[index]; layer.sourcePath = paths[index]; layer.rasterSource = binding;
        layer.kind = index == 0 ? WorkspaceLayerKind::Bathymetry : WorkspaceLayerKind::InputRaster;
        layers.append(layer); references.append({roles[index], ids[index]}); assets.append({ids[index], paths[index], binding});
        const QJsonObject asset{{"role", roles[index]}, {"path", paths[index]}, {"sha256", binding.sourceSha256}};
        inputs.append(asset);
        auto declaration = coastal.value(roles[index]).toObject();
        declaration.insert("asset", asset);
        declaration.insert("format", index == 0 ? QStringLiteral("esri_ascii_grid") : binding.format);
        declaration.insert("value_semantics", QJsonObject{{"quantity", binding.quantityId()}, {"units", binding.units()}});
        coastal.insert(roles[index], declaration);
    }
    // A second interchange alias must still resolve to the same single source.
    auto alias = inputs[0].toObject(); alias.insert("role", "bathymetry"); inputs.append(alias);
    if (includePackages) {
        LocalDomainPreparationOptions options;
        options.inputPath = fixture.original; options.outputDirectory = QDir(root).filePath("prepared");
        options.horizontalCrs = "LOCAL_METRES"; options.verticalDatum = "Declared local datum";
        options.cropEnabled = true; options.cropRow = 1; options.cropColumn = 1; options.cropRows = 2; options.cropColumns = 3;
        options.mesh = true;
        if (!LocalDomainPreparation::prepare(options, &fixture.prepared, error)) return false;
        const auto prepared = PreparedDomain::load(fixture.prepared, error);
        if (!prepared) return false;
        fixture.preparedGrid = prepared->gridPath; fixture.preparedMesh = prepared->meshPath;
        fixture.preparedBytes = Read(fixture.prepared); fixture.meshBytes = Read(fixture.preparedMesh);
        inputs.append(QJsonObject{{"role", "prepared_domain"}, {"path", fixture.prepared}, {"sha256", Sha(fixture.preparedBytes)}});
        if (!ResultPackage(root, fixture)) return false;
    }
    coastal.insert("vertical_datum_transformations", QJsonArray{QJsonObject{{"kind", "declared-fixture-only"},
        {"report", QJsonObject{{"path", fixture.report}, {"sha256", Sha(fixture.reportBytes)}}}}});
    configuration.insert("coastal_data", coastal); configuration.insert("inputs", inputs);
    auto output = configuration.value("output").toObject(); output.insert("directory", "unchanged-relative-output"); configuration.insert("output", output);
    configuration.insert("provider_unknown", QJsonObject{{"path", "/not-a-registered-input"}, {"uri", "vendor://keep-original"}});
    WorkspaceScenarioDraft draft;
    if (!WorkspaceScenarioDraft::adoptCanonical("storage-scenario", configuration, references, assets, draft, error)) return false;
    if (!fixture.document.setParameterSnapshot(DefaultParameterSnapshot(), error)) return false;
    fixture.document.execution().bathymetryFile = fixture.original;
    if (!fixture.document.applyScenarioInputs(draft, layers, error)) return false;
    auto profile = fixture.document.runProfile(); profile.inputMode = RunInputMode::CanonicalConfig; profile.canonicalConfigPath.clear();
    if (!fixture.document.setRunProfile(profile, error)) return false;
    ModelDraft model;
    BuildingModel building;
    building.id = "building-fixture"; building.name = "Storage fixture building";
    building.horizontalCrs = "LOCAL_METRES"; building.verticalDatum = "Declared local datum";
    building.footprint = {{105, 205}, {109, 205}, {109, 209}, {105, 209}};
    building.structuralReference = "/descriptive-reference-not-a-dependency";
    building.notes = "Artificial authoring only; no stability calculation or normative acceptance";
    model.buildings.append(building);
    if (!fixture.document.setModelDraft(model, error)) return false;
    if (includePackages) {
        fixture.document.execution().resultDirectory = fixture.results;
        WorkspaceLayerData result;
        result.id = "result"; result.name = "Fixture result"; result.kind = WorkspaceLayerKind::ResultField;
        result.sourcePath = fixture.results; result.datasetId = "state_eta";
        if (!fixture.document.upsertLayer(result, error)) return false;
    }
    return fixture.document.validate(error);
}

inline QString NonRasterPath(const WorkspaceDocument& document, const QString& role)
{
    if (!document.scenarioDraft()) return {};
    for (const auto& value : document.scenarioDraft()->configuration.value("inputs").toArray())
        if (value.toObject().value("role").toString() == role) return value.toObject().value("path").toString();
    return {};
}

inline QString RegisteredFilePath(const WorkspaceDocument& document, const QString& role)
{
    if (role != "datum_report") return NonRasterPath(document, role);
    if (!document.scenarioDraft()) return {};
    const auto transformations = document.scenarioDraft()->configuration.value("coastal_data").toObject()
        .value("vertical_datum_transformations").toArray();
    return transformations.isEmpty() ? QString() : transformations[0].toObject().value("report").toObject().value("path").toString();
}

inline bool SetRegisteredFile(WorkspaceDocument& document, const QString& role,
    const QString& path, const QString& sha, QString* error)
{
    if (!document.scenarioDraft()) return false;
    auto draft = *document.scenarioDraft();
    if (role == "datum_report") {
        auto coastal = draft.configuration.value("coastal_data").toObject();
        auto transformations = coastal.value("vertical_datum_transformations").toArray();
        if (transformations.isEmpty()) return false;
        auto transformation = transformations[0].toObject();
        transformation.insert("report", QJsonObject{{"path", path}, {"sha256", sha}});
        transformations[0] = transformation; coastal.insert("vertical_datum_transformations", transformations);
        draft.configuration.insert("coastal_data", coastal);
    } else {
        auto inputs = draft.configuration.value("inputs").toArray();
        bool replaced = false;
        for (qsizetype index = 0; index < inputs.size(); ++index)
            if (inputs[index].toObject().value("role").toString() == role) {
                auto input = inputs[index].toObject(); input.insert("path", path); input.insert("sha256", sha);
                inputs[index] = input; replaced = true;
            }
        if (!replaced) inputs.append(QJsonObject{{"role", role}, {"path", path}, {"sha256", sha}});
        draft.configuration.insert("inputs", inputs);
    }
    return document.setScenarioDraft(draft, error);
}

inline bool AddSupportFile(Fixture& fixture, QString& path, QByteArray& bytes, QString* error)
{
    path = QDir(fixture.root).filePath("support/opaque-report.bin");
    bytes = QByteArray::fromHex("00ff010220304050") + QByteArray("deliberately opaque support bytes\n");
    return Write(path, bytes) && SetRegisteredFile(fixture.document, "support_report", path, Sha(bytes), error);
}

inline bool ProjectionSlotsEmpty(const WorkspaceDocument& document)
{
    if (!document.scenarioDraft()) return false;
    for (const auto& value : document.scenarioDraft()->configuration.value("inputs").toArray()) {
        const auto input = value.toObject(); const auto role = input.value("role").toString();
        if (role == "bathymetry" || role == "topobathymetry" || role == "roughness" || role == "structures")
            if (!input.value("path").toString().isEmpty() || !input.value("sha256").toString().isEmpty()) return false;
    }
    return true;
}

} // namespace SharedScenarioStorageFixtures
