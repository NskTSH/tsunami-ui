#include "RunSession.h"

RunSession::RunSession(QObject* parent)
    : QObject(parent)
{
}

void RunSession::reset()
{
    state_ = State::Idle;
    currentTimestep_ = 0;
    totalTimesteps_ = 0;
    exitCode_ = -1;
    parPath_.clear();
    bathymetryPath_.clear();
    simulatorPath_.clear();
    arguments_.clear();
    outputDir_.clear();
    log_.clear();
    startTime_ = {};
    endTime_ = {};
    telemetry_.reset();
    emit stateChanged(state_);
    emit progressChanged(currentTimestep_, totalTimesteps_);
    emit telemetryChanged();
}

void RunSession::setTelemetry(const RunTelemetry& telemetry)
{
    telemetry_ = telemetry;
    emit telemetryChanged();
}

void RunSession::setState(State s)
{
    if (state_ != s) {
        state_ = s;
        emit stateChanged(s);
    }
}

void RunSession::setCurrentTimestep(int t)
{
    currentTimestep_ = t;
    emit progressChanged(currentTimestep_, totalTimesteps_);
}

void RunSession::appendLog(const QString& text)
{
    log_ += text;
    emit logAppended(text);
}
