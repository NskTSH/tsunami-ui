#pragma once

#include "assistant/AssistantTypes.h"

#include <QObject>

namespace assistant {

// One model exchange at a time: the conversation so far and the tool catalogue
// go in; streamed text and one terminal signal (finished or failed) come out.
// Implementations never block the calling (GUI) thread.
//
// A command line agent (Claude Code, Codex) runs its own tool loop inside one
// exchange and reaches the tools over MCP: it asks the session for each call
// with toolCallRequested, the session runs it (after the user's approval for a
// change) and answers with completeToolCall; its reply has no tool calls.
class AssistantBackend : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;
    ~AssistantBackend() override = default;

    virtual void request(const QVector<ChatMessage>& conversation, const QVector<ToolSpec>& tools) = 0;
    // Stops the current exchange; no terminal signal follows a cancel.
    virtual void cancel() = 0;
    virtual bool isBusy() const = 0;
    // The answer to a toolCallRequested; unknown or withdrawn tickets are ignored.
    virtual void completeToolCall(const QString& ticket, const assistant::ToolResult& result)
    {
        Q_UNUSED(ticket)
        Q_UNUSED(result)
    }

signals:
    void textDelta(const QString& text);
    // The complete assistant message, with the tool calls it requests (if any).
    void finished(const assistant::ChatMessage& reply);
    void failed(const QString& error);
    // Agents: one tool call in the middle of the exchange (see the class comment).
    void toolCallRequested(const QString& ticket, const assistant::ToolCall& call);
    // Agents: the agent gave up a call it requested (its own stop or time limit).
    void toolCallCancelled(const QString& ticket);
    // Progress worth showing that is not part of the answer ("Starting Claude...").
    void statusChanged(const QString& text);
};

} // namespace assistant
