#ifndef NSKTSH_SOLVER_BUILD
#define NSKTSH_SOLVER_BUILD
#endif
#include "nsktsh_solver_api.h"

NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v1* out)
{
    (void)requested_abi;
    if (out && out_size >= sizeof(*out)) {
        out->abi_version = NSKTSH_SOLVER_ABI_V1 + 1;
        out->struct_size = (uint32_t)sizeof(*out);
    }
    return NSKTSH_SOLVER_UNSUPPORTED_ABI;
}
