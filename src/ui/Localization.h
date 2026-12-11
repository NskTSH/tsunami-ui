#pragma once

#include <QStringList>

class QCoreApplication;

// Call on the application thread. An empty code selects the system UI language.
void InstallTranslators(QCoreApplication& app, const QString& language);
QStringList AvailableLanguages();
