#pragma once

#include "SolverRunJob.h"
#include "model/LoadControl.h"

struct SolverModelPreflightResult
{
    bool ready = false;
    bool cancelled = false;
    QString error;
    QJsonObject report;
};

// Read-only advisory admission of a copied UI request. The caller runs this on
// a worker. Provider queries run in the isolated host, never in the GUI process;
// this operation never solves, creates a job/history entry or writes results.
class SolverModelPreflight final
{
public:
    static SolverModelPreflightResult check(const SolverRunOptions&,
                                            const LoadControl& control = {});
};
