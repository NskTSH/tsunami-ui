#pragma once

#include "assistant/AssistantBackend.h"
#include "assistant/AssistantToolRegistry.h"

#include <QObject>
#include <QPointer>
#include <QSet>

namespace assistant {

// One conversation and its turn loop: user message -> model -> tool calls ->
// results -> model ... until the model answers without calls, the round limit
// is reached, the user stops it, or an error ends it. Read tools run at once;
// a change waits for approve() or reject() of exactly that call. Every turn
// ends with exactly one turnFinished.
class AssistantSession : public QObject
{
    Q_OBJECT

public:
    enum class State { Idle, WaitingModel, WaitingApproval, RunningTool };
    Q_ENUM(State)
    enum class Outcome { Answered, Stopped, Failed, RoundLimit };
    Q_ENUM(Outcome)

    // The session neither owns the backend nor the registry; both must outlive it.
    AssistantSession(AssistantBackend* backend, const AssistantToolRegistry* tools, QObject* parent = nullptr);

    void setSystemPrompt(const QString& text);
    void setMaximumToolRounds(int rounds);
    // Restores an earlier conversation (no tool calls are replayed).
    void setConversation(const QVector<ChatMessage>& messages);
    const QVector<ChatMessage>& conversation() const { return conversation_; }
    State state() const { return state_; }
    quint64 turnId() const { return turnId_; }

    // Starts a turn; refused (false) while one is running.
    bool send(const QString& userText);
    // Ends the running turn: the backend is cancelled, a pending approval is
    // withdrawn and no further tool of this turn runs.
    void stop();
    // The user's decision on the pending change (callId from approvalRequested).
    void approve(const QString& callId);
    void reject(const QString& callId, const QString& reason = {});

signals:
    void stateChanged(assistant::AssistantSession::State state);
    void textDelta(const QString& text);
    void messageAdded(const assistant::ChatMessage& message);
    // A change waits for the user; `summary` comes from the tool's preview.
    void approvalRequested(const QString& callId, const QString& toolName, const QString& summary);
    void approvalWithdrawn(const QString& callId);
    // Before and after any tool runs (read or approved change).
    void toolStarted(const QString& callId, const QString& toolName, const QJsonObject& arguments);
    void toolFinished(const QString& callId, const QString& toolName, bool ok, const QString& content);
    void turnFinished(assistant::AssistantSession::Outcome outcome, const QString& detail);

private:
    using ToolExecutor = decltype(AssistantTool::execute);
    // A tool call a command line agent made in the middle of an exchange.
    struct AgentCall
    {
        QString ticket;
        ToolCall call;
    };

    void setState(State state);
    void addMessage(ChatMessage message);
    void requestModel(quint64 turn);
    void disconnectExchange();
    void acceptReply(quint64 turn, const ChatMessage& reply);
    void processCalls(quint64 turn);
    void execute(const ToolCall& call, const ToolExecutor& run);
    // Agent calls run one at a time; a change waits for approve()/reject().
    void processAgentCalls(quint64 turn);
    void runAgentCall(quint64 turn, const AgentCall& agentCall, const ToolExecutor& run);
    void answerAgent(const QString& ticket, const ToolResult& result);
    void cancelAgentCall(const QString& ticket);
    // Answers every agent call still open with "stopped" (the exchange ended).
    void withdrawAgentCalls();
    QString queueToolResult(const ToolCall& call, QString content);
    void publishToolResults();
    void finishStopped();
    void finish(Outcome outcome, const QString& detail = {});

    QPointer<AssistantBackend> backend_;
    const AssistantToolRegistry* tools_;
    QVector<ChatMessage> conversation_;
    QString systemPrompt_;
    QString turnPrompt_;
    State state_ = State::Idle;
    quint64 turnId_ = 0;
    quint64 exchangeId_ = 0;
    int maximumToolRounds_ = BackendProfile{}.maximumToolRounds;
    int remainingExchanges_ = 0;
    QVector<QMetaObject::Connection> exchangeConnections_;
    QVector<ToolCall> pendingCalls_;
    QVector<ChatMessage> pendingResults_;
    QSet<QString> seenCallIds_;
    QSet<QString> issuedApprovalIds_;
    QString approvalId_;
    ToolExecutor approvedExecutor_;
    QVector<AgentCall> agentQueue_;
    AgentCall agentApproval_;      // the agent call waiting for the user (ticket empty when none)
    bool agentRunning_ = false;
    int agentCallsLeft_ = 0;       // tool calls an agent may still make in this turn
    QString partialReply_;
    bool deferringStop_ = false;
    bool stopping_ = false;
    bool finishing_ = false;
};

} // namespace assistant
