#pragma once

#include "ColorScheme.h"

#include <QIcon>
#include <QObject>
#include <QStringList>

#include <optional>
#include <vector>

// The colour schemes the palette window offers: the standard ones (built in,
// read-only) and the shared ones (made by the user, offered to every layer and
// kept in a JSON file of the user profile). A layer's own scheme lives in the
// layer itself (see PaletteReference), never only in this catalogue.
// Mirrors PetroGM.XtraEditors.ColorSchemes.IColorSchemeCatalog.
class ColorSchemeCatalog : public QObject
{
    Q_OBJECT

public:
    enum class SaveResult {
        Saved,      // saved and kept
        NotWritten, // offered to the layers, but the file could not be written
        Refused     // the name is reserved
    };

    // An empty path uses <AppData>/color_schemes.json.
    explicit ColorSchemeCatalog(const QString& storagePath = {}, QObject* parent = nullptr);

    // The application-wide catalogue (created on first use, in the GUI thread).
    static ColorSchemeCatalog& instance();

    // Shared schemes first, then the standard ones.
    QStringList names() const;
    QString defaultName() const { return QStringLiteral("ocean"); }
    bool exists(const QString& name) const { return isStandard(name) || isShared(name); }
    bool isStandard(const QString& name) const;
    bool isShared(const QString& name) const;
    // A shared scheme cannot take a standard name or look like a stored reference.
    bool isReservedName(const QString& name) const;

    std::optional<ColorScheme> scheme(const QString& name) const;
    QString freeSharedName(const QString& baseName) const;
    SaveResult saveShared(const ColorScheme& scheme);
    bool removeShared(const QString& name);
    QString storagePath() const { return storagePath_; }
    // The last write or read problem (empty when none).
    QString lastError() const { return lastError_; }

    // The catalogue name the stored layer reference stands for: the standard
    // name itself, or the shared scheme an inline reference was saved from
    // (same name and colours); empty for a layer's own scheme.
    QString nameOfReference(const QString& reference) const;
    // The reference a layer stores for a catalogue scheme.
    QString referenceOf(const QString& name) const;

signals:
    void changed();

private:
    void load();
    bool write();

    QString storagePath_;
    QString lastError_;
    std::vector<ColorScheme> shared_;
};

// A 48 x 12 preview strip of a catalogue scheme for lists and combo boxes.
QIcon ColorSchemePreviewIcon(const QString& name);
// The same for a layer's palette reference: a catalogue scheme or one kept in
// the layer itself (changed for that layer). Null when it cannot be read.
QIcon ColorSchemeReferencePreviewIcon(const QString& reference);
