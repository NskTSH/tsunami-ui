#include "Localization.h"

#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QStandardPaths>
#include <QTranslator>
#include <QVariant>

#include <memory>

namespace {

bool UseRussian(const QString& language)
{
    const QByteArray overrideLanguage = qgetenv("TSUNAMI_UI_LANGUAGE");
    if (QStandardPaths::isTestModeEnabled() || overrideLanguage == "en")
        return false;
    if (overrideLanguage == "ru" || language == QStringLiteral("ru"))
        return true;
    if (language == QStringLiteral("en"))
        return false;

    const QLocale system = QLocale::system();
    const QString preferred = system.uiLanguages().value(0, system.name());
    return QLocale(preferred).language() == QLocale::Russian;
}

bool UpdateTranslator(QCoreApplication& app, const QString& name, const bool enabled,
                      const QStringList& directories)
{
    auto* installed = app.findChild<QTranslator*>(name, Qt::FindDirectChildrenOnly);
    if (!enabled) {
        delete installed; // QTranslator removes itself from the application.
        return false;
    }
    if (installed)
        return true;

    auto translator = std::make_unique<QTranslator>(&app);
    const QString fileName = name + QStringLiteral(".qm");
    for (const QString& directory : directories) {
        if (!translator->load(fileName, directory, QStringLiteral("")) || translator->isEmpty())
            continue;
        translator->setObjectName(name);
        if (app.installTranslator(translator.get())) {
            translator.release();
            return true;
        }
    }
    return false;
}

} // namespace

void InstallTranslators(QCoreApplication& app, const QString& language)
{
    const bool russian = UseRussian(language);
    const QString resourceDirectory = QStringLiteral(":/i18n");
    const bool russianQt = UpdateTranslator(app, QStringLiteral("qtbase_ru"), russian,
                                           {QLibraryInfo::path(QLibraryInfo::TranslationsPath),
                                            app.applicationDirPath() + QStringLiteral("/translations"),
                                            resourceDirectory});
    UpdateTranslator(app, QStringLiteral("tsunamiui_ru"), russian, {resourceDirectory});

    // Qt draws the dialog controls in Russian even on an English desktop.
    constexpr auto dialogsOverridden = "tsunamiuiRussianDialogs";
    if (russianQt && !app.testAttribute(Qt::AA_DontUseNativeDialogs)) {
        app.setAttribute(Qt::AA_DontUseNativeDialogs);
        app.setProperty(dialogsOverridden, true);
    } else if (!russianQt && app.property(dialogsOverridden).toBool()) {
        app.setAttribute(Qt::AA_DontUseNativeDialogs, false);
        app.setProperty(dialogsOverridden, {});
    }
}

QStringList AvailableLanguages()
{
    return {QString(), QStringLiteral("ru"), QStringLiteral("en")};
}
