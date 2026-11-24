#ifndef NSKTSH_SOLVER_BUILD
#define NSKTSH_SOLVER_BUILD
#endif
#include "nsktsh_solver_api.h"
#include <string.h>

static uint32_t variant;

NSKTSH_SOLVER_EXPORT void NSKTSH_SOLVER_CALL nsktsh_solver_fixture_variant(uint32_t selected)
{ variant = selected; }

static int32_t NSKTSH_SOLVER_CALL never_solve(const nsktsh_solver_input_v1* input,
    const nsktsh_solver_host_v1* host, nsktsh_solver_error_v1* error)
{
    (void)input; (void)host; (void)error;
    return NSKTSH_SOLVER_FAILED;
}

NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v1* out)
{
    static const unsigned char invalid_utf8[] = {0xff};
    static const char id[] = "malformed";
    static const char version[] = "1.0.0";
    static const char name[] = "Malformed test fixture";
    if (requested_abi != NSKTSH_SOLVER_ABI_V1) return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    if (!out || out_size < sizeof(*out)) return NSKTSH_SOLVER_INVALID_INPUT;
    memset(out, 0, sizeof(*out));
    out->abi_version = NSKTSH_SOLVER_ABI_V1;
    out->struct_size = (uint32_t)sizeof(*out);
    out->solver_id.data = id; out->solver_id.size = sizeof(id) - 1;
    out->solver_version.data = version; out->solver_version.size = sizeof(version) - 1;
    out->display_name.data = name; out->display_name.size = sizeof(name) - 1;
    out->capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    out->solve = never_solve;
    switch (variant) {
    case 0: out->solve = NULL; break;
    case 1: out->capabilities &= ~NSKTSH_SOLVER_CAP_CANCELLATION; break;
    case 2: out->solver_id.data = (const char*)invalid_utf8; out->solver_id.size = sizeof(invalid_utf8); break;
    case 3: out->solver_id.size = UINT64_MAX; break;
    case 4: out->solver_id.data = "bad\nid"; out->solver_id.size = 6; break;
    case 5: out->solver_version.size = 0; break;
    case 6: out->struct_size -= 1; break;
    case 7: out->capabilities |= UINT64_C(1) << 63; break;
    case 8: out->capabilities &= ~NSKTSH_SOLVER_CAP_REGULAR_GRID; break;
    case 9: out->display_name.data = "bad\nname"; out->display_name.size = 8; break;
    default: out->solve = NULL; break;
    }
    return NSKTSH_SOLVER_OK;
}
