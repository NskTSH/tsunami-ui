#pragma once

#include <QJsonObject>
#include <QMetaType>
#include <QString>
#include <QVector>

// The data of an assistant conversation, independent of any provider protocol.
namespace assistant {

// A read leaves the project as it is; a change needs the user's approval.
enum class ToolEffect { Read, Change };

// One operation the model may request. `parameters` is a JSON Schema object
// (type "object", "properties", "required"); the dispatcher validates calls.
struct ToolSpec
{
    QString name;
    QString description;
    QJsonObject parameters;
    ToolEffect effect = ToolEffect::Read;
};

struct ToolCall
{
    QString id;          // provider call id, echoed with the result
    QString name;
    QJsonObject arguments;
};

struct ToolResult
{
    QString callId;
    bool ok = true;
    // What the model reads back (JSON text or plain text), bounded in size.
    QString content;
};

struct ChatMessage
{
    enum class Role { System, User, Assistant, Tool };
    Role role = Role::User;
    QString text;
    QVector<ToolCall> toolCalls;   // Assistant: calls requested in this message
    QString toolCallId;            // Tool: the call this message answers
};

// What answers for a profile.
namespace BackendKind {
// An OpenAI-compatible Chat Completions server (cloud with a key, or local).
inline constexpr QLatin1StringView OpenAiChat{"openai-chat"};
// Claude Code (claude.exe) with the user's own Claude subscription; no key.
inline constexpr QLatin1StringView ClaudeCli{"claude-cli"};
// OpenAI Codex CLI with the user's own ChatGPT account; no key.
inline constexpr QLatin1StringView CodexCli{"codex-cli"};
} // namespace BackendKind

// A connection the user configured. The API key is never part of it: it lives
// in the credential store under `id`.
struct BackendProfile
{
    QString id;                 // UUID
    QString name;               // shown to the user
    QString kind = QStringLiteral("openai-chat");
    QString baseUrl;            // e.g. https://api.openai.com/v1 or http://127.0.0.1:1234/v1
    QString model;              // empty for a command line agent: its own default
    int timeoutSeconds = 120;
    int maximumToolRounds = 8;  // model exchanges per user message (agents: steps)
    QString executablePath;     // command line agents: the program; empty finds the installed one
    QString effort;             // Codex: model_reasoning_effort (low .. xhigh); empty for its default
};

inline bool IsCommandLineAgent(const BackendProfile& profile)
{
    return profile.kind == BackendKind::ClaudeCli || profile.kind == BackendKind::CodexCli;
}

} // namespace assistant

Q_DECLARE_METATYPE(assistant::ChatMessage)
Q_DECLARE_METATYPE(assistant::ToolCall)
