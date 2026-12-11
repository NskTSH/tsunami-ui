// A stand-in for "claude -p" and "codex exec" in the assistant tests: it takes
// the same arguments, reads the message the same way, prints the same JSON
// lines, and calls the application's tools through its MCP server for real.
//
// A message line "use-tool <name> <json arguments>" calls that tool; anything
// else is echoed with what the agent was given (model, resume, prompt).
// "crash-now" ends the process without an answer.
#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <iostream>
#include <string>

namespace {

void Print(const QJsonObject& object)
{
    const QByteArray line = QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
    std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
    std::fflush(stdout);
}

QString Value(const QStringList& arguments, const QString& option)
{
    const qsizetype at = arguments.indexOf(option);
    return at >= 0 && at + 1 < arguments.size() ? arguments.at(at + 1) : QString();
}

struct Endpoint
{
    QString url;
    QByteArray authorization;
};

QJsonObject Post(const Endpoint& endpoint, const QJsonObject& message, int* status)
{
    QNetworkAccessManager network;
    QNetworkRequest request{QUrl(endpoint.url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    request.setRawHeader("Accept", "application/json, text/event-stream");
    request.setRawHeader("Authorization", endpoint.authorization);
    QNetworkReply* reply = network.post(request, QJsonDocument(message).toJson(QJsonDocument::Compact));
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    *status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QJsonObject answer = QJsonDocument::fromJson(reply->readAll()).object();
    reply->deleteLater();
    return answer;
}

// The MCP conversation of a real agent: initialize, initialized, tools/list,
// then the scripted calls. Returns what the tools answered.
QString CallTools(const Endpoint& endpoint, const QString& message, QStringList* called)
{
    int status = 0;
    int id = 0;
    const QJsonObject initialized = Post(endpoint, {{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "initialize"},
        {"params", QJsonObject{{"protocolVersion", "2025-06-18"}, {"capabilities", QJsonObject{}},
                               {"clientInfo", QJsonObject{{"name", "fake-agent"}, {"version", "1"}}}}}}, &status);
    if (status != 200 || initialized.value("result").toObject().value("protocolVersion").toString() != "2025-06-18")
        return QStringLiteral("initialize failed (HTTP %1)").arg(status);
    Post(endpoint, {{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}, &status);
    if (status != 202)
        return QStringLiteral("initialized notification got HTTP %1").arg(status);
    const QJsonObject listed = Post(endpoint, {{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/list"}}, &status);
    QStringList names;
    for (const QJsonValue& tool : listed.value("result").toObject().value("tools").toArray())
        names.append(tool.toObject().value("name").toString());

    QStringList results;
    for (const QString& line : message.split('\n')) {
        const QString trimmed = line.trimmed();
        if (!trimmed.startsWith(QLatin1String("use-tool ")))
            continue;
        const QString rest = trimmed.mid(9);
        const qsizetype space = rest.indexOf(' ');
        const QString name = space < 0 ? rest : rest.left(space);
        const QJsonObject arguments = space < 0 ? QJsonObject{} : QJsonDocument::fromJson(rest.mid(space + 1).toUtf8()).object();
        if (called)
            called->append(name);
        const QJsonObject answer = Post(endpoint, {{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"},
                                                   {"params", QJsonObject{{"name", name}, {"arguments", arguments}}}}, &status);
        const QJsonObject result = answer.value("result").toObject();
        if (!answer.value("error").isUndefined())
            results.append(QStringLiteral("%1 -> rpc error %2").arg(name).arg(answer.value("error").toObject().value("code").toInt()));
        else
            results.append(QStringLiteral("%1 -> %2%3").arg(name,
                result.value("content").toArray().at(0).toObject().value("text").toString(),
                result.value("isError").toBool() ? QStringLiteral(" (error)") : QString()));
    }
    return QStringLiteral("tools [%1]; %2").arg(names.join(','), results.join(QStringLiteral("; ")));
}

// A command is a line of its own; quoted earlier messages ("User: use-tool ...") are not.
bool HasLine(const QString& message, QLatin1StringView command)
{
    for (const QString& line : message.split('\n'))
        if (line.trimmed().startsWith(command))
            return true;
    return false;
}

int Claude(const QStringList& arguments)
{
    if (qEnvironmentVariableIsSet("CLAUDECODE")) {
        std::fputs("Claude Code cannot be launched inside another Claude Code session.\n", stderr);
        return 3;
    }
    // What the application must always ask for.
    const qsizetype tools = arguments.indexOf("--tools");
    if (tools < 0 || tools + 1 >= arguments.size() || !arguments.at(tools + 1).isEmpty()
        || !arguments.contains("--strict-mcp-config") || !arguments.contains("--restricted")
        || Value(arguments, "--permission-mode") != "dontAsk" || qEnvironmentVariable("MCP_TOOL_TIMEOUT").isEmpty()) {
        std::fputs("fake claude: unsafe arguments\n", stderr);
        return 4;
    }
    QFile config(Value(arguments, "--mcp-config"));
    QFile prompt(Value(arguments, "--system-prompt-file"));
    if (!config.open(QIODevice::ReadOnly) || !prompt.open(QIODevice::ReadOnly)) {
        std::fputs("fake claude: configuration files missing\n", stderr);
        return 5;
    }
    const QJsonObject server = QJsonDocument::fromJson(config.readAll()).object().value("mcpServers").toObject().value("tsunami").toObject();
    const Endpoint endpoint{server.value("url").toString(),
                            server.value("headers").toObject().value("Authorization").toString().toUtf8()};
    const QString systemPrompt = QString::fromUtf8(prompt.readAll());
    const QString resume = Value(arguments, "--resume");
    if (resume == QLatin1String("missing-session")) {
        std::fputs("No conversation found with session ID: missing-session\n", stderr);
        return 1;
    }
    const QString session = resume.isEmpty() ? QStringLiteral("fake-session-%1").arg(QCoreApplication::applicationPid()) : resume;

    int turn = 0;
    std::string raw;
    while (std::getline(std::cin, raw)) {
        const QJsonObject input = QJsonDocument::fromJson(QByteArray::fromStdString(raw)).object();
        const QString text = input.value("message").toObject().value("content").toArray().at(0).toObject().value("text").toString();
        if (text.trimmed() == QLatin1String("crash-now"))
            return 6;
        ++turn;
        Print({{"type", "system"}, {"subtype", "init"}, {"session_id", session},
               {"mcp_servers", QJsonArray{QJsonObject{{"name", "tsunami"}, {"status", "connected"}}}}});
        const QString reply = HasLine(text, QLatin1String("use-tool "))
            ? QStringLiteral("Tool results: %1").arg(CallTools(endpoint, text, nullptr))
            : QStringLiteral("Echo %1: %2 | model=%3 | resumed=%4 | prompt=%5")
                  .arg(turn).arg(text, Value(arguments, "--model"), resume.isEmpty() ? QStringLiteral("no") : QStringLiteral("yes"),
                                 systemPrompt.section('\n', 0, 0));
        const QString id = QStringLiteral("msg-%1").arg(turn);
        Print({{"type", "stream_event"}, {"event", QJsonObject{{"type", "message_start"}, {"message", QJsonObject{{"id", id}}}}}});
        const qsizetype half = reply.size() / 2;
        for (const QString& part : {reply.left(half), reply.mid(half)})
            Print({{"type", "stream_event"}, {"event", QJsonObject{{"type", "content_block_delta"},
                                                                   {"delta", QJsonObject{{"type", "text_delta"}, {"text", part}}}}}});
        Print({{"type", "assistant"}, {"message", QJsonObject{{"id", id},
            {"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", reply}}}}}}});
        Print({{"type", "result"}, {"subtype", "success"}, {"is_error", false}, {"result", reply}, {"session_id", session}});
    }
    return 0;
}

int Codex(const QStringList& arguments)
{
    if (!arguments.contains("--ignore-user-config") || !arguments.contains("sandbox_mode=\"read-only\"")
        || arguments.last() != QLatin1String("-")) {
        std::fputs("fake codex: unsafe arguments\n", stderr);
        return 4;
    }
    const bool resumed = arguments.value(1) == QLatin1String("resume");
    QString url;
    QString tokenVariable;
    QString effort;
    for (qsizetype i = 0; i + 1 < arguments.size(); ++i) {
        if (arguments.at(i) != QLatin1String("-c"))
            continue;
        const QString setting = arguments.at(i + 1);
        const QString value = setting.section('=', 1).remove('"');
        if (setting.startsWith(QLatin1String("mcp_servers.tsunami.url=")))
            url = value;
        else if (setting.startsWith(QLatin1String("mcp_servers.tsunami.bearer_token_env_var=")))
            tokenVariable = value;
        else if (setting.startsWith(QLatin1String("model_reasoning_effort=")))
            effort = value;
    }
    const Endpoint endpoint{url, "Bearer " + qgetenv(tokenVariable.toLatin1().constData())};
    const QString thread = resumed ? arguments.at(arguments.size() - 2) : QStringLiteral("fake-thread-%1").arg(QCoreApplication::applicationPid());

    std::string all;
    for (std::string line; std::getline(std::cin, line);)
        all += line + '\n';
    const QString message = QString::fromStdString(all).trimmed();

    Print({{"type", "thread.started"}, {"thread_id", thread}});
    Print({{"type", "turn.started"}});
    if (HasLine(message, QLatin1String("fail-turn"))) {
        Print({{"type", "turn.failed"}, {"error", QJsonObject{{"message", "usage limit reached"}}}});
        return 1;
    }
    QString reply;
    if (HasLine(message, QLatin1String("use-tool "))) {
        QStringList called;
        Print({{"type", "item.started"}, {"item", QJsonObject{{"type", "mcp_tool_call"}, {"tool", "scripted"}}}});
        reply = QStringLiteral("Tool results: %1").arg(CallTools(endpoint, message, &called));
    } else {
        reply = QStringLiteral("Echo: %1 | model=%2 | effort=%3 | resumed=%4")
                    .arg(message, Value(arguments, "-m"), effort, resumed ? QStringLiteral("yes") : QStringLiteral("no"));
    }
    Print({{"type", "item.completed"}, {"item", QJsonObject{{"type", "agent_message"}, {"text", reply}}}});
    Print({{"type", "turn.completed"}});
    return 0;
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    const QStringList arguments = application.arguments().mid(1);
    return arguments.value(0) == QLatin1String("exec") ? Codex(arguments) : Claude(arguments);
}
