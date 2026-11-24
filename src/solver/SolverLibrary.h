#pragma once

#include <nsktsh_solver_api_v3.h>

#include <QString>
#include <memory>
#include <mutex>

class QLibrary;

// Copied numerical capabilities only. Safe to obtain from an isolated host;
// contains no module handle, entry point, borrowed text or native pointers.
struct SolverCapabilityDescriptor
{
    uint32_t abiVersion = 0;
    uint64_t capabilities = 0;
    uint32_t gaugeEvaluationMethod = 0;
    uint64_t nativeBasisMask = 0;
    uint64_t rasterQuantityMask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
};

// An explicitly selected native module. Loading executes native library code;
// project opening/path editing must not call load() implicitly. Each solve
// keeps the module alive, and calls to the same canonical DLL are serialized.
class SolverLibrary final : public std::enable_shared_from_this<SolverLibrary>
{
public:
    static std::shared_ptr<SolverLibrary> load(const QString& path,
        QString* error = nullptr, const QString& requiredId = {});
    ~SolverLibrary();

    QString id() const { return id_; }
    QString solverId() const { return id_; }
    QString version() const { return version_; }
    QString solverVersion() const { return version_; }
    QString displayName() const { return displayName_; }
    QString filePath() const { return path_; }
    bool supportsV2() const { return apiV2_.solve != nullptr; }
    bool supportsV3() const { return apiV3_.solve != nullptr; }
    uint32_t abiVersion() const { return supportsV3() ? NSKTSH_SOLVER_ABI_V3 : supportsV2() ? NSKTSH_SOLVER_ABI_V2 : NSKTSH_SOLVER_ABI_V1; }
    uint64_t capabilities() const { return supportsV3() ? apiV3_.base.capabilities : supportsV2() ? apiV2_.capabilities : api_.capabilities; }
    uint32_t gaugeEvaluationMethod() const { return supportsV3() ? apiV3_.base.gauge_evaluation_method : supportsV2() ? apiV2_.gauge_evaluation_method : 0; }
    uint64_t nativeBasisMask() const { return supportsV3() ? apiV3_.base.native_basis_mask : supportsV2() ? apiV2_.native_basis_mask : 0; }
    uint64_t rasterQuantityMask() const { return supportsV3() ? apiV3_.base.raster_quantity_mask : supportsV2() ? apiV2_.raster_quantity_mask : NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA); }
    SolverCapabilityDescriptor capabilityDescriptor() const;
    static bool validateDescriptor(const SolverCapabilityDescriptor&, QString* error = nullptr);

    // The same request admission used by solve(), without loading a provider.
    // The descriptor names the entry-point ABI actually selected by the host.
    static bool validateCapabilities(const nsktsh_solver_input_v1&, const SolverCapabilityDescriptor&, QString* error = nullptr);
    static bool validateCapabilities(const nsktsh_solver_input_v2&, const SolverCapabilityDescriptor&, QString* error = nullptr);
    static bool validateCapabilities(const nsktsh_solver_input_v3&, const SolverCapabilityDescriptor&, QString* error = nullptr);

    bool validateCapabilities(const nsktsh_solver_input_v1& input,
                              QString* error = nullptr) const;
    int32_t solve(const nsktsh_solver_input_v1& input,
                  const nsktsh_solver_host_v1& host,
                  QString* error = nullptr) const;
    bool validateCapabilities(const nsktsh_solver_input_v2& input,
                              QString* error = nullptr) const;
    int32_t solve(const nsktsh_solver_input_v2& input,
                  const nsktsh_solver_host_v2& host,
                  QString* error = nullptr) const;
    bool validateCapabilities(const nsktsh_solver_input_v3& input,
                              QString* error = nullptr) const;
    int32_t solve(const nsktsh_solver_input_v3& input,
                  const nsktsh_solver_host_v3& host,
                  QString* error = nullptr) const;

    SolverLibrary(const SolverLibrary&) = delete;
    SolverLibrary& operator=(const SolverLibrary&) = delete;

private:
    SolverLibrary();
    std::unique_ptr<QLibrary> library_;
    std::shared_ptr<std::mutex> callMutex_;
    nsktsh_solver_api_v1 api_{};
    nsktsh_solver_api_v2 apiV2_{};
    nsktsh_solver_api_v3 apiV3_{};
    QString path_;
    QString id_;
    QString version_;
    QString displayName_;
};
