#ifndef NSKTSH_SOLVER_BUILD
#define NSKTSH_SOLVER_BUILD
#endif
#include "nsktsh_solver_api.h"
#include <string.h>

static nsktsh_solver_string_v1 text(const char* value)
{
    nsktsh_solver_string_v1 result = {value, (uint64_t)strlen(value)};
    return result;
}

static int32_t NSKTSH_SOLVER_CALL invalid_frame(const nsktsh_solver_input_v1* input,
    const nsktsh_solver_host_v1* host, nsktsh_solver_error_v1* error)
{
    const double only_one_value = 1.0;
    nsktsh_solver_frame_v1 frame;
    (void)error;
    if (!input || !host || !input->grids || !input->grid_count) return NSKTSH_SOLVER_INVALID_INPUT;
    if (input->snapshot_interval_steps == UINT64_C(999)) {
        uint32_t index;
        for (index = 0; index < UINT32_C(100000); ++index)
            host->progress(host->user, input->steps, input->steps, input->step_seconds * (double)input->steps);
    }
    host->progress(host->user, input->steps, input->steps, input->step_seconds * (double)input->steps);
    memset(&frame, 0, sizeof(frame));
    frame.struct_size = (uint32_t)sizeof(frame);
    frame.quantity = text("water_surface_elevation"); frame.units = text("m");
    frame.timestep = input->steps; frame.time_seconds = input->step_seconds * (double)input->steps;
    frame.rows = input->grids[0].rows; frame.columns = input->grids[0].columns;
    frame.values = &only_one_value;
    frame.value_count = 1; /* Shape claims a whole grid; buffer contains one cell. */
    host->frame(host->user, &frame);
    return NSKTSH_SOLVER_OK; /* Deliberately ignore rejection to test host latching. */
}

NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t abi, uint32_t out_size, nsktsh_solver_api_v1* out)
{
    if (abi != NSKTSH_SOLVER_ABI_V1) return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    if (!out || out_size < sizeof(*out)) return NSKTSH_SOLVER_INVALID_INPUT;
    memset(out, 0, sizeof(*out));
    out->abi_version = NSKTSH_SOLVER_ABI_V1; out->struct_size = (uint32_t)sizeof(*out);
    out->solver_id = text("invalid-frame"); out->solver_version = text("1.0.0");
    out->display_name = text("Invalid frame fixture");
    out->capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    out->solve = invalid_frame;
    return NSKTSH_SOLVER_OK;
}
