// The command line agents (Claude Code, Codex with the user's own subscription)
// against a stand-in program: the MCP tool server over real HTTP, the stream
// parsers, and the session running and approving the calls an agent makes in
// the middle of its answer. NSKTSH_ASSISTANT_LIVE=claude|codex also asks the
// real program (optional NSKTSH_ASSISTANT_LIVE_MODEL, NSKTSH_ASSISTANT_LIVE_EFFORT).
#include "assistant/AssistantSession.h"
#include "assistant/CommandLineAgents.h"
#include "assistant/McpToolServer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QHostAddress>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTimer>
#include <QtTest>

#include <memory>

using namespace assistant;

namespace {

QJsonObject Schema(const QJsonObject& properties, const QStringList& required)
{
    return {{"type", "object"}, {"properties", properties}, {"required", QJsonArray::fromStringList(required)},
            {"additionalProperties", false}};
}

// A read and a change, as the window's tools are.
struct Tools
{
    AssistantToolRegistry registry;
    double value = 0;
    int reads = 0;

    Tools()
    {
        AssistantTool read;
        read.spec = {QStringLiteral("read_value"), QStringLiteral("Reads a named value of the test project."),
                     Schema({{"name", QJsonObject{{"type", "string"}}}}, {"name"}), ToolEffect::Read};
        read.execute = [this](const QJsonObject& arguments) {
            ++reads;
            return ToolResult{{}, true, QStringLiteral("%1 = 42").arg(arguments.value("name").toString())};
        };
        AssistantTool change;
        change.spec = {QStringLiteral("set_value"), QStringLiteral("Sets the value of the test project."),
                       Schema({{"value", QJsonObject{{"type", "number"}}}}, {"value"}), ToolEffect::Change};
        change.preview = [](const QJsonObject& arguments) {
            return ToolPreview{true, QStringLiteral("Set the value to %1").arg(arguments.value("value").toDouble()), {}};
        };
        change.execute = [this](const QJsonObject& arguments) {
            value = arguments.value("value").toDouble();
            return ToolResult{{}, true, QStringLiteral("value is %1").arg(value)};
        };
        registry.add(read);
        registry.add(change);
    }
};

// An agent without a process: it asks for its scripted calls one after the
// other, each after the previous one was answered, then finishes.
class ScriptedAgent final : public AssistantBackend
{
public:
    QVector<ToolCall> calls;
    QVector<QPair<QString, ToolResult>> answers;

    void request(const QVector<ChatMessage>&, const QVector<ToolSpec>&) override
    {
        busy_ = true;
        next_ = 0;
        QTimer::singleShot(0, this, [this] { askNext(); });
    }
    void cancel() override { busy_ = false; }
    bool isBusy() const override { return busy_; }
    void completeToolCall(const QString& ticket, const ToolResult& result) override
    {
        answers.append({ticket, result});
        QTimer::singleShot(0, this, [this] { askNext(); });
    }

private:
    void askNext()
    {
        if (!busy_)
            return;
        if (next_ < calls.size()) {
            const ToolCall call = calls.at(next_++);
            emit toolCallRequested(call.id, call);
            return;
        }
        busy_ = false;
        emit finished({ChatMessage::Role::Assistant, QStringLiteral("All calls answered."), {}, {}});
    }

    bool busy_ = false;
    qsizetype next_ = 0;
};

struct Http
{
    int status = 0;
    QJsonObject json;
};

QNetworkReply* Send(QNetworkAccessManager& network, const QString& url, const QByteArray& body, const QByteArray& token,
                    const QByteArray& origin = {})
{
    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    request.setRawHeader("Accept", "application/json, text/event-stream");
    if (!token.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + token);
    if (!origin.isEmpty())
        request.setRawHeader("Origin", origin);
    return network.post(request, body);
}

Http Wait(QNetworkReply* reply)
{
    Http result;
    if (!QTest::qWaitFor([reply] { return reply->isFinished(); }, 10000))
        return result;
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.json = QJsonDocument::fromJson(reply->readAll()).object();
    reply->deleteLater();
    return result;
}

QByteArray Rpc(int id, const QString& method, const QJsonObject& parameters = {})
{
    QJsonObject message{{"jsonrpc", "2.0"}, {"method", method}};
    if (id >= 0)
        message.insert("id", id);
    if (!parameters.isEmpty())
        message.insert("params", parameters);
    return QJsonDocument(message).toJson(QJsonDocument::Compact);
}

QString LastAnswer(const AssistantSession& session)
{
    for (auto it = session.conversation().crbegin(); it != session.conversation().crend(); ++it)
        if (it->role == ChatMessage::Role::Assistant)
            return it->text;
    return {};
}

BackendProfile FakeProfile(QLatin1StringView kind)
{
    BackendProfile profile;
    profile.id = QStringLiteral("00000000-0000-4000-8000-000000000001");
    profile.name = QStringLiteral("Fake agent");
    profile.kind = QString(kind);
    profile.executablePath = QStringLiteral(FAKE_AGENT_CLI);
    profile.maximumToolRounds = 24;
    return profile;
}

} // namespace

class AssistantAgentTests final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void toolServerRefusesStrangers();
    void toolServerListsAndCallsTools();
    void claudeStreamIsReadAsTheChatShowsIt();
    void codexStreamIsReadAsTheChatShowsIt();
    void argumentsKeepTheAgentToOurTools();
    void agentCallsGoThroughTheSessionAndItsApproval();
    void claudeAgentKeepsOneProcessPerConversation();
    void claudeAgentThatEndsWithoutAnswerIsReported();
    void stopEndsTheAgentAndWithdrawsTheCard();
    void codexAgentResumesItsThread();
    void agentStepsAreLimited();
    void toolServerReadsOnlyWellFormedRequests();
    void liveAgentAnswersWithTheTools();

private:
    // Sends `text` and waits for the end of the turn; approves changes when asked.
    AssistantSession::Outcome Ask(AssistantSession& session, const QString& text, bool approve = true, int timeout = 30000);
};

void AssistantAgentTests::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName(QStringLiteral("AssistantAgentTests"));
    QCoreApplication::setApplicationName(QStringLiteral("AssistantAgentTests"));
    QVERIFY(QFileInfo(QStringLiteral(FAKE_AGENT_CLI)).isFile());
}

AssistantSession::Outcome AssistantAgentTests::Ask(AssistantSession& session, const QString& text, bool approve, int timeout)
{
    std::optional<AssistantSession::Outcome> outcome;
    QString detail;
    const auto finished = connect(&session, &AssistantSession::turnFinished, this,
                                  [&](AssistantSession::Outcome value, const QString& why) { outcome = value; detail = why; });
    const auto approval = connect(&session, &AssistantSession::approvalRequested, this,
                                  [&session, approve](const QString& id, const QString&, const QString&) {
        QTimer::singleShot(0, &session, [&session, id, approve] {
            if (approve) session.approve(id); else session.reject(id);
        });
    });
    if (!session.send(text))
        return AssistantSession::Outcome::Failed;
    const bool ended = QTest::qWaitFor([&outcome] { return outcome.has_value(); }, timeout);
    disconnect(finished);
    disconnect(approval);
    if (!ended)
        qInfo().noquote() << "turn did not end within" << timeout << "ms";
    if (!detail.isEmpty())
        qInfo().noquote() << "turn detail:" << detail;
    return outcome.value_or(AssistantSession::Outcome::Failed);
}

void AssistantAgentTests::toolServerRefusesStrangers()
{
    McpToolServer server(QStringLiteral("tsunami"));
    QString error;
    QVERIFY2(server.start(&error), qPrintable(error));
    QVERIFY(server.url().startsWith(QLatin1String("http://127.0.0.1:")));
    QNetworkAccessManager network;
    const QByteArray ping = Rpc(1, QStringLiteral("ping"));

    QCOMPARE(Wait(Send(network, server.url(), ping, {})).status, 401);
    QCOMPARE(Wait(Send(network, server.url(), ping, "not-the-token")).status, 401);
    QCOMPARE(Wait(Send(network, server.url(), ping, server.token().toLatin1(), "https://evil.example")).status, 403);
    QCOMPARE(Wait(Send(network, server.url().replace(QLatin1String("/mcp"), QLatin1String("/other")), ping,
                       server.token().toLatin1())).status, 404);
    // A local origin with the token is served.
    const Http local = Wait(Send(network, server.url(), ping, server.token().toLatin1(), "http://localhost:5173"));
    QCOMPARE(local.status, 200);
    QVERIFY(local.json.value("result").isObject());

    QNetworkRequest get{QUrl(server.url())};
    get.setRawHeader("Authorization", "Bearer " + server.token().toLatin1());
    QCOMPARE(Wait(network.get(get)).status, 405);
    const Http broken = Wait(Send(network, server.url(), "{not json", server.token().toLatin1()));
    QCOMPARE(broken.status, 400);
    QCOMPARE(broken.json.value("error").toObject().value("code").toInt(), -32700);
    QCOMPARE(Wait(Send(network, server.url(), "[" + ping + "]", server.token().toLatin1())).status, 400);
}

void AssistantAgentTests::toolServerListsAndCallsTools()
{
    Tools tools;
    McpToolServer server(QStringLiteral("tsunami"));
    QVERIFY(server.start());
    server.setTools(tools.registry.specs());
    const QByteArray token = server.token().toLatin1();
    QNetworkAccessManager network;

    const Http initialized = Wait(Send(network, server.url(), Rpc(1, "initialize", {{"protocolVersion", "2025-06-18"}}), token));
    QCOMPARE(initialized.status, 200);
    QCOMPARE(initialized.json.value("result").toObject().value("protocolVersion").toString(), QStringLiteral("2025-06-18"));
    QCOMPARE(initialized.json.value("result").toObject().value("serverInfo").toObject().value("name").toString(), QStringLiteral("tsunami"));
    const Http future = Wait(Send(network, server.url(), Rpc(2, "initialize", {{"protocolVersion", "2099-01-01"}}), token));
    QCOMPARE(future.json.value("result").toObject().value("protocolVersion").toString(), QStringLiteral("2025-11-25"));
    QCOMPARE(Wait(Send(network, server.url(), Rpc(-1, "notifications/initialized"), token)).status, 202);

    const QJsonArray listed = Wait(Send(network, server.url(), Rpc(3, "tools/list"), token))
                                  .json.value("result").toObject().value("tools").toArray();
    QCOMPARE(listed.size(), 2);
    QCOMPARE(listed.at(0).toObject().value("name").toString(), QStringLiteral("read_value"));
    QVERIFY(listed.at(0).toObject().value("annotations").toObject().value("readOnlyHint").toBool());
    QVERIFY(listed.at(1).toObject().value("annotations").toObject().value("destructiveHint").toBool());
    QCOMPARE(listed.at(1).toObject().value("inputSchema").toObject().value("required").toArray().at(0).toString(),
             QStringLiteral("value"));

    // A call waits for the session's answer.
    QSignalSpy requested(&server, &McpToolServer::toolCallRequested);
    QSignalSpy cancelled(&server, &McpToolServer::toolCallCancelled);
    QNetworkReply* call = Send(network, server.url(),
                               Rpc(4, "tools/call", {{"name", "read_value"}, {"arguments", QJsonObject{{"name", "depth"}}}}), token);
    QTRY_COMPARE(requested.size(), 1);
    const QString ticket = requested.at(0).at(0).toString();
    const ToolCall asked = requested.at(0).at(1).value<ToolCall>();
    QCOMPARE(asked.name, QStringLiteral("read_value"));
    QCOMPARE(asked.arguments.value("name").toString(), QStringLiteral("depth"));
    QTest::qWait(50);
    QVERIFY(!call->isFinished());
    QCOMPARE(server.pendingCalls(), 1);
    server.complete(ticket, {asked.id, true, QStringLiteral("depth = 42")});
    const Http answered = Wait(call);
    QCOMPARE(answered.status, 200);
    QCOMPARE(answered.json.value("id").toInt(), 4);
    QCOMPARE(answered.json.value("result").toObject().value("content").toArray().at(0).toObject().value("text").toString(),
             QStringLiteral("depth = 42"));
    QVERIFY(!answered.json.value("result").toObject().value("isError").toBool());

    // Tools the session did not offer are refused at once.
    const Http unknown = Wait(Send(network, server.url(), Rpc(5, "tools/call", {{"name", "format_disk"}}), token));
    QCOMPARE(unknown.json.value("error").toObject().value("code").toInt(), -32602);
    QCOMPARE(requested.size(), 1);

    // The agent cancels a call: its connection is answered and the session told.
    QNetworkReply* pending = Send(network, server.url(),
                                  Rpc(77, "tools/call", {{"name", "set_value"}, {"arguments", QJsonObject{{"value", 1}}}}), token);
    QTRY_COMPARE(requested.size(), 2);
    QCOMPARE(Wait(Send(network, server.url(), Rpc(-1, "notifications/cancelled", {{"requestId", 77}}), token)).status, 202);
    QCOMPARE(Wait(pending).json.value("error").toObject().value("code").toInt(), -32800);
    QCOMPARE(cancelled.size(), 1);
    QCOMPARE(cancelled.at(0).at(0).toString(), requested.at(1).at(0).toString());

    // The agent goes away in the middle of a call.
    QNetworkReply* dropped = Send(network, server.url(),
                                  Rpc(8, "tools/call", {{"name", "read_value"}, {"arguments", QJsonObject{{"name", "x"}}}}), token);
    QTRY_COMPARE(requested.size(), 3);
    dropped->abort();
    QTRY_COMPARE(cancelled.size(), 2);
    QCOMPARE(server.pendingCalls(), 0);
    dropped->deleteLater();
}

void AssistantAgentTests::claudeStreamIsReadAsTheChatShowsIt()
{
    ClaudeStreamParser parser;
    QVERIFY(parser.parse("not json at all").isEmpty());
    auto events = parser.parse(R"({"type":"system","subtype":"init","session_id":"s-1","mcp_servers":[{"name":"tsunami","status":"failed"}]})");
    QCOMPARE(events.size(), 1);
    QCOMPARE(events.at(0).kind, AgentEvent::Kind::Started);
    QCOMPARE(events.at(0).failedServers, QStringList{QStringLiteral("tsunami (failed)")});
    QCOMPARE(parser.sessionId(), QStringLiteral("s-1"));

    QString text;
    const auto collect = [&text](const QVector<AgentEvent>& list) {
        for (const AgentEvent& event : list)
            if (event.kind == AgentEvent::Kind::Text) text += event.text;
    };
    collect(parser.parse(R"({"type":"stream_event","event":{"type":"message_start","message":{"id":"m1"}}})"));
    collect(parser.parse(R"({"type":"stream_event","event":{"type":"content_block_delta","delta":{"type":"text_delta","text":"Hel"}}})"));
    collect(parser.parse(R"({"type":"stream_event","event":{"type":"content_block_delta","delta":{"type":"text_delta","text":"lo"}}})"));
    // The complete form of a streamed message is not repeated.
    collect(parser.parse(R"({"type":"assistant","message":{"id":"m1","content":[{"type":"text","text":"Hello"},{"type":"tool_use","name":"x"}]}})"));
    // A message after a tool call starts after a blank line.
    collect(parser.parse(R"({"type":"assistant","message":{"id":"m2","content":[{"type":"text","text":"World"}]}})"));
    QCOMPARE(text, QStringLiteral("Hello\n\nWorld"));
    events = parser.parse(R"({"type":"result","subtype":"success","is_error":false,"result":"Hello World","session_id":"s-2"})");
    QCOMPARE(events.size(), 1);
    QCOMPARE(events.at(0).kind, AgentEvent::Kind::Finished);
    QVERIFY(!events.at(0).error);
    QCOMPARE(parser.sessionId(), QStringLiteral("s-2"));

    ClaudeStreamParser limited;
    events = limited.parse(R"({"type":"result","subtype":"error_max_turns","is_error":true})");
    QCOMPARE(events.size(), 1);
    QVERIFY(events.at(0).error);
    QVERIFY(events.at(0).text.contains(QLatin1String("too many steps")));

    // Nothing streamed: the result is the answer.
    ClaudeStreamParser quiet;
    events = quiet.parse(R"({"type":"result","subtype":"success","result":"Only this"})");
    QCOMPARE(events.size(), 2);
    QCOMPARE(events.at(0).text, QStringLiteral("Only this"));
}

void AssistantAgentTests::codexStreamIsReadAsTheChatShowsIt()
{
    CodexStreamParser parser;
    parser.parse(R"({"type":"thread.started","thread_id":"t-9"})");
    QCOMPARE(parser.threadId(), QStringLiteral("t-9"));
    // A configuration warning before the turn is not an answer.
    QVERIFY(parser.parse(R"({"type":"item.completed","item":{"type":"error","message":"unknown key"}})").isEmpty());
    QCOMPARE(parser.parse(R"({"type":"turn.started"})").at(0).kind, AgentEvent::Kind::Status);
    const auto calling = parser.parse(R"({"type":"item.started","item":{"type":"mcp_tool_call","tool":"read_value"}})");
    QVERIFY(calling.at(0).text.contains(QLatin1String("read_value")));
    QCOMPARE(parser.parse(R"({"type":"item.completed","item":{"type":"agent_message","text":"A"}})").at(0).text, QStringLiteral("A"));
    QCOMPARE(parser.parse(R"({"type":"item.completed","item":{"type":"agent_message","text":"B"}})").at(0).text, QStringLiteral("\n\nB"));
    parser.parse(R"({"type":"error","message":"Reconnecting... 1/5"})");
    QCOMPARE(parser.lastError(), QStringLiteral("Reconnecting... 1/5"));
    QVERIFY(!parser.finished());
    parser.parse(R"({"type":"turn.completed","usage":{}})");
    QVERIFY(parser.finished());
    QVERIFY(parser.error().isEmpty());

    CodexStreamParser failing;
    const auto failed = failing.parse(R"({"type":"turn.failed","error":{"message":"usage limit reached"}})");
    QVERIFY(failing.finished());
    QCOMPARE(failing.error(), QStringLiteral("usage limit reached"));
    QVERIFY(failed.at(0).error);
}

void AssistantAgentTests::argumentsKeepTheAgentToOurTools()
{
    BackendProfile profile = FakeProfile(BackendKind::ClaudeCli);
    profile.model = QStringLiteral("claude-haiku-5-5");
    ClaudeCliBackend claude(profile);
    const QStringList arguments = claude.arguments(QStringLiteral("c.json"), QStringLiteral("p.txt"), QStringLiteral("s-1"));
    const qsizetype tools = arguments.indexOf(QStringLiteral("--tools"));
    QVERIFY(tools >= 0);
    QCOMPARE(arguments.at(tools + 1), QString());   // no built-in tool at all
    for (const char* flag : {"--restricted", "--strict-mcp-config", "-p"})
        QVERIFY2(arguments.contains(QLatin1String(flag)), flag);
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("--allowedTools")) + 1), QStringLiteral("mcp__tsunami"));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("--permission-mode")) + 1), QStringLiteral("dontAsk"));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("--mcp-config")) + 1), QStringLiteral("c.json"));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("--model")) + 1), QStringLiteral("claude-haiku-5-5"));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("--resume")) + 1), QStringLiteral("s-1"));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("--max-turns")) + 1), QStringLiteral("24"));
    QVERIFY(!claude.arguments({}, {}, {}).contains(QStringLiteral("--resume")));
    const QJsonObject line = QJsonDocument::fromJson(ClaudeCliBackend::userLine(QStringLiteral("Привет \"мир\""))).object();
    QCOMPARE(line.value("message").toObject().value("content").toArray().at(0).toObject().value("text").toString(),
             QStringLiteral("Привет \"мир\""));
    QVERIFY(ClaudeCliBackend::userLine(QStringLiteral("a\nb")).count('\n') == 1);

    BackendProfile codexProfile = FakeProfile(BackendKind::CodexCli);
    codexProfile.model = QStringLiteral("gpt-6.2-sol");
    codexProfile.effort = QStringLiteral("medium");
    CodexCliBackend codex(codexProfile);
    QVERIFY(codex.toolServer()->start());
    const QStringList first = codex.arguments({});
    QCOMPARE(first.front(), QStringLiteral("exec"));
    QCOMPARE(first.back(), QStringLiteral("-"));
    for (const QString& expected : {QStringLiteral("--json"), QStringLiteral("--ignore-user-config"),
                                    QStringLiteral("sandbox_mode=\"read-only\""), QStringLiteral("approval_policy=\"never\""),
                                    QStringLiteral("mcp_servers.tsunami.url=\"%1\"").arg(codex.toolServer()->url()),
                                    QStringLiteral("mcp_servers.tsunami.bearer_token_env_var=\"TSUNAMI_ASSISTANT_MCP_TOKEN\""),
                                    QStringLiteral("mcp_servers.tsunami.tool_timeout_sec=86400"),
                                    QStringLiteral("mcp_servers.tsunami.default_tools_approval_mode=\"approve\""),
                                    QStringLiteral("features.shell_tool=false"), QStringLiteral("features.unified_exec=false"),
                                    QStringLiteral("web_search=\"disabled\""),
                                    QStringLiteral("shell_environment_policy.inherit=\"none\""),
                                    QStringLiteral("model_reasoning_effort=\"medium\"")})
        QVERIFY2(first.contains(expected), qPrintable(expected));
    // The token goes through the environment, never the command line.
    QVERIFY(!first.join(' ').contains(codex.toolServer()->token()));
    const QStringList next = codex.arguments(QStringLiteral("t-1"));
    QCOMPARE(next.at(1), QStringLiteral("resume"));
    QCOMPARE(next.at(next.size() - 2), QStringLiteral("t-1"));

    const auto launcher = CodexCliBackend::findLauncher(QStringLiteral(FAKE_AGENT_CLI));
    QVERIFY(launcher.has_value());
    QVERIFY(launcher->prefix.isEmpty());
    QVERIFY(!CodexCliBackend::findLauncher(QStringLiteral("Z:/nowhere/codex.exe")).has_value());
    QCOMPARE(QFileInfo(ClaudeCliBackend::findExecutable(QStringLiteral(FAKE_AGENT_CLI))).canonicalFilePath(),
             QFileInfo(QStringLiteral(FAKE_AGENT_CLI)).canonicalFilePath());
    QVERIFY(ClaudeCliBackend::findExecutable(QStringLiteral("Z:/nowhere/claude.exe")).isEmpty());
}

void AssistantAgentTests::agentCallsGoThroughTheSessionAndItsApproval()
{
    Tools tools;
    ScriptedAgent agent;
    agent.calls = {
        {QStringLiteral("t1"), QStringLiteral("read_value"), QJsonObject{{"name", "depth"}}},
        {QStringLiteral("t2"), QStringLiteral("set_value"), QJsonObject{{"value", 7}}},
        {QStringLiteral("t3"), QStringLiteral("format_disk"), QJsonObject{}},
        {QStringLiteral("t4"), QStringLiteral("set_value"), QJsonObject{{"value", "seven"}}},
        {QStringLiteral("t5"), QStringLiteral("set_value"), QJsonObject{{"value", 9}}},
    };
    AssistantSession session(&agent, &tools.registry);
    QSignalSpy approvals(&session, &AssistantSession::approvalRequested);
    QSignalSpy started(&session, &AssistantSession::toolStarted);
    QSignalSpy turns(&session, &AssistantSession::turnFinished);
    QVERIFY(session.send(QStringLiteral("go")));

    // The read ran by itself; the change waits for the user.
    QTRY_COMPARE(session.state(), AssistantSession::State::WaitingApproval);
    QCOMPARE(tools.reads, 1);
    QCOMPARE(agent.answers.size(), 1);
    QCOMPARE(agent.answers.at(0).second.content, QStringLiteral("depth = 42"));
    QCOMPARE(approvals.size(), 1);
    QCOMPARE(approvals.at(0).at(2).toString(), QStringLiteral("Set the value to 7"));
    QCOMPARE(tools.value, 0.0);
    session.approve(approvals.at(0).at(0).toString());
    QCOMPARE(tools.value, 7.0);

    // Unknown tools and bad arguments are answered as errors; the next change waits again.
    QTRY_COMPARE(approvals.size(), 2);
    QCOMPARE(agent.answers.size(), 4);
    QCOMPARE(agent.answers.at(1).second.content, QStringLiteral("value is 7"));
    QVERIFY(!agent.answers.at(2).second.ok);
    QVERIFY(agent.answers.at(2).second.content.contains(QLatin1String("Unknown tool")));
    QVERIFY(!agent.answers.at(3).second.ok);
    QVERIFY(agent.answers.at(3).second.content.contains(QLatin1String("Invalid arguments")));
    session.reject(approvals.at(1).at(0).toString(), QStringLiteral("not now"));
    QTRY_COMPARE(turns.size(), 1);
    QCOMPARE(turns.at(0).at(0).value<AssistantSession::Outcome>(), AssistantSession::Outcome::Answered);
    QCOMPARE(tools.value, 7.0);
    QCOMPARE(agent.answers.size(), 5);
    QVERIFY(agent.answers.at(4).second.content.contains(QLatin1String("declined")));
    QCOMPARE(started.size(), 2);   // the read and the approved change
    QCOMPARE(LastAnswer(session), QStringLiteral("All calls answered."));
}

void AssistantAgentTests::claudeAgentKeepsOneProcessPerConversation()
{
    Tools tools;
    BackendProfile profile = FakeProfile(BackendKind::ClaudeCli);
    profile.model = QStringLiteral("claude-test");
    ClaudeCliBackend backend(profile);
    AssistantSession session(&backend, &tools.registry);
    session.setSystemPrompt(QStringLiteral("You are the test assistant.\nSecond line."));

    QCOMPARE(Ask(session, QStringLiteral("hello")), AssistantSession::Outcome::Answered);
    QCOMPARE(LastAnswer(session), QStringLiteral("Echo 1: hello | model=claude-test | resumed=no | prompt=You are the test assistant."));
    QCOMPARE(Ask(session, QStringLiteral("again")), AssistantSession::Outcome::Answered);
    QVERIFY2(LastAnswer(session).startsWith(QLatin1String("Echo 2: again")), qPrintable(LastAnswer(session)));
    QCOMPARE(backend.processesStarted(), 1);

    // The agent reads through the MCP server; the session runs the tool.
    QCOMPARE(Ask(session, QStringLiteral("use-tool read_value {\"name\":\"depth\"}")), AssistantSession::Outcome::Answered);
    QVERIFY2(LastAnswer(session).contains(QLatin1String("tools [read_value,set_value]; read_value -> depth = 42")),
             qPrintable(LastAnswer(session)));
    // A change is applied only after approval.
    QCOMPARE(Ask(session, QStringLiteral("use-tool set_value {\"value\": 5}")), AssistantSession::Outcome::Answered);
    QVERIFY2(LastAnswer(session).contains(QLatin1String("set_value -> value is 5")), qPrintable(LastAnswer(session)));
    QCOMPARE(tools.value, 5.0);
    QCOMPARE(Ask(session, QStringLiteral("use-tool set_value {\"value\": 6}"), false), AssistantSession::Outcome::Answered);
    QVERIFY2(LastAnswer(session).contains(QLatin1String("declined")), qPrintable(LastAnswer(session)));
    QCOMPARE(tools.value, 5.0);
    QCOMPARE(backend.processesStarted(), 1);

    // New instructions (a folder attached): the same agent gets them with the message, once.
    session.setSystemPrompt(QStringLiteral("Other prompt"));
    QCOMPARE(Ask(session, QStringLiteral("after prompt")), AssistantSession::Outcome::Answered);
    QVERIFY2(LastAnswer(session).contains(QLatin1String("Updated instructions for this conversation (they replace the earlier "
                                                        "ones):\nOther prompt\n\nUser message:\nafter prompt")),
             qPrintable(LastAnswer(session)));
    QCOMPARE(Ask(session, QStringLiteral("same prompt")), AssistantSession::Outcome::Answered);
    QVERIFY2(LastAnswer(session).contains(QLatin1String(": same prompt | model=claude-test")), qPrintable(LastAnswer(session)));
    QVERIFY(!LastAnswer(session).contains(QLatin1String("Updated instructions")));
    QCOMPARE(backend.processesStarted(), 1);

    // A new conversation starts a new agent conversation, with the current instructions.
    session.setConversation({});
    QCOMPARE(Ask(session, QStringLiteral("fresh")), AssistantSession::Outcome::Answered);
    QVERIFY2(LastAnswer(session).startsWith(QLatin1String("Echo 1: fresh | model=claude-test | resumed=no | prompt=Other prompt")),
             qPrintable(LastAnswer(session)));
    QCOMPARE(backend.processesStarted(), 2);

    // A conversation from the history goes to the agent as context.
    session.setConversation({{ChatMessage::Role::User, QStringLiteral("old question"), {}, {}},
                             {ChatMessage::Role::Assistant, QStringLiteral("old answer"), {}, {}}});
    QCOMPARE(Ask(session, QStringLiteral("follow-up")), AssistantSession::Outcome::Answered);
    QVERIFY2(LastAnswer(session).contains(QLatin1String("Earlier messages of this conversation")), qPrintable(LastAnswer(session)));
    QVERIFY(LastAnswer(session).contains(QLatin1String("Assistant: old answer")));
    QCOMPARE(backend.processesStarted(), 3);
    // No file with the token is left behind.
    QTRY_VERIFY(QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/assistant/claude"))
                    .entryList({QStringLiteral("mcp-*.json")}, QDir::Files).size() <= 1);
}

void AssistantAgentTests::claudeAgentThatEndsWithoutAnswerIsReported()
{
    Tools tools;
    ClaudeCliBackend backend(FakeProfile(BackendKind::ClaudeCli));
    AssistantSession session(&backend, &tools.registry);
    QSignalSpy turns(&session, &AssistantSession::turnFinished);
    QVERIFY(session.send(QStringLiteral("crash-now")));
    QTRY_COMPARE_WITH_TIMEOUT(turns.size(), 1, 30000);
    QCOMPARE(turns.at(0).at(0).value<AssistantSession::Outcome>(), AssistantSession::Outcome::Failed);
    QVERIFY2(turns.at(0).at(1).toString().contains(QLatin1String("exit code 6")), qPrintable(turns.at(0).at(1).toString()));
    // It was tried twice, then the next message works.
    QCOMPARE(backend.processesStarted(), 2);
    QCOMPARE(Ask(session, QStringLiteral("hello")), AssistantSession::Outcome::Answered);

    // A program that is not there.
    BackendProfile missing = FakeProfile(BackendKind::ClaudeCli);
    missing.executablePath = QStringLiteral("Z:/nowhere/claude.exe");
    ClaudeCliBackend absent(missing);
    AssistantSession lost(&absent, &tools.registry);
    QSignalSpy lostTurns(&lost, &AssistantSession::turnFinished);
    QVERIFY(lost.send(QStringLiteral("hello")));
    QTRY_COMPARE(lostTurns.size(), 1);
    QVERIFY(lostTurns.at(0).at(1).toString().contains(QLatin1String("not found")));
}

void AssistantAgentTests::stopEndsTheAgentAndWithdrawsTheCard()
{
    Tools tools;
    ClaudeCliBackend backend(FakeProfile(BackendKind::ClaudeCli));
    AssistantSession session(&backend, &tools.registry);
    QSignalSpy approvals(&session, &AssistantSession::approvalRequested);
    QSignalSpy withdrawn(&session, &AssistantSession::approvalWithdrawn);
    QSignalSpy turns(&session, &AssistantSession::turnFinished);
    QVERIFY(session.send(QStringLiteral("use-tool set_value {\"value\": 3}")));
    QTRY_COMPARE_WITH_TIMEOUT(approvals.size(), 1, 30000);
    QCOMPARE(backend.toolServer()->pendingCalls(), 1);
    session.stop();
    QCOMPARE(turns.size(), 1);
    QCOMPARE(turns.at(0).at(0).value<AssistantSession::Outcome>(), AssistantSession::Outcome::Stopped);
    QCOMPARE(withdrawn.size(), 1);
    QVERIFY(!backend.isBusy());
    QCOMPARE(backend.toolServer()->pendingCalls(), 0);
    // An approval after Stop changes nothing.
    session.approve(approvals.at(0).at(0).toString());
    QCOMPARE(tools.value, 0.0);
    // The next message starts a new agent with the earlier messages as context.
    QCOMPARE(Ask(session, QStringLiteral("still there?")), AssistantSession::Outcome::Answered);
    QVERIFY2(LastAnswer(session).contains(QLatin1String("still there?")), qPrintable(LastAnswer(session)));
    QCOMPARE(backend.processesStarted(), 2);
}

void AssistantAgentTests::codexAgentResumesItsThread()
{
    Tools tools;
    BackendProfile profile = FakeProfile(BackendKind::CodexCli);
    profile.model = QStringLiteral("gpt-test");
    profile.effort = QStringLiteral("low");
    CodexCliBackend backend(profile);
    AssistantSession session(&backend, &tools.registry);
    session.setSystemPrompt(QStringLiteral("You are the test assistant."));

    QCOMPARE(Ask(session, QStringLiteral("hi")), AssistantSession::Outcome::Answered);
    QString answer = LastAnswer(session);
    QVERIFY2(answer.contains(QLatin1String("Instructions for this conversation:\nYou are the test assistant.\n\nUser message:\nhi")),
             qPrintable(answer));
    QVERIFY(answer.contains(QLatin1String("model=gpt-test | effort=low | resumed=no")));

    QCOMPARE(Ask(session, QStringLiteral("next")), AssistantSession::Outcome::Answered);
    answer = LastAnswer(session);
    QVERIFY2(answer.startsWith(QLatin1String("Echo: next | model=gpt-test | effort=low | resumed=yes")), qPrintable(answer));
    // A resumed thread keeps its first instructions: new ones come with the message.
    session.setSystemPrompt(QStringLiteral("Changed prompt"));
    QCOMPARE(Ask(session, QStringLiteral("after change")), AssistantSession::Outcome::Answered);
    answer = LastAnswer(session);
    QVERIFY2(answer.contains(QLatin1String("Updated instructions for this conversation (they replace the earlier ones):\n"
                                           "Changed prompt\n\nUser message:\nafter change")), qPrintable(answer));
    QVERIFY(answer.contains(QLatin1String("resumed=yes")));

    QCOMPARE(Ask(session, QStringLiteral("use-tool read_value {\"name\":\"x\"}")), AssistantSession::Outcome::Answered);
    QVERIFY2(LastAnswer(session).contains(QLatin1String("read_value -> x = 42")), qPrintable(LastAnswer(session)));
    QCOMPARE(Ask(session, QStringLiteral("use-tool set_value {\"value\": 11}")), AssistantSession::Outcome::Answered);
    QCOMPARE(tools.value, 11.0);

    QSignalSpy turns(&session, &AssistantSession::turnFinished);
    QVERIFY(session.send(QStringLiteral("fail-turn")));
    QTRY_COMPARE_WITH_TIMEOUT(turns.size(), 1, 30000);
    QCOMPARE(turns.at(0).at(0).value<AssistantSession::Outcome>(), AssistantSession::Outcome::Failed);
    QCOMPARE(turns.at(0).at(1).toString(), QStringLiteral("Codex: usage limit reached"));
    QCOMPARE(backend.processesStarted(), 6);
}

void AssistantAgentTests::agentStepsAreLimited()
{
    Tools tools;
    ScriptedAgent agent;
    agent.calls = {{QStringLiteral("a"), QStringLiteral("read_value"), QJsonObject{{"name", "1"}}},
                   {QStringLiteral("b"), QStringLiteral("read_value"), QJsonObject{{"name", "2"}}},
                   {QStringLiteral("c"), QStringLiteral("read_value"), QJsonObject{{"name", "3"}}}};
    AssistantSession session(&agent, &tools.registry);
    session.setMaximumToolRounds(2);
    QSignalSpy turns(&session, &AssistantSession::turnFinished);
    QVERIFY(session.send(QStringLiteral("go")));
    QTRY_COMPARE(turns.size(), 1);
    QCOMPARE(tools.reads, 2);
    QCOMPARE(agent.answers.size(), 3);
    QVERIFY(!agent.answers.at(2).second.ok);
    QVERIFY(agent.answers.at(2).second.content.contains(QLatin1String("step limit")));
}

void AssistantAgentTests::toolServerReadsOnlyWellFormedRequests()
{
    McpToolServer server(QStringLiteral("tsunami"));
    QVERIFY(server.start());
    const quint16 port = quint16(QUrl(server.url()).port());
    const QByteArray head = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer " + server.token().toLatin1()
                          + "\r\nContent-Type: application/json\r\n";
    const auto exchange = [port](const QByteArray& request) {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, port);
        if (!socket.waitForConnected(5000))
            return QByteArray();
        socket.write(request);
        QByteArray answer;
        const bool closed = QTest::qWaitFor([&socket, &answer] {
            answer += socket.readAll();
            return socket.state() == QAbstractSocket::UnconnectedState;
        }, 5000);
        Q_UNUSED(closed)
        return answer + socket.readAll();
    };

    const QByteArray ping = Rpc(1, QStringLiteral("ping"));
    const QByteArray first = ping.left(10);
    const QByteArray second = ping.mid(10);
    const QByteArray chunked = exchange(head + "Transfer-Encoding: chunked\r\n\r\n"
        + QByteArray::number(first.size(), 16) + "\r\n" + first + "\r\n"
        + QByteArray::number(second.size(), 16) + "\r\n" + second + "\r\n0\r\n\r\n");
    QVERIFY2(chunked.startsWith("HTTP/1.1 200"), chunked.constData());
    QVERIFY(chunked.contains("\"result\""));
    // A chunk size that would overflow the arithmetic.
    QVERIFY(exchange(head + "Transfer-Encoding: chunked\r\n\r\n4\r\n{\"js\r\n7fffffffffffffff\r\n").startsWith("HTTP/1.1 413"));
    // Chunk data not followed by its line end.
    QVERIFY(exchange(head + "Transfer-Encoding: chunked\r\n\r\n4\r\n{\"jsXX0\r\n\r\n").startsWith("HTTP/1.1 400"));
    // Two different lengths.
    QVERIFY(exchange(head + "Content-Length: 5\r\nContent-Length: 6\r\n\r\n" + ping).startsWith("HTTP/1.1 400"));
    // An ordinary request still works.
    QVERIFY(exchange(head + "Content-Length: " + QByteArray::number(ping.size()) + "\r\n\r\n" + ping).startsWith("HTTP/1.1 200"));
}

void AssistantAgentTests::liveAgentAnswersWithTheTools()
{
    const QString live = qEnvironmentVariable("NSKTSH_ASSISTANT_LIVE");
    if (live != QLatin1String("claude") && live != QLatin1String("codex"))
        QSKIP("NSKTSH_ASSISTANT_LIVE=claude|codex asks the installed program with the user's own account.");

    Tools tools;
    BackendProfile profile;
    profile.id = QStringLiteral("00000000-0000-4000-8000-000000000002");
    profile.kind = live == QLatin1String("claude") ? QString(BackendKind::ClaudeCli) : QString(BackendKind::CodexCli);
    profile.model = qEnvironmentVariable("NSKTSH_ASSISTANT_LIVE_MODEL");
    profile.effort = qEnvironmentVariable("NSKTSH_ASSISTANT_LIVE_EFFORT");
    profile.maximumToolRounds = 24;
    std::unique_ptr<AssistantBackend> backend;
    if (live == QLatin1String("claude"))
        backend = std::make_unique<ClaudeCliBackend>(profile);
    else
        backend = std::make_unique<CodexCliBackend>(profile);
    AssistantSession session(backend.get(), &tools.registry);
    session.setSystemPrompt(QStringLiteral("You are the assistant of a test application. Use the tools to answer; never invent values. "
                                           "Tools that change something need the user's approval. Answer briefly."));
    connect(backend.get(), &AssistantBackend::statusChanged, this, [](const QString& text) { qInfo().noquote() << "status:" << text; });
    connect(&session, &AssistantSession::toolStarted, this,
            [](const QString&, const QString& name, const QJsonObject& arguments) {
        qInfo().noquote() << "tool:" << name << QJsonDocument(arguments).toJson(QJsonDocument::Compact);
    });

    const auto outcome = Ask(session, QStringLiteral("Read the value named 'depth' with read_value, then set the value to 12 "
                                                     "with set_value, then tell me both results in one sentence."), true, 300000);
    qInfo().noquote() << "answer:" << LastAnswer(session);
    QCOMPARE(outcome, AssistantSession::Outcome::Answered);
    QVERIFY(tools.reads >= 1);
    QCOMPARE(tools.value, 12.0);
    QVERIFY(!LastAnswer(session).trimmed().isEmpty());

    // The second message continues the same conversation.
    QCOMPARE(Ask(session, QStringLiteral("What value did you set? Answer with the number only."), true, 300000),
             AssistantSession::Outcome::Answered);
    qInfo().noquote() << "answer:" << LastAnswer(session);
    QVERIFY(LastAnswer(session).contains(QLatin1String("12")));
}

QTEST_GUILESS_MAIN(AssistantAgentTests)
#include "AssistantAgentTests.moc"
