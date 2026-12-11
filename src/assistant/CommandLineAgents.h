#pragma once

#include "assistant/AssistantBackend.h"

#include <QProcessEnvironment>
#include <QSet>
#include <QStringList>

#include <optional>

class QProcess;

namespace assistant {

class McpToolServer;

// One line of an agent's JSON output, as the chat shows it.
struct AgentEvent
{
    enum class Kind { Started, Text, Status, Finished };
    Kind kind = Kind::Text;
    QString text;               // Text: the next piece of the answer; Finished: the error, if any
    bool error = false;         // Finished: the turn failed
    QStringList failedServers;  // Started: MCP servers that did not connect, as "name (status)"
};

// The lines of "claude -p --output-format stream-json --include-partial-messages":
// text arrives as deltas; a message whose deltas were seen is not repeated when
// its complete form follows; texts of consecutive messages are separated by a
// blank line; "result" ends the turn.
class ClaudeStreamParser
{
public:
    QVector<AgentEvent> parse(const QByteArray& line);
    QString sessionId() const { return sessionId_; }

private:
    void enterMessage(const QString& id);
    void addText(QString text, QVector<AgentEvent>* events);

    QSet<QString> streamed_;
    QString current_;
    QString sessionId_;
    bool anyText_ = false;
    bool separatorNeeded_ = false;
};

// The lines of "codex exec --json": thread.started (the thread to resume),
// item.started / item.completed (tool calls, agent messages), turn.completed or
// turn.failed. Error items before the turn starts are configuration warnings.
class CodexStreamParser
{
public:
    QVector<AgentEvent> parse(const QByteArray& line);
    QString threadId() const { return threadId_; }
    bool finished() const { return finished_; }
    // Why the turn failed; empty while it has not.
    QString error() const { return error_; }
    // The last error event: explains a run that ends without completing its turn.
    QString lastError() const { return lastError_; }

private:
    QString threadId_;
    QString error_;
    QString lastError_;
    bool finished_ = false;
    bool turnStarted_ = false;
    bool anyText_ = false;
};

// What the command line agents share: the MCP server with the session's tools,
// the folder they run in, and the conversation the agent has already seen, so a
// conversation that changed under it (history, another connection) starts anew
// with the earlier messages as context.
class CommandLineAgentBackend : public AssistantBackend
{
    Q_OBJECT

public:
    ~CommandLineAgentBackend() override;

    bool isBusy() const override { return busy_; }
    void completeToolCall(const QString& ticket, const ToolResult& result) override;
    // Exposed for tests.
    McpToolServer* toolServer() const { return mcp_; }
    int processesStarted() const { return processesStarted_; }

    // The earlier user and assistant texts as context before the new message.
    static QString withEarlierMessages(const QVector<ChatMessage>& earlier, const QString& userText);

protected:
    struct Exchange
    {
        QString systemPrompt;
        QString userText;
        QVector<ChatMessage> earlier;   // before the new user message, without the system prompt
    };

    CommandLineAgentBackend(BackendProfile profile, QObject* parent);

    static Exchange split(const QVector<ChatMessage>& conversation);
    // True when `earlier` is exactly what the agent's own conversation holds.
    bool continues(const QVector<ChatMessage>& earlier) const;
    void remember(const Exchange& exchange, const QString& reply);
    void forget() { seen_.clear(); }
    bool prepareTools(const QVector<ToolSpec>& tools, QString* error);
    // `failed` after the event loop turns, unless cancelled in between.
    void failLater(const QString& error);
    // An empty folder of our own: the agents would otherwise read the project
    // instructions (CLAUDE.md, AGENTS.md) of the current directory.
    static QString workFolder(const QString& name, QString* error);
    // The user's environment without the variables that make an agent believe
    // it runs inside another Claude Code session, or bill an API key.
    static QProcessEnvironment environment();
    // What the agent gets for this message: with the earlier messages when it
    // starts anew, with updated instructions when the window's prompt changed.
    QString messageFor(const Exchange& exchange, bool fresh);
    // Ends the process with the processes it started; nothing else.
    static void endProcess(QProcess* process);
    // Complete lines from `buffer` (the rest stays); false when a line is too long.
    static bool takeLines(QByteArray* buffer, QList<QByteArray>* lines);
    static QString tail(const QString& text);

    BackendProfile profile_;
    McpToolServer* mcp_ = nullptr;
    bool busy_ = false;
    quint64 generation_ = 0;
    int processesStarted_ = 0;

private:
    QVector<QPair<int, QString>> seen_;
    QString agentPrompt_;   // the instructions the agent's conversation has
};

// Claude Code with the user's own subscription. One "claude -p" process serves
// the conversation: each message goes in as a stream-json line, the answer comes
// back as stream-json, and the process waits for the next message. Claude Code's
// own tools (files, shell, web) are off, the user's Claude settings and hooks
// are not loaded, and the only tools are ours through the MCP server. When the
// process ends (stopped, crashed) the next message resumes the conversation.
class ClaudeCliBackend final : public CommandLineAgentBackend
{
    Q_OBJECT

public:
    explicit ClaudeCliBackend(BackendProfile profile, QObject* parent = nullptr);
    ~ClaudeCliBackend() override;

    void request(const QVector<ChatMessage>& conversation, const QVector<ToolSpec>& tools) override;
    void cancel() override;

    // claude.exe: the configured path (a claude.cmd is followed to the program
    // it starts), else the one the npm launcher starts, else ~/.local/bin, else PATH.
    static QString findExecutable(const QString& configured);
    // The arguments of a process (exposed for tests).
    QStringList arguments(const QString& mcpConfig, const QString& promptFile, const QString& resume) const;
    // One user message as a stream-json input line.
    static QByteArray userLine(const QString& text);

private:
    bool startProcess(QString* error);
    void stopProcess();
    void readOutput();
    void ended(int exitCode, bool failedToStart);
    void deliver(const AgentEvent& event);
    void removeFiles();

    QProcess* process_ = nullptr;
    QStringList files_;
    QString sessionId_;
    bool resumed_ = false;
    ClaudeStreamParser parser_;
    QByteArray stdout_;
    QByteArray stderr_;
    Exchange exchange_;
    QString sentText_;
    QString reply_;
    int linesSeen_ = 0;
    int attempt_ = 0;
};

// OpenAI Codex CLI with the user's own ChatGPT account. Each message runs
// "codex exec --json" (the first) or "codex exec resume <thread> --json" (the
// next), with the message on standard input. The user's Codex configuration is
// not loaded; our MCP server is its only extra tool source; its sandbox is read-only.
class CodexCliBackend final : public CommandLineAgentBackend
{
    Q_OBJECT

public:
    struct Launcher
    {
        QString program;
        QStringList prefix;   // node: the codex.js script
    };

    explicit CodexCliBackend(BackendProfile profile, QObject* parent = nullptr);
    ~CodexCliBackend() override;

    void request(const QVector<ChatMessage>& conversation, const QVector<ToolSpec>& tools) override;
    void cancel() override;

    // node with codex.js (as the npm launcher runs it), or a codex.exe / codex.js given in the profile.
    static std::optional<Launcher> findLauncher(const QString& configured);
    // The arguments after the launcher's own (exposed for tests).
    QStringList arguments(const QString& thread) const;

private:
    void stopProcess();
    void readOutput();
    void ended(int exitCode, bool failedToStart);

    QProcess* process_ = nullptr;
    QString threadId_;
    CodexStreamParser parser_;
    QByteArray stdout_;
    QByteArray stderr_;
    Exchange exchange_;
    QString reply_;
};

} // namespace assistant
