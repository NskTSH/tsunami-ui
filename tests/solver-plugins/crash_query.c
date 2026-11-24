#ifndef NSKTSH_SOLVER_BUILD
#define NSKTSH_SOLVER_BUILD
#endif
#include "nsktsh_solver_api.h"

#include <stdlib.h>

/* Deliberately fatal native query: loading/inspection must be isolated too. */
NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t abi, uint32_t out_size, nsktsh_solver_api_v1* out)
{
    (void)abi;
    (void)out_size;
    (void)out;
    abort();
}
