#define NSKTSH_SOLVER_BUILD_V3
#define NSKTSH_SOLVER_BUILD
#include "nsktsh_solver_api_v3.h"
#include <string.h>

static uint32_t variant;
NSKTSH_SOLVER_V3_EXPORT void NSKTSH_SOLVER_CALL nsktsh_solver_fixture_variant(uint32_t selected)
{ variant = selected; }

static int32_t NSKTSH_SOLVER_CALL never_solve(const nsktsh_solver_input_v3* input,
    const nsktsh_solver_host_v3* host, nsktsh_solver_error_v1* error)
{ (void)input; (void)host; (void)error; return NSKTSH_SOLVER_FAILED; }

NSKTSH_SOLVER_V3_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query_v3(
    uint32_t abi, uint32_t capacity, nsktsh_solver_api_v3* out)
{
    if (abi != NSKTSH_SOLVER_ABI_V3) return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    if (!out || capacity != sizeof(*out)) return NSKTSH_SOLVER_INVALID_INPUT;
    memset(out, 0, sizeof(*out));
    out->abi_version = NSKTSH_SOLVER_ABI_V3;
    out->struct_size = (uint32_t)sizeof(*out);
    out->base.abi_version = NSKTSH_SOLVER_ABI_V2;
    out->base.struct_size = (uint32_t)sizeof(out->base);
    out->base.solver_id.data = "malformed-v3"; out->base.solver_id.size = 12;
    out->base.solver_version.data = "1.0.0"; out->base.solver_version.size = 5;
    out->base.display_name.data = "Malformed v3 fixture"; out->base.display_name.size = 20;
    out->base.capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT |
        NSKTSH_SOLVER_CAP_CANCELLATION | NSKTSH_SOLVER_CAP_RIGID_CELLS | NSKTSH_SOLVER_CAP_OBJECT_LOADS;
    out->base.raster_quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
    out->solve = never_solve;
    switch (variant) {
    case 0: out->solve = NULL; break;
    case 1: out->abi_version = NSKTSH_SOLVER_ABI_V2; break;
    case 2: out->struct_size -= 1; break;
    case 3: out->base.struct_size -= 1; break;
    case 4: out->base.capabilities |= UINT64_C(1) << 63; break;
    case 5: out->base.capabilities &= ~NSKTSH_SOLVER_CAP_CANCELLATION; break;
    case 6: out->base.solver_id.data = "bad\nid"; out->base.solver_id.size = 6; break;
    case 7: out->base.reserved = 1; break;
    default: out->base.solver_id.size = UINT64_MAX; break;
    }
    return NSKTSH_SOLVER_OK;
}

static int32_t NSKTSH_SOLVER_CALL older_solve(const nsktsh_solver_input_v1* input,
    const nsktsh_solver_host_v1* host, nsktsh_solver_error_v1* error)
{ (void)input; (void)host; (void)error; return NSKTSH_SOLVER_FAILED; }

/* Valid older descriptor makes every malformed-v3 case a downgrade control. */
NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t abi, uint32_t capacity, nsktsh_solver_api_v1* out)
{
    if (abi != NSKTSH_SOLVER_ABI_V1) return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    if (!out || capacity != sizeof(*out)) return NSKTSH_SOLVER_INVALID_INPUT;
    memset(out, 0, sizeof(*out));
    out->abi_version = NSKTSH_SOLVER_ABI_V1; out->struct_size = (uint32_t)sizeof(*out);
    out->solver_id.data = "malformed-v3"; out->solver_id.size = 12;
    out->solver_version.data = "1.0.0"; out->solver_version.size = 5;
    out->display_name.data = "Malformed v3 fixture"; out->display_name.size = 20;
    out->capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT |
        NSKTSH_SOLVER_CAP_CANCELLATION;
    out->solve = older_solve;
    return NSKTSH_SOLVER_OK;
}
