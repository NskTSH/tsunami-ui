#include "ColorSchemeCatalog.h"

#include "model/PaletteReference.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QPixmap>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

constexpr qint64 MaximumCatalogueBytes = 16LL * 1024LL * 1024LL;
constexpr int MaximumSharedSchemes = 512;

QString DefaultStoragePath()
{
    QString directory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (directory.isEmpty()) directory = QDir::homePath();
    return QDir(directory).filePath(QStringLiteral("color_schemes.json"));
}

} // namespace

ColorSchemeCatalog::ColorSchemeCatalog(const QString& storagePath, QObject* parent)
    : QObject(parent), storagePath_(storagePath.isEmpty() ? DefaultStoragePath() : storagePath)
{
    load();
}

ColorSchemeCatalog& ColorSchemeCatalog::instance()
{
    static ColorSchemeCatalog catalogue;
    return catalogue;
}

QStringList ColorSchemeCatalog::names() const
{
    QStringList result;
    for (const ColorScheme& scheme : shared_) result.append(scheme.name);
    result.append(PaletteReference::StandardNames());
    return result;
}

bool ColorSchemeCatalog::isStandard(const QString& name) const
{
    return PaletteReference::IsStandard(name);
}

bool ColorSchemeCatalog::isShared(const QString& name) const
{
    for (const ColorScheme& scheme : shared_)
        if (scheme.name == name) return true;
    return false;
}

bool ColorSchemeCatalog::isReservedName(const QString& name) const
{
    return isStandard(name) || PaletteReference::IsInline(name) || name.trimmed().isEmpty() ||
        name.size() > PaletteReference::MaximumNameLength;
}

std::optional<ColorScheme> ColorSchemeCatalog::scheme(const QString& name) const
{
    if (auto builtIn = ColorScheme::standard(name)) return builtIn;
    for (const ColorScheme& scheme : shared_)
        if (scheme.name == name) return scheme;
    return std::nullopt;
}

QString ColorSchemeCatalog::freeSharedName(const QString& baseName) const
{
    // Room for a suffix, and never the reserved reference prefix: otherwise no
    // candidate could ever be free.
    QString base = baseName.trimmed();
    while (base.startsWith(PaletteReference::InlinePrefix())) base = base.mid(PaletteReference::InlinePrefix().size()).trimmed();
    base = base.left(PaletteReference::MaximumNameLength - 16).trimmed();
    if (base.isEmpty()) base = tr("My scheme");
    QString candidate = isReservedName(base) ? tr("%1 (copy)").arg(base) : base;
    for (int index = 2; (exists(candidate) || isReservedName(candidate)) && index < 100000; ++index)
        candidate = tr("%1 (%2)").arg(base).arg(index);
    return exists(candidate) || isReservedName(candidate)
        ? QStringLiteral("scheme %1").arg(QDateTime::currentMSecsSinceEpoch()) : candidate;
}

ColorSchemeCatalog::SaveResult ColorSchemeCatalog::saveShared(const ColorScheme& scheme)
{
    if (isReservedName(scheme.name)) return SaveResult::Refused;
    ColorScheme copy = scheme;
    copy.normalize();
    // Only what the catalogue (and a layer) can read back is offered.
    if (!PaletteReference::ValidateDefinition(copy.toJson(), &lastError_)) return SaveResult::Refused;
    bool replaced = false;
    for (ColorScheme& existing : shared_) {
        if (existing.name != copy.name) continue;
        existing = copy;
        replaced = true;
        break;
    }
    if (!replaced) {
        if (static_cast<int>(shared_.size()) >= MaximumSharedSchemes) return SaveResult::Refused;
        shared_.push_back(copy);
    }
    const bool written = write();
    emit changed();
    return written ? SaveResult::Saved : SaveResult::NotWritten;
}

bool ColorSchemeCatalog::removeShared(const QString& name)
{
    for (auto it = shared_.begin(); it != shared_.end(); ++it) {
        if (it->name != name) continue;
        shared_.erase(it);
        write();
        emit changed();
        return true;
    }
    return false;
}

QString ColorSchemeCatalog::nameOfReference(const QString& reference) const
{
    if (isStandard(reference)) return reference;
    const auto definition = PaletteReference::InlineDefinition(reference);
    if (!definition) return {};
    const auto parsed = ColorScheme::fromJson(*definition);
    if (!parsed || parsed->name.isEmpty()) return {};
    const auto known = scheme(parsed->name);
    return known && known->sameColorsAs(*parsed) ? parsed->name : QString();
}

QString ColorSchemeCatalog::referenceOf(const QString& name) const
{
    if (isStandard(name)) return name;
    const auto known = scheme(name);
    return known ? known->reference() : QString();
}

namespace {

QIcon PreviewIcon(const ColorScheme* scheme)
{
    QPixmap pixmap(48, 12);
    pixmap.fill(Qt::transparent);
    if (!scheme) return QIcon(pixmap);
    QPainter painter(&pixmap);
    for (int x = 0; x < 46; ++x) {
        painter.setPen(QColor::fromRgba(scheme->evaluate(x / 45.0)));
        painter.drawLine(x + 1, 1, x + 1, 10);
    }
    painter.setPen(Qt::gray);
    painter.drawRect(0, 0, 47, 11);
    return QIcon(pixmap);
}

} // namespace

QIcon ColorSchemePreviewIcon(const QString& name)
{
    const auto scheme = ColorSchemeCatalog::instance().scheme(name);
    return PreviewIcon(scheme ? &*scheme : nullptr);
}

QIcon ColorSchemeReferencePreviewIcon(const QString& reference)
{
    const QString name = ColorSchemeCatalog::instance().nameOfReference(reference);
    if (!name.isEmpty()) return ColorSchemePreviewIcon(name);
    // A scheme changed for one layer is kept in the layer itself.
    bool ok = false;
    const ColorScheme scheme = ColorScheme::fromReference(reference, &ok);
    return ok ? PreviewIcon(&scheme) : QIcon();
}

void ColorSchemeCatalog::load()
{
    shared_.clear();
    QFile file(storagePath_);
    if (!file.exists()) return;
    if (file.size() > MaximumCatalogueBytes || !file.open(QIODevice::ReadOnly)) {
        lastError_ = tr("The shared colour schemes cannot be read from %1.").arg(storagePath_);
        return;
    }
    QJsonParseError parse{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        lastError_ = tr("The shared colour scheme file %1 is not valid JSON.").arg(storagePath_);
        return;
    }
    for (const QJsonValue& value : document.object().value(QStringLiteral("schemes")).toArray()) {
        QString error;
        auto parsed = ColorScheme::fromJson(value.toObject(), &error);
        // A damaged entry is skipped; the others stay usable.
        if (!parsed || isReservedName(parsed->name) || isShared(parsed->name)) continue;
        shared_.push_back(*parsed);
        if (static_cast<int>(shared_.size()) >= MaximumSharedSchemes) break;
    }
}

bool ColorSchemeCatalog::write()
{
    QJsonArray schemes;
    for (const ColorScheme& scheme : shared_) schemes.append(scheme.toJson());
    const QJsonObject root{{QStringLiteral("format"), QStringLiteral("nsktsh-color-schemes")},
                           {QStringLiteral("version"), 1},
                           {QStringLiteral("schemes"), schemes}};
    if (!QDir().mkpath(QFileInfo(storagePath_).absolutePath())) {
        lastError_ = tr("The folder of %1 cannot be created.").arg(storagePath_);
        return false;
    }
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (bytes.size() > MaximumCatalogueBytes) {
        lastError_ = tr("The shared colour schemes exceed the size the catalogue reads back.");
        return false;
    }
    QSaveFile file(storagePath_);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) < 0 || !file.commit()) {
        lastError_ = tr("The shared colour schemes cannot be written to %1.").arg(storagePath_);
        return false;
    }
    lastError_.clear();
    return true;
}
