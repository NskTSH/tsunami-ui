#include "assistant/CommandLineAgents.h"

#include "assistant/McpToolServer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

namespace assistant {
namespace {

constexpr qsizetype MaximumLineBytes = 64 * 1024 * 1024;
constexpr qsizetype MaximumErrorBytes = 4000;
constexpr qsizetype MaximumEarlierCharacters = 60000;
constexpr auto ServerName = "tsunami";
constexpr auto TokenVariable = "TSUNAMI_ASSISTANT_MCP_TOKEN";

QString Unquoted(const QString& path)
{
    QString result = path.trimmed();
    if (result.size() >= 2 && result.startsWith(QLatin1Char('"')) && result.endsWith(QLatin1Char('"')))
        result = result.mid(1, result.size() - 2).trimmed();
    return result;
}

QStringList PathFolders()
{
    QStringList folders;
    for (const QString& folder : qEnvironmentVariable("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
        const QString clean = Unquoted(folder);
        if (!clean.isEmpty())
            folders.append(clean);
    }
    return folders;
}

QString ExistingFile(const QString& path)
{
    return !path.isEmpty() && QFileInfo(path).isFile() ? QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath())
                                                       : QString();
}

QString NpmFolder()
{
    const QString appData = qEnvironmentVariable("APPDATA");
    return appData.isEmpty() ? QString() : QDir(appData).filePath(QStringLiteral("npm"));
}

void AppendLimited(QByteArray* buffer, const QByteArray& bytes)
{
    *buffer += bytes;
    if (buffer->size() > MaximumErrorBytes)
        buffer->remove(0, buffer->size() - MaximumErrorBytes);
}

QVector<QPair<int, QString>> Texts(const QVector<ChatMessage>& messages)
{
    QVector<QPair<int, QString>> texts;
    for (const ChatMessage& message : messages)
        if ((message.role == ChatMessage::Role::User || message.role == ChatMessage::Role::Assistant)
            && !message.text.trimmed().isEmpty())
            texts.append({int(message.role), message.text});
    return texts;
}

} // namespace

// ---------------------------------------------------------------------------
// ClaudeStreamParser

QVector<AgentEvent> ClaudeStreamParser::parse(const QByteArray& line)
{
    QVector<AgentEvent> events;
    const QJsonDocument document = QJsonDocument::fromJson(line);
    if (!document.isObject())
        return events;   // not ours to show (a warning printed as plain text)
    const QJsonObject item = document.object();
    if (const QString session = item.value(QStringLiteral("session_id")).toString(); !session.isEmpty())
        sessionId_ = session;

    const QString type = item.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("system")) {
        const QString subtype = item.value(QStringLiteral("subtype")).toString();
        if (subtype == QLatin1String("init")) {
            AgentEvent started;
            started.kind = AgentEvent::Kind::Started;
            for (const QJsonValue& server : item.value(QStringLiteral("mcp_servers")).toArray()) {
                const QString status = server.toObject().value(QStringLiteral("status")).toString();
                if (status != QLatin1String("connected"))
                    started.failedServers.append(QStringLiteral("%1 (%2)").arg(
                        server.toObject().value(QStringLiteral("name")).toString(), status));
            }
            events.append(started);
        } else if (subtype == QLatin1String("api_retry")) {
            events.append({AgentEvent::Kind::Status, QObject::tr("Retrying the request to Claude..."), false, {}});
        }
    } else if (type == QLatin1String("stream_event")) {
        const QJsonObject event = item.value(QStringLiteral("event")).toObject();
        const QString eventType = event.value(QStringLiteral("type")).toString();
        if (eventType == QLatin1String("message_start")) {
            enterMessage(event.value(QStringLiteral("message")).toObject().value(QStringLiteral("id")).toString());
        } else if (eventType == QLatin1String("content_block_delta")) {
            const QJsonObject delta = event.value(QStringLiteral("delta")).toObject();
            if (delta.value(QStringLiteral("type")).toString() == QLatin1String("text_delta")) {
                if (!current_.isEmpty())
                    streamed_.insert(current_);
                addText(delta.value(QStringLiteral("text")).toString(), &events);
            }
        }
    } else if (type == QLatin1String("assistant")) {
        const QJsonObject message = item.value(QStringLiteral("message")).toObject();
        const QString id = message.value(QStringLiteral("id")).toString();
        enterMessage(id);
        if (id.isEmpty() || !streamed_.contains(id)) {
            for (const QJsonValue& block : message.value(QStringLiteral("content")).toArray())
                if (block.toObject().value(QStringLiteral("type")).toString() == QLatin1String("text"))
                    addText(block.toObject().value(QStringLiteral("text")).toString(), &events);
        }
    } else if (type == QLatin1String("result")) {
        const QString subtype = item.value(QStringLiteral("subtype")).toString();
        const bool error = item.value(QStringLiteral("is_error")).toBool() || subtype.startsWith(QLatin1String("error"));
        QString text = item.value(QStringLiteral("result")).toString();
        if (error) {
            if (text.trimmed().isEmpty()) {
                QStringList errors;
                for (const QJsonValue& value : item.value(QStringLiteral("errors")).toArray())
                    errors.append(value.isString() ? value.toString()
                                                   : QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact)));
                text = errors.join(QStringLiteral("; "));
            }
            if (text.trimmed().isEmpty())
                text = subtype == QLatin1String("error_max_turns")
                    ? QObject::tr("Claude took too many steps and stopped; ask it to continue if needed.")
                    : QObject::tr("Claude ended with an error (%1).").arg(subtype);
        } else if (!anyText_ && !text.isEmpty()) {
            // Nothing was streamed: the result is the whole answer.
            addText(text, &events);
        }
        events.append({AgentEvent::Kind::Finished, error ? text : QString(), error, {}});
    }
    return events;
}

void ClaudeStreamParser::enterMessage(const QString& id)
{
    if (id.isEmpty() || id == current_)
        return;
    current_ = id;
    separatorNeeded_ = anyText_;
}

void ClaudeStreamParser::addText(QString text, QVector<AgentEvent>* events)
{
    if (text.isEmpty())
        return;
    if (separatorNeeded_) {
        while (text.startsWith(QLatin1Char('\n')))
            text.remove(0, 1);
        text.prepend(QStringLiteral("\n\n"));
        separatorNeeded_ = false;
    }
    anyText_ = true;
    events->append({AgentEvent::Kind::Text, text, false, {}});
}

// ---------------------------------------------------------------------------
// CodexStreamParser

QVector<AgentEvent> CodexStreamParser::parse(const QByteArray& line)
{
    QVector<AgentEvent> events;
    const QJsonDocument document = QJsonDocument::fromJson(line);
    if (!document.isObject())
        return events;
    const QJsonObject item = document.object();
    const QString type = item.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("thread.started")) {
        if (const QString thread = item.value(QStringLiteral("thread_id")).toString(); !thread.isEmpty())
            threadId_ = thread;
    } else if (type == QLatin1String("turn.started")) {
        turnStarted_ = true;
        events.append({AgentEvent::Kind::Status, QObject::tr("Codex is thinking..."), false, {}});
    } else if (type == QLatin1String("item.started")) {
        const QJsonObject started = item.value(QStringLiteral("item")).toObject();
        if (started.value(QStringLiteral("type")).toString() == QLatin1String("mcp_tool_call"))
            events.append({AgentEvent::Kind::Status,
                           QObject::tr("Codex calls %1...").arg(started.value(QStringLiteral("tool")).toString()), false, {}});
    } else if (type == QLatin1String("item.completed")) {
        const QJsonObject completed = item.value(QStringLiteral("item")).toObject();
        const QString kind = completed.value(QStringLiteral("type")).toString();
        if (kind == QLatin1String("agent_message")) {
            const QString text = completed.value(QStringLiteral("text")).toString();
            if (!text.isEmpty()) {
                events.append({AgentEvent::Kind::Text, anyText_ ? QStringLiteral("\n\n") + text : text, false, {}});
                anyText_ = true;
            }
        } else if (kind == QLatin1String("error") && turnStarted_) {
            events.append({AgentEvent::Kind::Status, completed.value(QStringLiteral("message")).toString(), false, {}});
        }
    } else if (type == QLatin1String("turn.completed")) {
        finished_ = true;
        events.append({AgentEvent::Kind::Finished, {}, false, {}});
    } else if (type == QLatin1String("turn.failed")) {
        finished_ = true;
        error_ = item.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
        if (error_.isEmpty())
            error_ = QObject::tr("the turn ended with an error");
        events.append({AgentEvent::Kind::Finished, error_, true, {}});
    } else if (type == QLatin1String("error")) {
        // Also transient ones ("Reconnecting... 1/5"): an error only if the turn never completes.
        if (const QString message = item.value(QStringLiteral("message")).toString(); !message.isEmpty())
            lastError_ = message;
        events.append({AgentEvent::Kind::Status, lastError_, false, {}});
    }
    return events;
}

// ---------------------------------------------------------------------------
// CommandLineAgentBackend

CommandLineAgentBackend::CommandLineAgentBackend(BackendProfile profile, QObject* parent)
    : AssistantBackend(parent), profile_(std::move(profile)), mcp_(new McpToolServer(QString::fromLatin1(ServerName), this))
{
    connect(mcp_, &McpToolServer::toolCallRequested, this, [this](const QString& ticket, const ToolCall& call) {
        if (busy_)
            emit toolCallRequested(ticket, call);
        else
            mcp_->complete(ticket, {call.id, false, tr("No answer is in progress.")});
    });
    connect(mcp_, &McpToolServer::toolCallCancelled, this, &AssistantBackend::toolCallCancelled);
}

CommandLineAgentBackend::~CommandLineAgentBackend() = default;

void CommandLineAgentBackend::completeToolCall(const QString& ticket, const ToolResult& result)
{
    mcp_->complete(ticket, result);
}

QString CommandLineAgentBackend::withEarlierMessages(const QVector<ChatMessage>& earlier, const QString& userText)
{
    QStringList parts;
    for (const auto& [role, text] : Texts(earlier))
        parts.append((role == int(ChatMessage::Role::User) ? QStringLiteral("User: ") : QStringLiteral("Assistant: ")) + text);
    if (parts.isEmpty())
        return userText;
    QString history = parts.join(QStringLiteral("\n\n"));
    if (history.size() > MaximumEarlierCharacters)
        history = QStringLiteral("...") + history.right(MaximumEarlierCharacters);
    return QStringLiteral("Earlier messages of this conversation, for context:\n\n%1\n\n(End of the earlier messages.)\n\n%2")
        .arg(history, userText);
}

CommandLineAgentBackend::Exchange CommandLineAgentBackend::split(const QVector<ChatMessage>& conversation)
{
    Exchange exchange;
    qsizetype last = -1;
    for (qsizetype i = 0; i < conversation.size(); ++i) {
        const ChatMessage& message = conversation.at(i);
        if (message.role == ChatMessage::Role::System && exchange.systemPrompt.isEmpty())
            exchange.systemPrompt = message.text;
        else if (message.role == ChatMessage::Role::User)
            last = i;
    }
    for (qsizetype i = 0; i < conversation.size(); ++i) {
        const ChatMessage& message = conversation.at(i);
        if (message.role == ChatMessage::Role::System)
            continue;
        if (i == last)
            exchange.userText = message.text;
        else if (i < last)
            exchange.earlier.append(message);
    }
    return exchange;
}

bool CommandLineAgentBackend::continues(const QVector<ChatMessage>& earlier) const
{
    return Texts(earlier) == seen_;
}

void CommandLineAgentBackend::remember(const Exchange& exchange, const QString& reply)
{
    seen_ = Texts(exchange.earlier);
    if (!exchange.userText.trimmed().isEmpty())
        seen_.append({int(ChatMessage::Role::User), exchange.userText});
    if (!reply.trimmed().isEmpty())
        seen_.append({int(ChatMessage::Role::Assistant), reply});
}

bool CommandLineAgentBackend::prepareTools(const QVector<ToolSpec>& tools, QString* error)
{
    if (!mcp_->start(error))
        return false;
    mcp_->setTools(tools);
    return true;
}

void CommandLineAgentBackend::failLater(const QString& error)
{
    QTimer::singleShot(0, this, [this, generation = generation_, error] {
        if (generation != generation_ || !busy_)
            return;
        busy_ = false;
        emit failed(error);
    });
}

QString CommandLineAgentBackend::workFolder(const QString& name, QString* error)
{
    QString root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (root.isEmpty())
        root = QDir(QDir::tempPath()).filePath(QStringLiteral("TsunamiSimUI"));
    const QString folder = QDir(root).filePath(QStringLiteral("assistant/") + name);
    if (QDir().mkpath(folder))
        return folder;
    if (error)
        *error = tr("The assistant's working folder cannot be created: %1").arg(QDir::toNativeSeparators(folder));
    return {};
}

QProcessEnvironment CommandLineAgentBackend::environment()
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    // A Claude Code started from inside another Claude Code session refuses to run.
    // API keys would make the agent bill the API instead of the subscription the profile names.
    for (const char* name : {"CLAUDECODE", "CLAUDE_CODE_ENTRYPOINT", "CLAUDE_CODE_SSE_PORT", "ANTHROPIC_API_KEY",
                             "ANTHROPIC_AUTH_TOKEN", "CODEX_API_KEY", "OPENAI_API_KEY"})
        environment.remove(QString::fromLatin1(name));
    return environment;
}

QString CommandLineAgentBackend::messageFor(const Exchange& exchange, bool fresh)
{
    if (fresh) {
        agentPrompt_ = exchange.systemPrompt;
        return withEarlierMessages(exchange.earlier, exchange.userText);
    }
    if (exchange.systemPrompt == agentPrompt_)
        return exchange.userText;
    // The window changed (a folder attached, the project renamed): a resumed
    // agent keeps its first instructions, so the new ones come with the message.
    agentPrompt_ = exchange.systemPrompt;
    return QStringLiteral("Updated instructions for this conversation (they replace the earlier ones):\n%1\n\nUser message:\n%2")
        .arg(exchange.systemPrompt, exchange.userText);
}

void CommandLineAgentBackend::endProcess(QProcess* process)
{
    if (!process)
        return;
#ifdef Q_OS_WIN
    if (process->state() != QProcess::NotRunning && process->processId() > 0) {
        const QString systemRoot = qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows"));
        QProcess taskkill;
        taskkill.start(QDir(systemRoot).filePath(QStringLiteral("System32/taskkill.exe")),
                       {QStringLiteral("/PID"), QString::number(process->processId()), QStringLiteral("/T"), QStringLiteral("/F")});
        taskkill.waitForFinished(5000);
    }
#endif
    if (process->state() != QProcess::NotRunning) {
        process->kill();
        process->waitForFinished(3000);
    }
}

bool CommandLineAgentBackend::takeLines(QByteArray* buffer, QList<QByteArray>* lines)
{
    qsizetype start = 0;
    qsizetype newline = 0;
    while ((newline = buffer->indexOf('\n', start)) >= 0) {
        const QByteArray line = buffer->mid(start, newline - start).trimmed();
        if (!line.isEmpty())
            lines->append(line);
        start = newline + 1;
    }
    buffer->remove(0, start);
    return buffer->size() <= MaximumLineBytes;
}

QString CommandLineAgentBackend::tail(const QString& text)
{
    return text.size() <= 800 ? text : QStringLiteral("...") + text.right(800);
}

// ---------------------------------------------------------------------------
// ClaudeCliBackend

ClaudeCliBackend::ClaudeCliBackend(BackendProfile profile, QObject* parent)
    : CommandLineAgentBackend(std::move(profile), parent)
{
}

ClaudeCliBackend::~ClaudeCliBackend()
{
    stopProcess();
}

QString ClaudeCliBackend::findExecutable(const QString& configured)
{
    const auto behindLauncher = [](const QString& launcher) {
        if (!QFileInfo(launcher).isFile())
            return QString();
        return ExistingFile(QFileInfo(launcher).dir().filePath(
            QStringLiteral("node_modules/@anthropic-ai/claude-code/bin/claude.exe")));
    };

    const QString path = Unquoted(configured);
    if (!path.isEmpty()) {
        if (path.endsWith(QLatin1String(".cmd"), Qt::CaseInsensitive))
            if (const QString native = behindLauncher(path); !native.isEmpty())
                return native;
        return ExistingFile(path);
    }

    QStringList folders;
    if (const QString npm = NpmFolder(); !npm.isEmpty())
        folders.append(npm);
    folders.append(PathFolders());
    for (const QString& folder : std::as_const(folders))
        if (const QString native = behindLauncher(QDir(folder).filePath(QStringLiteral("claude.cmd"))); !native.isEmpty())
            return native;
    if (const QString standalone = ExistingFile(QDir::home().filePath(QStringLiteral(".local/bin/claude.exe")));
        !standalone.isEmpty())
        return standalone;
    for (const QString& folder : std::as_const(folders))
        if (const QString candidate = ExistingFile(QDir(folder).filePath(QStringLiteral("claude.exe"))); !candidate.isEmpty())
            return candidate;
    return {};
}

QStringList ClaudeCliBackend::arguments(const QString& mcpConfig, const QString& promptFile, const QString& resume) const
{
    QStringList arguments{
        QStringLiteral("-p"),
        QStringLiteral("--input-format"), QStringLiteral("stream-json"),
        QStringLiteral("--output-format"), QStringLiteral("stream-json"),
        QStringLiteral("--verbose"),
        QStringLiteral("--include-partial-messages"),
        // No built-in tools, no user/project settings or hooks, no MCP servers but ours.
        QStringLiteral("--tools"), QString(),
        QStringLiteral("--restricted"),
        QStringLiteral("--strict-mcp-config"),
        QStringLiteral("--mcp-config"), mcpConfig,
        QStringLiteral("--allowedTools"), QStringLiteral("mcp__") + mcp_->name(),
        QStringLiteral("--permission-mode"), QStringLiteral("dontAsk"),
        QStringLiteral("--system-prompt-file"), promptFile,
        QStringLiteral("--max-turns"), QString::number(std::max(1, profile_.maximumToolRounds)),
    };
    if (!profile_.model.trimmed().isEmpty())
        arguments << QStringLiteral("--model") << profile_.model.trimmed();
    if (!resume.isEmpty())
        arguments << QStringLiteral("--resume") << resume;
    return arguments;
}

QByteArray ClaudeCliBackend::userLine(const QString& text)
{
    const QJsonObject message{
        {QStringLiteral("type"), QStringLiteral("user")},
        {QStringLiteral("message"), QJsonObject{
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                               {QStringLiteral("text"), text}}}}}}};
    return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}

void ClaudeCliBackend::request(const QVector<ChatMessage>& conversation, const QVector<ToolSpec>& tools)
{
    busy_ = true;
    ++generation_;
    QString error;
    if (!prepareTools(tools, &error)) {
        failLater(error);
        return;
    }

    exchange_ = split(conversation);
    if (!continues(exchange_.earlier)) {
        // Another conversation (history, a cleared one): Claude starts anew with it as context.
        stopProcess();
        sessionId_.clear();
    }
    sentText_ = messageFor(exchange_, !process_ && sessionId_.isEmpty());
    parser_ = {};
    reply_.clear();
    linesSeen_ = 0;
    attempt_ = 0;
    const quint64 generation = generation_;
    if (!process_ && !startProcess(&error)) {
        failLater(error);
        return;
    }
    if (generation != generation_ || !process_)
        return;   // stopped or failed while starting
    process_->write(userLine(sentText_));
    emit statusChanged(tr("Claude is thinking..."));
}

void ClaudeCliBackend::cancel()
{
    if (!busy_)
        return;
    busy_ = false;
    ++generation_;
    mcp_->cancelAll();
    // The conversation of a stopped answer is uncertain: the next message starts anew with it as context.
    stopProcess();
    sessionId_.clear();
    forget();
}

bool ClaudeCliBackend::startProcess(QString* error)
{
    const QString program = findExecutable(profile_.executablePath);
    if (program.isEmpty()) {
        *error = profile_.executablePath.trimmed().isEmpty()
            ? tr("Claude Code is not installed. Install it (npm install -g @anthropic-ai/claude-code), run claude "
                 "once to sign in with your Claude account, or give the path to claude.exe in the connection.")
            : tr("Claude Code was not found at %1.").arg(profile_.executablePath);
        return false;
    }
    const QString folder = workFolder(QStringLiteral("claude"), error);
    if (folder.isEmpty())
        return false;

    const QString stamp = QUuid::createUuid().toString(QUuid::Id128);
    const QString config = QDir(folder).filePath(QStringLiteral("mcp-%1.json").arg(stamp));
    const QString prompt = QDir(folder).filePath(QStringLiteral("prompt-%1.txt").arg(stamp));
    for (const auto& [path, bytes] : {std::pair{config, mcp_->clientConfigJson()}, std::pair{prompt, exchange_.systemPrompt.toUtf8()}}) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(bytes) != bytes.size()) {
            *error = tr("The assistant cannot write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
            QFile::remove(config);
            QFile::remove(prompt);
            return false;
        }
    }
    files_ = {config, prompt};

    resumed_ = !sessionId_.isEmpty();
    stdout_.clear();
    stderr_.clear();
    auto* process = new QProcess(this);
    process_ = process;
    process->setProgram(program);
    process->setArguments(arguments(config, prompt, sessionId_));
    process->setWorkingDirectory(folder);
    QProcessEnvironment environment = CommandLineAgentBackend::environment();
    // A tool call waits for the user (an approval card) as long as they need;
    // Claude Code would otherwise give up after its default time and call again.
    environment.insert(QStringLiteral("MCP_TOOL_TIMEOUT"), QStringLiteral("86400000"));
    process->setProcessEnvironment(environment);
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        if (process == process_)
            readOutput();
    });
    connect(process, &QProcess::readyReadStandardError, this, [this, process] {
        if (process == process_)
            AppendLimited(&stderr_, process->readAllStandardError());
    });
    connect(process, &QProcess::finished, this, [this, process](int exitCode) {
        if (process == process_)
            ended(exitCode, false);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError failure) {
        if (process != process_)
            return;
        if (failure == QProcess::FailedToStart) {
            ended(-1, true);
        } else if (failure == QProcess::WriteError && busy_) {
            // Claude stopped reading its messages without ending.
            busy_ = false;
            stopProcess();
            sessionId_.clear();
            forget();
            emit failed(tr("Claude stopped reading messages."));
        }
    });
    ++processesStarted_;
    process->start();
    if (process_ != process)
        return false;   // reported by ended()
    emit statusChanged(tr("Starting Claude..."));
    return true;
}

void ClaudeCliBackend::stopProcess()
{
    QProcess* process = std::exchange(process_, nullptr);
    if (process) {
        process->disconnect(this);
        endProcess(process);
        // May run inside one of the process's own signals.
        process->deleteLater();
    }
    removeFiles();
    stdout_.clear();
    stderr_.clear();
}

void ClaudeCliBackend::removeFiles()
{
    for (const QString& file : std::as_const(files_))
        QFile::remove(file);
    files_.clear();
}

void ClaudeCliBackend::readOutput()
{
    stdout_ += process_->readAllStandardOutput();
    QList<QByteArray> lines;
    const bool fits = takeLines(&stdout_, &lines);
    for (const QByteArray& line : std::as_const(lines)) {
        if (!busy_)
            continue;   // between answers, or after a stop
        ++linesSeen_;
        const quint64 generation = generation_;
        for (const AgentEvent& event : parser_.parse(line)) {
            deliver(event);
            if (generation != generation_ || !busy_)
                break;
        }
        if (!parser_.sessionId().isEmpty())
            sessionId_ = parser_.sessionId();
    }
    if (!fits && busy_) {
        busy_ = false;
        stopProcess();
        sessionId_.clear();
        forget();
        emit failed(tr("Claude printed a line too long to read."));
    }
}

void ClaudeCliBackend::deliver(const AgentEvent& event)
{
    switch (event.kind) {
    case AgentEvent::Kind::Started:
        if (!event.failedServers.isEmpty())
            emit statusChanged(tr("The application's tools did not connect: %1").arg(event.failedServers.join(QStringLiteral(", "))));
        break;
    case AgentEvent::Kind::Text:
        reply_ += event.text;
        emit textDelta(event.text);
        break;
    case AgentEvent::Kind::Status:
        emit statusChanged(event.text);
        break;
    case AgentEvent::Kind::Finished:
        busy_ = false;
        // Claude keeps the message and what it answered in its conversation either way.
        remember(exchange_, reply_);
        if (event.error)
            emit failed(tr("Claude: %1").arg(event.text));
        else
            emit finished({ChatMessage::Role::Assistant, reply_, {}, {}});
        break;
    }
}

void ClaudeCliBackend::ended(int exitCode, bool failedToStart)
{
    if (!failedToStart && process_)
        readOutput();
    QProcess* process = std::exchange(process_, nullptr);
    const QString errors = failedToStart && process ? process->errorString() : QString::fromUtf8(stderr_).trimmed();
    if (process) {
        process->disconnect(this);
        process->deleteLater();
    }
    removeFiles();
    stdout_.clear();
    stderr_.clear();
    if (!busy_)
        return;   // ended between messages: the next one resumes the conversation

    if (failedToStart) {
        busy_ = false;
        emit failed(tr("Claude Code could not start: %1").arg(errors));
        return;
    }
    if (linesSeen_ == 0 && attempt_ == 0) {
        // Ended before it answered anything: once more, a new conversation if the old one is gone.
        attempt_ = 1;
        if (resumed_ && errors.contains(QLatin1String("No conversation found"), Qt::CaseInsensitive)) {
            sessionId_.clear();
            sentText_ = messageFor(exchange_, true);
        }
        const quint64 generation = generation_;
        QString error;
        if (startProcess(&error)) {
            if (generation == generation_ && process_)
                process_->write(userLine(sentText_));
            return;
        }
        // A program that failed to start has been reported by the nested ended().
        if (busy_) {
            busy_ = false;
            emit failed(error);
        }
        return;
    }
    busy_ = false;
    sessionId_.clear();
    forget();
    emit failed(tr("Claude ended without an answer (exit code %1)%2")
                    .arg(exitCode)
                    .arg(errors.isEmpty() ? QStringLiteral(".") : QStringLiteral(": ") + tail(errors)));
}

// ---------------------------------------------------------------------------
// CodexCliBackend

CodexCliBackend::CodexCliBackend(BackendProfile profile, QObject* parent)
    : CommandLineAgentBackend(std::move(profile), parent)
{
}

CodexCliBackend::~CodexCliBackend()
{
    stopProcess();
}

std::optional<CodexCliBackend::Launcher> CodexCliBackend::findLauncher(const QString& configured)
{
    const auto behindLauncher = [](const QString& launcher) {
        return ExistingFile(QFileInfo(launcher).dir().filePath(QStringLiteral("node_modules/@openai/codex/bin/codex.js")));
    };

    QString script;
    const QString path = Unquoted(configured);
    if (!path.isEmpty()) {
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (suffix == QLatin1String("exe")) {
            const QString program = ExistingFile(path);
            return program.isEmpty() ? std::nullopt : std::optional<Launcher>(Launcher{program, {}});
        }
        script = suffix == QLatin1String("js") ? ExistingFile(path) : behindLauncher(path);
    } else {
        QStringList folders;
        if (const QString npm = NpmFolder(); !npm.isEmpty())
            folders.append(npm);
        folders.append(PathFolders());
        for (const QString& folder : std::as_const(folders)) {
            const QString launcher = QDir(folder).filePath(QStringLiteral("codex.cmd"));
            if (QFileInfo(launcher).isFile() && !(script = behindLauncher(launcher)).isEmpty())
                break;
        }
    }
    if (script.isEmpty() && path.isEmpty()) {
        // The standalone installation: codex.exe on PATH.
        for (const QString& folder : PathFolders())
            if (const QString program = ExistingFile(QDir(folder).filePath(QStringLiteral("codex.exe"))); !program.isEmpty())
                return Launcher{program, {}};
    }
    if (script.isEmpty())
        return std::nullopt;

    QString node = ExistingFile(QDir(qEnvironmentVariable("ProgramFiles")).filePath(QStringLiteral("nodejs/node.exe")));
    for (const QString& folder : PathFolders()) {
        if (!node.isEmpty())
            break;
        node = ExistingFile(QDir(folder).filePath(QStringLiteral("node.exe")));
    }
    return node.isEmpty() ? std::nullopt : std::optional<Launcher>(Launcher{node, {script}});
}

QStringList CodexCliBackend::arguments(const QString& thread) const
{
    QStringList arguments{QStringLiteral("exec")};
    if (!thread.isEmpty())
        arguments << QStringLiteral("resume");
    const QString server = QStringLiteral("mcp_servers.") + mcp_->name();
    arguments << QStringLiteral("--json") << QStringLiteral("--skip-git-repo-check") << QStringLiteral("--ignore-user-config")
              // As configuration, not "-s": "exec resume" has no -s option.
              << QStringLiteral("-c") << QStringLiteral("sandbox_mode=\"read-only\"")
              << QStringLiteral("-c") << QStringLiteral("approval_policy=\"never\"")
              // Only our tools: no shell commands (they could read any file of the user),
              // no web search, and nothing of this process's environment for a command.
              << QStringLiteral("-c") << QStringLiteral("features.shell_tool=false")
              << QStringLiteral("-c") << QStringLiteral("features.unified_exec=false")
              << QStringLiteral("-c") << QStringLiteral("web_search=\"disabled\"")
              << QStringLiteral("-c") << QStringLiteral("shell_environment_policy.inherit=\"none\"")
              << QStringLiteral("-c") << QStringLiteral("%1.url=\"%2\"").arg(server, mcp_->url())
              << QStringLiteral("-c") << QStringLiteral("%1.bearer_token_env_var=\"%2\"").arg(server, QLatin1String(TokenVariable))
              // A call waits for the user's approval: Codex's 60 s per call would drop it.
              << QStringLiteral("-c") << QStringLiteral("%1.tool_timeout_sec=86400").arg(server)
              // The application asks the user before every change (its approval card); Codex
              // would otherwise refuse changing tools itself, as no one can approve them in exec.
              << QStringLiteral("-c") << QStringLiteral("%1.default_tools_approval_mode=\"approve\"").arg(server);
    if (!profile_.model.trimmed().isEmpty())
        arguments << QStringLiteral("-m") << profile_.model.trimmed();
    if (!profile_.effort.trimmed().isEmpty())
        arguments << QStringLiteral("-c") << QStringLiteral("model_reasoning_effort=\"%1\"").arg(profile_.effort.trimmed());
    if (!thread.isEmpty())
        arguments << thread;
    // The message comes on standard input.
    arguments << QStringLiteral("-");
    return arguments;
}

void CodexCliBackend::request(const QVector<ChatMessage>& conversation, const QVector<ToolSpec>& tools)
{
    busy_ = true;
    ++generation_;
    stopProcess();
    QString error;
    if (!prepareTools(tools, &error)) {
        failLater(error);
        return;
    }
    const auto launcher = findLauncher(profile_.executablePath);
    if (!launcher) {
        failLater(profile_.executablePath.trimmed().isEmpty()
                      ? tr("Codex CLI is not installed. Install it (npm install -g @openai/codex), sign in with "
                           "\"codex login\", or give its path in the connection.")
                      : tr("Codex CLI was not found at %1.").arg(profile_.executablePath));
        return;
    }
    const QString folder = workFolder(QStringLiteral("codex"), &error);
    if (folder.isEmpty()) {
        failLater(error);
        return;
    }

    exchange_ = split(conversation);
    if (!continues(exchange_.earlier))
        threadId_.clear();
    // Codex keeps its own system prompt; ours goes with the first message of a conversation.
    const bool fresh = threadId_.isEmpty();
    QString message = messageFor(exchange_, fresh);
    if (fresh && !exchange_.systemPrompt.isEmpty())
        message = QStringLiteral("Instructions for this conversation:\n%1\n\nUser message:\n%2").arg(exchange_.systemPrompt, message);

    parser_ = {};
    reply_.clear();
    const quint64 generation = generation_;
    emit statusChanged(fresh ? tr("Starting Codex...") : tr("Codex continues the conversation..."));
    if (generation != generation_)
        return;   // stopped meanwhile
    auto* process = new QProcess(this);
    process_ = process;
    process->setProgram(launcher->program);
    process->setArguments(launcher->prefix + arguments(threadId_));
    process->setWorkingDirectory(folder);
    QProcessEnvironment environment = CommandLineAgentBackend::environment();
    environment.insert(QString::fromLatin1(TokenVariable), mcp_->token());
    process->setProcessEnvironment(environment);
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        if (process == process_)
            readOutput();
    });
    connect(process, &QProcess::readyReadStandardError, this, [this, process] {
        if (process == process_)
            AppendLimited(&stderr_, process->readAllStandardError());
    });
    connect(process, &QProcess::finished, this, [this, process](int exitCode) {
        if (process == process_)
            ended(exitCode, false);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError failure) {
        if (process != process_)
            return;
        if (failure == QProcess::FailedToStart) {
            ended(-1, true);
        } else if (failure == QProcess::WriteError && busy_) {
            busy_ = false;
            stopProcess();
            threadId_.clear();
            forget();
            emit failed(tr("Codex did not read the message."));
        }
    });
    ++processesStarted_;
    process->start();
    if (process_ != process)
        return;   // failed to start; already reported
    process->write(message.toUtf8());
    process->closeWriteChannel();
}

void CodexCliBackend::cancel()
{
    if (!busy_)
        return;
    busy_ = false;
    ++generation_;
    mcp_->cancelAll();
    stopProcess();
    threadId_.clear();
    forget();
}

void CodexCliBackend::stopProcess()
{
    QProcess* process = std::exchange(process_, nullptr);
    if (process) {
        process->disconnect(this);
        endProcess(process);
        // May run inside one of the process's own signals.
        process->deleteLater();
    }
    stdout_.clear();
    stderr_.clear();
}

void CodexCliBackend::readOutput()
{
    stdout_ += process_->readAllStandardOutput();
    QList<QByteArray> lines;
    const bool fits = takeLines(&stdout_, &lines);
    for (const QByteArray& line : std::as_const(lines)) {
        for (const AgentEvent& event : parser_.parse(line)) {
            if (!busy_)
                return;
            if (event.kind == AgentEvent::Kind::Text) {
                reply_ += event.text;
                emit textDelta(event.text);
            } else if (event.kind == AgentEvent::Kind::Status && !event.text.isEmpty()) {
                emit statusChanged(event.text);
            }
        }
    }
    if (!fits && busy_) {
        busy_ = false;
        stopProcess();
        threadId_.clear();
        forget();
        emit failed(tr("Codex printed a line too long to read."));
    }
}

void CodexCliBackend::ended(int exitCode, bool failedToStart)
{
    if (!failedToStart && process_) {
        readOutput();
        stdout_ += '\n';   // a last line without a newline
        readOutput();
    }
    QProcess* process = std::exchange(process_, nullptr);
    const QString errors = failedToStart && process ? process->errorString() : QString::fromUtf8(stderr_).trimmed();
    if (process) {
        process->disconnect(this);
        process->deleteLater();
    }
    stdout_.clear();
    stderr_.clear();
    if (!busy_)
        return;
    busy_ = false;

    if (failedToStart) {
        emit failed(tr("Codex could not start: %1").arg(errors));
        return;
    }
    if (!parser_.threadId().isEmpty())
        threadId_ = parser_.threadId();
    if (!parser_.error().isEmpty()) {
        remember(exchange_, reply_);
        emit failed(tr("Codex: %1").arg(parser_.error()));
        return;
    }
    if (!parser_.finished()) {
        threadId_.clear();
        forget();
        const QString why = !parser_.lastError().isEmpty() ? parser_.lastError() : tail(errors);
        emit failed(tr("Codex ended without an answer (exit code %1)%2")
                        .arg(exitCode)
                        .arg(why.isEmpty() ? QStringLiteral(".") : QStringLiteral(": ") + why));
        return;
    }
    remember(exchange_, reply_);
    emit finished({ChatMessage::Role::Assistant, reply_, {}, {}});
}

} // namespace assistant
