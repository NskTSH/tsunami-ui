#include "assistant/AssistantSession.h"

#include <QByteArray>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace assistant {
namespace {

constexpr qsizetype maximumToolContentBytes = 64 * 1024;
constexpr qsizetype maximumPartialReplyLength = 8 * 1024 * 1024;

QString boundedToolContent(QString content)
{
    const QByteArray bytes = QStringView(content).first(std::min(content.size(), maximumToolContentBytes)).toUtf8();
    if (content.size() <= maximumToolContentBytes && bytes.size() <= maximumToolContentBytes)
        return content;

    constexpr QByteArrayView marker = "\n[Tool result truncated]";
    qsizetype end = maximumToolContentBytes - marker.size();
    while ((static_cast<unsigned char>(bytes.at(end)) & 0xC0) == 0x80)
        --end;
    return QString::fromUtf8(bytes.constData(), end) + QString::fromLatin1(marker);
}

} // namespace

AssistantSession::AssistantSession(AssistantBackend* backend, const AssistantToolRegistry* tools, QObject* parent)
    : QObject(parent), backend_(backend), tools_(tools)
{
}

void AssistantSession::setSystemPrompt(const QString& text)
{
    systemPrompt_ = text;
}

void AssistantSession::setMaximumToolRounds(int rounds)
{
    maximumToolRounds_ = std::max(1, rounds);
}

void AssistantSession::setConversation(const QVector<ChatMessage>& messages)
{
    if (state_ == State::Idle && !finishing_)
        conversation_ = messages;
}

bool AssistantSession::send(const QString& userText)
{
    if (state_ != State::Idle || finishing_ || !backend_ || backend_->isBusy())
        return false;

    const auto turn = ++turnId_;
    remainingExchanges_ = maximumToolRounds_;
    agentCallsLeft_ = maximumToolRounds_;
    turnPrompt_ = systemPrompt_;
    state_ = State::WaitingModel;
    addMessage({ChatMessage::Role::User, userText, {}, {}});
    if (turn == turnId_ && state_ == State::WaitingModel) {
        emit stateChanged(State::WaitingModel);
        requestModel(turn);
    }
    return true;
}

void AssistantSession::stop()
{
    if (state_ == State::Idle || stopping_ || finishing_)
        return;

    stopping_ = true;
    disconnectExchange();
    if (backend_)
        backend_->cancel();
    if (!deferringStop_)
        finishStopped();
}

void AssistantSession::approve(const QString& callId)
{
    if (state_ != State::WaitingApproval || stopping_ || approvalId_.isEmpty() || callId != approvalId_)
        return;

    approvalId_.clear();
    const auto turn = turnId_;
    const auto run = std::exchange(approvedExecutor_, {});
    if (!agentApproval_.ticket.isEmpty()) {
        const AgentCall agentCall = std::exchange(agentApproval_, {});
        runAgentCall(turn, agentCall, run);
        processAgentCalls(turn);
        return;
    }
    const ToolCall call = pendingCalls_.at(pendingResults_.size());
    execute(call, run);
    processCalls(turn);
}

void AssistantSession::reject(const QString& callId, const QString& reason)
{
    if (state_ != State::WaitingApproval || stopping_ || approvalId_.isEmpty() || callId != approvalId_)
        return;

    approvalId_.clear();
    approvedExecutor_ = {};
    const auto turn = turnId_;
    const QString declined = reason.isEmpty() ? QStringLiteral("The user declined.")
                                              : QStringLiteral("The user declined: %1").arg(reason);
    if (!agentApproval_.ticket.isEmpty()) {
        const AgentCall agentCall = std::exchange(agentApproval_, {});
        answerAgent(agentCall.ticket, {agentCall.call.id, false, declined});
        setState(State::WaitingModel);
        processAgentCalls(turn);
        return;
    }
    const ToolCall call = pendingCalls_.at(pendingResults_.size());
    queueToolResult(call, declined);
    processCalls(turn);
}

void AssistantSession::setState(State state)
{
    if (state_ != state) {
        state_ = state;
        emit stateChanged(state);
    }
}

void AssistantSession::addMessage(ChatMessage message)
{
    conversation_.append(message);
    emit messageAdded(message);
}

void AssistantSession::requestModel(quint64 turn)
{
    if (turn != turnId_ || state_ == State::Idle || stopping_)
        return;
    if (!backend_) {
        finish(Outcome::Failed, tr("The assistant backend is unavailable."));
        return;
    }
    if (remainingExchanges_ == 0) {
        finish(Outcome::RoundLimit, QStringLiteral("The tool round limit was reached."));
        return;
    }

    --remainingExchanges_;
    setState(State::WaitingModel);
    if (turn != turnId_ || state_ != State::WaitingModel || stopping_)
        return;
    if (!backend_) {
        finish(Outcome::Failed, tr("The assistant backend is unavailable."));
        return;
    }

    // Disconnecting does not remove Qt signal deliveries already queued for this receiver.
    const auto exchange = ++exchangeId_;
    // An agent backend keeps its exchange open while its tool calls run or wait
    // for approval, so the exchange stays current in any state of the turn.
    const auto current = [this, turn, exchange] {
        return turn == turnId_ && exchange == exchangeId_
            && state_ != State::Idle && !stopping_;
    };
    exchangeConnections_ = {
        connect(backend_, &AssistantBackend::textDelta, this, [this, current](const QString& text) {
            if (!current())
                return;
            const auto length = std::min(text.size(), maximumPartialReplyLength - partialReply_.size());
            partialReply_.append(QStringView(text).first(length));
            emit textDelta(text);
        }, Qt::QueuedConnection),
        connect(backend_, &AssistantBackend::finished, this, [this, turn, current](const ChatMessage& reply) {
            if (!current())
                return;
            withdrawAgentCalls();
            // Its signals may have stopped this turn (and even begun the next).
            if (current())
                acceptReply(turn, reply);
        }, Qt::QueuedConnection),
        connect(backend_, &AssistantBackend::failed, this, [this, current](const QString& error) {
            if (current())
                finish(Outcome::Failed, error);
        }, Qt::QueuedConnection),
        connect(backend_, &AssistantBackend::toolCallRequested, this,
                [this, turn, current](const QString& ticket, const ToolCall& call) {
            if (!current()) {
                answerAgent(ticket, {call.id, false, QStringLiteral("Tool call stopped.")});
                return;
            }
            agentQueue_.append({ticket, call});
            processAgentCalls(turn);
        }, Qt::QueuedConnection),
        connect(backend_, &AssistantBackend::toolCallCancelled, this, [this, current](const QString& ticket) {
            if (current())
                cancelAgentCall(ticket);
        }, Qt::QueuedConnection),
    };
    auto messages = conversation_;
    if (!turnPrompt_.isEmpty())
        messages.prepend({ChatMessage::Role::System, turnPrompt_, {}, {}});
    backend_->request(messages, tools_ ? tools_->specs() : QVector<ToolSpec>{});
}

void AssistantSession::disconnectExchange()
{
    ++exchangeId_;
    for (const auto& connection : std::as_const(exchangeConnections_))
        disconnect(connection);
    exchangeConnections_.clear();
}

void AssistantSession::acceptReply(quint64 turn, const ChatMessage& reply)
{
    disconnectExchange();
    for (const auto& call : reply.toolCalls) {
        if (call.id.isEmpty() || seenCallIds_.contains(call.id)) {
            finish(Outcome::Failed, tr("The assistant returned a missing or repeated tool call ID."));
            return;
        }
        seenCallIds_.insert(call.id);
    }

    partialReply_.clear();
    pendingCalls_ = reply.toolCalls;
    addMessage({ChatMessage::Role::Assistant, reply.text, reply.toolCalls, {}});
    if (turn != turnId_ || state_ == State::Idle || stopping_)
        return;

    if (pendingCalls_.isEmpty())
        finish(Outcome::Answered);
    else
        processCalls(turn);
}

void AssistantSession::processCalls(quint64 turn)
{
    while (turn == turnId_ && state_ != State::Idle && !stopping_) {
        if (pendingResults_.size() == pendingCalls_.size()) {
            publishToolResults();
            if (stopping_)
                finishStopped();
            else
                requestModel(turn);
            return;
        }

        const ToolCall call = pendingCalls_.at(pendingResults_.size());
        const AssistantTool* registered = tools_ ? tools_->find(call.name) : nullptr;
        if (!registered) {
            queueToolResult(call, QStringLiteral("Unknown tool '%1'.").arg(call.name));
            continue;
        }
        const AssistantTool tool = *registered;
        QString error;
        if (!AssistantToolRegistry::validate(tool.spec.parameters, call.arguments, &error)) {
            queueToolResult(call, QStringLiteral("Invalid arguments: %1").arg(error));
            continue;
        }
        if (tool.spec.effect == ToolEffect::Read) {
            execute(call, tool.execute);
            continue;
        }

        ToolPreview preview;
        try {
            preview = tool.preview(call.arguments);
        } catch (...) {
            preview = {false, {}, QStringLiteral("The tool preview failed.")};
        }
        if (turn != turnId_ || state_ == State::Idle || stopping_)
            return;
        if (!preview.ok) {
            queueToolResult(call, preview.error.isEmpty() ? QStringLiteral("The tool preview failed.") : preview.error);
            continue;
        }

        setState(State::WaitingApproval);
        if (turn == turnId_ && state_ == State::WaitingApproval && !stopping_) {
            // Some providers reuse call IDs in later turns. An old UI decision
            // must never match a new approval for the same provider ID.
            QString approvalId = call.id;
            while (issuedApprovalIds_.contains(approvalId))
                approvalId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            issuedApprovalIds_.insert(approvalId);
            approvalId_ = approvalId;
            approvedExecutor_ = tool.execute;
            emit approvalRequested(approvalId, call.name, preview.summary);
        }
        return;
    }
}

void AssistantSession::execute(const ToolCall& call, const ToolExecutor& run)
{
    const auto turn = turnId_;
    setState(State::RunningTool);
    if (turn != turnId_ || state_ != State::RunningTool || stopping_)
        return;

    // A synchronous tool can process GUI events. If it receives Stop, record its
    // actual result before filling in the calls that have not started.
    deferringStop_ = true;
    emit toolStarted(call.id, call.name, call.arguments);
    ToolResult result;
    if (stopping_) {
        result = {call.id, false, tr("Tool call stopped.")};
    } else {
        try {
            result = run(call.arguments);
        } catch (...) {
            result.ok = false;
        }
    }
    if (!result.ok && result.content.isEmpty())
        result.content = tr("The tool failed during execution.");
    result.content = queueToolResult(call, std::move(result.content));
    emit toolFinished(call.id, call.name, result.ok, result.content);
    deferringStop_ = false;
    if (stopping_)
        finishStopped();
}

void AssistantSession::processAgentCalls(quint64 turn)
{
    const auto stopped = [](const ToolCall& call) {
        return ToolResult{call.id, false, QStringLiteral("Tool call stopped.")};
    };
    while (turn == turnId_ && state_ != State::Idle && !stopping_ && !agentRunning_
           && agentApproval_.ticket.isEmpty() && !agentQueue_.isEmpty()) {
        const AgentCall next = agentQueue_.takeFirst();
        const ToolCall& call = next.call;
        // The agent runs its own loop; the profile's step limit still holds.
        if (agentCallsLeft_ <= 0) {
            answerAgent(next.ticket, {call.id, false,
                                      QStringLiteral("The tool step limit of this answer was reached. "
                                                     "Answer with what you have; the user can ask you to continue.")});
            continue;
        }
        --agentCallsLeft_;
        const AssistantTool* registered = tools_ ? tools_->find(call.name) : nullptr;
        if (!registered) {
            answerAgent(next.ticket, {call.id, false, QStringLiteral("Unknown tool '%1'.").arg(call.name)});
            continue;
        }
        const AssistantTool tool = *registered;
        QString error;
        if (!AssistantToolRegistry::validate(tool.spec.parameters, call.arguments, &error)) {
            answerAgent(next.ticket, {call.id, false, QStringLiteral("Invalid arguments: %1").arg(error)});
            continue;
        }
        if (tool.spec.effect == ToolEffect::Read) {
            runAgentCall(turn, next, tool.execute);
            continue;
        }

        ToolPreview preview;
        try {
            preview = tool.preview(call.arguments);
        } catch (...) {
            preview = {false, {}, QStringLiteral("The tool preview failed.")};
        }
        if (turn != turnId_ || state_ == State::Idle || stopping_) {
            answerAgent(next.ticket, stopped(call));
            return;
        }
        if (!preview.ok) {
            answerAgent(next.ticket, {call.id, false,
                                      preview.error.isEmpty() ? QStringLiteral("The tool preview failed.") : preview.error});
            continue;
        }

        // Taken before the state signal, so a call delivered from inside it waits in the queue.
        agentApproval_ = next;
        setState(State::WaitingApproval);
        if (turn != turnId_ || state_ != State::WaitingApproval || stopping_ || agentApproval_.ticket != next.ticket) {
            if (agentApproval_.ticket == next.ticket)
                agentApproval_ = {};
            answerAgent(next.ticket, stopped(call));
            return;
        }
        QString approvalId = call.id;
        while (approvalId.isEmpty() || issuedApprovalIds_.contains(approvalId))
            approvalId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        issuedApprovalIds_.insert(approvalId);
        approvalId_ = approvalId;
        approvedExecutor_ = tool.execute;
        emit approvalRequested(approvalId, call.name, preview.summary);
        return;
    }
}

void AssistantSession::runAgentCall(quint64 turn, const AgentCall& agentCall, const ToolExecutor& run)
{
    const ToolCall& call = agentCall.call;
    setState(State::RunningTool);
    if (turn != turnId_ || state_ != State::RunningTool || stopping_) {
        answerAgent(agentCall.ticket, {call.id, false, QStringLiteral("Tool call stopped.")});
        return;
    }

    // As in execute(): a tool that processes events may receive Stop.
    agentRunning_ = true;
    deferringStop_ = true;
    emit toolStarted(call.id, call.name, call.arguments);
    ToolResult result;
    if (stopping_) {
        result = {call.id, false, tr("Tool call stopped.")};
    } else {
        try {
            result = run(call.arguments);
        } catch (...) {
            result.ok = false;
        }
    }
    if (!result.ok && result.content.isEmpty())
        result.content = tr("The tool failed during execution.");
    result.callId = call.id;
    result.content = boundedToolContent(std::move(result.content));
    emit toolFinished(call.id, call.name, result.ok, result.content);
    answerAgent(agentCall.ticket, result);
    agentRunning_ = false;
    deferringStop_ = false;
    if (stopping_) {
        finishStopped();
        return;
    }
    if (turn == turnId_ && state_ == State::RunningTool)
        setState(State::WaitingModel);
}

void AssistantSession::answerAgent(const QString& ticket, const ToolResult& result)
{
    if (backend_)
        backend_->completeToolCall(ticket, result);
}

void AssistantSession::cancelAgentCall(const QString& ticket)
{
    if (!ticket.isEmpty() && agentApproval_.ticket == ticket) {
        agentApproval_ = {};
        approvedExecutor_ = {};
        if (!approvalId_.isEmpty())
            emit approvalWithdrawn(std::exchange(approvalId_, {}));
        const auto turn = turnId_;
        if (state_ == State::WaitingApproval && !stopping_)
            setState(State::WaitingModel);
        processAgentCalls(turn);
        return;
    }
    agentQueue_.removeIf([&ticket](const AgentCall& queued) { return queued.ticket == ticket; });
}

void AssistantSession::withdrawAgentCalls()
{
    const QString stopped = QStringLiteral("Tool call stopped.");
    if (!agentApproval_.ticket.isEmpty()) {
        const AgentCall open = std::exchange(agentApproval_, {});
        approvedExecutor_ = {};
        if (!approvalId_.isEmpty())
            emit approvalWithdrawn(std::exchange(approvalId_, {}));
        answerAgent(open.ticket, {open.call.id, false, stopped});
    }
    const auto queued = std::exchange(agentQueue_, {});
    for (const AgentCall& call : queued)
        answerAgent(call.ticket, {call.call.id, false, stopped});
}

QString AssistantSession::queueToolResult(const ToolCall& call, QString content)
{
    content = boundedToolContent(std::move(content));
    pendingResults_.append({ChatMessage::Role::Tool, content, {}, call.id});
    return content;
}

void AssistantSession::publishToolResults()
{
    pendingCalls_.clear();
    const auto results = std::exchange(pendingResults_, {});
    conversation_.append(results);
    deferringStop_ = true;
    for (const auto& result : results)
        emit messageAdded(result);
    deferringStop_ = false;
}

void AssistantSession::finishStopped()
{
    if (!approvalId_.isEmpty())
        emit approvalWithdrawn(std::exchange(approvalId_, {}));
    while (pendingResults_.size() < pendingCalls_.size()) {
        const ToolCall& call = pendingCalls_.at(pendingResults_.size());
        queueToolResult(call, QStringLiteral("Tool call stopped."));
    }
    publishToolResults();
    finish(Outcome::Stopped);
}

void AssistantSession::finish(Outcome outcome, const QString& detail)
{
    finishing_ = true;
    disconnectExchange();
    withdrawAgentCalls();
    if (!partialReply_.isEmpty())
        addMessage({ChatMessage::Role::Assistant, std::exchange(partialReply_, {}), {}, {}});
    pendingCalls_.clear();
    seenCallIds_.clear();
    pendingResults_.clear();
    approvalId_.clear();
    approvedExecutor_ = {};
    turnPrompt_.clear();
    stopping_ = false;
    setState(State::Idle);
    finishing_ = false;
    emit turnFinished(outcome, detail);
}

} // namespace assistant
