#ifndef NSKTSH_SOLVER_BUILD
#define NSKTSH_SOLVER_BUILD
#endif
#include "nsktsh_solver_api.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

static int crash_on_unload = 0;

/* The library owner unloads only after the package's atomic publication. This
 * mode exercises death between that commit point and the durable outcome. */
#if defined(_WIN32)
BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)instance;
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH && crash_on_unload) abort();
    return TRUE;
}
#else
__attribute__((destructor)) static void unload_fixture(void)
{
    if (crash_on_unload) abort();
}
#endif

static nsktsh_solver_string_v1 text(const char* value)
{
    nsktsh_solver_string_v1 result = {value, (uint64_t)strlen(value)};
    return result;
}

static int32_t NSKTSH_SOLVER_CALL crash_solve(const nsktsh_solver_input_v1* input,
    const nsktsh_solver_host_v1* host, nsktsh_solver_error_v1* error)
{
    (void)error;
    if (input && input->snapshot_interval_steps == UINT64_C(778)) {
        /* A DLL cannot claim completion through the private control channel.
         * The parent must reject this wrong-token claim and reap this worker. */
        const char forged[] = "{\"format\":\"nsktsh-solver-host-message\",\"schema_version\":1,\"token\":\"wrong-token\",\"sequence\":\"999\",\"kind\":\"finished\",\"payload\":{\"succeeded\":true}}\n";
        (void)fwrite(forged, 1, sizeof(forged) - 1, stdout);
        (void)fflush(stdout);
        for (;;) {
#if defined(_WIN32)
            Sleep(1000);
#else
            sleep(1);
#endif
        }
    }
    if (input && host && input->snapshot_interval_steps == UINT64_C(777)) {
        const nsktsh_solver_grid_v1* root;
        nsktsh_solver_frame_v1 frame;
        double* values;
        if (!input->grids || input->grid_count != 1 || !host->frame || !host->progress)
            return NSKTSH_SOLVER_INVALID_INPUT;
        root = &input->grids[0];
        if (root->value_count == 0 || root->value_count > UINT64_C(1000000))
            return NSKTSH_SOLVER_INVALID_INPUT;
        values = (double*)calloc((size_t)root->value_count, sizeof(double));
        if (!values) return NSKTSH_SOLVER_FAILED;
        memset(&frame, 0, sizeof(frame));
        frame.struct_size = (uint32_t)sizeof(frame);
        frame.quantity = text("water_surface_elevation");
        frame.units = text("m");
        frame.rows = root->rows; frame.columns = root->columns;
        frame.values = values; frame.value_count = root->value_count;
        if (!host->progress(host->user, 0, input->steps, 0.0) || !host->frame(host->user, &frame)) {
            free(values);
            return NSKTSH_SOLVER_CANCELLED;
        }
        frame.timestep = input->steps;
        frame.time_seconds = (double)input->steps * input->step_seconds;
        if (!host->progress(host->user, input->steps, input->steps, frame.time_seconds) || !host->frame(host->user, &frame)) {
            free(values);
            return NSKTSH_SOLVER_CANCELLED;
        }
        free(values);
        crash_on_unload = 1;
        return NSKTSH_SOLVER_OK;
    }
    if (input && host && host->progress)
        host->progress(host->user, UINT64_C(0), input->steps, 0.0);
    abort();
}

NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t abi, uint32_t out_size, nsktsh_solver_api_v1* out)
{
    if (abi != NSKTSH_SOLVER_ABI_V1) return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    if (!out || out_size < sizeof(*out)) return NSKTSH_SOLVER_INVALID_INPUT;
    memset(out, 0, sizeof(*out));
    out->abi_version = NSKTSH_SOLVER_ABI_V1;
    out->struct_size = (uint32_t)sizeof(*out);
    out->solver_id = text("crash-solve");
    out->solver_version = text("1.0.0");
    out->display_name = text("Fatal solve fixture");
    out->capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID |
        NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    out->solve = crash_solve;
    return NSKTSH_SOLVER_OK;
}
