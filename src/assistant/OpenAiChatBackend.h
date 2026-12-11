#pragma once

#include "assistant/AssistantBackend.h"

#include <QByteArray>
#include <QPointer>

#include <functional>
#include <utility>

class QJsonArray;
class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QTimer;

namespace assistant {

// Server-sent events: feed raw bytes in any split (UTF-8 and lines may be cut
// anywhere), take complete events out. Only "data:" fields are kept.
class SseReader
{
public:
    void feed(const QByteArray& bytes);
    // Complete event payloads ("data" lines joined with '\n'), oldest first.
    QList<QByteArray> takeEvents();
    bool overflowed() const { return overflowed_; }

private:
    friend class OpenAiChatBackend;
    void consumeLine();
    bool hasPartialEvent() const { return !buffer_.isEmpty() || hasData_; }

    QByteArray buffer_;
    QByteArray data_;
    QList<QByteArray> events_;
    qsizetype queuedBytes_ = 0;
    bool firstLine_ = true;
    bool skipLineFeed_ = false;
    bool hasData_ = false;
    bool overflowed_ = false;
};

// OpenAI-compatible Chat Completions with tools and streaming
// (POST <baseUrl>/chat/completions, "stream": true). Works with OpenAI and with
// local servers that speak the same protocol on loopback. HTTPS is required
// except for 127.0.0.1/::1/localhost; a TLS error stops the request; redirects
// to another origin are refused so the key never leaves the configured host.
class OpenAiChatBackend final : public AssistantBackend
{
    Q_OBJECT

public:
    // `apiKey` is asked for at each request (from the credential store); an
    // empty key sends no Authorization header (local servers).
    OpenAiChatBackend(BackendProfile profile, std::function<QString()> apiKey, QObject* parent = nullptr);
    ~OpenAiChatBackend() override;

    void request(const QVector<ChatMessage>& conversation, const QVector<ToolSpec>& tools) override;
    void cancel() override;
    bool isBusy() const override;

    // The request body for `conversation` and `tools` (exposed for tests).
    QByteArray requestBody(const QVector<ChatMessage>& conversation, const QVector<ToolSpec>& tools) const;
    // Turns one SSE "data" payload into progress; returns false on a protocol error.
    // (Exposed for tests; request() feeds the network reply through it.)
    bool consumeEvent(const QByteArray& payload, QString* error);

private:
    void post(const QNetworkRequest& request, const QByteArray& body);
    void readReply(QNetworkReply* reply);
    void finishReply(QNetworkReply* reply, const QByteArray& requestBody);
    void releaseReply();
    void fail(const QString& error);
    bool consumeCalls(const QJsonArray& calls, bool plain, QString* error);
    bool finishMessage(QString* error);

    BackendProfile profile_;
    std::function<QString()> apiKey_;
    QNetworkAccessManager* network_ = nullptr;
    QPointer<QNetworkReply> reply_;
    QTimer* timeout_ = nullptr;
    SseReader sse_;
    QByteArray response_;
    qsizetype bytesReceived_ = 0;
    qsizetype eventBytes_ = 0;
    int redirectCount_ = 0;
    quint64 generation_ = 0;
    // Accumulated streamed reply: text and tool calls by index.
    QString text_;
    struct PendingCall { QString id, name; QByteArray arguments; };
    QVector<PendingCall> calls_;
    QString finishReason_;
    bool sawChoice_ = false;
    bool starting_ = false;
    bool done_ = false;
};

// A scripted backend for tests: each request() takes the next scripted reply
// and emits it after the event queue turns, like a network reply would.
class FakeAssistantBackend final : public AssistantBackend
{
    Q_OBJECT

public:
    using AssistantBackend::AssistantBackend;
    void script(QVector<ChatMessage> replies) { replies_ = std::move(replies); }
    void failNext(const QString& error) { failure_ = error; }
    void request(const QVector<ChatMessage>& conversation, const QVector<ToolSpec>& tools) override;
    void cancel() override;
    bool isBusy() const override { return busy_; }
    // What the session sent, for assertions.
    const QVector<QVector<ChatMessage>>& requests() const { return requests_; }
    const QVector<QVector<ToolSpec>>& toolCatalogues() const { return catalogues_; }

private:
    QVector<ChatMessage> replies_;
    QString failure_;
    QVector<QVector<ChatMessage>> requests_;
    QVector<QVector<ToolSpec>> catalogues_;
    bool busy_ = false;
    quint64 generation_ = 0;
};

} // namespace assistant
