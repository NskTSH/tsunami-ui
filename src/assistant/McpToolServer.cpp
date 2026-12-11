#include "assistant/McpToolServer.h"

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QUuid>

#include <algorithm>
#include <array>

namespace assistant {
namespace {

constexpr qsizetype MaximumHeaderBytes = 64 * 1024;
constexpr qsizetype MaximumBodyBytes = 16 * 1024 * 1024;
constexpr qsizetype MaximumConnections = 64;
constexpr int RequestDeadlineMs = 30000;
constexpr auto LatestProtocolVersion = "2025-11-25";
constexpr std::array SupportedProtocolVersions{"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
constexpr auto Path = "/mcp";

QByteArray Reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Content Too Large";
    default: return status >= 500 ? "Internal Server Error" : "Status";
    }
}

QJsonObject RpcResult(const QJsonValue& id, const QJsonObject& result)
{
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id},
            {QStringLiteral("result"), result}};
}

QJsonObject RpcError(const QJsonValue& id, int code, const QString& message)
{
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), id.isUndefined() ? QJsonValue(QJsonValue::Null) : id},
            {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}}};
}

QByteArray Compact(const QJsonObject& object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool LocalOrigin(const QByteArray& origin)
{
    const QUrl url(QString::fromUtf8(origin));
    const QString host = url.host();
    return url.isValid() && (host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost")
                             || host == QLatin1String("::1"));
}

QString NewToken()
{
    std::array<quint32, 8> words{};
    QRandomGenerator::system()->generate(words.begin(), words.end());
    const QByteArray bytes(reinterpret_cast<const char*>(words.data()), qsizetype(words.size() * sizeof(quint32)));
    return QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

} // namespace

McpToolServer::McpToolServer(QString name, QObject* parent)
    : QObject(parent), name_(std::move(name)), token_(NewToken())
{
}

McpToolServer::~McpToolServer()
{
    // No cancellation signals while the server goes away.
    const auto sockets = clients_.keys();
    for (QTcpSocket* socket : sockets) {
        socket->disconnect(this);
        socket->abort();
    }
    clients_.clear();
    calls_.clear();
}

bool McpToolServer::start(QString* error)
{
    if (server_ && server_->isListening())
        return true;
    if (!server_) {
        server_ = new QTcpServer(this);
        connect(server_, &QTcpServer::newConnection, this, &McpToolServer::accept);
    }
    if (server_->listen(QHostAddress::LocalHost, 0))
        return true;
    if (error)
        *error = tr("The tool server for the assistant could not start: %1").arg(server_->errorString());
    return false;
}

bool McpToolServer::isListening() const
{
    return server_ && server_->isListening();
}

QString McpToolServer::url() const
{
    return QStringLiteral("http://127.0.0.1:%1%2").arg(server_ ? server_->serverPort() : 0).arg(QLatin1String(Path));
}

QByteArray McpToolServer::clientConfigJson() const
{
    const QJsonObject server{
        {QStringLiteral("type"), QStringLiteral("http")},
        {QStringLiteral("url"), url()},
        {QStringLiteral("headers"), QJsonObject{{QStringLiteral("Authorization"), QStringLiteral("Bearer ") + token_}}}};
    return QJsonDocument(QJsonObject{{QStringLiteral("mcpServers"), QJsonObject{{name_, server}}}})
        .toJson(QJsonDocument::Indented);
}

void McpToolServer::complete(const QString& ticket, const ToolResult& result)
{
    const auto it = calls_.find(ticket);
    if (it == calls_.end())
        return;
    const PendingCall call = it.value();
    calls_.erase(it);
    if (!call.socket)
        return;
    const QJsonObject answer{
        {QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                           {QStringLiteral("text"), result.content}}}},
        {QStringLiteral("isError"), !result.ok}};
    respond(call.socket, 200, Compact(RpcResult(call.id, answer)), {{"Content-Type", "application/json"}});
}

void McpToolServer::cancelAll()
{
    const auto calls = std::exchange(calls_, {});
    for (const PendingCall& call : calls) {
        if (call.socket)
            respond(call.socket, 200, Compact(RpcError(call.id, -32800, QStringLiteral("Request cancelled"))),
                    {{"Content-Type", "application/json"}});
    }
}

void McpToolServer::accept()
{
    while (QTcpSocket* socket = server_->nextPendingConnection()) {
        // An agent makes a few connections at a time; more are not ours.
        if (clients_.size() >= MaximumConnections) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        clients_.insert(socket, {});
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] { dropped(socket); });
        // A request must arrive in time; a call waiting for the user may wait as long as needed.
        QTimer::singleShot(RequestDeadlineMs, socket, [this, socket] {
            const auto it = clients_.constFind(socket);
            if (it != clients_.cend() && !it->answered)
                socket->abort();
        });
        if (socket->bytesAvailable() > 0)
            read(socket);
    }
}

void McpToolServer::read(QTcpSocket* socket)
{
    const auto it = clients_.find(socket);
    if (it == clients_.end())
        return;
    Client& client = it.value();
    if (client.answered) {
        socket->readAll();
        return;
    }
    client.buffer += socket->readAll();
    Request request;
    const Parse parsed = parse(socket, client, &request);
    if (parsed == Parse::Incomplete)
        return;
    // One request per connection; `client` must not be used after this point
    // (answering may close the connection and forget it).
    client.answered = true;
    client.buffer.clear();
    if (parsed == Parse::Invalid)
        respond(socket, 400);
    else if (parsed == Parse::TooLarge)
        respond(socket, 413);
    else
        handle(socket, request);
}

void McpToolServer::dropped(QTcpSocket* socket)
{
    clients_.remove(socket);
    QStringList abandoned;
    for (auto it = calls_.begin(); it != calls_.end();) {
        if (!it.value().socket || it.value().socket == socket) {
            abandoned.append(it.key());
            it = calls_.erase(it);
        } else {
            ++it;
        }
    }
    socket->deleteLater();
    for (const QString& ticket : std::as_const(abandoned))
        emit toolCallCancelled(ticket);
}

McpToolServer::Parse McpToolServer::parse(QTcpSocket* socket, Client& client, Request* request)
{
    const qsizetype headerEnd = client.buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0)
        return client.buffer.size() > MaximumHeaderBytes ? Parse::TooLarge : Parse::Incomplete;
    if (headerEnd > MaximumHeaderBytes)
        return Parse::TooLarge;

    const QList<QByteArray> lines = client.buffer.left(headerEnd).split('\n');
    const QList<QByteArray> start = lines.front().trimmed().split(' ');
    if (start.size() < 3 || !start.at(2).startsWith("HTTP/1."))
        return Parse::Invalid;
    request->method = start.at(0).toUpper();
    const QByteArray& target = start.at(1);
    const qsizetype query = target.indexOf('?');
    request->path = query >= 0 ? target.left(query) : target;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0)
            continue;
        const QByteArray name = line.left(colon).trimmed().toLower();
        const QByteArray value = line.mid(colon + 1).trimmed();
        // Two different lengths would let the body be read two ways.
        if (name == "content-length" && request->headers.contains(name) && request->headers.value(name) != value)
            return Parse::Invalid;
        request->headers.insert(name, value);
    }

    const QByteArray rest = client.buffer.mid(headerEnd + 4);
    const auto waitForBody = [&] {
        // Clients that announce the body wait for this before sending it.
        if (!client.continued && request->headers.value("expect").toLower() == "100-continue") {
            client.continued = true;
            socket->write("HTTP/1.1 100 Continue\r\n\r\n");
        }
        return Parse::Incomplete;
    };

    if (request->headers.value("transfer-encoding").toLower().contains("chunked")) {
        QByteArray body;
        qsizetype position = 0;
        while (true) {
            const qsizetype lineEnd = rest.indexOf("\r\n", position);
            if (lineEnd < 0)
                return rest.size() - position > 1024 ? Parse::Invalid : waitForBody();
            bool ok = false;
            const qlonglong size = rest.mid(position, lineEnd - position).split(';').front().trimmed().toLongLong(&ok, 16);
            if (!ok || size < 0)
                return Parse::Invalid;
            if (size == 0) {
                // The trailer section ends with an empty line.
                const qsizetype trailers = lineEnd + 2;
                if (rest.mid(trailers, 2) != "\r\n" && rest.indexOf("\r\n\r\n", trailers) < 0)
                    return rest.size() - trailers > 1024 ? Parse::Invalid : waitForBody();
                request->body = body;
                return Parse::Complete;
            }
            if (size > MaximumBodyBytes - body.size())
                return Parse::TooLarge;
            const qsizetype data = lineEnd + 2;
            if (rest.size() - data < size + 2)
                return waitForBody();
            if (rest.mid(data + size, 2) != "\r\n")
                return Parse::Invalid;
            body += rest.mid(data, size);
            position = data + size + 2;
        }
    }

    qlonglong length = 0;
    const QByteArray lengthHeader = request->headers.value("content-length");
    if (!lengthHeader.isEmpty()) {
        bool ok = false;
        length = lengthHeader.toLongLong(&ok);
        if (!ok || length < 0)
            return Parse::Invalid;
        if (length > MaximumBodyBytes)
            return Parse::TooLarge;
    }
    if (rest.size() < length)
        return waitForBody();
    request->body = rest.left(length);
    return Parse::Complete;
}

void McpToolServer::handle(QTcpSocket* socket, const Request& request)
{
    const QByteArray path = request.path.endsWith('/') ? request.path.chopped(1) : request.path;
    if (path != Path) {
        respond(socket, 404);
        return;
    }
    const QByteArray origin = request.headers.value("origin");
    if (!origin.isEmpty() && !LocalOrigin(origin)) {
        respond(socket, 403);
        return;
    }
    if (!authorized(request.headers.value("authorization"))) {
        respond(socket, 401, {}, {{"WWW-Authenticate", "Bearer"}});
        return;
    }
    if (request.method != "POST") {
        // No server-initiated stream (GET) and no session to end (DELETE).
        respond(socket, 405, {}, {{"Allow", "POST"}});
        return;
    }

    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError) {
        respond(socket, 400, Compact(RpcError(QJsonValue::Null, -32700, QStringLiteral("Parse error"))),
                {{"Content-Type", "application/json"}});
        return;
    }
    if (!document.isObject()) {
        // JSON-RPC batches were dropped from MCP in 2025-06-18.
        respond(socket, 400, Compact(RpcError(QJsonValue::Null, -32600, QStringLiteral("Invalid Request"))),
                {{"Content-Type", "application/json"}});
        return;
    }

    const QJsonObject message = document.object();
    const QJsonObject response = dispatch(socket, message);
    if (!response.isEmpty())
        respond(socket, 200, Compact(response), {{"Content-Type", "application/json"}});
    else if (!message.contains(QStringLiteral("id")))
        respond(socket, 202);
    // Otherwise a tools/call that complete() answers.
}

QJsonObject McpToolServer::dispatch(QTcpSocket* socket, const QJsonObject& message)
{
    const QJsonValue id = message.value(QStringLiteral("id"));
    if (message.value(QStringLiteral("jsonrpc")).toString() != QLatin1String("2.0")
        || !message.value(QStringLiteral("method")).isString())
        return RpcError(id, -32600, QStringLiteral("Invalid Request"));

    const bool notification = !message.contains(QStringLiteral("id"));
    const QString method = message.value(QStringLiteral("method")).toString();
    const QJsonObject parameters = message.value(QStringLiteral("params")).toObject();

    if (method == QLatin1String("notifications/cancelled")) {
        // The agent gave up a call: its connection gets an answer, the session forgets it.
        const QJsonValue cancelled = parameters.value(QStringLiteral("requestId"));
        for (auto it = calls_.begin(); it != calls_.end(); ++it) {
            if (it.value().id != cancelled)
                continue;
            const QString ticket = it.key();
            const PendingCall call = it.value();
            calls_.erase(it);
            if (call.socket)
                respond(call.socket, 200, Compact(RpcError(call.id, -32800, QStringLiteral("Request cancelled"))),
                        {{"Content-Type", "application/json"}});
            emit toolCallCancelled(ticket);
            break;
        }
        return notification ? QJsonObject{} : RpcResult(id, {});
    }
    if (notification)
        return {};

    if (method == QLatin1String("initialize")) {
        const QString requested = parameters.value(QStringLiteral("protocolVersion")).toString();
        QString version = QString::fromLatin1(LatestProtocolVersion);
        for (const char* supported : SupportedProtocolVersions)
            if (requested == QLatin1String(supported))
                version = requested;
        return RpcResult(id, {
            {QStringLiteral("protocolVersion"), version},
            {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"),
                                                          QJsonObject{{QStringLiteral("listChanged"), false}}}}},
            {QStringLiteral("serverInfo"), QJsonObject{{QStringLiteral("name"), name_},
                                                       {QStringLiteral("version"), QStringLiteral("1.0")}}},
            {QStringLiteral("instructions"),
             QStringLiteral("The tools work with the project open in TsunamiSimUI. Tools that change the project "
                            "run only after the user approves them in the application.")}});
    }
    if (method == QLatin1String("ping"))
        return RpcResult(id, {});
    if (method == QLatin1String("tools/list")) {
        QJsonArray tools;
        for (const ToolSpec& spec : std::as_const(tools_)) {
            const bool readOnly = spec.effect == ToolEffect::Read;
            QJsonObject schema = spec.parameters;
            if (schema.isEmpty())
                schema = {{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), QJsonObject{}}};
            tools.append(QJsonObject{
                {QStringLiteral("name"), spec.name},
                {QStringLiteral("description"), spec.description},
                {QStringLiteral("inputSchema"), schema},
                {QStringLiteral("annotations"), QJsonObject{{QStringLiteral("readOnlyHint"), readOnly},
                                                            {QStringLiteral("destructiveHint"), !readOnly},
                                                            {QStringLiteral("openWorldHint"), false}}}});
        }
        return RpcResult(id, {{QStringLiteral("tools"), tools}});
    }
    if (method == QLatin1String("tools/call"))
        return callTool(socket, id, parameters);
    return RpcError(id, -32601, QStringLiteral("Method not found: %1").arg(method));
}

QJsonObject McpToolServer::callTool(QTcpSocket* socket, const QJsonValue& id, const QJsonObject& parameters)
{
    const QString name = parameters.value(QStringLiteral("name")).toString();
    if (name.isEmpty())
        return RpcError(id, -32602, QStringLiteral("tools/call needs a tool name."));
    const bool known = std::any_of(tools_.cbegin(), tools_.cend(), [&name](const ToolSpec& spec) { return spec.name == name; });
    if (!known)
        return RpcError(id, -32602, QStringLiteral("Unknown tool: %1").arg(name));
    const QJsonValue arguments = parameters.value(QStringLiteral("arguments"));
    if (!arguments.isUndefined() && !arguments.isNull() && !arguments.isObject())
        return RpcError(id, -32602, QStringLiteral("tools/call arguments must be an object."));

    const QString ticket = QUuid::createUuid().toString(QUuid::WithoutBraces);
    calls_.insert(ticket, {socket, id});
    emit toolCallRequested(ticket, ToolCall{ticket, name, arguments.toObject()});
    return {};
}

bool McpToolServer::authorized(const QByteArray& header) const
{
    if (!header.toLower().startsWith("bearer "))
        return false;
    const QByteArray given = header.mid(7).trimmed();
    const QByteArray expected = token_.toLatin1();
    // Constant time in the length of the token.
    int difference = int(given.size() ^ expected.size());
    for (qsizetype i = 0; i < given.size() && i < expected.size(); ++i)
        difference |= given.at(i) ^ expected.at(i);
    return difference == 0;
}

void McpToolServer::respond(QTcpSocket* socket, int status, const QByteArray& body,
                            const QList<QPair<QByteArray, QByteArray>>& headers)
{
    if (!socket || socket->state() != QAbstractSocket::ConnectedState)
        return;
    QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + Reason(status) + "\r\n";
    for (const auto& header : headers)
        head += header.first + ": " + header.second + "\r\n";
    head += "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n";
    socket->write(head + body);
    socket->disconnectFromHost();
}

} // namespace assistant
