#pragma once
#include "ScenarioRevisionLedger.h"
#include "model/LoadControl.h"

// TASK-ONLY worker implementation. No native/provider execution was performed.
// File observation/publication must execute off the application owner thread.
class CanonicalScenarioExport final
{
public:
    static std::shared_ptr<const ScenarioDiskRevision> observeDestination(
        const QString&,QString* error=nullptr,const LoadControl& control={},
        QByteArray* exactObservedBytes=nullptr);
    static std::shared_ptr<const ScenarioExportReceipt> publish(
        const std::shared_ptr<const ScenarioExportTicket>&,QString* error=nullptr,
        const LoadControl& control={});
    // Pure one-shot alternative when no worker started. Cannot race a claimed
    // publication into a false cancelled receipt.
    static std::shared_ptr<const ScenarioExportReceipt> cancelBeforeStart(
        const std::shared_ptr<const ScenarioExportTicket>&,QString* error=nullptr);
private:
    static std::shared_ptr<ScenarioExportReceipt> receipt(const ScenarioExportTicket&);
};
