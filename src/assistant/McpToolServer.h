#pragma once

#include "assistant/AssistantTypes.h"

#include <QHash>
#include <QJsonValue>
#include <QObject>
#include <QPointer>

class QTcpServer;
class QTcpSocket;

namespace assistant {

// The session's tools for a command line agent (Claude Code, Codex) over the
// Model Context Protocol, "Streamable HTTP" transport: POST /mcp with one
// JSON-RPC message, answered with plain JSON. initialize, ping, tools/list and
// tools/call are served; notifications are accepted.
//
// Only this computer can connect (127.0.0.1, a free port), only with the bearer
// token handed to the agent this application started, and never from a web
// page (an Origin that is not local is refused). A tools/call is not run here:
// it is announced with toolCallRequested and answered by complete(), so every
// call goes through the session, its approval cards and its Undo.
class McpToolServer final : public QObject
{
    Q_OBJECT

public:
    explicit McpToolServer(QString name, QObject* parent = nullptr);
    ~McpToolServer() override;

    // Listens on 127.0.0.1; true when already listening.
    bool start(QString* error = nullptr);
    bool isListening() const;
    // The server name an agent prefixes our tools with (Claude: mcp__<name>__<tool>).
    QString name() const { return name_; }
    QString url() const;
    QString token() const { return token_; }
    // {"mcpServers": {<name>: {"type": "http", "url", "headers"}}} for Claude Code.
    QByteArray clientConfigJson() const;

    // The tools listed to the agent; set before each exchange.
    void setTools(QVector<ToolSpec> tools) { tools_ = std::move(tools); }
    // Answers a call announced with toolCallRequested; unknown tickets are ignored.
    void complete(const QString& ticket, const ToolResult& result);
    // Answers every call under way as stopped (the user's Stop, the agent ended).
    void cancelAll();
    int pendingCalls() const { return int(calls_.size()); }

signals:
    void toolCallRequested(const QString& ticket, const assistant::ToolCall& call);
    // The agent gave up a call (notifications/cancelled, or it closed the connection).
    void toolCallCancelled(const QString& ticket);

private:
    struct Request
    {
        QByteArray method;
        QByteArray path;
        QHash<QByteArray, QByteArray> headers;   // lower-case names
        QByteArray body;
    };
    struct Client
    {
        QByteArray buffer;
        bool continued = false;   // "100 Continue" sent
        bool answered = false;    // one request per connection
    };
    struct PendingCall
    {
        QPointer<QTcpSocket> socket;
        QJsonValue id;
    };
    enum class Parse { Incomplete, Complete, Invalid, TooLarge };

    void accept();
    void read(QTcpSocket* socket);
    void dropped(QTcpSocket* socket);
    Parse parse(QTcpSocket* socket, Client& client, Request* request);
    void handle(QTcpSocket* socket, const Request& request);
    // Returns the JSON-RPC response, or an empty object for a notification or a
    // tools/call answered later.
    QJsonObject dispatch(QTcpSocket* socket, const QJsonObject& message);
    QJsonObject callTool(QTcpSocket* socket, const QJsonValue& id, const QJsonObject& parameters);
    bool authorized(const QByteArray& header) const;
    static void respond(QTcpSocket* socket, int status, const QByteArray& body = {},
                        const QList<QPair<QByteArray, QByteArray>>& headers = {});

    QString name_;
    QString token_;
    QTcpServer* server_ = nullptr;
    QVector<ToolSpec> tools_;
    QHash<QTcpSocket*, Client> clients_;
    QHash<QString, PendingCall> calls_;   // by ticket
};

} // namespace assistant
