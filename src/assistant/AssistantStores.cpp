#include "assistant/AssistantStores.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>
#include <QUuid>

#include <algorithm>
#include <string>
#include <utility>

#ifdef Q_OS_WIN
#include <QStringConverter>
#include <qt_windows.h>
#include <wincred.h>
#endif

namespace assistant {
namespace {

constexpr int formatVersion = 1;
constexpr qint64 maxProfileBytes = 1024 * 1024;
constexpr qint64 maxConversationBytes = 8 * 1024 * 1024;

struct AssistantStores
{
    Q_DECLARE_TR_FUNCTIONS(AssistantStores)
};

void clearError(QString* error)
{
    if (error)
        error->clear();
}

bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

QString defaultPath(const QString& relativePath)
{
    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (root.isEmpty())
        return {};
    return QDir(root).filePath(QStringLiteral("assistant/") + relativePath);
}

QString canonicalId(const QString& id)
{
    const QUuid uuid = QUuid::fromString(id);
    if (uuid.isNull())
        return {};

    const QString canonical = uuid.toString(QUuid::WithoutBraces);
    if (id.compare(canonical, Qt::CaseInsensitive) == 0
        || id.compare(uuid.toString(), Qt::CaseInsensitive) == 0)
        return canonical;
    return {};
}

bool isPlainFileOrMissing(const QFileInfo& info)
{
    return !info.isSymLink() && (!info.exists() || info.isFile());
}

bool readJson(const QString& path, qint64 maxBytes, QJsonObject* object, QString* error)
{
    if (!isPlainFileOrMissing(QFileInfo(path)))
        return fail(error, AssistantStores::tr("The assistant storage path is not a regular file."));

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(error, file.errorString());
    if (file.size() > maxBytes)
        return fail(error, AssistantStores::tr("The assistant data file exceeds the size limit."));

    // Bound the read independently of size(), in case an external writer changes the file.
    const QByteArray bytes = file.read(maxBytes + 1);
    if (file.error() != QFileDevice::NoError)
        return fail(error, file.errorString());
    if (bytes.size() > maxBytes)
        return fail(error, AssistantStores::tr("The assistant data file exceeds the size limit."));

    const auto document = QJsonDocument::fromJson(bytes);
    if (!document.isObject())
        return fail(error, AssistantStores::tr("The assistant data file contains invalid JSON."));

    const auto root = document.object();
    if (root.value(QStringLiteral("version")).toInt(-1) != formatVersion)
        return fail(error, AssistantStores::tr("The assistant data file has an unsupported version."));

    *object = root;
    return true;
}

bool makeDirectory(const QString& directory, QString* error)
{
    if (directory.isEmpty() || !QDir().mkpath(directory))
        return fail(error, AssistantStores::tr("Could not create the assistant storage directory."));
    return true;
}

bool writeJson(const QString& path, const QJsonObject& object, qint64 maxBytes, QString* error)
{
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (bytes.size() > maxBytes)
        return fail(error, AssistantStores::tr("The assistant data file exceeds the size limit."));

    const QFileInfo target(path);
    if (!isPlainFileOrMissing(target))
        return fail(error, AssistantStores::tr("The assistant storage path is not a regular file."));
    if (!makeDirectory(target.absolutePath(), error))
        return false;

    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return fail(error, file.errorString());
    return true;
}

bool profileIsValid(const BackendProfile& profile)
{
    const QUrl endpoint(profile.baseUrl, QUrl::StrictMode);
    return !canonicalId(profile.id).isEmpty() && profile.timeoutSeconds > 0
        && profile.maximumToolRounds >= 0
        && (profile.baseUrl.isEmpty() || endpoint.isValid())
        && endpoint.userInfo().isEmpty() && !endpoint.hasQuery() && !endpoint.hasFragment();
}

QJsonObject profileJson(const BackendProfile& profile)
{
    return {
        {QStringLiteral("id"), profile.id},
        {QStringLiteral("name"), profile.name},
        {QStringLiteral("kind"), profile.kind},
        {QStringLiteral("baseUrl"), profile.baseUrl},
        {QStringLiteral("model"), profile.model},
        {QStringLiteral("timeoutSeconds"), profile.timeoutSeconds},
        {QStringLiteral("maximumToolRounds"), profile.maximumToolRounds},
        {QStringLiteral("executablePath"), profile.executablePath},
        {QStringLiteral("effort"), profile.effort}
    };
}

bool parseProfile(const QJsonValue& value, BackendProfile* profile)
{
    const auto object = value.toObject();
    const auto id = object.value(QStringLiteral("id"));
    const auto name = object.value(QStringLiteral("name"));
    const auto kind = object.value(QStringLiteral("kind"));
    const auto baseUrl = object.value(QStringLiteral("baseUrl"));
    const auto model = object.value(QStringLiteral("model"));
    if (!id.isString() || !name.isString() || !kind.isString() || !baseUrl.isString() || !model.isString())
        return false;

    // Optional: profiles written before the command line agents have neither.
    const auto executablePath = object.value(QStringLiteral("executablePath"));
    const auto effort = object.value(QStringLiteral("effort"));
    if ((!executablePath.isUndefined() && !executablePath.isString()) || (!effort.isUndefined() && !effort.isString()))
        return false;

    *profile = {id.toString(), name.toString(), kind.toString(), baseUrl.toString(), model.toString(),
                object.value(QStringLiteral("timeoutSeconds")).toInt(-1),
                object.value(QStringLiteral("maximumToolRounds")).toInt(-1),
                executablePath.toString(), effort.toString()};
    return profileIsValid(*profile);
}

bool addProfileId(const QString& id, QSet<QString>* profileIds)
{
    const QString canonical = canonicalId(id);
    if (profileIds->contains(canonical))
        return false;
    profileIds->insert(canonical);
    return true;
}

QString roleName(ChatMessage::Role role)
{
    switch (role) {
    case ChatMessage::Role::System: return QStringLiteral("system");
    case ChatMessage::Role::User: return QStringLiteral("user");
    case ChatMessage::Role::Assistant: return QStringLiteral("assistant");
    case ChatMessage::Role::Tool: return QStringLiteral("tool");
    }
    return {};
}

bool parseMessage(const QJsonValue& value, ChatMessage* message)
{
    const auto object = value.toObject();
    const auto role = object.value(QStringLiteral("role")).toString();
    const auto text = object.value(QStringLiteral("text"));
    const auto toolCalls = object.value(QStringLiteral("toolCalls"));
    const auto toolCallId = object.value(QStringLiteral("toolCallId"));
    if (!text.isString() || !toolCalls.isArray() || !toolCallId.isString())
        return false;

    if (role == QStringLiteral("system"))
        message->role = ChatMessage::Role::System;
    else if (role == QStringLiteral("user"))
        message->role = ChatMessage::Role::User;
    else if (role == QStringLiteral("assistant"))
        message->role = ChatMessage::Role::Assistant;
    else if (role == QStringLiteral("tool"))
        message->role = ChatMessage::Role::Tool;
    else
        return false;

    message->text = text.toString();
    message->toolCallId = toolCallId.toString();
    const QJsonArray calls = toolCalls.toArray();
    for (const auto& callValue : calls) {
        const auto call = callValue.toObject();
        const auto id = call.value(QStringLiteral("id"));
        const auto name = call.value(QStringLiteral("name"));
        const auto arguments = call.value(QStringLiteral("arguments"));
        if (!id.isString() || !name.isString() || !arguments.isObject())
            return false;
        message->toolCalls.push_back({id.toString(), name.toString(), arguments.toObject()});
    }
    return true;
}

QJsonObject messageJson(const ChatMessage& message, const QString& role)
{
    QJsonArray toolCalls;
    for (const auto& call : message.toolCalls) {
        toolCalls.append(QJsonObject{
            {QStringLiteral("id"), call.id},
            {QStringLiteral("name"), call.name},
            {QStringLiteral("arguments"), call.arguments}
        });
    }
    return {
        {QStringLiteral("role"), role},
        {QStringLiteral("text"), message.text},
        {QStringLiteral("toolCalls"), toolCalls},
        {QStringLiteral("toolCallId"), message.toolCallId}
    };
}

QString conversationPath(const QString& directory, const QString& id)
{
    return QDir(directory).filePath(id + QStringLiteral(".json"));
}

bool readConversation(const QString& path, const QString& expectedId, const QString& projectFilter,
                      ConversationHeader* header, QVector<ChatMessage>* messages, QString* error)
{
    QJsonObject root;
    if (!readJson(path, maxConversationBytes, &root, error))
        return false;

    const auto id = root.value(QStringLiteral("id")).toString();
    const auto title = root.value(QStringLiteral("title"));
    const auto projectKey = root.value(QStringLiteral("projectKey"));
    const auto updated = QDateTime::fromString(root.value(QStringLiteral("updated")).toString(),
                                              Qt::ISODateWithMs);
    const auto savedMessages = root.value(QStringLiteral("messages"));
    if (canonicalId(id) != expectedId || !title.isString() || !projectKey.isString()
        || !updated.isValid() || !savedMessages.isArray())
        return fail(error, AssistantStores::tr("The assistant conversation has invalid metadata."));

    const QString project = projectKey.toString();
    if (!projectFilter.isEmpty() && project != projectFilter)
        return false;

    const QJsonArray entries = savedMessages.toArray();
    QVector<ChatMessage> loaded;
    for (const auto& entry : entries) {
        ChatMessage message;
        if (!parseMessage(entry, &message))
            return fail(error, AssistantStores::tr("The assistant conversation contains an invalid message."));
        if (messages)
            loaded.push_back(std::move(message));
    }

    if (header)
        *header = {id, title.toString(), project, updated};
    if (messages)
        *messages = std::move(loaded);
    return true;
}

bool lockConversation(QLockFile& lock, QString* error)
{
    if (!lock.tryLock(0)) {
        if (lock.error() == QLockFile::LockFailedError)
            return fail(error, AssistantStores::tr("The assistant conversation is being updated elsewhere."));
        return fail(error, AssistantStores::tr("Could not lock the assistant conversation file."));
    }
    return true;
}

#ifdef Q_OS_WIN
bool credentialError(QString* error, DWORD code)
{
    if (code == ERROR_NOT_FOUND)
        return fail(error, AssistantStores::tr("No API key is stored for this assistant profile."));
    return fail(error, AssistantStores::tr("Windows Credential Manager returned error %1.").arg(code));
}

std::wstring credentialTarget(const QString& profileId)
{
    if (canonicalId(profileId).isEmpty())
        return {};
    return (QStringLiteral("TsunamiUI/Assistant/") + profileId).toStdWString();
}

class SystemCredentialStore final : public CredentialStore
{
public:
    bool write(const QString& profileId, const QString& secret, QString* error) override
    {
        clearError(error);
        auto target = credentialTarget(profileId);
        if (target.empty())
            return fail(error, AssistantStores::tr("The assistant profile ID is invalid."));
        if (secret.isEmpty())
            return fail(error, AssistantStores::tr("The API key is empty."));
        if (secret.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE)
            return fail(error, AssistantStores::tr("The API key exceeds the credential store size limit."));

        QByteArray bytes = secret.toUtf8();
        if (bytes.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE) {
            SecureZeroMemory(bytes.data(), static_cast<SIZE_T>(bytes.size()));
            return fail(error, AssistantStores::tr("The API key exceeds the credential store size limit."));
        }

        CREDENTIALW credential{};
        credential.Type = CRED_TYPE_GENERIC;
        credential.TargetName = target.data();
        credential.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
        credential.CredentialBlobSize = static_cast<DWORD>(bytes.size());
        credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
        const BOOL written = CredWriteW(&credential, 0);
        const DWORD code = written ? ERROR_SUCCESS : GetLastError();
        SecureZeroMemory(bytes.data(), static_cast<SIZE_T>(bytes.size()));
        return written || credentialError(error, code);
    }

    bool read(const QString& profileId, QString* secret, QString* error) const override
    {
        clearError(error);
        if (!secret)
            return fail(error, AssistantStores::tr("An API key output is required."));
        secret->clear();

        const auto target = credentialTarget(profileId);
        if (target.empty())
            return fail(error, AssistantStores::tr("The assistant profile ID is invalid."));

        PCREDENTIALW raw = nullptr;
        if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &raw))
            return credentialError(error, GetLastError());
        const std::unique_ptr<CREDENTIALW, decltype(&CredFree)> credential(raw, CredFree);
        if (!credential->CredentialBlob || !credential->CredentialBlobSize
            || credential->CredentialBlobSize > CRED_MAX_CREDENTIAL_BLOB_SIZE)
            return fail(error, AssistantStores::tr("The stored API key has an invalid size."));

        QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless
                                                     | QStringConverter::Flag::ConvertInitialBom);
        const auto* data = reinterpret_cast<const char*>(credential->CredentialBlob);
        QString key = decoder(QByteArrayView(data, credential->CredentialBlobSize));
        SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
        if (decoder.hasError())
            return fail(error, AssistantStores::tr("The stored API key has an invalid encoding."));
        *secret = std::move(key);
        return true;
    }

    bool remove(const QString& profileId, QString* error) override
    {
        clearError(error);
        const auto target = credentialTarget(profileId);
        if (target.empty())
            return fail(error, AssistantStores::tr("The assistant profile ID is invalid."));
        if (CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0))
            return true;
        const DWORD code = GetLastError();
        return code == ERROR_NOT_FOUND || credentialError(error, code);
    }
};
#else
class SystemCredentialStore final : public CredentialStore
{
public:
    bool write(const QString&, const QString&, QString* error) override { return unavailable(error); }
    bool read(const QString&, QString* secret, QString* error) const override
    {
        if (secret)
            secret->clear();
        return unavailable(error);
    }
    bool remove(const QString&, QString* error) override { return unavailable(error); }

private:
    static bool unavailable(QString* error)
    {
        return fail(error, AssistantStores::tr("Assistant credential storage is only available on Windows."));
    }
};
#endif

} // namespace

std::unique_ptr<CredentialStore> CredentialStore::createSystem()
{
    return std::make_unique<SystemCredentialStore>();
}

AssistantProfileStore::AssistantProfileStore(QString path)
    : path_(path.isEmpty() ? defaultPath(QStringLiteral("profiles.json")) : std::move(path))
{
}

bool AssistantProfileStore::load(QString* error)
{
    clearError(error);
    if (path_.isEmpty())
        return fail(error, AssistantStores::tr("The assistant profile storage location is unavailable."));

    const QFileInfo info(path_);
    if (!info.isSymLink() && !info.exists()) {
        profiles_.clear();
        activeId_.clear();
        return true;
    }

    QJsonObject root;
    if (!readJson(path_, maxProfileBytes, &root, error))
        return false;

    const auto savedProfiles = root.value(QStringLiteral("profiles"));
    const auto activeId = root.value(QStringLiteral("activeId"));
    if (!savedProfiles.isArray() || !activeId.isString())
        return fail(error, AssistantStores::tr("The assistant profile file has invalid metadata."));

    const QJsonArray entries = savedProfiles.toArray();
    QVector<BackendProfile> loaded;
    QSet<QString> profileIds;
    for (const auto& entry : entries) {
        BackendProfile profile;
        if (!parseProfile(entry, &profile) || !addProfileId(profile.id, &profileIds))
            return fail(error, AssistantStores::tr("The assistant profile file has an invalid or duplicate profile."));
        loaded.push_back(std::move(profile));
    }
    const QString selected = activeId.toString();
    if (!selected.isEmpty() && !profileIds.contains(canonicalId(selected)))
        return fail(error, AssistantStores::tr("The active assistant profile is missing."));

    profiles_ = std::move(loaded);
    activeId_ = selected;
    return true;
}

bool AssistantProfileStore::save(QString* error) const
{
    clearError(error);
    if (path_.isEmpty())
        return fail(error, AssistantStores::tr("The assistant profile storage location is unavailable."));

    QJsonArray entries;
    QSet<QString> profileIds;
    for (const auto& profile : profiles_) {
        if (!profileIsValid(profile) || !addProfileId(profile.id, &profileIds))
            return fail(error, AssistantStores::tr("An assistant profile is invalid or has a duplicate ID."));
        entries.append(profileJson(profile));
    }
    if (!activeId_.isEmpty() && !profileIds.contains(canonicalId(activeId_)))
        return fail(error, AssistantStores::tr("The active assistant profile is missing."));

    return writeJson(path_, {{QStringLiteral("version"), formatVersion},
                            {QStringLiteral("activeId"), activeId_},
                            {QStringLiteral("profiles"), entries}}, maxProfileBytes, error);
}

QVector<BackendProfile> AssistantProfileStore::defaultProfiles()
{
    const auto make = [](const QString& name, QLatin1StringView kind, const QString& model, const QString& baseUrl = {},
                         const QString& effort = {}) {
        BackendProfile profile;
        profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        profile.name = name;
        profile.kind = QString(kind);
        profile.model = model;
        profile.baseUrl = baseUrl;
        profile.effort = effort;
        // An agent takes one step per tool call; a chat server one exchange per round of calls.
        profile.maximumToolRounds = kind == BackendKind::OpenAiChat ? 8 : 24;
        return profile;
    };
    return {
        make(QString::fromLatin1(QT_TRANSLATE_NOOP("AssistantProfiles", "Claude Haiku (subscription)")),
             BackendKind::ClaudeCli, QStringLiteral("claude-haiku-5-5")),
        make(QString::fromLatin1(QT_TRANSLATE_NOOP("AssistantProfiles", "Claude Opus (subscription)")),
             BackendKind::ClaudeCli, QStringLiteral("claude-opus-5-5")),
        make(QString::fromLatin1(QT_TRANSLATE_NOOP("AssistantProfiles", "ChatGPT (Codex, subscription)")),
             BackendKind::CodexCli, QStringLiteral("gpt-6.2-sol"), {},
             QStringLiteral("medium")),
        make(QString::fromLatin1(QT_TRANSLATE_NOOP("AssistantProfiles", "Local model (Ollama)")),
             BackendKind::OpenAiChat, QStringLiteral("llama3.1:8b"),
             QStringLiteral("http://127.0.0.1:11434/v1")),
    };
}

const BackendProfile* AssistantProfileStore::active() const
{
    const QString selected = canonicalId(activeId_);
    if (selected.isEmpty())
        return nullptr;
    const auto found = std::find_if(profiles_.cbegin(), profiles_.cend(), [&](const BackendProfile& profile) {
        return canonicalId(profile.id) == selected;
    });
    return found == profiles_.cend() ? nullptr : &*found;
}

AssistantConversationStore::AssistantConversationStore(QString directory)
    : directory_(directory.isEmpty() ? defaultPath(QStringLiteral("history")) : std::move(directory))
{
}

QVector<ConversationHeader> AssistantConversationStore::list(const QString& projectKey) const
{
    QVector<ConversationHeader> result;
    if (directory_.isEmpty())
        return result;

    const auto files = QDir(directory_).entryInfoList({QStringLiteral("*.json")},
                                                    QDir::Files | QDir::NoSymLinks, QDir::NoSort);
    for (const auto& file : files) {
        const QString id = file.completeBaseName();
        if (canonicalId(id) != id || id.isEmpty())
            continue;

        ConversationHeader header;
        if (readConversation(file.filePath(), id, projectKey, &header, nullptr, nullptr))
            result.push_back(std::move(header));
    }

    std::sort(result.begin(), result.end(), [](const ConversationHeader& lhs, const ConversationHeader& rhs) {
        if (lhs.updated != rhs.updated)
            return lhs.updated > rhs.updated;
        return lhs.id < rhs.id;
    });
    return result;
}

bool AssistantConversationStore::save(const ConversationHeader& header, const QVector<ChatMessage>& messages,
                                      QString* error) const
{
    clearError(error);
    const QString id = canonicalId(header.id);
    const QString updated = header.updated.toUTC().toString(Qt::ISODateWithMs);
    if (id.isEmpty() || updated.isEmpty())
        return fail(error, AssistantStores::tr("The assistant conversation ID or timestamp is invalid."));

    // A QString code unit needs at least one JSON byte (surrogate pairs need four).
    qint64 textUnits = header.title.size() + header.projectKey.size();
    QJsonArray entries;
    for (const auto& message : messages) {
        textUnits += message.text.size();
        if (textUnits > maxConversationBytes)
            return fail(error, AssistantStores::tr("The assistant data file exceeds the size limit."));
        const QString role = roleName(message.role);
        if (role.isEmpty())
            return fail(error, AssistantStores::tr("The assistant conversation contains an invalid message."));
        entries.append(messageJson(message, role));
    }

    if (!makeDirectory(directory_, error))
        return false;
    const QString path = conversationPath(directory_, id);
    QLockFile lock(path + QStringLiteral(".lock"));
    if (!lockConversation(lock, error))
        return false;

    return writeJson(path, {{QStringLiteral("version"), formatVersion},
                            {QStringLiteral("id"), header.id},
                            {QStringLiteral("title"), header.title},
                            {QStringLiteral("projectKey"), header.projectKey},
                            {QStringLiteral("updated"), updated},
                            {QStringLiteral("messages"), entries}}, maxConversationBytes, error);
}

bool AssistantConversationStore::load(const QString& id, ConversationHeader* header, QVector<ChatMessage>* messages,
                                      QString* error) const
{
    clearError(error);
    const QString canonical = canonicalId(id);
    if (canonical.isEmpty())
        return fail(error, AssistantStores::tr("The assistant conversation ID is invalid."));
    if (directory_.isEmpty())
        return fail(error, AssistantStores::tr("The assistant history storage location is unavailable."));

    return readConversation(conversationPath(directory_, canonical), canonical, {}, header, messages, error);
}

bool AssistantConversationStore::remove(const QString& id, QString* error) const
{
    clearError(error);
    const QString canonical = canonicalId(id);
    if (canonical.isEmpty())
        return fail(error, AssistantStores::tr("The assistant conversation ID is invalid."));
    if (directory_.isEmpty())
        return fail(error, AssistantStores::tr("The assistant history storage location is unavailable."));
    if (!QDir(directory_).exists())
        return true;

    const QString path = conversationPath(directory_, canonical);
    QLockFile lock(path + QStringLiteral(".lock"));
    if (!lockConversation(lock, error))
        return false;

    const QFileInfo info(path);
    if (!isPlainFileOrMissing(info))
        return fail(error, AssistantStores::tr("The assistant storage path is not a regular file."));
    if (!info.exists())
        return true;

    QFile file(path);
    return file.remove() || fail(error, file.errorString());
}

} // namespace assistant
