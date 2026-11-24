/* Contract example only: this deterministic depth-scaled signal is NOT a
 * tsunami/wave model and has no scientific or production qualification. */
#ifndef NSKTSH_SOLVER_BUILD
#define NSKTSH_SOLVER_BUILD
#endif
#include "nsktsh_solver_api.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static nsktsh_solver_string_v1 text(const char* value)
{
    nsktsh_solver_string_v1 result;
    result.data = value;
    result.size = (uint64_t)strlen(value);
    return result;
}

static int32_t failure(nsktsh_solver_error_v1* error, int32_t code, const char* message)
{
    if (error && error->struct_size == sizeof(*error)) {
        size_t length = strlen(message);
        if (length >= sizeof(error->message)) length = sizeof(error->message) - 1;
        error->code = code;
        memcpy(error->message, message, length);
        error->message[length] = '\0';
    }
    return code;
}

static int32_t NSKTSH_SOLVER_CALL solve_example(const nsktsh_solver_input_v1* input,
    const nsktsh_solver_host_v1* host, nsktsh_solver_error_v1* error)
{
    const nsktsh_solver_grid_v1* grid;
    double* values;
    uint64_t step;
    uint64_t index;
    if (!input || input->abi_version != NSKTSH_SOLVER_ABI_V1 || input->struct_size != sizeof(*input) ||
        !host || host->abi_version != NSKTSH_SOLVER_ABI_V1 || host->struct_size != sizeof(*host) ||
        !host->is_cancelled || !host->progress || !host->frame ||
        input->grid_count != 1 || !input->grids || input->mesh_count != 0 ||
        !isfinite(input->step_seconds) || input->step_seconds <= 0.0 ||
        input->steps == 0 ||
        !isfinite((double)input->steps * input->step_seconds))
        return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "SDK example requires one regular grid and finite run controls.");
    grid = &input->grids[0];
    if (grid->struct_size != sizeof(*grid) || grid->parent_index != -1 ||
        grid->rows == 0 || grid->columns == 0 || grid->rows > UINT64_C(64000000) / grid->columns ||
        grid->value_count != grid->rows * grid->columns || !grid->depth || !grid->valid ||
        grid->value_count > (uint64_t)(SIZE_MAX / sizeof(double)))
        return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "SDK example received an invalid or oversized grid.");
    if (host->is_cancelled(host->user)) return failure(error, NSKTSH_SOLVER_CANCELLED, "Cancelled.");
    values = (double*)malloc((size_t)grid->value_count * sizeof(double));
    if (!values) return failure(error, NSKTSH_SOLVER_FAILED, "SDK example could not allocate its private frame buffer.");
    if (host->log) host->log(host->user, text("SDK conformance signal; not a physical solver."));
    for (step = 0;; ++step) {
        const double time_seconds = (double)step * input->step_seconds;
        if (host->is_cancelled(host->user) || !host->progress(host->user, step, input->steps, time_seconds)) {
            free(values);
            return failure(error, NSKTSH_SOLVER_CANCELLED, "Host requested cancellation.");
        }
        if (step == input->steps || (input->snapshot_interval_steps > 0 &&
            (step == 0 || step % input->snapshot_interval_steps == 0))) {
            nsktsh_solver_frame_v1 frame;
            const double scale = 0.01 * (1.0 - (double)step / (double)input->steps);
            for (index = 0; index < grid->value_count; ++index) {
                if ((index & UINT64_C(1023)) == 0 && host->is_cancelled(host->user)) {
                    free(values);
                    return failure(error, NSKTSH_SOLVER_CANCELLED, "Host requested cancellation.");
                }
                if (!isfinite(grid->depth[index]) || grid->valid[index] > 1) {
                    free(values);
                    return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "SDK example requires finite prepared values and a binary mask.");
                }
                values[index] = grid->valid[index] ? grid->depth[index] * scale : 0.0;
            }
            memset(&frame, 0, sizeof(frame));
            frame.struct_size = (uint32_t)sizeof(frame);
            frame.quantity = text("water_surface_elevation");
            frame.units = text("m");
            frame.timestep = step;
            frame.time_seconds = time_seconds;
            frame.rows = grid->rows;
            frame.columns = grid->columns;
            frame.values = values;
            frame.value_count = grid->value_count;
            if (!host->frame(host->user, &frame)) {
                free(values);
                return failure(error, NSKTSH_SOLVER_CANCELLED, "Host rejected a frame or requested cancellation.");
            }
        }
        if (step == input->steps) break;
    }
    free(values);
    return failure(error, NSKTSH_SOLVER_OK, "");
}

NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v1* out)
{
    if (requested_abi != NSKTSH_SOLVER_ABI_V1) return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    if (!out || out_size < sizeof(*out) || out->struct_size != sizeof(*out)) return NSKTSH_SOLVER_INVALID_INPUT;
    memset(out, 0, sizeof(*out));
    out->abi_version = NSKTSH_SOLVER_ABI_V1;
    out->struct_size = (uint32_t)sizeof(*out);
    out->solver_id = text("sdk-example");
    out->solver_version = text("1.0.0");
    out->display_name = text("SDK conformance example (not physics)");
    out->capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    out->solve = solve_example;
    return NSKTSH_SOLVER_OK;
}
