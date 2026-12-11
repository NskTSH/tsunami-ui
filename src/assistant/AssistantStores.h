#pragma once

#include "assistant/AssistantTypes.h"

#include <QDateTime>
#include <QString>
#include <QVector>

#include <memory>

namespace assistant {

// API keys. The Windows implementation keeps them in the Credential Manager
// (generic credential "TsunamiUI/Assistant/<profileId>", current user); keys
// never reach files, logs, the project or the command line.
class CredentialStore
{
public:
    virtual ~CredentialStore() = default;
    virtual bool write(const QString& profileId, const QString& secret, QString* error = nullptr) = 0;
    virtual bool read(const QString& profileId, QString* secret, QString* error = nullptr) const = 0;
    virtual bool remove(const QString& profileId, QString* error = nullptr) = 0;
    // The platform store (Windows Credential Manager on Windows).
    static std::unique_ptr<CredentialStore> createSystem();
};

// Profiles (without keys) and the active one, in one JSON file written with QSaveFile.
class AssistantProfileStore
{
public:
    // An empty path uses <AppLocalData>/assistant/profiles.json.
    explicit AssistantProfileStore(QString path = {});
    bool load(QString* error = nullptr);
    bool save(QString* error = nullptr) const;
    const QVector<BackendProfile>& profiles() const { return profiles_; }
    void setProfiles(QVector<BackendProfile> profiles) { profiles_ = std::move(profiles); }
    QString activeId() const { return activeId_; }
    void setActiveId(const QString& id) { activeId_ = id; }
    const BackendProfile* active() const;
    QString path() const { return path_; }
    // What a new user starts with: Claude Code and Codex with their own
    // subscriptions (no key), and a local model server; the first is active.
    static QVector<BackendProfile> defaultProfiles();

private:
    QString path_;
    QVector<BackendProfile> profiles_;
    QString activeId_;
};

struct ConversationHeader
{
    QString id;          // UUID, also the file name
    QString title;       // first user line, shortened
    QString projectKey;  // canonical project path, or a temporary id while unsaved
    QDateTime updated;
};

// One versioned JSON file per conversation under <AppLocalData>/assistant/history.
// Damaged files are skipped in the list (never deleted silently).
class AssistantConversationStore
{
public:
    explicit AssistantConversationStore(QString directory = {});
    QVector<ConversationHeader> list(const QString& projectKey = {}) const;   // newest first
    bool save(const ConversationHeader& header, const QVector<ChatMessage>& messages, QString* error = nullptr) const;
    bool load(const QString& id, ConversationHeader* header, QVector<ChatMessage>* messages, QString* error = nullptr) const;
    bool remove(const QString& id, QString* error = nullptr) const;
    QString directory() const { return directory_; }

private:
    QString directory_;
};

} // namespace assistant
