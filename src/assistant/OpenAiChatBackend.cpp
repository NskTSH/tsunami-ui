#include "assistant/OpenAiChatBackend.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QSslError>
#include <QTimer>
#include <QUrl>

#include <limits>

namespace assistant {
namespace {

constexpr qsizetype MaximumResponseBytes = 4 * 1024 * 1024;
constexpr qsizetype MaximumEventBytes = 1024 * 1024;
constexpr qsizetype MaximumQueuedEvents = 4096;
constexpr qsizetype MaximumArgumentBytes = 64 * 1024;
constexpr qsizetype MaximumCallFieldLength = 1024;
constexpr int MaximumCalls = 16;
constexpr int MaximumRedirects = 4;
constexpr qint64 ReadChunkBytes = 16 * 1024;

bool isLoopback(const QUrl& url)
{
    const QString host = url.host();
    return host == QStringLiteral("localhost") || host == QStringLiteral("127.0.0.1") ||
           host == QStringLiteral("::1");
}

bool isSameOrigin(const QUrl& first, const QUrl& second)
{
    const int defaultPort = first.scheme() == QStringLiteral("https") ? 443 : 80;
    return first.scheme() == second.scheme() && first.host() == second.host() &&
           first.port(defaultPort) == second.port(defaultPort);
}

bool hasUserInfo(const QUrl& url)
{
    return url.authority().contains(QLatin1Char('@'));
}

int httpStatus(const QNetworkReply* reply)
{
    return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
}

bool isHttpSuccess(int status)
{
    return status >= 200 && status < 300;
}

bool isEventStream(const QNetworkReply* reply)
{
    const QByteArray mediaType = reply->rawHeader("Content-Type").split(';').value(0).trimmed();
    return mediaType.compare("text/event-stream", Qt::CaseInsensitive) == 0;
}

bool protocolError(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

bool appendCallField(const QJsonValue& value, QString& field)
{
    if (value.isUndefined())
        return true;
    if (!value.isString())
        return false;
    const QString fragment = value.toString();
    if (fragment.size() > MaximumCallFieldLength - field.size())
        return false;
    field += fragment;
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
    Q_UNREACHABLE_RETURN({});
}

} // namespace

void SseReader::feed(const QByteArray& bytes)
{
    qsizetype offset = 0;
    while (offset < bytes.size() && !overflowed_) {
        if (std::exchange(skipLineFeed_, false) && bytes.at(offset) == '\n') {
            ++offset;
            continue;
        }

        const qsizetype start = offset;
        while (offset < bytes.size() && bytes.at(offset) != '\n' && bytes.at(offset) != '\r')
            ++offset;
        const qsizetype length = offset - start;
        if (length > MaximumEventBytes - buffer_.size()) {
            overflowed_ = true;
            return;
        }
        buffer_.append(bytes.constData() + start, length);
        if (offset == bytes.size())
            return;

        skipLineFeed_ = bytes.at(offset++) == '\r';
        consumeLine();
        buffer_.clear();
    }
}

void SseReader::consumeLine()
{
    QByteArrayView line(buffer_);
    if (std::exchange(firstLine_, false) && line.startsWith("\xEF\xBB\xBF"))
        line = line.sliced(3);

    if (line.isEmpty()) {
        if (hasData_) {
            if (events_.size() >= MaximumQueuedEvents || data_.size() > MaximumResponseBytes - queuedBytes_) {
                overflowed_ = true;
                return;
            }
            queuedBytes_ += data_.size();
            events_.append(std::exchange(data_, {}));
            hasData_ = false;
        }
        return;
    }

    if (line.startsWith("data:")) {
        line = line.sliced(5);
        if (line.startsWith(' '))
            line = line.sliced(1);
    } else if (line == "data") {
        line = {};
    } else {
        return;
    }

    if (line.size() + (hasData_ ? 1 : 0) > MaximumEventBytes - data_.size()) {
        overflowed_ = true;
        return;
    }
    if (hasData_)
        data_.append('\n');
    data_.append(line);
    hasData_ = true;
}

QList<QByteArray> SseReader::takeEvents()
{
    queuedBytes_ = 0;
    return std::exchange(events_, {});
}

OpenAiChatBackend::OpenAiChatBackend(BackendProfile profile, std::function<QString()> apiKey, QObject* parent)
    : AssistantBackend(parent), profile_(std::move(profile)), apiKey_(std::move(apiKey)),
      network_(new QNetworkAccessManager(this)), timeout_(new QTimer(this))
{
    timeout_->setSingleShot(true);
    connect(timeout_, &QTimer::timeout, this, [this] {
        if (reply_)
            fail(tr("The assistant provider timed out."));
    });
}

OpenAiChatBackend::~OpenAiChatBackend()
{
    cancel();
}

QByteArray OpenAiChatBackend::requestBody(const QVector<ChatMessage>& conversation,
                                         const QVector<ToolSpec>& tools) const
{
    QJsonArray messages;
    for (const ChatMessage& message : conversation) {
        QJsonObject entry{{QStringLiteral("role"), roleName(message.role)},
                          {QStringLiteral("content"), message.text}};
        if (message.role == ChatMessage::Role::Assistant && !message.toolCalls.isEmpty()) {
            QJsonArray calls;
            for (const ToolCall& call : message.toolCalls) {
                const auto arguments = QJsonDocument(call.arguments).toJson(QJsonDocument::Compact);
                const QJsonObject function{{QStringLiteral("name"), call.name},
                                           {QStringLiteral("arguments"), QString::fromUtf8(arguments)}};
                calls.append(QJsonObject{{QStringLiteral("id"), call.id},
                                         {QStringLiteral("type"), QStringLiteral("function")},
                                         {QStringLiteral("function"), function}});
            }
            entry.insert(QStringLiteral("tool_calls"), calls);
        }
        if (message.role == ChatMessage::Role::Tool)
            entry.insert(QStringLiteral("tool_call_id"), message.toolCallId);
        messages.append(entry);
    }

    QJsonObject body{{QStringLiteral("model"), profile_.model},
                     {QStringLiteral("messages"), messages}, {QStringLiteral("stream"), true}};
    if (!tools.isEmpty()) {
        QJsonArray functions;
        for (const ToolSpec& tool : tools) {
            const QJsonObject function{{QStringLiteral("name"), tool.name},
                                       {QStringLiteral("description"), tool.description},
                                       {QStringLiteral("parameters"), tool.parameters}};
            functions.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("function")},
                                         {QStringLiteral("function"), function}});
        }
        body.insert(QStringLiteral("tools"), functions);
    }
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

void OpenAiChatBackend::request(const QVector<ChatMessage>& conversation, const QVector<ToolSpec>& tools)
{
    if (isBusy())
        return;

    cancel();
    done_ = false;
    starting_ = true;
    QUrl url(profile_.baseUrl.trimmed(), QUrl::StrictMode);
    const bool loopback = isLoopback(url);
    if (!url.isValid() || url.host().isEmpty() || hasUserInfo(url) || url.hasQuery() || url.hasFragment() ||
        (url.scheme() != QStringLiteral("https") && !(loopback && url.scheme() == QStringLiteral("http")))) {
        fail(tr("Enter an HTTPS provider URL or an HTTP URL on localhost, 127.0.0.1 or ::1."));
        return;
    }
    if (profile_.model.trimmed().isEmpty()) {
        fail(tr("Enter a model name for the assistant provider."));
        return;
    }
    QString path = url.path(QUrl::FullyEncoded);
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    url.setPath(path + QStringLiteral("/chat/completions"), QUrl::StrictMode);

    if (loopback)
        network_->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "text/event-stream, application/json");

    QPointer<OpenAiChatBackend> self(this);
    const quint64 generation = generation_;
    QByteArray key;
    try {
        const auto keyProvider = apiKey_;
        if (keyProvider)
            key = keyProvider().toUtf8();
    } catch (...) {
        if (self && generation_ == generation)
            fail(tr("The assistant provider key could not be read."));
        return;
    }
    if (!self || generation_ != generation)
        return;
    if (key.contains('\r') || key.contains('\n') || key.contains('\0')) {
        fail(tr("The assistant provider key contains invalid characters."));
        return;
    }
    if (!key.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + key);

    const QByteArray body = requestBody(conversation, tools);
    const int seconds = profile_.timeoutSeconds;
    timeout_->start(seconds > 0 && seconds <= std::numeric_limits<int>::max() / 1000 ? seconds * 1000 : 120000);
    post(request, body);
}

void OpenAiChatBackend::post(const QNetworkRequest& request, const QByteArray& body)
{
    QNetworkReply* const reply = network_->post(request, body);
    reply_ = reply;
    starting_ = false;
    reply->setReadBufferSize(ReadChunkBytes);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] { readReply(reply); });
    connect(reply, &QNetworkReply::finished, this, [this, reply, body] { finishReply(reply, body); });
    connect(reply, &QNetworkReply::sslErrors, this, [this, reply](const QList<QSslError>&) {
        if (reply_ == reply)
            fail(tr("The assistant provider failed TLS verification."));
    });
}

void OpenAiChatBackend::readReply(QNetworkReply* reply)
{
    if (reply_ != reply)
        return;

    const bool stream = isHttpSuccess(httpStatus(reply)) && isEventStream(reply);
    while (reply->bytesAvailable() > 0) {
        const QByteArray chunk = reply->read(ReadChunkBytes);
        if (chunk.isEmpty())
            return;
        if (chunk.size() > MaximumResponseBytes - bytesReceived_) {
            fail(tr("The assistant provider response is too large."));
            return;
        }
        bytesReceived_ += chunk.size();
        if (!stream) {
            response_ += chunk;
            continue;
        }

        sse_.feed(chunk);
        if (sse_.overflowed()) {
            fail(tr("The assistant provider sent an oversized event."));
            return;
        }
        const auto events = sse_.takeEvents();
        for (const auto& event : events) {
            QPointer<OpenAiChatBackend> self(this);
            QString error;
            const bool valid = consumeEvent(event, &error);
            if (!self || reply_ != reply)
                return;
            if (!valid) {
                fail(error);
                return;
            }
        }
    }
}

void OpenAiChatBackend::finishReply(QNetworkReply* reply, const QByteArray& requestBody)
{
    if (reply_ != reply)
        return;

    const int status = httpStatus(reply);
    if ((status == 0 || isHttpSuccess(status)) && reply->error() != QNetworkReply::NoError) {
        fail(tr("The assistant provider connection failed. %1").arg(reply->errorString()));
        return;
    }
    QPointer<OpenAiChatBackend> self(this);
    readReply(reply);
    if (!self || reply_ != reply)
        return;

    if (status == 301 || status == 302 || status == 307 || status == 308) {
        const QUrl location = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        const QUrl target = reply->url().resolved(location);
        if (location.isEmpty() || !target.isValid() || hasUserInfo(target) || !isSameOrigin(reply->url(), target)) {
            fail(tr("The assistant provider redirected to an unapproved address."));
            return;
        }
        if (++redirectCount_ > MaximumRedirects) {
            fail(tr("The assistant provider sent too many redirects."));
            return;
        }
        QNetworkRequest redirected = reply->request();
        redirected.setUrl(target);
        releaseReply();
        response_.clear();
        // Chat Completions always uses POST, including after a same-origin redirect.
        post(redirected, requestBody);
        return;
    }

    if (!isHttpSuccess(status)) {
        QString error;
        switch (status) {
        case 401: error = tr("The assistant provider rejected the API key (401)."); break;
        case 403: error = tr("The assistant provider denied access to the model (403)."); break;
        case 404: error = tr("The assistant provider could not find the endpoint or model (404)."); break;
        case 429: error = tr("The assistant provider rate limit or quota was reached (429)."); break;
        default: error = tr("The assistant provider returned HTTP %1.").arg(status); break;
        }
        const QJsonObject payload = QJsonDocument::fromJson(response_).object();
        const QString detail = payload.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
        if (!detail.trimmed().isEmpty())
            error += QLatin1Char(' ') + detail;
        fail(error);
        return;
    }

    QString error;
    if (isEventStream(reply)) {
        if (finishReason_.isEmpty() || sse_.hasPartialEvent()) {
            fail(tr("The assistant provider stream ended before the response was complete."));
            return;
        }
        if (!finishMessage(&error))
            fail(error);
    } else if (!consumeEvent(response_, &error)) {
        fail(error);
    } else if (self && reply_ == reply) {
        fail(tr("The assistant provider did not send a complete response."));
    }
}

bool OpenAiChatBackend::consumeCalls(const QJsonArray& calls, bool plain, QString* error)
{
    const QString invalidCall = tr("The assistant provider sent an invalid tool call.");
    if (calls.size() > MaximumCalls)
        return protocolError(error, tr("The assistant provider sent too many tool calls."));

    for (qsizetype position = 0; position < calls.size(); ++position) {
        if (!calls.at(position).isObject())
            return protocolError(error, invalidCall);
        const QJsonObject call = calls.at(position).toObject();
        const int index = plain ? static_cast<int>(position) : call.value(QStringLiteral("index")).toInt(-1);
        if (index < 0 || index >= MaximumCalls)
            return protocolError(error, invalidCall);
        const auto type = call.value(QStringLiteral("type"));
        const auto function = call.value(QStringLiteral("function"));
        if ((!type.isUndefined() && type.toString() != QStringLiteral("function")) ||
            (!function.isUndefined() && !function.isObject())) {
            return protocolError(error, invalidCall);
        }

        if (index >= calls_.size())
            calls_.resize(index + 1);
        PendingCall& pending = calls_[index];
        const QJsonObject fields = function.toObject();
        if (!appendCallField(call.value(QStringLiteral("id")), pending.id) ||
            !appendCallField(fields.value(QStringLiteral("name")), pending.name)) {
            return protocolError(error, invalidCall);
        }
        const auto arguments = fields.value(QStringLiteral("arguments"));
        if (!arguments.isUndefined()) {
            if (!arguments.isString())
                return protocolError(error, invalidCall);
            const QByteArray fragment = arguments.toString().toUtf8();
            if (fragment.size() > MaximumArgumentBytes - pending.arguments.size())
                return protocolError(error, tr("The assistant provider sent oversized tool arguments."));
            pending.arguments += fragment;
        }
    }
    return true;
}

bool OpenAiChatBackend::consumeEvent(const QByteArray& payload, QString* error)
{
    if (error)
        error->clear();
    if (done_)
        return true;
    if (payload.size() > MaximumResponseBytes - eventBytes_)
        return protocolError(error, tr("The assistant provider response is too large."));
    eventBytes_ += payload.size();

    if (payload.trimmed() == "[DONE]") {
        if (!sawChoice_)
            return protocolError(error, tr("The assistant provider did not send a response choice."));
        if (!calls_.isEmpty() && finishReason_ != QStringLiteral("tool_calls"))
            return protocolError(error, tr("The assistant provider stream did not complete its tool calls."));
        return finishMessage(error);
    }

    const QJsonDocument json = QJsonDocument::fromJson(payload);
    if (!json.isObject())
        return protocolError(error, tr("The assistant provider sent invalid JSON."));
    const QJsonObject root = json.object();
    const auto providerError = root.value(QStringLiteral("error"));
    if (!providerError.isUndefined() && !providerError.isNull()) {
        const QString detail = providerError.toObject().value(QStringLiteral("message")).toString();
        return protocolError(error, detail.isEmpty() ? tr("The assistant provider reported an error.") : detail);
    }

    const QString invalidChoice = tr("The assistant provider sent an invalid response choice.");
    const auto choicesValue = root.value(QStringLiteral("choices"));
    if (!choicesValue.isArray())
        return protocolError(error, invalidChoice);
    const QJsonArray choices = choicesValue.toArray();
    if (choices.isEmpty())
        return true; // Providers can send optional usage after the finish reason.
    if (!finishReason_.isEmpty() || !choices.first().isObject())
        return protocolError(error, invalidChoice);
    const QJsonObject choice = choices.first().toObject();
    const bool plain = choice.contains(QStringLiteral("message"));
    const auto message = choice.value(plain ? QStringLiteral("message") : QStringLiteral("delta"));
    if (!message.isObject())
        return protocolError(error, invalidChoice);

    const QJsonObject fields = message.toObject();
    const auto content = fields.value(QStringLiteral("content"));
    const auto calls = fields.value(QStringLiteral("tool_calls"));
    if ((!content.isNull() && !content.isUndefined() && !content.isString()) ||
        (!calls.isNull() && !calls.isUndefined() && !calls.isArray())) {
        return protocolError(error, invalidChoice);
    }
    if (!consumeCalls(calls.toArray(), plain, error))
        return false;

    sawChoice_ = true;
    const QString delta = content.toString();
    text_ += delta;
    const auto reason = choice.value(QStringLiteral("finish_reason"));
    QPointer<OpenAiChatBackend> self(this);
    const quint64 generation = generation_;
    if (!delta.isEmpty())
        emit textDelta(delta);
    if (!self || generation_ != generation)
        return true;

    if (!reason.isNull() && !reason.isUndefined()) {
        finishReason_ = reason.toString();
        if (finishReason_ == QStringLiteral("length"))
            return protocolError(error, tr("The assistant provider reached its response length limit."));
        if (finishReason_ == QStringLiteral("content_filter"))
            return protocolError(error, tr("The assistant provider blocked the response with its content filter."));
        if (finishReason_ != QStringLiteral("stop") && finishReason_ != QStringLiteral("tool_calls"))
            return protocolError(error, tr("The assistant provider reported an unsupported finish reason."));
    }
    return !plain || finishMessage(error);
}

bool OpenAiChatBackend::finishMessage(QString* error)
{
    if (!finishReason_.isEmpty() && (finishReason_ == QStringLiteral("tool_calls")) != !calls_.isEmpty())
        return protocolError(error, tr("The assistant provider returned an incomplete tool call response."));

    ChatMessage result;
    result.role = ChatMessage::Role::Assistant;
    result.text = text_;
    QSet<QString> ids;
    for (const PendingCall& call : std::as_const(calls_)) {
        if (call.id.trimmed().isEmpty() || call.name.trimmed().isEmpty() || ids.contains(call.id))
            return protocolError(error, tr("The assistant provider sent an incomplete or duplicate tool call."));
        const QJsonDocument arguments = QJsonDocument::fromJson(call.arguments);
        if (!arguments.isObject())
            return protocolError(error, tr("The assistant provider sent invalid JSON tool arguments."));
        ids.insert(call.id);
        result.toolCalls.append(ToolCall{call.id, call.name, arguments.object()});
    }

    cancel();
    emit finished(result);
    return true;
}

void OpenAiChatBackend::releaseReply()
{
    if (QNetworkReply* const reply = reply_.data()) {
        reply_.clear();
        disconnect(reply, nullptr, this, nullptr);
        reply->deleteLater();
        if (!reply->isFinished())
            reply->abort();
    }
}

void OpenAiChatBackend::cancel()
{
    ++generation_;
    timeout_->stop();
    sse_ = {};
    response_.clear();
    bytesReceived_ = 0;
    eventBytes_ = 0;
    redirectCount_ = 0;
    text_.clear();
    calls_.clear();
    finishReason_.clear();
    sawChoice_ = false;
    starting_ = false;
    done_ = true;
    releaseReply();
}

bool OpenAiChatBackend::isBusy() const
{
    return starting_ || !reply_.isNull();
}

void OpenAiChatBackend::fail(const QString& error)
{
    QString detail = error;
    if (reply_) {
        const QByteArray auth = reply_->request().rawHeader("Authorization");
        if (auth.startsWith("Bearer ") && auth.size() > 7)
            detail.replace(QString::fromUtf8(auth.sliced(7)), QStringLiteral("[redacted]"));
    }
    cancel();
    emit failed(detail.simplified().left(1024));
}

void FakeAssistantBackend::request(const QVector<ChatMessage>& conversation, const QVector<ToolSpec>& tools)
{
    if (busy_)
        return;
    requests_.append(conversation);
    catalogues_.append(tools);
    busy_ = true;
    const quint64 generation = ++generation_;
    QString error = std::exchange(failure_, {});
    ChatMessage reply;
    if (error.isEmpty()) {
        if (replies_.isEmpty())
            error = tr("No scripted assistant reply is available.");
        else
            reply = replies_.takeFirst();
    }

    QTimer::singleShot(0, this, [this, generation, error = std::move(error), reply = std::move(reply)] {
        if (generation_ != generation)
            return;
        if (!error.isEmpty()) {
            busy_ = false;
            emit failed(error);
            return;
        }
        QPointer<FakeAssistantBackend> self(this);
        if (!reply.text.isEmpty())
            emit textDelta(reply.text);
        if (!self || generation_ != generation)
            return;
        busy_ = false;
        emit finished(reply);
    });
}

void FakeAssistantBackend::cancel()
{
    ++generation_;
    busy_ = false;
}

} // namespace assistant
