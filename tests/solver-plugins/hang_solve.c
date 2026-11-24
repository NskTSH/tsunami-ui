#ifndef NSKTSH_SOLVER_BUILD
#define NSKTSH_SOLVER_BUILD
#endif
#include "nsktsh_solver_api.h"

#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

static nsktsh_solver_string_v1 text(const char* value)
{
    nsktsh_solver_string_v1 result = {value, (uint64_t)strlen(value)};
    return result;
}

static int32_t NSKTSH_SOLVER_CALL hang_solve(const nsktsh_solver_input_v1* input,
    const nsktsh_solver_host_v1* host, nsktsh_solver_error_v1* error)
{
    (void)error;
    if (input && host && host->progress)
        host->progress(host->user, UINT64_C(0), input->steps, 0.0);
    /* Deliberately ignores cancellation to exercise the parent kill deadline. */
    for (;;) {
#if defined(_WIN32)
        Sleep(1000);
#else
        sleep(1);
#endif
    }
}

NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t abi, uint32_t out_size, nsktsh_solver_api_v1* out)
{
    if (abi != NSKTSH_SOLVER_ABI_V1) return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    if (!out || out_size < sizeof(*out)) return NSKTSH_SOLVER_INVALID_INPUT;
    memset(out, 0, sizeof(*out));
    out->abi_version = NSKTSH_SOLVER_ABI_V1;
    out->struct_size = (uint32_t)sizeof(*out);
    out->solver_id = text("hang-solve");
    out->solver_version = text("1.0.0");
    out->display_name = text("Non-cooperative solve fixture");
    out->capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID |
        NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    out->solve = hang_solve;
    return NSKTSH_SOLVER_OK;
}
