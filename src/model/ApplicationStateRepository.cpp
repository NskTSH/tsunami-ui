#include "ApplicationStateRepository.h"

#include <QDir>
#include <QSettings>
#include <QStandardPaths>
#include <QFileInfo>

#include <utility>

namespace {

struct DirectoryKeys
{
    QString canonical;
    QString legacy;
};

DirectoryKeys KeysFor(const PersistentDialogDirectory directory)
{
    switch (directory) {
    case PersistentDialogDirectory::Parameters:
        return {QStringLiteral("dialogs/parameters"), QStringLiteral("lastParDir")};
    case PersistentDialogDirectory::Bathymetry:
        return {QStringLiteral("dialogs/bathymetry"), QStringLiteral("lastBathDir")};
    case PersistentDialogDirectory::ResultDirectory:
        return {QStringLiteral("dialogs/resultDirectory"),
                QStringLiteral("lastResultDir")};
    case PersistentDialogDirectory::ResultFile:
        return {QStringLiteral("dialogs/resultFile"),
                QStringLiteral("lastResultFile")};
    }
    return {};
}

} // namespace

ApplicationStoragePaths ApplicationStoragePaths::standard()
{
    ApplicationStoragePaths result;
    result.durableRoot = QStandardPaths::writableLocation(
        QStandardPaths::AppDataLocation);
    result.localRoot = QStandardPaths::writableLocation(
        QStandardPaths::AppLocalDataLocation);
    result.requestsRoot = QDir(result.durableRoot).filePath(
        QStringLiteral("requests"));
    result.runsRoot = QDir(result.durableRoot).filePath(QStringLiteral("runs"));
    result.crashDumpsRoot = QDir(result.localRoot).filePath(
        QStringLiteral("crashdumps"));
    return result;
}

ApplicationStateRepository::ApplicationStateRepository()
    // The (organization, application) constructor always uses the native store
    // (the registry on Windows); honouring the default format keeps that store
    // for the application while a test that switches to INI files stays isolated.
    : settings_(std::make_unique<QSettings>(QSettings::defaultFormat(), QSettings::UserScope,
          QStringLiteral("PostGS"), QStringLiteral("TsunamiSimUI")))
{
}

ApplicationStateRepository::ApplicationStateRepository(const QString& iniFilePath)
    : settings_(std::make_unique<QSettings>(iniFilePath, QSettings::IniFormat))
{
}

ApplicationStateRepository::~ApplicationStateRepository() = default;
ApplicationStateRepository::ApplicationStateRepository(
    ApplicationStateRepository&&) noexcept = default;
ApplicationStateRepository& ApplicationStateRepository::operator=(
    ApplicationStateRepository&&) noexcept = default;

QString ApplicationStateRepository::readCanonical(
    const QString& canonical, const QString& legacy) const
{
    const QString current = settings_->value(canonical).toString().trimmed();
    return current.isEmpty()
        ? settings_->value(legacy).toString().trimmed()
        : current;
}

bool ApplicationStateRepository::sync()
{
    settings_->sync();
    return settings_->status() == QSettings::NoError;
}

QString ApplicationStateRepository::language() const
{
    const QString language = settings_->value(QStringLiteral("ui/language")).toString();
    if (language == QStringLiteral("ru") || language == QStringLiteral("en"))
        return language;
    return {};
}

bool ApplicationStateRepository::setLanguage(const QString& language)
{
    if (!language.isEmpty() && language != QStringLiteral("ru") && language != QStringLiteral("en"))
        return false;

    settings_->setValue(QStringLiteral("ui/language"), language);
    return sync();
}

bool ApplicationStateRepository::writeCanonicalAndLegacy(
    const QString& canonical, const QString& legacy, const QString& value)
{
    settings_->setValue(canonical, value);
    settings_->setValue(legacy, value);
    return sync();
}

QString ApplicationStateRepository::simulatorPath() const
{
    return readCanonical(
        QStringLiteral("simulator/path"), QStringLiteral("simulatorPath"));
}

bool ApplicationStateRepository::setSimulatorPath(const QString& path)
{
    return writeCanonicalAndLegacy(
        QStringLiteral("simulator/path"), QStringLiteral("simulatorPath"), path);
}

QString ApplicationStateRepository::lastProjectPath() const
{
    return readCanonical(
        QStringLiteral("project/lastPath"), QStringLiteral("lastProjectPath"));
}

bool ApplicationStateRepository::setLastProjectPath(const QString& path)
{
    return writeCanonicalAndLegacy(
        QStringLiteral("project/lastPath"), QStringLiteral("lastProjectPath"), path);
}

QStringList ApplicationStateRepository::recentProjectPaths() const
{
    QStringList result;
    const QStringList stored = settings_->value(
        QStringLiteral("project/recentPaths")).toStringList();
    for (const QString& path : stored) {
        const QString normalized = QFileInfo(path.trimmed()).absoluteFilePath();
        if (!path.trimmed().isEmpty() && !result.contains(normalized, Qt::CaseInsensitive))
            result.push_back(normalized);
    }
    return result;
}

bool ApplicationStateRepository::recordRecentProjectPath(
    const QString& path, const int maximumEntries)
{
    if (path.trimmed().isEmpty() || maximumEntries < 1 || maximumEntries > 100)
        return false;
    const QString normalized = QFileInfo(path).absoluteFilePath();
    QStringList paths = recentProjectPaths();
    paths.removeIf([&normalized](const QString& existing) {
        return existing.compare(normalized, Qt::CaseInsensitive) == 0;
    });
    paths.prepend(normalized);
    while (paths.size() > maximumEntries) paths.removeLast();
    settings_->setValue(QStringLiteral("project/recentPaths"), paths);
    settings_->setValue(QStringLiteral("project/lastPath"), normalized);
    settings_->setValue(QStringLiteral("lastProjectPath"), normalized);
    return sync();
}

QString ApplicationStateRepository::lastDirectory(
    const PersistentDialogDirectory directory) const
{
    const DirectoryKeys keys = KeysFor(directory);
    return readCanonical(keys.canonical, keys.legacy);
}

bool ApplicationStateRepository::setLastDirectory(
    const PersistentDialogDirectory directory, const QString& path)
{
    const DirectoryKeys keys = KeysFor(directory);
    return writeCanonicalAndLegacy(keys.canonical, keys.legacy, path);
}

QByteArray ApplicationStateRepository::mainWindowGeometry() const
{
    return settings_->value(QStringLiteral("mainWindow/geometry")).toByteArray();
}

QByteArray ApplicationStateRepository::mainWindowState() const
{
    return settings_->value(QStringLiteral("mainWindow/state")).toByteArray();
}

bool ApplicationStateRepository::setMainWindowLayout(
    const QByteArray& geometry, const QByteArray& state)
{
    settings_->setValue(QStringLiteral("mainWindow/geometry"), geometry);
    settings_->setValue(QStringLiteral("mainWindow/state"), state);
    return sync();
}
