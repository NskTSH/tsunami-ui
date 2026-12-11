#include "assistant/AssistantSession.h"
#include "assistant/AssistantStores.h"
#include "assistant/OpenAiChatBackend.h"

#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>

#include <utility>

namespace {

using namespace assistant;
using State = AssistantSession::State;
using Outcome = AssistantSession::Outcome;
using Role = ChatMessage::Role;

constexpr int eventTimeoutMs = 3000;

QJsonObject objectFromJson(const QByteArray& json)
{
    return QJsonDocument::fromJson(json).object();
}

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool writeFile(const QString& path, const QByteArray& data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QJsonObject layerArguments()
{
    return {{QStringLiteral("layer"), QStringLiteral("bathy")}};
}

ToolCall makeCall(const char* id, const char* name, QJsonObject arguments = layerArguments())
{
    return {QString::fromLatin1(id), QString::fromLatin1(name), std::move(arguments)};
}

ChatMessage assistantReply(const QString& text, QVector<ToolCall> calls = {})
{
    return {Role::Assistant, text, std::move(calls), {}};
}

void verifyTurn(const QSignalSpy& terminal, Outcome outcome)
{
    QCOMPARE(terminal.size(), qsizetype{1});
    QCOMPARE(terminal.first().first().value<Outcome>(), outcome);
}

class SessionFixture
{
public:
    bool addTools()
    {
        const auto schema = objectFromJson(R"({"type":"object","required":["layer"],
            "properties":{"layer":{"type":"string","maxLength":20},
                "range":{"type":"object","properties":{"minimum":{"type":"number"}}}}})");
        return tools.add({{QStringLiteral("read_layer"), QStringLiteral("Read a layer"), schema, ToolEffect::Read},
                          {}, [this](const QJsonObject& arguments) {
                              ++reads;
                              return ToolResult{{}, true, arguments.value(QStringLiteral("layer")).toString()};
                          }})
            && tools.add({{QStringLiteral("change_layer"), QStringLiteral("Change a layer"), schema, ToolEffect::Change},
                          [this](const QJsonObject& arguments) {
                              ++previews;
                              return ToolPreview{previewError.isEmpty(), QStringLiteral("Change %1")
                                  .arg(arguments.value(QStringLiteral("layer")).toString()), previewError};
                          }, [this](const QJsonObject&) {
                              ++changes;
                              return ToolResult{{}, true, QStringLiteral("layer changed")};
                          }});
    }

    int reads = 0;
    int previews = 0;
    int changes = 0;
    QString previewError;
    AssistantToolRegistry tools;
    FakeAssistantBackend backend;
    AssistantSession session{&backend, &tools};
};

class ScriptedHttpServer
{
public:
    ScriptedHttpServer(const QByteArray& status, const QByteArray& type, QByteArray body,
                       qsizetype firstChunkSize, int missingBytes)
        : headers_("HTTP/1.1 " + status + "\r\nContent-Type: " + type
                   + "\r\nConnection: close\r\nContent-Length: "
                   + QByteArray::number(body.size() + missingBytes) + "\r\n\r\n"),
          body_(std::move(body)), firstChunkSize_(firstChunkSize)
    {
        QObject::connect(&server_, &QTcpServer::newConnection, &server_, [this] {
            if (auto* socket = server_.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] { read(socket); });
                read(socket);
            }
        });
    }

    bool listen() { return server_.listen(QHostAddress::LocalHost); }
    QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(server_.serverPort()); }
    const QByteArray& request() const { return request_; }

private:
    void read(QTcpSocket* socket)
    {
        request_ += socket->readAll();
        if (responded_) return;
        const qsizetype headerEnd = request_.indexOf("\r\n\r\n");
        if (headerEnd < 0) return;
        int contentLength = -1;
        for (const auto& line : request_.left(headerEnd).split('\n')) {
            if (line.toLower().startsWith("content-length:")) {
                bool ok = false;
                contentLength = line.mid(15).trimmed().toInt(&ok);
                if (!ok) contentLength = -1;
                break;
            }
        }
        if (contentLength < 0 || request_.size() < headerEnd + 4 + contentLength) return;
        responded_ = true;
        socket->write(headers_ + body_.left(firstChunkSize_));
        if (firstChunkSize_ == body_.size()) {
            socket->disconnectFromHost();
            return;
        }
        QTimer::singleShot(20, socket, [socket, tail = body_.mid(firstChunkSize_)] {
            socket->write(tail);
            socket->disconnectFromHost();
        });
    }

    QByteArray headers_;
    QByteArray body_;
    qsizetype firstChunkSize_;
    QByteArray request_;
    bool responded_ = false;
    QTcpServer server_;
};

class RefusingCredentialStore final : public CredentialStore
{
public:
    bool write(const QString&, const QString&, QString* error) override { return refuse(error); }
    bool read(const QString&, QString* secret, QString* error) const override
    {
        if (secret) secret->clear();
        return refuse(error);
    }
    bool remove(const QString&, QString* error) override { return refuse(error); }

private:
    static bool refuse(QString* error)
    {
        if (error) *error = QStringLiteral("Test credential store refuses access");
        return false;
    }
};

} // namespace

class AssistantCoreTests final : public QObject
{
    Q_OBJECT

private slots:
    void registryValidatesNestedArguments_data();
    void registryValidatesNestedArguments();
    void readToolContinuesTurn();
    void changeToolWaitsForDecision_data();
    void changeToolWaitsForDecision();
    void previewFailurePreventsApprovalAndExecution();
    void reusedProviderCallIdRequiresFreshApproval();
    void stopWithdrawsPendingApproval();
    void stopIgnoresQueuedReplyWhenNextTurnStarts();
    void stopDuringToolStartedFinishesNotificationWithoutExecuting();
    void toolRoundLimitCountsModelExchanges();
    void toolResultRespectsUtf8ByteLimit();
    void backendFailureFinishesTurn();
    void invalidCallsReturnErrorsToModel_data();
    void invalidCallsReturnErrorsToModel();
    void sseReaderPreservesSplitUtf8AndLines();
    void consumeEventAssemblesParallelCalls();
    void requestBodySerializesConversationAndTools();
    void loopbackChatCompletion_data();
    void loopbackChatCompletion();
    void profileStoreRoundTripsAndReportsDamage();
    void conversationStoreRoundTripsAndSkipsDamage();
    void credentialStore();
};

void AssistantCoreTests::registryValidatesNestedArguments_data()
{
    QTest::addColumn<QByteArray>("argumentsJson");
    QTest::addColumn<bool>("valid");
    QTest::addColumn<QString>("errorField");

    QTest::newRow("valid") << QByteArray(R"({"layer":{"name":"sea","palette":"ocean","limits":[0,10]}})")
                           << true << QString();
    QTest::newRow("required") << QByteArray(R"({"layer":{"name":"sea"}})")
                              << false << QStringLiteral("limits");
    QTest::newRow("unknown") << QByteArray(R"({"layer":{"name":"sea","limits":[],"extra":true}})")
                             << false << QStringLiteral("extra");
    QTest::newRow("max-length") << QByteArray(R"({"layer":{"name":"long name","limits":[]}})")
                                << false << QStringLiteral("name");
    QTest::newRow("enum") << QByteArray(R"({"layer":{"name":"sea","palette":"bogus","limits":[]}})")
                          << false << QStringLiteral("palette");
    QTest::newRow("item-type") << QByteArray(R"({"layer":{"name":"sea","limits":[1.25]}})")
                               << false << QStringLiteral("limits");
    QTest::newRow("item-range") << QByteArray(R"({"layer":{"name":"sea","limits":[11]}})")
                                << false << QStringLiteral("limits");
    QTest::newRow("max-items") << QByteArray(R"({"layer":{"name":"sea","limits":[0,1,2]}})")
                               << false << QStringLiteral("limits");
}

void AssistantCoreTests::registryValidatesNestedArguments()
{
    QFETCH(QByteArray, argumentsJson);
    QFETCH(bool, valid);
    QFETCH(QString, errorField);
    const auto schema = objectFromJson(R"({"type":"object","required":["layer"],"properties":{"layer":{
        "type":"object","required":["name","limits"],"properties":{
            "name":{"type":"string","maxLength":3},"palette":{"type":"string","enum":["ocean","terrain"]},
            "limits":{"type":"array","maxItems":2,"items":{"type":"integer","minimum":0,"maximum":10}}
        }}}})");
    QString error;
    QCOMPARE(AssistantToolRegistry::validate(schema, objectFromJson(argumentsJson), &error), valid);
    if (!valid) QVERIFY2(error.contains(errorField, Qt::CaseInsensitive), qPrintable(error));
}

void AssistantCoreTests::readToolContinuesTurn()
{
    SessionFixture fixture;
    QVERIFY(fixture.addTools());
    fixture.session.setSystemPrompt(QStringLiteral("Project context"));
    fixture.backend.script({assistantReply({}, {makeCall("read-1", "read_layer")}),
                            assistantReply(QStringLiteral("The layer is bathy."))});
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);
    QSignalSpy approved(&fixture.session, &AssistantSession::approvalRequested);
    QSignalSpy tool(&fixture.session, &AssistantSession::toolFinished);

    QVERIFY(fixture.session.send(QStringLiteral("Read the layer")));
    QCOMPARE(fixture.session.state(), State::WaitingModel);
    QVERIFY(!fixture.session.send(QStringLiteral("Concurrent turn")));
    QTRY_COMPARE_WITH_TIMEOUT(terminal.size(), qsizetype{1}, eventTimeoutMs);
    fixture.session.stop();
    verifyTurn(terminal, Outcome::Answered);
    QCOMPARE(fixture.session.state(), State::Idle);
    QCOMPARE(approved.size(), qsizetype{0});
    QCOMPARE(tool.size(), qsizetype{1});
    QVERIFY(tool.first().at(2).toBool());
    QCOMPARE(fixture.reads, 1);
    QCOMPARE(fixture.backend.requests().size(), qsizetype{2});
    QCOMPARE(fixture.backend.requests().first().first().role, Role::System);
    QCOMPARE(fixture.backend.toolCatalogues().first().size(), qsizetype{2});
    const auto& result = fixture.backend.requests().last().last();
    QCOMPARE(result.role, Role::Tool);
    QCOMPARE(result.toolCallId, QStringLiteral("read-1"));
    QCOMPARE(result.text, QStringLiteral("bathy"));
    QCOMPARE(fixture.session.conversation().last().text, QStringLiteral("The layer is bathy."));
}

void AssistantCoreTests::changeToolWaitsForDecision_data()
{
    QTest::addColumn<bool>("approve");
    QTest::newRow("approve") << true;
    QTest::newRow("reject") << false;
}

void AssistantCoreTests::changeToolWaitsForDecision()
{
    QFETCH(bool, approve);
    SessionFixture fixture;
    QVERIFY(fixture.addTools());
    fixture.backend.script({assistantReply({}, {makeCall("change-1", "change_layer")}),
                            assistantReply(QStringLiteral("Decision recorded."))});
    QSignalSpy approval(&fixture.session, &AssistantSession::approvalRequested);
    QSignalSpy started(&fixture.session, &AssistantSession::toolStarted);
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);

    QVERIFY(fixture.session.send(QStringLiteral("Change the layer")));
    QTRY_COMPARE_WITH_TIMEOUT(approval.size(), qsizetype{1}, eventTimeoutMs);
    QCOMPARE(fixture.session.state(), State::WaitingApproval);
    QCOMPARE(approval.first().at(0).toString(), QStringLiteral("change-1"));
    QCOMPARE(approval.first().at(1).toString(), QStringLiteral("change_layer"));
    QCOMPARE(approval.first().at(2).toString(), QStringLiteral("Change bathy"));
    QCOMPARE(fixture.previews, 1);
    QCOMPARE(fixture.changes, 0);
    QCOMPARE(started.size(), qsizetype{0});
    QCOMPARE(fixture.backend.requests().size(), qsizetype{1});
    fixture.session.approve(QStringLiteral("different-call"));
    fixture.session.reject(QStringLiteral("different-call"));
    QCOMPARE(fixture.session.state(), State::WaitingApproval);
    QCOMPARE(terminal.size(), qsizetype{0});

    const QString reason = QStringLiteral("Keep this palette");
    if (approve) fixture.session.approve(QStringLiteral("change-1"));
    else fixture.session.reject(QStringLiteral("change-1"), reason);
    QTRY_COMPARE_WITH_TIMEOUT(terminal.size(), qsizetype{1}, eventTimeoutMs);
    fixture.session.approve(QStringLiteral("change-1"));
    fixture.session.reject(QStringLiteral("change-1"));
    verifyTurn(terminal, Outcome::Answered);
    QCOMPARE(fixture.changes, approve ? 1 : 0);
    QCOMPARE(started.size(), approve ? qsizetype{1} : qsizetype{0});
    QCOMPARE(fixture.backend.requests().size(), qsizetype{2});
    const auto& result = fixture.backend.requests().last().last();
    QCOMPARE(result.role, Role::Tool);
    QCOMPARE(result.toolCallId, QStringLiteral("change-1"));
    QVERIFY(result.text.contains(approve ? QStringLiteral("layer changed") : reason));
}

void AssistantCoreTests::previewFailurePreventsApprovalAndExecution()
{
    SessionFixture fixture;
    QVERIFY(fixture.addTools());
    fixture.previewError = QStringLiteral("The layer is unavailable.");
    fixture.backend.script({assistantReply({}, {makeCall("change-1", "change_layer")}),
                            assistantReply(QStringLiteral("The change could not be previewed."))});
    QSignalSpy approval(&fixture.session, &AssistantSession::approvalRequested);
    QSignalSpy started(&fixture.session, &AssistantSession::toolStarted);
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);

    QVERIFY(fixture.session.send(QStringLiteral("Change the layer")));
    QTRY_COMPARE_WITH_TIMEOUT(terminal.size(), qsizetype{1}, eventTimeoutMs);
    verifyTurn(terminal, Outcome::Answered);
    QCOMPARE(fixture.previews, 1);
    QCOMPARE(fixture.changes, 0);
    QVERIFY(approval.isEmpty());
    QVERIFY(started.isEmpty());
    QCOMPARE(fixture.backend.requests().size(), qsizetype{2});
    const auto& result = fixture.backend.requests().last().last();
    QCOMPARE(result.role, Role::Tool);
    QCOMPARE(result.toolCallId, QStringLiteral("change-1"));
    QCOMPARE(result.text, QStringLiteral("The layer is unavailable."));
}

void AssistantCoreTests::reusedProviderCallIdRequiresFreshApproval()
{
    SessionFixture fixture;
    QVERIFY(fixture.addTools());
    const auto call = makeCall("call_0", "change_layer");
    fixture.backend.script({assistantReply({}, {call}), assistantReply({}, {call}),
                            assistantReply(QStringLiteral("Applied."))});
    QSignalSpy approval(&fixture.session, &AssistantSession::approvalRequested);
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);

    QVERIFY(fixture.session.send(QStringLiteral("First change")));
    QTRY_COMPARE_WITH_TIMEOUT(approval.size(), qsizetype{1}, eventTimeoutMs);
    const QString staleId = approval.first().first().toString();
    fixture.session.stop();
    verifyTurn(terminal, Outcome::Stopped);
    terminal.clear();

    QVERIFY(fixture.session.send(QStringLiteral("New change")));
    QTRY_COMPARE_WITH_TIMEOUT(approval.size(), qsizetype{2}, eventTimeoutMs);
    const QString currentId = approval.last().first().toString();
    QVERIFY(currentId != staleId);
    fixture.session.approve(staleId);
    fixture.session.reject(staleId);
    QCOMPARE(fixture.changes, 0);
    QCOMPARE(fixture.session.state(), State::WaitingApproval);

    fixture.session.approve(currentId);
    QTRY_COMPARE_WITH_TIMEOUT(terminal.size(), qsizetype{1}, eventTimeoutMs);
    verifyTurn(terminal, Outcome::Answered);
    QCOMPARE(fixture.changes, 1);
    QCOMPARE(fixture.backend.requests().last().last().toolCallId, call.id);
}

void AssistantCoreTests::stopWithdrawsPendingApproval()
{
    SessionFixture fixture;
    QVERIFY(fixture.addTools());
    fixture.backend.script({assistantReply({}, {makeCall("change-1", "change_layer"),
                                                makeCall("read-2", "read_layer")})});
    QSignalSpy approval(&fixture.session, &AssistantSession::approvalRequested);
    QSignalSpy withdrawn(&fixture.session, &AssistantSession::approvalWithdrawn);
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);

    QVERIFY(fixture.session.send(QStringLiteral("Change then read")));
    QTRY_COMPARE_WITH_TIMEOUT(approval.size(), qsizetype{1}, eventTimeoutMs);
    fixture.session.stop();
    fixture.session.stop();
    fixture.session.approve(QStringLiteral("change-1"));
    fixture.session.reject(QStringLiteral("change-1"));
    QCoreApplication::processEvents();

    verifyTurn(terminal, Outcome::Stopped);
    QCOMPARE(fixture.session.state(), State::Idle);
    QCOMPARE(withdrawn.size(), qsizetype{1});
    QCOMPARE(withdrawn.first().first().toString(), QStringLiteral("change-1"));
    QCOMPARE(fixture.changes, 0);
    QCOMPARE(fixture.reads, 0);
    QCOMPARE(fixture.backend.requests().size(), qsizetype{1});
}

void AssistantCoreTests::stopIgnoresQueuedReplyWhenNextTurnStarts()
{
    SessionFixture fixture;
    QVERIFY(fixture.addTools());
    fixture.backend.script({assistantReply(QStringLiteral("Old reply"), {makeCall("old", "read_layer")}),
                            assistantReply(QStringLiteral("New reply"))});
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);
    QSignalSpy delta(&fixture.session, &AssistantSession::textDelta);
    QSignalSpy backendFinished(&fixture.backend, &AssistantBackend::finished);

    QVERIFY(fixture.session.send(QStringLiteral("First turn")));
    QVERIFY(fixture.backend.isBusy());
    const quint64 firstTurn = fixture.session.turnId();
    // Queue deliveries to the session before Stop also cancels the fake's pending callback.
    fixture.backend.textDelta(QStringLiteral("Old delta"));
    fixture.backend.finished(assistantReply(QStringLiteral("Old reply"), {makeCall("old", "read_layer")}));
    QCOMPARE(backendFinished.size(), qsizetype{1});
    QVERIFY(terminal.isEmpty());
    QVERIFY(delta.isEmpty());
    fixture.session.stop();
    QVERIFY(!fixture.backend.isBusy());
    verifyTurn(terminal, Outcome::Stopped);
    terminal.clear();

    QVERIFY(fixture.session.send(QStringLiteral("Second turn")));
    QVERIFY(fixture.session.turnId() != firstTurn);
    QTRY_COMPARE_WITH_TIMEOUT(terminal.size(), qsizetype{1}, eventTimeoutMs);
    QCoreApplication::processEvents();
    verifyTurn(terminal, Outcome::Answered);
    QCOMPARE(fixture.reads, 0);
    QCOMPARE(fixture.backend.requests().size(), qsizetype{2});
    QCOMPARE(backendFinished.size(), qsizetype{2});
    QCOMPARE(delta.size(), qsizetype{1});
    QCOMPARE(delta.first().first().toString(), QStringLiteral("New reply"));
    for (const auto& message : fixture.session.conversation()) {
        QVERIFY(message.text != QStringLiteral("Old reply"));
        QVERIFY(message.text != QStringLiteral("Old delta"));
    }
    QCOMPARE(fixture.session.conversation().last().text, QStringLiteral("New reply"));
}

void AssistantCoreTests::stopDuringToolStartedFinishesNotificationWithoutExecuting()
{
    SessionFixture fixture;
    QVERIFY(fixture.addTools());
    fixture.backend.script({assistantReply({}, {makeCall("read-1", "read_layer")})});
    QSignalSpy started(&fixture.session, &AssistantSession::toolStarted);
    QSignalSpy finished(&fixture.session, &AssistantSession::toolFinished);
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);
    bool finishedBeforeTerminal = false;
    connect(&fixture.session, &AssistantSession::toolStarted, &fixture.session, &AssistantSession::stop);
    connect(&fixture.session, &AssistantSession::turnFinished, &fixture.session, [&] {
        finishedBeforeTerminal = finished.size() == 1;
    });

    QVERIFY(fixture.session.send(QStringLiteral("Read the layer")));
    QTRY_COMPARE_WITH_TIMEOUT(terminal.size(), qsizetype{1}, eventTimeoutMs);
    verifyTurn(terminal, Outcome::Stopped);
    QCOMPARE(started.size(), qsizetype{1});
    QCOMPARE(finished.size(), qsizetype{1});
    QCOMPARE(finished.first().at(0).toString(), QStringLiteral("read-1"));
    QVERIFY(!finished.first().at(2).toBool());
    QVERIFY(finishedBeforeTerminal);
    QCOMPARE(fixture.reads, 0);
    QCOMPARE(fixture.backend.requests().size(), qsizetype{1});
    QCOMPARE(fixture.session.conversation().last().toolCallId, QStringLiteral("read-1"));
}

void AssistantCoreTests::toolRoundLimitCountsModelExchanges()
{
    SessionFixture fixture;
    QVERIFY(fixture.addTools());
    fixture.session.setMaximumToolRounds(2);
    fixture.backend.script({assistantReply({}, {makeCall("round-1", "read_layer")}),
                            assistantReply({}, {makeCall("round-2", "read_layer")}),
                            assistantReply(QStringLiteral("Extra exchange"))});
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);

    QVERIFY(fixture.session.send(QStringLiteral("Read repeatedly")));
    QTRY_COMPARE_WITH_TIMEOUT(terminal.size(), qsizetype{1}, eventTimeoutMs);
    fixture.session.stop();
    verifyTurn(terminal, Outcome::RoundLimit);
    QCOMPARE(fixture.session.state(), State::Idle);
    QCOMPARE(fixture.backend.requests().size(), qsizetype{2});
    QCOMPARE(fixture.reads, 2);
    QCOMPARE(fixture.session.conversation().last().role, Role::Tool);
    QCOMPARE(fixture.session.conversation().last().toolCallId, QStringLiteral("round-2"));
}

void AssistantCoreTests::toolResultRespectsUtf8ByteLimit()
{
    constexpr qsizetype maximumBytes = 64 * 1024;
    const QString wave = QStringLiteral("\U0001F30A");
    const QString oversized = QStringLiteral("x") + wave.repeated(maximumBytes / wave.toUtf8().size() + 2);
    SessionFixture fixture;
    QVERIFY(fixture.tools.add({{QStringLiteral("read_large"), QStringLiteral("Read a large result"),
                                objectFromJson(R"({"type":"object","properties":{}})"), ToolEffect::Read},
                               {}, [oversized](const QJsonObject&) { return ToolResult{{}, true, oversized}; }}));
    fixture.backend.script({assistantReply({}, {makeCall("large", "read_large", {})}), assistantReply(QStringLiteral("Done"))});
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);
    QSignalSpy tool(&fixture.session, &AssistantSession::toolFinished);

    QVERIFY(fixture.session.send(QStringLiteral("Read large result")));
    QTRY_COMPARE_WITH_TIMEOUT(terminal.size(), qsizetype{1}, eventTimeoutMs);
    verifyTurn(terminal, Outcome::Answered);
    QCOMPARE(fixture.backend.requests().size(), qsizetype{2});
    QCOMPARE(tool.size(), qsizetype{1});
    const auto& result = fixture.backend.requests().last().last();
    QCOMPARE(result.toolCallId, QStringLiteral("large"));
    QCOMPARE(result.text, tool.first().at(3).toString());
    const qsizetype byteCount = result.text.toUtf8().size();
    QVERIFY(byteCount <= maximumBytes);
    QVERIFY(byteCount > maximumBytes - wave.toUtf8().size());
    QVERIFY(!result.text.contains(QChar::ReplacementCharacter));
    const auto marker = result.text.indexOf(QLatin1Char('\n'));
    QVERIFY(marker > 0);
    QVERIFY(oversized.startsWith(QStringView(result.text).first(marker)));
}

void AssistantCoreTests::backendFailureFinishesTurn()
{
    SessionFixture fixture;
    const QString error = QStringLiteral("Scripted backend failure");
    fixture.backend.failNext(error);
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);

    QVERIFY(fixture.session.send(QStringLiteral("Ask model")));
    QTRY_COMPARE_WITH_TIMEOUT(terminal.size(), qsizetype{1}, eventTimeoutMs);
    fixture.session.stop();
    verifyTurn(terminal, Outcome::Failed);
    QCOMPARE(terminal.first().at(1).toString(), error);
    QCOMPARE(fixture.session.state(), State::Idle);
    QVERIFY(!fixture.backend.isBusy());
}

void AssistantCoreTests::invalidCallsReturnErrorsToModel_data()
{
    QTest::addColumn<QString>("toolName");
    QTest::addColumn<QJsonObject>("arguments");
    QTest::addColumn<QString>("errorResult");
    QTest::newRow("unknown-tool") << QStringLiteral("unlisted") << layerArguments()
                                  << QStringLiteral("Unknown tool 'unlisted'.");
    QTest::newRow("invalid-arguments") << QStringLiteral("read_layer")
        << objectFromJson(R"({"layer":"bathy","range":{"minimum":"zero"}})")
        << QStringLiteral("Invalid arguments: argument 'range.minimum' must be a number");
}

void AssistantCoreTests::invalidCallsReturnErrorsToModel()
{
    QFETCH(QString, toolName);
    QFETCH(QJsonObject, arguments);
    QFETCH(QString, errorResult);
    SessionFixture fixture;
    QVERIFY(fixture.addTools());
    const QString id = QStringLiteral("blocked-call");
    fixture.backend.script({assistantReply({}, {{id, toolName, arguments}}),
                            assistantReply(QStringLiteral("The tool request failed."))});
    QSignalSpy started(&fixture.session, &AssistantSession::toolStarted);
    QSignalSpy approval(&fixture.session, &AssistantSession::approvalRequested);
    QSignalSpy terminal(&fixture.session, &AssistantSession::turnFinished);

    QVERIFY(fixture.session.send(QStringLiteral("Try tool")));
    QTRY_COMPARE_WITH_TIMEOUT(terminal.size(), qsizetype{1}, eventTimeoutMs);
    fixture.session.stop();
    verifyTurn(terminal, Outcome::Answered);
    QCOMPARE(started.size(), qsizetype{0});
    QCOMPARE(approval.size(), qsizetype{0});
    QCOMPARE(fixture.reads, 0);
    QCOMPARE(fixture.changes, 0);
    QCOMPARE(fixture.backend.requests().size(), qsizetype{2});
    const auto& result = fixture.backend.requests().last().last();
    QCOMPARE(result.role, Role::Tool);
    QCOMPARE(result.toolCallId, id);
    QCOMPARE(result.text, errorResult);
}

void AssistantCoreTests::sseReaderPreservesSplitUtf8AndLines()
{
    SseReader reader;
    const QByteArray utf8 = QStringLiteral("\u041C\u043E\u0440\u0435 \u6D6A").toUtf8();
    reader.feed(": comment\r\nevent: ignored\r\nda");
    reader.feed("ta: " + utf8.left(1));
    QVERIFY(reader.takeEvents().isEmpty());
    reader.feed(utf8.mid(1) + "\r");
    reader.feed("\ndata: second line\r\n\r");
    reader.feed("\ndata: [DO");
    QCOMPARE(reader.takeEvents(), QList<QByteArray>{utf8 + "\nsecond line"});
    reader.feed("NE]\n\n");
    QCOMPARE(reader.takeEvents(), QList<QByteArray>{QByteArrayLiteral("[DONE]")});
    QVERIFY(reader.takeEvents().isEmpty());
    QVERIFY(!reader.overflowed());
}

void AssistantCoreTests::consumeEventAssemblesParallelCalls()
{
    OpenAiChatBackend backend(BackendProfile{}, {});
    QSignalSpy delta(&backend, &AssistantBackend::textDelta);
    QSignalSpy finished(&backend, &AssistantBackend::finished);
    QSignalSpy failed(&backend, &AssistantBackend::failed);
    QString error;
    const QList<QByteArray> events{
        R"json({"choices":[{"index":0,"delta":{"content":"Checking ","tool_calls":[
            {"index":1,"id":"call-b","type":"function","function":{"name":"change_layer","arguments":"{\"layer\":"}},
            {"index":0,"id":"call-a","type":"function","function":{"name":"read_layer","arguments":"{\"layer\":\"ba"}}
        ]},"finish_reason":null}]})json",
        R"json({"choices":[{"index":0,"delta":{"content":"layers","tool_calls":[
            {"index":0,"function":{"arguments":"thy\"}"}},
            {"index":1,"function":{"arguments":"\"coast\"}"}}
        ]},"finish_reason":null}]})json",
        R"json({"choices":[{"index":0,"delta":{},"finish_reason":"tool_calls"}]})json"};
    for (const auto& event : events) QVERIFY2(backend.consumeEvent(event, &error), qPrintable(error));
    QCOMPARE(finished.size(), qsizetype{0});
    QVERIFY2(backend.consumeEvent(QByteArrayLiteral("[DONE]"), &error), qPrintable(error));
    QCOMPARE(delta.size(), qsizetype{2});
    QCOMPARE(delta.first().first().toString(), QStringLiteral("Checking "));
    QCOMPARE(delta.last().first().toString(), QStringLiteral("layers"));
    QCOMPARE(failed.size(), qsizetype{0});
    QCOMPARE(finished.size(), qsizetype{1});
    const auto reply = finished.first().first().value<ChatMessage>();
    QCOMPARE(reply.role, Role::Assistant);
    QCOMPARE(reply.text, QStringLiteral("Checking layers"));
    QCOMPARE(reply.toolCalls.size(), qsizetype{2});
    QCOMPARE(reply.toolCalls.at(0).id, QStringLiteral("call-a"));
    QCOMPARE(reply.toolCalls.at(0).name, QStringLiteral("read_layer"));
    QCOMPARE(reply.toolCalls.at(0).arguments, layerArguments());
    QCOMPARE(reply.toolCalls.at(1).id, QStringLiteral("call-b"));
    QCOMPARE(reply.toolCalls.at(1).name, QStringLiteral("change_layer"));
    QCOMPARE(reply.toolCalls.at(1).arguments.value(QStringLiteral("layer")).toString(), QStringLiteral("coast"));
}

void AssistantCoreTests::requestBodySerializesConversationAndTools()
{
    SessionFixture fixture;
    QVERIFY(fixture.addTools());
    BackendProfile profile;
    profile.model = QStringLiteral("fixture-model");
    OpenAiChatBackend backend(profile, {});
    const QVector<ChatMessage> messages{
        {Role::System, QStringLiteral("Project context"), {}, {}},
        {Role::User, QStringLiteral("Read the layer"), {}, {}},
        assistantReply(QStringLiteral("Checking layer"), {makeCall("call-1", "read_layer")}),
        {Role::Tool, QStringLiteral("bathy"), {}, QStringLiteral("call-1")}};
    const QJsonObject body = objectFromJson(backend.requestBody(messages, fixture.tools.specs()));
    QCOMPARE(body.value(QStringLiteral("model")).toString(), profile.model);
    QVERIFY(body.value(QStringLiteral("stream")).toBool());
    const auto serialized = body.value(QStringLiteral("messages")).toArray();
    QCOMPARE(serialized.size(), qsizetype{4});
    QCOMPARE(serialized.at(0).toObject().value(QStringLiteral("role")).toString(), QStringLiteral("system"));
    QCOMPARE(serialized.at(0).toObject().value(QStringLiteral("content")).toString(), messages.at(0).text);
    QCOMPARE(serialized.at(1).toObject().value(QStringLiteral("role")).toString(), QStringLiteral("user"));
    QCOMPARE(serialized.at(1).toObject().value(QStringLiteral("content")).toString(), messages.at(1).text);
    const auto assistant = serialized.at(2).toObject();
    QCOMPARE(assistant.value(QStringLiteral("role")).toString(), QStringLiteral("assistant"));
    QCOMPARE(assistant.value(QStringLiteral("content")).toString(), messages.at(2).text);
    const auto calls = assistant.value(QStringLiteral("tool_calls")).toArray();
    QCOMPARE(calls.size(), qsizetype{1});
    const auto call = calls.first().toObject();
    QCOMPARE(call.value(QStringLiteral("id")).toString(), QStringLiteral("call-1"));
    QCOMPARE(call.value(QStringLiteral("type")).toString(), QStringLiteral("function"));
    const auto callFunction = call.value(QStringLiteral("function")).toObject();
    QCOMPARE(callFunction.value(QStringLiteral("name")).toString(), QStringLiteral("read_layer"));
    QCOMPARE(objectFromJson(callFunction.value(QStringLiteral("arguments")).toString().toUtf8()), layerArguments());
    const auto toolResult = serialized.at(3).toObject();
    QCOMPARE(toolResult.value(QStringLiteral("role")).toString(), QStringLiteral("tool"));
    QCOMPARE(toolResult.value(QStringLiteral("content")).toString(), messages.at(3).text);
    QCOMPARE(toolResult.value(QStringLiteral("tool_call_id")).toString(), QStringLiteral("call-1"));

    const auto specs = body.value(QStringLiteral("tools")).toArray();
    QCOMPARE(specs.size(), qsizetype{2});
    const auto specWrapper = specs.first().toObject();
    QCOMPARE(specWrapper.value(QStringLiteral("type")).toString(), QStringLiteral("function"));
    const auto spec = specWrapper.value(QStringLiteral("function")).toObject();
    const auto* registered = fixture.tools.find(QStringLiteral("read_layer"));
    QVERIFY(registered);
    QCOMPARE(spec.value(QStringLiteral("name")).toString(), registered->spec.name);
    QCOMPARE(spec.value(QStringLiteral("description")).toString(), registered->spec.description);
    QCOMPARE(spec.value(QStringLiteral("parameters")).toObject(), registered->spec.parameters);
}

void AssistantCoreTests::loopbackChatCompletion_data()
{
    QTest::addColumn<QByteArray>("status");
    QTest::addColumn<QByteArray>("type");
    QTest::addColumn<QByteArray>("body");
    QTest::addColumn<QString>("expectedText");
    QTest::addColumn<bool>("truncated");

    QTest::newRow("stream") << QByteArrayLiteral("200 OK") << QByteArrayLiteral("text/event-stream; charset=utf-8")
        << QByteArrayLiteral("data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Streamed \"},\"finish_reason\":null}]}\r\n\r\n"
                             "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"answer\"},\"finish_reason\":null}]}\n\n"
                             "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
                             "data: [DONE]\n\n")
        << QStringLiteral("Streamed answer") << false;
    QTest::newRow("plain-json") << QByteArrayLiteral("200 OK") << QByteArrayLiteral("application/json; charset=utf-8")
        << QByteArrayLiteral(R"({"choices":[{"index":0,"message":{"role":"assistant","content":"Plain answer"},"finish_reason":"stop"}]})")
        << QStringLiteral("Plain answer") << false;
    QTest::newRow("http-429") << QByteArrayLiteral("429 Too Many Requests") << QByteArrayLiteral("application/json")
        << QByteArrayLiteral(R"({"error":{"message":"Fixture rate limit"}})") << QString() << false;
    QTest::newRow("cut-response") << QByteArrayLiteral("200 OK") << QByteArrayLiteral("text/event-stream")
        << QByteArrayLiteral("data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Partial\"},\"finish_reason\":null}]}\n\n"
                             "data: {\"choices\":[") << QString() << true;
}

void AssistantCoreTests::loopbackChatCompletion()
{
    QFETCH(QByteArray, status);
    QFETCH(QByteArray, type);
    QFETCH(QByteArray, body);
    QFETCH(QString, expectedText);
    QFETCH(bool, truncated);
    const bool expectStream = type.startsWith("text/event-stream");
    ScriptedHttpServer server(status, type, body, expectStream ? body.size() / 2 : body.size(), truncated ? 32 : 0);
    QVERIFY(server.listen());
    BackendProfile profile;
    profile.baseUrl = server.baseUrl();
    profile.model = QStringLiteral("loopback-fixture");
    profile.timeoutSeconds = 2;
    OpenAiChatBackend backend(profile, {});
    QSignalSpy delta(&backend, &AssistantBackend::textDelta);
    QSignalSpy finished(&backend, &AssistantBackend::finished);
    QSignalSpy failed(&backend, &AssistantBackend::failed);

    backend.request({{Role::User, QStringLiteral("Fixture request"), {}, {}}}, {});
    QVERIFY(backend.isBusy());
    QTRY_COMPARE_WITH_TIMEOUT(finished.size() + failed.size(), qsizetype{1}, eventTimeoutMs);
    QCoreApplication::processEvents();
    QVERIFY(!backend.isBusy());
    QVERIFY(server.request().startsWith("POST /v1/chat/completions HTTP/1.1\r\n"));
    QVERIFY(!server.request().toLower().contains("\r\nauthorization:"));
    const qsizetype headerEnd = server.request().indexOf("\r\n\r\n");
    QVERIFY(headerEnd >= 0);
    QCOMPARE(objectFromJson(server.request().mid(headerEnd + 4)).value(QStringLiteral("model")).toString(), profile.model);
    if (expectedText.isEmpty()) {
        QCOMPARE(finished.size(), qsizetype{0});
        QCOMPARE(failed.size(), qsizetype{1});
        const QString error = failed.first().first().toString();
        QVERIFY(!error.trimmed().isEmpty());
        if (!truncated) QVERIFY2(error.contains(QStringLiteral("429")) || error.contains(QStringLiteral("Fixture rate limit")), qPrintable(error));
        return;
    }
    QCOMPARE(failed.size(), qsizetype{0});
    QCOMPARE(finished.size(), qsizetype{1});
    const auto reply = finished.first().first().value<ChatMessage>();
    QCOMPARE(reply.text, expectedText);
    QVERIFY(reply.toolCalls.isEmpty());
    if (expectStream) {
        QString streamed;
        for (const auto& chunk : delta) streamed += chunk.first().toString();
        QCOMPARE(streamed, expectedText);
    }
}

void AssistantCoreTests::profileStoreRoundTripsAndReportsDamage()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("profiles.json"));
    AssistantProfileStore store(path);
    QString error;
    QVERIFY2(store.load(&error), qPrintable(error));
    QVERIFY(store.profiles().isEmpty());
    const BackendProfile inactive{newId(), QStringLiteral("Inactive"), QStringLiteral("openai-chat"),
                                  QStringLiteral("http://127.0.0.1:1234/v1"), QStringLiteral("unused"), 120, 8};
    const BackendProfile active{newId(), QStringLiteral("Local test"), QStringLiteral("openai-chat"),
                                QStringLiteral("http://127.0.0.1:4321/v1"), QStringLiteral("fixture-model"), 40, 4};
    store.setProfiles({inactive, active});
    store.setActiveId(active.id);
    QVERIFY2(store.save(&error), qPrintable(error));

    AssistantProfileStore loaded(path);
    QVERIFY2(loaded.load(&error), qPrintable(error));
    QCOMPARE(loaded.profiles().size(), qsizetype{2});
    QCOMPARE(loaded.profiles().first().id, inactive.id);
    QCOMPARE(loaded.activeId(), active.id);
    QVERIFY(loaded.active());
    QCOMPARE(loaded.active()->id, active.id);
    QCOMPARE(loaded.active()->name, active.name);
    QCOMPARE(loaded.active()->kind, active.kind);
    QCOMPARE(loaded.active()->baseUrl, active.baseUrl);
    QCOMPARE(loaded.active()->model, active.model);
    QCOMPARE(loaded.active()->timeoutSeconds, active.timeoutSeconds);
    QCOMPARE(loaded.active()->maximumToolRounds, active.maximumToolRounds);

    const QByteArray damaged("{invalid JSON");
    QVERIFY(writeFile(path, damaged));
    error.clear();
    QVERIFY(!loaded.load(&error));
    QVERIFY(!error.isEmpty());
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), damaged);
}

void AssistantCoreTests::conversationStoreRoundTripsAndSkipsDamage()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto updated = QDateTime::fromString(QStringLiteral("2026-12-01T10:20:30.123Z"), Qt::ISODateWithMs);
    const ConversationHeader header{newId(), QStringLiteral("Read my layers"), QStringLiteral("test-project"), updated};
    const ConversationHeader other{newId(), QStringLiteral("Other conversation"), QStringLiteral("other-project"), updated.addSecs(-1)};
    const QVector<ChatMessage> messages{
        {Role::User, QStringLiteral("Inspect the layer"), {}, {}},
        assistantReply({}, {makeCall("call-1", "read_layer")}),
        {Role::Tool, QStringLiteral("bathy"), {}, QStringLiteral("call-1")},
        assistantReply(QStringLiteral("Read complete"))};
    AssistantConversationStore store(directory.path());
    QString error;
    QVERIFY2(store.save(header, messages, &error), qPrintable(error));
    QVERIFY2(store.save(other, messages, &error), qPrintable(error));
    const QString damagedId = newId();
    const QString damagedPath = directory.filePath(damagedId + QStringLiteral(".json"));
    const QByteArray damaged("{truncated");
    QVERIFY(writeFile(damagedPath, damaged));

    AssistantConversationStore reopened(directory.path());
    const auto entries = reopened.list();
    QCOMPARE(entries.size(), qsizetype{2});
    QCOMPARE(entries.first().id, header.id);
    const auto filtered = reopened.list(header.projectKey);
    QCOMPARE(filtered.size(), qsizetype{1});
    QCOMPARE(filtered.first().id, header.id);
    ConversationHeader loaded;
    QVector<ChatMessage> loadedMessages;
    QVERIFY2(reopened.load(header.id, &loaded, &loadedMessages, &error), qPrintable(error));
    QCOMPARE(loaded.id, header.id);
    QCOMPARE(loaded.title, header.title);
    QCOMPARE(loaded.projectKey, header.projectKey);
    QCOMPARE(loaded.updated, header.updated);
    QCOMPARE(loadedMessages.size(), messages.size());
    for (qsizetype i = 0; i < messages.size(); ++i) {
        const auto& expected = messages.at(i);
        const auto& actual = loadedMessages.at(i);
        QCOMPARE(actual.role, expected.role);
        QCOMPARE(actual.text, expected.text);
        QCOMPARE(actual.toolCallId, expected.toolCallId);
        QCOMPARE(actual.toolCalls.size(), expected.toolCalls.size());
        if (!expected.toolCalls.isEmpty()) {
            QCOMPARE(actual.toolCalls.first().id, expected.toolCalls.first().id);
            QCOMPARE(actual.toolCalls.first().name, expected.toolCalls.first().name);
            QCOMPARE(actual.toolCalls.first().arguments, expected.toolCalls.first().arguments);
        }
    }
    error.clear();
    QVERIFY(!reopened.load(damagedId, &loaded, &loadedMessages, &error));
    QVERIFY(!error.isEmpty());
    QFile file(damagedPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), damaged);
    QVERIFY2(reopened.remove(header.id, &error), qPrintable(error));
    QVERIFY(reopened.list(header.projectKey).isEmpty());
}

void AssistantCoreTests::credentialStore()
{
    const QString id = newId();
    const QString value = QStringLiteral("disposable-test-value");
    QString loaded;
    QString error;
    if (qgetenv("NSKTSH_TEST_SYSTEM_CREDENTIALS") != QByteArrayLiteral("1")) {
        RefusingCredentialStore fake;
        QVERIFY(!fake.write(id, value, &error));
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(!fake.read(id, &loaded, &error));
        QVERIFY(loaded.isEmpty());
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(!fake.remove(id, &error));
        QVERIFY(!error.isEmpty());
        return;
    }
#ifdef Q_OS_WIN
    const auto store = CredentialStore::createSystem();
    QVERIFY(store);
    auto cleanup = qScopeGuard([&] { store->remove(id); });
    QVERIFY2(store->write(id, value, &error), qPrintable(error));
    QVERIFY2(store->read(id, &loaded, &error), qPrintable(error));
    QVERIFY(loaded == value);
    QVERIFY2(store->remove(id, &error), qPrintable(error));
    cleanup.dismiss();
    QVERIFY(!store->read(id, &loaded, &error));
#else
    QSKIP("Windows Credential Manager is unavailable on this platform");
#endif
}

QTEST_GUILESS_MAIN(AssistantCoreTests)
#include "AssistantCoreTests.moc"
