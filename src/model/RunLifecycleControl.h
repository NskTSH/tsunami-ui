#pragma once

#include "RunRequest.h"

#include <QString>

struct RunLifecycleWriteResult
{
    bool succeeded = false;
    QString code;
    QString error;
};

// Reusable, filesystem-backed lifecycle commands shared by the widget,
// recovery tools, and future service/CLI frontends.
class RunLifecycleControl
{
public:
    static RunLifecycleWriteResult requestCancellation(const RunRequest& request);
    static RunLifecycleWriteResult writeDispatchOutcome(
        const RunRequest& request,
        bool cancelled,
        const QString& code);
    static RunLifecycleWriteResult cancelQueued(const RunRequest& request);
};
