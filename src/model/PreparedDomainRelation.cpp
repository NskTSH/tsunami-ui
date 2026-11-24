#include "PreparedDomainRelation.h"

#include "RasterSource.h"
#include "ScenarioDocument.h"
#include "ModelDraft.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <algorithm>
#include <utility>

namespace {
bool Fail(QString* error, const QString& text) { if (error) *error = text; return false; }
QString Clean(const QString& path) { return QDir::cleanPath(QDir::fromNativeSeparators(path)); }
bool PreparedRole(const QString& role)
{ return role == "prepared_domain" || role == "prepared_mesh" || role.startsWith("prepared_grid_"); }
// These file-policy/hash operations are extracted unchanged in semantics from
// PreparedSolverInput's canonical admission, including its 256 MiB dependency
// cap, cancellation, no-secret/no-reparse policy and complete-byte hash.
bool SafePath(const QString& path)
{
    const QFileInfo info(path);
    if (path.isEmpty() || !info.isFile()) return false;
    QString current = info.absoluteFilePath();
    for (const auto& part : QDir::fromNativeSeparators(current).split('/')) {
        const auto lower = part.toCaseFolded();
        if (lower == "secrets" || lower == ".env" || lower.startsWith(".env.") ||
            lower.endsWith(".key") || lower.endsWith(".pem") || lower.endsWith(".pfx")) return false;
    }
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo ancestor(current);
        if (ancestor.isSymLink() || ancestor.isJunction()) return false;
        const QString parent = ancestor.absolutePath();
        if (parent == current) return true;
        current = parent;
    }
    return false;
}
QString Identity(const QString& path)
{
    QString result = QFileInfo(path).canonicalFilePath();
#ifdef Q_OS_WIN
    result = result.toCaseFolded();
#endif
    return result;
}
QString HashExact(const QString& path, const LoadControl& control)
{
    if (!SafePath(path)) return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return {};
    const qint64 expected = file.size();
    if (expected < 0 || static_cast<quint64>(expected) > 256ULL * 1024 * 1024) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 completed = 0;
    while (completed < expected) {
        if (control.isCancelled()) return {};
        const QByteArray bytes = file.read(qMin(LoadIo::ChunkBytes, expected - completed));
        if (bytes.isEmpty()) return {};
        hash.addData(bytes); completed += bytes.size();
        control.report({QStringLiteral("Preparing solver input hash"), path,
            static_cast<quint64>(completed), static_cast<quint64>(expected), 0, 0});
    }
    if (control.isCancelled() || !file.read(1).isEmpty() || file.error() != QFile::NoError || file.size() != expected) return {};
    return QString::fromLatin1(hash.result().toHex());
}
QByteArray Fingerprint(const QJsonObject& configuration)
{
    if (!ScenarioDocument::validateStructure(configuration).isEmpty()) return {};
    return QCryptographicHash::hash(QJsonDocument(configuration).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
}
}

bool PreparedDomainInputFiles::safePath(const QString& path) { return SafePath(path); }
QString PreparedDomainInputFiles::identity(const QString& path) { return Identity(path); }
QString PreparedDomainInputFiles::hashExact(const QString& path, const LoadControl& control) { return HashExact(path,control); }
bool PreparedDomainInputFiles::validateCoastalAlias(const QJsonObject& config,
    const QString& rootPath, QString* error, const LoadControl& control)
{
    // Exact existing numeric coastal-alias rule, shared by authoring relation
    // and numerical preparation. Identical bytes at another locator are not
    // the declared prepared root; no path/string normalization is invented.
    const auto raster = config.value("coastal_data").toObject().value("topobathymetry").toObject().value("asset").toObject();
    if (!raster.value("path").toString().isEmpty() &&
        (Identity(raster.value("path").toString()) != Identity(rootPath) ||
            raster.value("sha256").toString().toLower() != HashExact(rootPath, control)))
        return Fail(error, QStringLiteral("Canonical coastal bathymetry alias or SHA-256 disagrees with the numeric root."));
    return true;
}

bool VerifiedPreparedDomainRelation::hasPreparedPorts(const QJsonObject& configuration)
{ return !preparedPorts(configuration).isEmpty(); }
QJsonArray VerifiedPreparedDomainRelation::preparedPorts(const QJsonObject& configuration)
{
    QJsonArray result;
    for (const auto& value : configuration.value("inputs").toArray())
        if (PreparedRole(value.toObject().value("role").toString())) result.append(value);
    return result;
}
std::shared_ptr<const VerifiedPreparedDomainRelation> VerifiedPreparedDomainRelation::load(
    const QJsonObject& canonical, QString* error, const LoadControl& control, const QString& builderManifest)
{
    if (error) error->clear();
    const auto reject = [&](const QString& text) -> std::shared_ptr<const VerifiedPreparedDomainRelation> { Fail(error,text); return {}; };
    const auto fingerprint = Fingerprint(canonical);
    if (fingerprint.isEmpty()) return reject(QStringLiteral("Prepared relation requires a bounded canonical configuration."));
    struct Input { QString path, sha; };
    QMap<QString,Input> bindings;
    static const QRegularExpression hashPattern(QStringLiteral("^[0-9a-fA-F]{64}$"));
    for (const auto& value : canonical.value("inputs").toArray()) {
        const auto input = value.toObject(); const auto role = input.value("role").toString();
        if (!PreparedRole(role) && role != "bathymetry" && role != "topobathymetry") continue;
        const auto path = input.value("path").toString(), sha = input.value("sha256").toString().toLower();
        if (bindings.contains(role) || !hashPattern.match(sha).hasMatch() || HashExact(path,control) != sha)
            return reject(control.isCancelled() ? QStringLiteral("Prepared relation admission cancelled.") :
                QStringLiteral("Canonical prepared input '%1' is missing, duplicated or has a SHA-256 mismatch.").arg(role));
        bindings.insert(role,{path,sha});
    }
    if (!bindings.contains("prepared_domain")) {
        if (hasPreparedPorts(canonical) || builderManifest.isEmpty())
            return reject(QStringLiteral("Prepared grid/mesh inputs require a verified prepared-domain binding."));
        const auto hash=HashExact(builderManifest,control);
        if(hash.isEmpty())return reject(QStringLiteral("Current builder manifest cannot be read completely."));
        bindings.insert("prepared_domain",{builderManifest,hash});
    }
    auto loaded = PreparedDomain::load(bindings.value("prepared_domain").path,error,control);
    if (!loaded) return {};
    if (loaded->manifestSha256 != bindings.value("prepared_domain").sha)
        return reject(QStringLiteral("Prepared manifest changed during relation admission."));
    QString rootPath;
    if (bindings.contains("topobathymetry")) rootPath = bindings.value("topobathymetry").path;
    if (bindings.contains("bathymetry")) {
        if (!rootPath.isEmpty() && Identity(rootPath) != Identity(bindings.value("bathymetry").path))
            return reject(QStringLiteral("Canonical bathymetry aliases disagree."));
        rootPath = bindings.value("bathymetry").path;
    }
    if (!rootPath.isEmpty() && Identity(rootPath) != Identity(loaded->gridPath))
        return reject(QStringLiteral("Canonical bathymetry differs from the prepared root grid."));
    if (bindings.contains("prepared_mesh") && (Identity(bindings.value("prepared_mesh").path) != Identity(loaded->meshPath) ||
        bindings.value("prepared_mesh").sha != loaded->manifest.value("mesh").toObject().value("sha256").toString()))
        return reject(QStringLiteral("Canonical prepared mesh differs from the domain's verified mesh."));
    for (auto binding=bindings.cbegin();binding!=bindings.cend();++binding) {
        if (!binding.key().startsWith("prepared_grid_")) continue;
        const auto id=binding.key().mid(14);
        const auto found=std::find_if(loaded->levels.cbegin(),loaded->levels.cend(),[&](const PreparedDomainLevel& level){return level.id==id;});
        if (found==loaded->levels.cend() || Identity(binding->path)!=Identity(found->gridPath) || binding->sha!=found->gridSha256)
            return reject(QStringLiteral("Canonical child-grid binding disagrees with its verified hierarchy."));
    }
    if(!PreparedDomainInputFiles::validateCoastalAlias(canonical,loaded->gridPath,error,control))return {};
    // Retest all declared relevant bytes after the existing loader has admitted
    // the complete real package. A relation never admits a changed descriptor.
    for (const auto& input : std::as_const(bindings))
        if (HashExact(input.path,control)!=input.sha) return reject(QStringLiteral("Prepared input changed during relation admission."));
    auto result=std::shared_ptr<VerifiedPreparedDomainRelation>(new VerifiedPreparedDomainRelation);
    result->domain_=std::make_shared<const PreparedDomain>(std::move(*loaded)); result->configurationSha256_=fingerprint;
    return result;
}
bool VerifiedPreparedDomainRelation::matchesConfiguration(const QJsonObject& canonical) const
{ const auto hash=Fingerprint(canonical); return !hash.isEmpty() && hash==configurationSha256_; }
bool VerifiedPreparedDomainRelation::matchesAuthoring(const QJsonObject& draft, QString* error, const LoadControl& control) const
{
    if (error) error->clear();
    if (draft.isEmpty()) return true; // Standalone imported scenario has no fabricated builder definition.
    ModelDraft bounded;bounded.domainPreparation=draft;
    if(!bounded.validate(error))return false;
    const auto mismatch=[&]{return Fail(error,QStringLiteral("Prepared relation does not match the original builder source, interpretation or geometry; rebuild the domain."));};
    if (draft.value("horizontal_crs").toString()!=domain().horizontalCrs || draft.value("vertical_datum").toString()!=domain().verticalDatum) return mismatch();
    const auto provenance=domain().manifest.value("provenance").toObject();
    const auto source=domain().manifest.value("source").toObject();
    const bool crop=draft.value("crop_enabled").toBool();
    if (provenance.value("crop_row").toInt()!= (crop?draft.value("crop_row").toInt():0) ||
        provenance.value("crop_column").toInt()!= (crop?draft.value("crop_column").toInt():0) ||
        provenance.value("crop_rows").toInt()!= (crop?draft.value("crop_rows").toInt():source.value("rows").toInt()) ||
        provenance.value("crop_columns").toInt()!= (crop?draft.value("crop_columns").toInt():source.value("columns").toInt()) ||
        provenance.value("refinement_ratio")!=draft.value("refinement_ratio") ||
        draft.value("build_mesh").toBool()!=!domain().meshPath.isEmpty()) return mismatch();
    RasterImportOptions options;
    if (draft.contains("raster_import") && !RasterImportOptions::fromJson(draft.value("raster_import").toObject(),options,error)) return false;
    const auto normalization=domain().manifest.value("normalization").toObject();
    if (!normalization.isEmpty() && normalization.value("import_options").toObject()!=options.toJson()) return mismatch();
    if (normalization.isEmpty() && options!=RasterImportOptions{}) return mismatch();
    if(Clean(draft.value("source_path").toString())!=Clean(domain().sourcePath)) {
        RasterSourceMetadata relocated;
        if(!RasterSource::inspect(draft.value("source_path").toString(),relocated,error,options,control))return false;
        if(relocated.sourceSha256!=domain().sourceSha256 || relocated.rows!=source.value("rows").toInt() ||
            relocated.columns!=source.value("columns").toInt() || (!normalization.isEmpty() && relocated.normalizationRecord()!=normalization))return mismatch();
    }
    const bool definition=draft.value("definition_enabled").toBool();
    if (definition!=(domain().schemaVersion==2)) return mismatch();
    if (definition) {
        const auto requested=draft.value("definition").toObject();
        auto actualLevels=domain().manifest.value("hierarchy").toObject().value("levels").toArray();
        for (qsizetype i=0;i<actualLevels.size();++i) { auto level=actualLevels.at(i).toObject();level.remove("grid");actualLevels[i]=level; }
        if (actualLevels!=requested.value("levels").toArray()) return mismatch();
        QJsonObject adaptation{{"enabled",false},{"max_passes",12},{"max_triangles",200000},
            {"coast_band_m",0.0},{"slope_threshold",0.0},{"target_size",0.0}};
        const auto requestedOptions=requested.value("adaptation").toObject();
        for(auto it=requestedOptions.constBegin();it!=requestedOptions.constEnd();++it)adaptation.insert(it.key(),it.value());
        if(adaptation!=domain().adaptation.value("options").toObject())return mismatch();
    }
    return true;
}
namespace {
QByteArray AuthoringFingerprint(QJsonObject draft)
{
    ModelDraft bounded;bounded.domainPreparation=draft;
    if(!bounded.validate())return {};
    // The admitted replacement supplies its verified new manifest path. Every
    // other exact requested authoring value is retained in this private proof.
    draft.remove("prepared_manifest_path");
    return QCryptographicHash::hash(QJsonDocument(draft).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);
}
}
std::shared_ptr<const VerifiedPreparedDomainRelation> VerifiedPreparedDomainRelation::bindAuthoring(
    const QJsonObject& draft, QString* error, const LoadControl& control) const
{
    if(!matchesAuthoring(draft,error,control))return {};
    const auto hash=AuthoringFingerprint(draft);
    if(hash.isEmpty()){Fail(error,QStringLiteral("Cannot bind an invalid or oversized prepared authoring capture."));return {};}
    auto result=std::shared_ptr<VerifiedPreparedDomainRelation>(new VerifiedPreparedDomainRelation);
    result->domain_=domain_;result->configurationSha256_=configurationSha256_;result->authoringSha256_=hash;
    return result;
}
bool VerifiedPreparedDomainRelation::matchesAuthoringCapture(const QJsonObject& draft) const
{
    const auto hash=AuthoringFingerprint(draft);
    return !hash.isEmpty() && !authoringSha256_.isEmpty() && hash==authoringSha256_;
}
bool VerifiedPreparedDomainRelation::requireCurrentAuthoring(const QJsonObject& draft,
    const QJsonObject& canonical, const QString& selectedBathymetry, QString* error, const LoadControl& control)
{
    if(error)error->clear(); if(draft.isEmpty())return true;
    ModelDraft bounded;bounded.domainPreparation=draft;
    if(!bounded.validate(error))return false;
    const auto manifest=draft.value("prepared_manifest_path").toString();
    if(manifest.isEmpty())return Fail(error,QStringLiteral("The builder model has no current prepared domain. Rebuild it before Check or Run; raw/legacy fallback is unavailable."));
    std::shared_ptr<const VerifiedPreparedDomainRelation> relation;
    if(!canonical.isEmpty()) {
        relation=load(canonical,error,control,manifest);if(!relation)return false;
    } else {
        if(!SafePath(manifest))return Fail(error,QStringLiteral("Current builder manifest must be a safe regular dependency."));
        auto domain=PreparedDomain::load(manifest,error,control);if(!domain)return false;
        auto legacy=std::shared_ptr<VerifiedPreparedDomainRelation>(new VerifiedPreparedDomainRelation);
        legacy->domain_=std::make_shared<const PreparedDomain>(std::move(*domain));relation=std::move(legacy);
        if(!SafePath(selectedBathymetry) || Identity(selectedBathymetry)!=Identity(relation->domain().gridPath))
            return Fail(error,QStringLiteral("Legacy bathymetry differs from the current prepared builder grid."));
    }
    if(Clean(manifest)!=Clean(relation->domain().manifestPath))
        return Fail(error,QStringLiteral("Canonical prepared domain differs from the current builder artifact."));
    if(!selectedBathymetry.isEmpty() && (!SafePath(selectedBathymetry) || Identity(selectedBathymetry)!=Identity(relation->domain().gridPath)))
        return Fail(error,QStringLiteral("Selected bathymetry alias differs from the current prepared root."));
    if(!relation->matchesAuthoring(draft,error,control))return false;
    // Relation admission intentionally does not reread the original. Check/Run
    // does: use the one existing terrain reader on this dedicated worker, so a
    // same-path external source/normalization change also requires a rebuild.
    RasterImportOptions options;
    if(draft.contains("raster_import") && !RasterImportOptions::fromJson(draft.value("raster_import").toObject(),options,error))return false;
    RasterSourceMetadata original;
    if(!RasterSource::inspect(draft.value("source_path").toString(),original,error,options,control))return false;
    const auto source=relation->domain().manifest.value("source").toObject();
    const auto normalization=relation->domain().manifest.value("normalization").toObject();
    if(original.sourceSha256!=relation->domain().sourceSha256 || original.rows!=source.value("rows").toInt() ||
        original.columns!=source.value("columns").toInt() || (!normalization.isEmpty() && original.normalizationRecord()!=normalization))
        return Fail(error,QStringLiteral("Original builder source bytes or normalization changed. Rebuild the prepared domain before Check or Run."));
    return true;
}
