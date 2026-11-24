#ifndef NSKTSH_SOLVER_BUILD
#define NSKTSH_SOLVER_BUILD
#endif
#include "nsktsh_solver_api.h"
#include <cstring>
#include <thread>

namespace {
nsktsh_solver_string_v1 Text(const char* value)
{ return {value, static_cast<uint64_t>(std::strlen(value))}; }

int32_t NSKTSH_SOLVER_CALL WrongThread(const nsktsh_solver_input_v1* input,
    const nsktsh_solver_host_v1* host, nsktsh_solver_error_v1*)
{
    if (!input || !host) return NSKTSH_SOLVER_INVALID_INPUT;
    std::thread reporter([host, input] {
        host->progress(host->user, input->steps, input->steps,
            input->step_seconds * static_cast<double>(input->steps));
    });
    reporter.join();
    return NSKTSH_SOLVER_OK;
}
}

NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t abi, uint32_t size, nsktsh_solver_api_v1* out)
{
    if (abi != NSKTSH_SOLVER_ABI_V1) return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    if (!out || size < sizeof(*out)) return NSKTSH_SOLVER_INVALID_INPUT;
    *out = {NSKTSH_SOLVER_ABI_V1, static_cast<uint32_t>(sizeof(*out)), Text("wrong-thread"), Text("1.0.0"),
        Text("Wrong callback thread fixture"),
        NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION,
        WrongThread};
    return NSKTSH_SOLVER_OK;
}
