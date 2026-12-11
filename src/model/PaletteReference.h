#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>

// A layer's palette as the workspace document stores it (Qt Core only, so the
// document layer can validate it without the widgets that draw it):
//   * the name of a standard scheme, e.g. "ocean"; or
//   * "scheme:" followed by a compact JSON definition of the levels and
//     intervals, which keeps an edited scheme inside the project file instead
//     of depending on the catalogue of the machine that saved it.
namespace PaletteReference {

inline const QString& InlinePrefix()
{
    static const QString prefix = QStringLiteral("scheme:");
    return prefix;
}

// Upper bounds that keep a hostile or corrupt document bounded.
constexpr int MaximumLevels = 1024;
constexpr qsizetype MaximumInlineBytes = 256 * 1024;
constexpr qsizetype MaximumNameLength = 256;

// The standard schemes, in the order the palette lists show them. The first
// four are the names every earlier document version used.
const QStringList& StandardNames();
bool IsStandard(const QString& reference);
bool IsInline(const QString& reference);

// Standard name or a well-formed inline definition.
bool Validate(const QString& reference, QString* error = nullptr);

// The JSON object of an inline reference; nullopt (with the reason) otherwise.
std::optional<QJsonObject> InlineDefinition(const QString& reference, QString* error = nullptr);
QString MakeInline(const QJsonObject& definition);

// Structural check of a scheme definition (shared by the reference parser and
// the user scheme catalogue file).
bool ValidateDefinition(const QJsonObject& definition, QString* error = nullptr);

} // namespace PaletteReference
