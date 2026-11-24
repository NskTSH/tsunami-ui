#pragma once

#include "model/GaugeDefinition.h"
#include "model/LoadControl.h"
#include "model/RunProfile.h"
#include "nsktsh_solver_api_v2.h"

#include <QJsonObject>
#include <memory>

class PreparedSolverInput;

// Owned point IDs and typed output policy. The base grid/mesh/settings views
// borrow the already immutable PreparedSolverInput, which must remain alive
// through the synchronous solve together with this object.
class PreparedSolverPorts final
{
public:
    static constexpr quint64 DefaultMaximumBytes = 512ULL * 1024 * 1024;
    static std::shared_ptr<PreparedSolverPorts> prepare(
        const PreparedSolverInput& prepared, const QList<GaugeDefinition>& projectGauges,
        const RunProfile& requestedProfile, QString* error = nullptr,
        const LoadControl& control = {}, quint64 maximumBytes = DefaultMaximumBytes);
    ~PreparedSolverPorts();
    PreparedSolverPorts(const PreparedSolverPorts&) = delete;
    PreparedSolverPorts& operator=(const PreparedSolverPorts&) = delete;

    const nsktsh_solver_input_v2& abi() const;
    bool requiresV2() const;
    QJsonObject effectiveOutput() const;

private:
    PreparedSolverPorts();
    struct Storage;
    std::unique_ptr<Storage> storage_;
};
