#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>

// Tests build documents of older schemas from a current encoding. Schema 7
// added map overlay layers and the per-view layer style; older schemas have
// neither. This removes both, leaving the rest of the document as encoded.
inline void DropSchemaSevenFields(QJsonObject& root)
{
    QSet<QString> overlays;
    QJsonArray layers;
    for (const auto& value : root.value(QStringLiteral("layers")).toArray()) {
        if (value.toObject().value(QStringLiteral("kind")).toString() == QStringLiteral("map_overlay"))
            overlays.insert(value.toObject().value(QStringLiteral("id")).toString());
        else layers.append(value);
    }
    root.insert(QStringLiteral("layers"), layers);
    QJsonArray views;
    for (const auto& viewValue : root.value(QStringLiteral("views")).toArray()) {
        QJsonObject view = viewValue.toObject();
        QJsonArray states;
        for (const auto& stateValue : view.value(QStringLiteral("layer_states")).toArray()) {
            QJsonObject state = stateValue.toObject();
            if (overlays.contains(state.value(QStringLiteral("layer_id")).toString())) continue;
            state.remove(QStringLiteral("style"));
            states.append(state);
        }
        view.insert(QStringLiteral("layer_states"), states);
        views.append(view);
    }
    root.insert(QStringLiteral("views"), views);
}
