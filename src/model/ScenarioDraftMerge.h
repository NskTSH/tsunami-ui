#pragma once

#include <QJsonObject>
#include <QStringList>
#include <QVector>

// A view keeps immutable accepted base values separately from pending text.
// The caller must parse pending text first and validate the captured project
// revision when publishing. This pure value operation does not grant admission
// to source files or change disk revisions.
struct ScenarioDraftEdit
{
    QJsonObject base;
    QJsonObject proposed;
};

class ScenarioDraftMerge final
{
public:
    enum class Scope { Document, ModelDraft };

    static constexpr qsizetype MaximumDocumentBytes = 16 * 1024 * 1024;
    static constexpr qsizetype MaximumNodes = 262144;
    static constexpr int MaximumDepth = 64;
    static constexpr qsizetype MaximumEditors = 32;
    static constexpr qsizetype MaximumChangedFields = 65536;
    static constexpr qsizetype MaximumChangePathCharacters = 1024 * 1024;

    // Object members merge independently. Arrays and type changes are atomic,
    // except for model plans whose ordered object identities match.
    // Removal is distinct from JSON null. On failure output is unchanged;
    // conflicts, if supplied, contains sorted unique JSON Pointer field paths.
    // No intermediate view's result may be published as a project operation.
    static bool merge(const QJsonObject& current,
                      const QVector<ScenarioDraftEdit>& edits,
                      QJsonObject& output,
                      QStringList* conflicts = nullptr,
                      QString* error = nullptr,
                      Scope scope = Scope::Document);
};
