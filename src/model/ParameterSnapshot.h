#pragma once

#include <QJsonObject>
#include <QString>

// Versioned, complete editor state. Kept independent of core and QObject so the
// workspace document can validate parameters before modifying a live project.
QJsonObject DefaultParameterSnapshot();
bool ValidateParameterSnapshot(const QJsonObject& snapshot, QString* error = nullptr);

