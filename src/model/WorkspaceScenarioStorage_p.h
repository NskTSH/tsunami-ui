#pragma once

#include "WorkspaceDocument.h"
#include "WorkspaceScenarioJson_p.h"
#include "NativeFilePath.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <functional>
#include <utility>

// Registered dependency traversal only. This is not RunConfig materialization
// or numerical admission. Stored raster aliases remain empty projection slots.
namespace WorkspaceScenarioStorage {

inline bool Fail(QString* error, const QString& text)
{ if (error) *error = text; return false; }

inline QString LocatorKey(const QString& value, const QDir& base)
{
    const QString absolute = QDir::fromNativeSeparators(QDir::cleanPath(base.absoluteFilePath(value)));
#ifdef Q_OS_WIN
    return absolute.toCaseFolded();
#else
    return absolute;
#endif
}

inline bool RasterRole(const QString& role)
{
    return role == QStringLiteral("bathymetry") || role == QStringLiteral("topobathymetry") ||
        role == QStringLiteral("roughness") || role == QStringLiteral("structures");
}

inline bool ValidateBoundAliases(const WorkspaceDocument& document, const QDir& base, QString* error)
{
    QHash<QString, QByteArray> identities;
    for (const auto& layer : document.layers()) {
        if (!layer.rasterSource) continue;
        if (!WorkspaceScenarioJson::Text(layer.sourcePath, 4096, false) || !layer.rasterSource->validate(error))
            return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("A typed source layer needs its sole locator and valid original identity."));
        const QString key = LocatorKey(layer.sourcePath, base);
        const QByteArray identity = layer.rasterSource->fingerprint();
        if (identities.contains(key) && identities.value(key) != identity)
            return Fail(error, QStringLiteral("Two source layers assign conflicting typed identities to the same locator."));
        identities.insert(key, identity);
    }
    QHash<QString, QByteArray> engineeringIdentities;
    const auto assets = document.scenarioAssets();
    for (const auto& model : document.models()) {
        if (model.draft.engineering) {
            auto inspected = *model.draft.engineering;
            if (!inspected.visitAssetReferences([&](QString& path, EngineeringAssetRole,
                    const QString& hash, quint64 bytes) {
                    const auto key = LocatorKey(path, base);
                    const QByteArray identity = hash.toLatin1() + ':' + QByteArray::number(bytes);
                    if (engineeringIdentities.contains(key) && engineeringIdentities.value(key) != identity)
                        return Fail(error, QStringLiteral("Engineering references assign conflicting byte identities to one locator."));
                    engineeringIdentities.insert(key, identity); return true;
                }, error)) return false;
        }
        if (model.scenario && !model.scenario->validateBindings(assets, error)) return false;
    }
    return true;
}

// Callback receives semantic port, the sole registered nonraster path, and its
// original declared SHA (if any). It may rewrite the locator but not identity.
using Visitor = std::function<bool(const QString&, QString&, const QString&)>;

inline bool RegisteredPathAndHash(const QString& path, const QString& hash, QString* error)
{
    return (WorkspaceScenarioJson::Text(path, 4096) && WorkspaceScenarioJson::Text(hash, 64) &&
        (hash.isEmpty() || WorkspaceScenarioJson::Digest(hash.toLower()))) ||
        Fail(error, QStringLiteral("Registered scenario source locators/SHA exceed their existing bounded text/identity contract."));
}

inline bool VisitNonRaster(WorkspaceScenarioDraft& draft, const Visitor& visit, QString* error)
{
    if (!draft.validate(error)) return false;
    WorkspaceScenarioDraft candidate = draft;
    auto configuration = candidate.configuration;
    auto inputs = configuration.value(QStringLiteral("inputs")).toArray();
    for (qsizetype index = 0; index < inputs.size(); ++index) {
        auto input = inputs.at(index).toObject();
        const QString role = input.value(QStringLiteral("role")).toString();
        if (RasterRole(role)) {
            // validate() already requires these slots empty. Do not create a
            // second persisted raster path or turn a layer ID into a filename.
            continue;
        }
        if ((input.contains(QStringLiteral("path")) && !input.value(QStringLiteral("path")).isString()) ||
            (input.contains(QStringLiteral("sha256")) && !input.value(QStringLiteral("sha256")).isString()))
            return Fail(error, QStringLiteral("A registered nonraster scenario input has invalid locator/SHA types."));
        QString path = input.value(QStringLiteral("path")).toString();
        const QString hash = input.value(QStringLiteral("sha256")).toString();
        if (!RegisteredPathAndHash(path, hash, error) || (!path.isEmpty() && !visit(role, path, hash))) return false;
        if (!WorkspaceScenarioJson::Text(path, 4096))
            return Fail(error, QStringLiteral("Rebased registered scenario input exceeds its 4096-character locator bound."));
        if (input.contains(QStringLiteral("path"))) input.insert(QStringLiteral("path"), path);
        inputs[index] = input;
    }
    configuration.insert(QStringLiteral("inputs"), inputs);
    auto coastal = configuration.value(QStringLiteral("coastal_data")).toObject();
    if (coastal.contains(QStringLiteral("vertical_datum_transformations"))) {
        const auto value = coastal.value(QStringLiteral("vertical_datum_transformations"));
        if (!value.isArray()) return Fail(error, QStringLiteral("Registered datum reports must be an array."));
        auto transformations = value.toArray();
        for (qsizetype index = 0; index < transformations.size(); ++index) {
            if (!transformations.at(index).isObject()) return Fail(error, QStringLiteral("A datum transformation must be an object."));
            auto transformation = transformations.at(index).toObject();
            if (!transformation.contains(QStringLiteral("report"))) continue;
            if (!transformation.value(QStringLiteral("report")).isObject())
                return Fail(error, QStringLiteral("A registered datum report must be an object."));
            auto report = transformation.value(QStringLiteral("report")).toObject();
            if ((report.contains(QStringLiteral("path")) && !report.value(QStringLiteral("path")).isString()) ||
                (report.contains(QStringLiteral("sha256")) && !report.value(QStringLiteral("sha256")).isString()))
                return Fail(error, QStringLiteral("A registered datum report has invalid locator/SHA types."));
            QString path = report.value(QStringLiteral("path")).toString();
            const QString hash = report.value(QStringLiteral("sha256")).toString();
            if (!RegisteredPathAndHash(path, hash, error) ||
                (!path.isEmpty() && !visit(QStringLiteral("datum_report"), path, hash))) return false;
            if (!WorkspaceScenarioJson::Text(path, 4096))
                return Fail(error, QStringLiteral("Rebased datum report exceeds its 4096-character locator bound."));
            if (report.contains(QStringLiteral("path"))) report.insert(QStringLiteral("path"), path);
            transformation.insert(QStringLiteral("report"), report); transformations[index] = transformation;
        }
        coastal.insert(QStringLiteral("vertical_datum_transformations"), transformations);
        configuration.insert(QStringLiteral("coastal_data"), coastal);
    }
    candidate.configuration = std::move(configuration);
    if (!candidate.validate(error)) return false;
    draft = std::move(candidate);
    return true;
}

// A registered report/support dependency is opaque storage data. It does not
// acquire a terrain binding just to prove a concrete managed/archive child.
struct RegisteredFileIdentity
{
    quint64 encodedBytes = 0;
    QString sha256;
};

// Caller retains a managed root and applies its no-secret/no-reparse guard
// before this I/O. Capture actual bytes even without a declared hash, so the
// exact same child can be checked again after promotion. Never call this for
// ordinary external links merely because a project is being saved/opened.
inline bool CaptureRegisteredBytes(const QString& path, const QString& declaredSha,
    quint64 maximumBytes, RegisteredFileIdentity& output, const LoadControl& control,
    QString* error, const std::function<bool()>& safeAfter, qint64 expectedBytes = -1)
{
    if (control.isCancelled()) return Fail(error, QStringLiteral("Registered source verification cancelled."));
    if (!declaredSha.isEmpty() && !WorkspaceScenarioJson::Digest(declaredSha.toLower()))
        return Fail(error, QStringLiteral("Registered source declared SHA is invalid."));
    const QFileInfo before(path);
    if (!before.isFile() || before.size() < 0 || static_cast<quint64>(before.size()) > maximumBytes ||
        (expectedBytes >= 0 && before.size() != expectedBytes))
        return Fail(error, QStringLiteral("Registered source is unavailable, changed encoded size or exceeds its existing per-file budget: %1").arg(path));
    const quint64 capturedSize = static_cast<quint64>(before.size());
    QFile file(NativeFilePath(path));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return Fail(error, file.errorString());
    QCryptographicHash digest(QCryptographicHash::Sha256);
    quint64 completed = 0;
    while (completed < capturedSize) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Registered source verification cancelled."));
        const quint64 amount = qMin<quint64>(static_cast<quint64>(LoadIo::ChunkBytes), capturedSize - completed);
        const QByteArray bytes = file.read(static_cast<qint64>(amount));
        if (bytes.size() != static_cast<qint64>(amount))
            return Fail(error, QStringLiteral("Registered source was truncated during verification."));
        digest.addData(bytes); completed += static_cast<quint64>(bytes.size());
        control.report({QStringLiteral("project_registered_source_hash"), path, completed, capturedSize, 0, 0});
    }
    const QString sha = QString::fromLatin1(digest.result().toHex());
    const QFileInfo after(path);
    if (control.isCancelled() || !file.read(1).isEmpty() || file.error() != QFile::NoError ||
        file.size() != before.size() || !after.isFile() || after.size() != before.size() ||
        after.lastModified() != before.lastModified() || after.canonicalFilePath() != before.canonicalFilePath() ||
        !safeAfter() || (!declaredSha.isEmpty() && sha != declaredSha.toLower()))
        return Fail(error, control.isCancelled() ? QStringLiteral("Registered source verification cancelled.") :
            QStringLiteral("Registered source bytes changed or do not match the captured SHA: %1").arg(path));
    output = {capturedSize, sha};
    return true;
}

inline bool VerifyRegisteredBytes(const QString& path, const RegisteredFileIdentity& expected,
    quint64 maximumBytes, const LoadControl& control, QString* error,
    const std::function<bool()>& safeAfter)
{
    if (expected.encodedBytes > maximumBytes || !WorkspaceScenarioJson::Digest(expected.sha256))
        return Fail(error, QStringLiteral("Captured registered source identity is invalid or exceeds this operation's existing per-file budget."));
    RegisteredFileIdentity inspected;
    return CaptureRegisteredBytes(path, expected.sha256, maximumBytes, inspected, control, error,
        safeAfter, static_cast<qint64>(expected.encodedBytes));
}

inline quint64 EngineeringMaximum(EngineeringAssetRole role)
{
    switch (role) {
    case EngineeringAssetRole::StructuralModelInput: return StructuralModelAsset::MaximumBytes;
    case EngineeringAssetRole::RecordedLoadSnapshotInput: return EngineeringDraft::MaximumSnapshotBytes;
    }
    return 0; // Unknown roles never inherit an unrestricted storage allowance.
}

// Same all-byte identity as the pure visitor. Workers only: no terrain binding,
// numeric admission or ordinary external-source readiness is fabricated.
inline bool VerifyEngineeringBytes(const QString& path, EngineeringAssetRole role,
    const QString& sha256, quint64 bytes, quint64 operationMaximum,
    const LoadControl& control, QString* error, const std::function<bool()>& safeAfter)
{
    const quint64 maximum = qMin(EngineeringMaximum(role), operationMaximum);
    const EngineeringAssetLocator expected{path, sha256, bytes};
    if (!expected.validate(maximum, error)) return false;
    return VerifyRegisteredBytes(path, {bytes, sha256}, maximum, control, error, safeAfter);
}

// Caller applies its ordinary/no-secret/no-reparse path guard before this I/O.
// Metadata/bytes are checked without interpreting terrain or opaque scalar data.
// Reading stops at the captured encoded bound plus one byte, even if a writer
// grows a file continuously. This operation belongs on the storage worker.
inline bool VerifyBoundBytes(const QString& path, const WorkspaceSourceBinding& binding,
    quint64 maximumBytes, const LoadControl& control, QString* error,
    const std::function<bool()>& safeAfter)
{
    if (control.isCancelled()) return Fail(error, QStringLiteral("Typed source verification cancelled."));
    if (!binding.validate(error)) return false;
    if (binding.encodedBytes > maximumBytes)
        return Fail(error, QStringLiteral("The typed source exceeds this storage operation's existing per-file budget."));
    const QFileInfo before(path);
    if (!before.isFile() || before.size() < 0 || static_cast<quint64>(before.size()) != binding.encodedBytes)
        return Fail(error, QStringLiteral("Typed source encoded size changed or is unavailable: %1").arg(path));
    QFile file(NativeFilePath(path));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return Fail(error, file.errorString());
    QCryptographicHash digest(QCryptographicHash::Sha256);
    quint64 completed = 0;
    while (completed < binding.encodedBytes) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Typed source verification cancelled."));
        const quint64 amount = qMin<quint64>(static_cast<quint64>(LoadIo::ChunkBytes), binding.encodedBytes - completed);
        const QByteArray bytes = file.read(static_cast<qint64>(amount));
        if (bytes.size() != static_cast<qint64>(amount)) return Fail(error, QStringLiteral("Typed source was truncated during verification."));
        digest.addData(bytes); completed += static_cast<quint64>(bytes.size());
        control.report({QStringLiteral("project_typed_source_hash"), path, completed, binding.encodedBytes, 0, 0});
    }
    const QFileInfo after(path);
    if (control.isCancelled() || !file.read(1).isEmpty() || file.error() != QFile::NoError ||
        file.size() != before.size() || after.size() != before.size() ||
        after.lastModified() != before.lastModified() || after.canonicalFilePath() != before.canonicalFilePath() ||
        !safeAfter() || QString::fromLatin1(digest.result().toHex()) != binding.sourceSha256)
        return Fail(error, control.isCancelled() ? QStringLiteral("Typed source verification cancelled.") :
            QStringLiteral("Typed source original bytes changed or do not match the captured SHA: %1").arg(path));
    return true;
}

} // namespace WorkspaceScenarioStorage
