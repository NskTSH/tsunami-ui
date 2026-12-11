#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <memory>

class QSettings;

enum class PersistentDialogDirectory {
    Parameters,
    Bathymetry,
    ResultDirectory,
    ResultFile
};

struct ApplicationStoragePaths
{
    QString durableRoot;
    QString localRoot;
    QString requestsRoot;
    QString runsRoot;
    QString crashDumpsRoot;

    static ApplicationStoragePaths standard();
};

// Single typed boundary for persistent UI state. Canonical keys are dual-written
// to the legacy aliases needed by a one-release rollback, while run history
// remains outside QSettings in the stable application-data roots above.
class ApplicationStateRepository final
{
public:
    ApplicationStateRepository();
    explicit ApplicationStateRepository(const QString& iniFilePath);
    ~ApplicationStateRepository();

    ApplicationStateRepository(const ApplicationStateRepository&) = delete;
    ApplicationStateRepository& operator=(const ApplicationStateRepository&) = delete;
    ApplicationStateRepository(ApplicationStateRepository&&) noexcept;
    ApplicationStateRepository& operator=(ApplicationStateRepository&&) noexcept;

    QString language() const;
    bool setLanguage(const QString& language);

    QString simulatorPath() const;
    bool setSimulatorPath(const QString& path);

    QString lastProjectPath() const;
    bool setLastProjectPath(const QString& path);
    QStringList recentProjectPaths() const;
    bool recordRecentProjectPath(const QString& path, int maximumEntries = 10);

    QString lastDirectory(PersistentDialogDirectory directory) const;
    bool setLastDirectory(PersistentDialogDirectory directory, const QString& path);

    QByteArray mainWindowGeometry() const;
    QByteArray mainWindowState() const;
    bool setMainWindowLayout(const QByteArray& geometry, const QByteArray& state);

private:
    QString readCanonical(const QString& canonical, const QString& legacy) const;
    bool writeCanonicalAndLegacy(const QString& canonical, const QString& legacy,
                                 const QString& value);
    bool sync();

    std::unique_ptr<QSettings> settings_;
};
