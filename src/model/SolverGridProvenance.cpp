#include "SolverGridProvenance.h"
#include "TerminalRunManifest.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QtEndian>

#include <bit>
#include <cmath>
#include <limits>
#include <new>
#include <utility>

namespace {
constexpr quint64 ReserveBytes = 64ULL * 1024 * 1024;
const QString DescriptorId = QStringLiteral("solver_grid_provenance");
const QString DepthId = QStringLiteral("solver_root_depth");
const QString ValidId = QStringLiteral("solver_root_valid");
const QString DescriptorPath = QStringLiteral("provenance/root-grid.json");
const QString DepthPath = QStringLiteral("provenance/root.depth.f64le");
const QString ValidPath = QStringLiteral("provenance/root.valid.u8");

bool Fail(QString* error, const QString& reason)
{ if (error) *error = reason; return false; }
std::shared_ptr<std::vector<std::uint8_t>> RetainMask(quint64 count, QString* error)
{
    try { return std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(count)); }
    catch (const std::bad_alloc&) {
        Fail(error, QStringLiteral("Insufficient memory to retain the verified solver root mask."));
        return {};
    }
}
QString Hash(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QByteArray Encode(const QJsonObject& object)
{ return QJsonDocument(object).toJson(QJsonDocument::Compact); }
bool Text(const QString& value)
{
    if (value.isEmpty() || value.size() > 4096 || QString::fromUtf8(value.toUtf8()) != value) return false;
    for (const auto character : value)
        if (character.unicode() < 32 || character.unicode() == 127) return false;
    return true;
}
bool SafePath(const QString& path, bool write)
{
    if (path.isEmpty() || !QFileInfo(path).isAbsolute()) return false;
    QString current = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (write && current.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive)) return false;
    for (const auto& component : current.split('/')) {
        const auto part = component.toCaseFolded();
        if (part == QStringLiteral("secrets") || part.startsWith(QStringLiteral(".env")) ||
            part.endsWith(QStringLiteral(".key")) || part.endsWith(QStringLiteral(".pem")) || part.endsWith(QStringLiteral(".pfx"))) return false;
    }
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        const QString parent = info.absolutePath();
        if (parent == current) return true;
        current = parent;
    }
    return false;
}
QString Bits(double value)
{
    char bytes[8];
    qToLittleEndian<quint64>(std::bit_cast<quint64>(value), bytes);
    return QString::fromLatin1(QByteArray(bytes, 8).toHex());
}
bool Number(const QJsonValue& value, double& output)
{
    const QString text = value.toString();
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{16}$"));
    if (!value.isString() || !hex.match(text).hasMatch()) return false;
    const QByteArray bytes = QByteArray::fromHex(text.toLatin1());
    output = std::bit_cast<double>(qFromLittleEndian<quint64>(bytes.constData()));
    return std::isfinite(output);
}
bool Unsigned(const QJsonValue& value, quint64& output)
{
    if (!value.isString()) return false;
    bool valid = false;
    output = value.toString().toULongLong(&valid);
    return valid && output > 0 && QString::number(output) == value.toString();
}
bool Keys(const QJsonObject& object, const QStringList& keys)
{
    if (object.size() != keys.size()) return false;
    for (const auto& key : keys) if (!object.contains(key)) return false;
    return true;
}
bool Digest(const QString& value)
{ return QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(value).hasMatch(); }
bool Space(const QString& path, quint64 bytes)
{
    QStorageInfo storage(QFileInfo(path).absolutePath());
    storage.refresh();
    return storage.isValid() && storage.isReady() && storage.bytesAvailable() >= 0 &&
        bytes <= std::numeric_limits<quint64>::max() - ReserveBytes &&
        static_cast<quint64>(storage.bytesAvailable()) >= bytes + ReserveBytes;
}
QJsonObject Artifact(const QString& id, const QString& path, const QString& sha,
                     quint64 bytes, const QJsonArray& shape, const QString& dtype)
{
    return {{"id", id}, {"path", path}, {"sha256", sha}, {"size_bytes", static_cast<qint64>(bytes)},
        {"shape", shape}, {"dtype", dtype}, {"required", true},
        {"media_type", dtype == QStringLiteral("json") ? QStringLiteral("application/json") : QStringLiteral("application/octet-stream")}};
}
const TerminalArtifact* Find(const TerminalRunManifest& manifest, const QString& id)
{
    for (const auto& artifact : manifest.artifacts()) if (artifact.id == id) return &artifact;
    return nullptr;
}
bool Read(const TerminalRunManifest& manifest, const TerminalArtifact& artifact, QByteArray& output,
          qint64 maximum, QString* error, const LoadControl& control)
{
    const QString path = manifest.artifactPath(artifact.id);
    const QFileInfo info(path);
    if (!SafePath(path, false) || !info.isFile() || info.size() != artifact.sizeBytes || info.size() > maximum)
        return Fail(error, QStringLiteral("Solver grid provenance artifact is unsafe or its size changed."));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || !LoadIo::ReadDocument(file, maximum, output, control, QStringLiteral("solver-grid-provenance")) ||
        output.size() != artifact.sizeBytes || Hash(output) != artifact.sha256)
        return Fail(error, control.isCancelled() ? QStringLiteral("Solver grid provenance read cancelled.") : QStringLiteral("Solver grid provenance artifact checksum mismatch."));
    return true;
}
bool VerifyData(const TerminalRunManifest& manifest, const TerminalArtifact& artifact,
                quint64 values, bool floating, QString* error, const LoadControl& control,
                std::vector<std::uint8_t>* retainedMask = nullptr)
{
    const QString path = manifest.artifactPath(artifact.id);
    const QFileInfo info(path);
    const quint64 expected = values * (floating ? 8U : 1U);
    if (!SafePath(path, false) || !info.isFile() || info.size() < 0 || static_cast<quint64>(info.size()) != expected ||
        artifact.sizeBytes != info.size()) return Fail(error, QStringLiteral("Solver root numerical payload size changed."));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return Fail(error, file.errorString());
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 admitted = 0;
    while (admitted < expected) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Solver grid provenance verification cancelled."));
        const QByteArray bytes = file.read(static_cast<qint64>(qMin<quint64>(static_cast<quint64>(LoadIo::ChunkBytes), expected - admitted)));
        if (bytes.isEmpty() || (floating && bytes.size() % 8 != 0)) return Fail(error, QStringLiteral("Solver root numerical payload is truncated."));
        for (qsizetype index = 0; index < bytes.size(); index += floating ? 8 : 1) {
            if (floating ? !std::isfinite(std::bit_cast<double>(qFromLittleEndian<quint64>(bytes.constData() + index)))
                         : static_cast<unsigned char>(bytes[index]) > 1)
                return Fail(error, QStringLiteral("Solver root numerical payload contains a nonfinite value or invalid mask."));
            if (!floating && retainedMask)
                (*retainedMask)[static_cast<std::size_t>(admitted) + static_cast<std::size_t>(index)] =
                    static_cast<std::uint8_t>(static_cast<unsigned char>(bytes[index]));
        }
        admitted += static_cast<quint64>(bytes.size());
        hash.addData(bytes);
        LoadIo::ReportFile(control, QStringLiteral("solver-grid-provenance"), file);
    }
    return (admitted == expected && file.read(1).isEmpty() && file.error() == QFile::NoError && !control.isCancelled() &&
        QString::fromLatin1(hash.result().toHex()) == artifact.sha256) ||
        Fail(error, QStringLiteral("Solver root numerical payload checksum mismatch or verification cancelled."));
}
}

bool SolverGridProvenance::write(const QString& stagingDirectory, const nsktsh_solver_grid_v1& root,
    const QString& horizontalCrs, const QString& verticalDatum, QJsonArray& artifacts,
    SolverGridProvenance& output, QString* error, const LoadControl& control, quint64 maximumBytes)
{
    if (error) error->clear();
    if (!SafePath(stagingDirectory, true) || !QFileInfo(stagingDirectory).isDir() ||
        root.struct_size != sizeof(root) || root.parent_index != -1 || root.rows == 0 || root.columns == 0 ||
        root.rows > static_cast<quint64>(std::numeric_limits<int>::max()) ||
        root.columns > static_cast<quint64>(std::numeric_limits<int>::max()) ||
        root.rows > std::numeric_limits<quint64>::max() / root.columns || root.value_count != root.rows * root.columns ||
        !root.depth || !root.valid || !std::isfinite(root.xll_corner) || !std::isfinite(root.yll_corner) ||
        !std::isfinite(root.spacing_x) || !std::isfinite(root.spacing_y) || root.spacing_x <= 0 || root.spacing_y <= 0 ||
        !std::isfinite(root.xll_corner + static_cast<double>(root.columns) * root.spacing_x) ||
        !std::isfinite(root.yll_corner + static_cast<double>(root.rows) * root.spacing_y) ||
        !Text(horizontalCrs) || !Text(verticalDatum) || control.isCancelled())
        return Fail(error, QStringLiteral("Solver root provenance input or destination is invalid or cancelled."));
    const quint64 budget = qMin(maximumBytes, MaximumDataBytes);
    if (root.value_count > budget / 9)
        return Fail(error, QStringLiteral("Solver grid provenance exceeds the staging byte limit."));
    auto retainedMask = RetainMask(root.value_count, error);
    if (!retainedMask) return false;
    if (!QDir(stagingDirectory).mkdir(QStringLiteral("provenance")))
        return Fail(error, QStringLiteral("Cannot create new solver grid provenance staging."));
    QJsonArray appended;
    QString depthSha, validSha;
    quint64 written = 0;
    for (const bool floating : {true, false}) {
        const QString relative = floating ? DepthPath : ValidPath;
        const QString path = QDir(stagingDirectory).filePath(relative);
        QFile file(path);
        if (!SafePath(path, true) || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Fail(error, file.errorString());
        QCryptographicHash hash(QCryptographicHash::Sha256);
        const quint64 width = floating ? 8 : 1;
        for (quint64 start = 0; start < root.value_count;) {
            if (control.isCancelled()) return Fail(error, QStringLiteral("Solver grid provenance write cancelled."));
            const quint64 count = qMin(root.value_count - start, static_cast<quint64>(LoadIo::ChunkBytes) / width);
            QByteArray bytes(static_cast<qsizetype>(count * width), Qt::Uninitialized);
            for (quint64 index = 0; index < count; ++index) {
                if (floating) {
                    if (!std::isfinite(root.depth[start + index])) return Fail(error, QStringLiteral("Solver root depth contains a nonfinite value."));
                    qToLittleEndian<quint64>(std::bit_cast<quint64>(root.depth[start + index]), bytes.data() + static_cast<qsizetype>(index * 8));
                } else {
                    const std::uint8_t value = root.valid[start + index];
                    if (value > 1) return Fail(error, QStringLiteral("Solver root validity mask is not binary."));
                    bytes[static_cast<qsizetype>(index)] = static_cast<char>(value);
                    (*retainedMask)[static_cast<std::size_t>(start + index)] = value;
                }
            }
            if (static_cast<quint64>(bytes.size()) > budget - written || !Space(path, static_cast<quint64>(bytes.size())) ||
                file.write(bytes) != bytes.size()) return Fail(error, QStringLiteral("Solver grid provenance write exceeded storage or reserve policy."));
            hash.addData(bytes); written += static_cast<quint64>(bytes.size()); start += count;
            control.report({QStringLiteral("solver-grid-provenance-write"), relative, start * width, root.value_count * width, 0, 0});
        }
        if (!file.flush()) return Fail(error, file.errorString());
        const QString digest = QString::fromLatin1(hash.result().toHex());
        if (floating) depthSha = digest; else validSha = digest;
        appended.append(Artifact(floating ? DepthId : ValidId, relative, digest, root.value_count * width,
            {static_cast<qint64>(root.rows), static_cast<qint64>(root.columns)}, floating ? QStringLiteral("float64-le") : QStringLiteral("uint8")));
    }
    QJsonObject descriptor{{"format", "nsktsh-solver-grid-provenance"}, {"schema_version", 1},
        {"rows", QString::number(root.rows)}, {"columns", QString::number(root.columns)},
        {"xll_corner_f64le", Bits(root.xll_corner)}, {"yll_corner_f64le", Bits(root.yll_corner)},
        {"spacing_x_f64le", Bits(root.spacing_x)}, {"spacing_y_f64le", Bits(root.spacing_y)},
        {"horizontal_crs", horizontalCrs}, {"vertical_datum", verticalDatum},
        {"horizontal_units", "m"}, {"vertical_units", "m"}, {"orientation", "north_to_south"}, {"depth_positive_down", true},
        {"depth_artifact_id", DepthId}, {"depth_sha256", depthSha}, {"valid_artifact_id", ValidId}, {"valid_sha256", validSha}};
    const QString identity = Hash(Encode(descriptor));
    descriptor.insert(QStringLiteral("grid_identity"), identity);
    const QByteArray bytes = Encode(descriptor);
    const QString path = QDir(stagingDirectory).filePath(DescriptorPath);
    QFile file(path);
    if (bytes.size() > MaximumDescriptorBytes || static_cast<quint64>(bytes.size()) > budget - written ||
        !Space(path, static_cast<quint64>(bytes.size())) || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        file.write(bytes) != bytes.size() || !file.flush() || control.isCancelled())
        return Fail(error, QStringLiteral("Cannot publish solver grid provenance descriptor."));
    written += static_cast<quint64>(bytes.size());
    appended.append(Artifact(DescriptorId, DescriptorPath, Hash(bytes), static_cast<quint64>(bytes.size()), {1}, QStringLiteral("json")));
    SolverGridProvenance candidate;
    candidate.identity_ = identity; candidate.crs_ = horizontalCrs; candidate.datum_ = verticalDatum;
    candidate.rows_ = root.rows; candidate.columns_ = root.columns; candidate.xll_ = root.xll_corner; candidate.yll_ = root.yll_corner;
    candidate.dx_ = root.spacing_x; candidate.dy_ = root.spacing_y; candidate.bytes_ = written; candidate.descriptor_ = descriptor;
    candidate.validMask_ = std::move(retainedMask);
    for (const auto& artifact : appended) artifacts.append(artifact);
    output = std::move(candidate);
    return true;
}

bool SolverGridProvenance::load(const TerminalRunManifest& manifest, SolverGridProvenance& output,
                              QString* error, const LoadControl& control)
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QStringLiteral("Solver grid provenance verification cancelled."));
    if (!manifest.isValid()) return Fail(error, manifest.error());
    const auto* descriptorArtifact = Find(manifest, DescriptorId);
    if (!descriptorArtifact) {
        if (Find(manifest, DepthId) || Find(manifest, ValidId))
            return Fail(error, QStringLiteral("Solver grid provenance descriptor is missing from its numerical ledger."));
        output = {}; return true;
    }
    const auto* depth = Find(manifest, DepthId);
    const auto* valid = Find(manifest, ValidId);
    if (!manifest.isValid() || !descriptorArtifact->required || descriptorArtifact->relativePath != DescriptorPath ||
        descriptorArtifact->dtype != QStringLiteral("json") || descriptorArtifact->shape != QList<quint64>{1} ||
        !depth || !valid || !depth->required || !valid->required || depth->relativePath != DepthPath || valid->relativePath != ValidPath ||
        depth->dtype != QStringLiteral("float64-le") || valid->dtype != QStringLiteral("uint8"))
        return Fail(error, QStringLiteral("Solver grid provenance ledger is incomplete or unsupported."));
    QByteArray bytes;
    if (!Read(manifest, *descriptorArtifact, bytes, MaximumDescriptorBytes, error, control)) return false;
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(bytes, &parse);
    const auto object = document.object();
    SolverGridProvenance candidate;
    if (parse.error != QJsonParseError::NoError || !document.isObject() || Encode(object) != bytes ||
        !Keys(object, {"format", "schema_version", "rows", "columns", "xll_corner_f64le", "yll_corner_f64le", "spacing_x_f64le", "spacing_y_f64le",
            "horizontal_crs", "vertical_datum", "horizontal_units", "vertical_units", "orientation", "depth_positive_down",
            "depth_artifact_id", "depth_sha256", "valid_artifact_id", "valid_sha256", "grid_identity"}) ||
        object.value("format").toString() != QStringLiteral("nsktsh-solver-grid-provenance") || object.value("schema_version").toDouble() != 1 ||
        !Unsigned(object.value("rows"), candidate.rows_) || !Unsigned(object.value("columns"), candidate.columns_) ||
        candidate.rows_ > static_cast<quint64>(std::numeric_limits<int>::max()) || candidate.columns_ > static_cast<quint64>(std::numeric_limits<int>::max()) ||
        candidate.rows_ > MaximumDataBytes / 9 / candidate.columns_ ||
        !Number(object.value("xll_corner_f64le"), candidate.xll_) || !Number(object.value("yll_corner_f64le"), candidate.yll_) ||
        !Number(object.value("spacing_x_f64le"), candidate.dx_) || !Number(object.value("spacing_y_f64le"), candidate.dy_) || candidate.dx_ <= 0 || candidate.dy_ <= 0 ||
        !std::isfinite(candidate.xll_ + static_cast<double>(candidate.columns_) * candidate.dx_) ||
        !std::isfinite(candidate.yll_ + static_cast<double>(candidate.rows_) * candidate.dy_) ||
        object.value("horizontal_units").toString() != QStringLiteral("m") || object.value("vertical_units").toString() != QStringLiteral("m") ||
        object.value("orientation").toString() != QStringLiteral("north_to_south") || object.value("depth_positive_down") != QJsonValue(true))
        return Fail(error, QStringLiteral("Solver grid provenance descriptor is malformed or unsupported."));
    candidate.crs_ = object.value("horizontal_crs").toString(); candidate.datum_ = object.value("vertical_datum").toString();
    candidate.identity_ = object.value("grid_identity").toString();
    auto identityObject = object; identityObject.remove(QStringLiteral("grid_identity"));
    const quint64 count = candidate.rows_ * candidate.columns_;
    const QList<quint64> shape{candidate.rows_, candidate.columns_};
    if (!Text(candidate.crs_) || !Text(candidate.datum_) || !Digest(candidate.identity_) || Hash(Encode(identityObject)) != candidate.identity_ ||
        object.value("depth_artifact_id").toString() != DepthId || object.value("valid_artifact_id").toString() != ValidId ||
        object.value("depth_sha256").toString() != depth->sha256 || object.value("valid_sha256").toString() != valid->sha256 ||
        depth->shape != shape || valid->shape != shape || !VerifyData(manifest, *depth, count, true, error, control)) {
        if (error && error->isEmpty()) *error = QStringLiteral("Solver grid provenance identity or numerical binding is invalid.");
        return false;
    }
    // Populate the owned mask from the same bounded chunks whose bytes and
    // binary values are admitted; never reopen it later on a UI consumer.
    auto retainedMask = RetainMask(count, error);
    if (!retainedMask) return false;
    if (!VerifyData(manifest, *valid, count, false, error, control, retainedMask.get())) return false;
    candidate.validMask_ = std::move(retainedMask);
    candidate.bytes_ = static_cast<quint64>(bytes.size()) + count * 9; candidate.descriptor_ = object;
    if (control.isCancelled()) return Fail(error, QStringLiteral("Solver grid provenance verification cancelled."));
    output = std::move(candidate);
    return true;
}

bool SolverGridProvenance::verifyDepth(const TerminalRunManifest& manifest,
    const std::vector<double>& northFirstValues, QString* error, const LoadControl& control) const
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QStringLiteral("Solver root depth comparison cancelled."));
    const auto* descriptorArtifact = Find(manifest, DescriptorId);
    const auto* depth = Find(manifest, DepthId);
    const quint64 count = rows_ * columns_;
    const QByteArray descriptorBytes = Encode(descriptor_);
    if (!isValid() || !manifest.isValid() || !descriptorArtifact || !depth ||
        descriptorArtifact->sha256 != Hash(descriptorBytes) || descriptorArtifact->sizeBytes != descriptorBytes.size() ||
        !descriptorArtifact->required || descriptorArtifact->relativePath != DescriptorPath ||
        descriptorArtifact->dtype != QStringLiteral("json") || descriptorArtifact->shape != QList<quint64>{1} ||
        depth->sha256 != descriptor_.value(QStringLiteral("depth_sha256")).toString() || !depth->required || depth->relativePath != DepthPath ||
        depth->dtype != QStringLiteral("float64-le") || depth->shape != QList<quint64>{rows_, columns_} ||
        count == 0 || count > MaximumDataBytes / 9 || northFirstValues.size() != count ||
        depth->sizeBytes < 0 || static_cast<quint64>(depth->sizeBytes) != count * 8)
        return Fail(error, QStringLiteral("Decoded bathymetry shape or root provenance binding is invalid."));
    const QString path = manifest.artifactPath(depth->id);
    const QFileInfo info(path);
    if (!SafePath(path, false) || !info.isFile() || info.size() != depth->sizeBytes)
        return Fail(error, QStringLiteral("Bound solver root depth payload changed or is unavailable."));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return Fail(error, file.errorString());
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 compared = 0;
    while (compared < count) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Solver root depth comparison cancelled."));
        const quint64 chunkValues = qMin(count - compared, static_cast<quint64>(LoadIo::ChunkBytes) / 8);
        const QByteArray bytes = file.read(static_cast<qint64>(chunkValues * 8));
        if (bytes.size() != static_cast<qsizetype>(chunkValues * 8))
            return Fail(error, QStringLiteral("Bound solver root depth payload is truncated."));
        for (quint64 index = 0; index < chunkValues; ++index) {
            const double expected = std::bit_cast<double>(qFromLittleEndian<quint64>(bytes.constData() + static_cast<qsizetype>(index * 8)));
            const double actual = northFirstValues[static_cast<std::size_t>(compared + index)];
            if (!std::isfinite(expected) || !std::isfinite(actual) || expected != actual)
                return Fail(error, QStringLiteral("Requested bathymetry raster differs from the bound numerical root depth."));
        }
        hash.addData(bytes); compared += chunkValues;
        LoadIo::ReportFile(control, QStringLiteral("solver-root-depth-compare"), file);
    }
    if (control.isCancelled()) return Fail(error, QStringLiteral("Solver root depth comparison cancelled."));
    if (!file.read(1).isEmpty() || file.error() != QFile::NoError || QString::fromLatin1(hash.result().toHex()) != depth->sha256)
        return Fail(error, QStringLiteral("Bound solver root depth checksum mismatch."));
    return true;
}
