#ifndef NSKTSH_SOLVER_BUILD
#define NSKTSH_SOLVER_BUILD
#endif
#include "nsktsh_solver_api.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

/* No cancellation callback exists during query. The host deadline must win. */
NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t abi, uint32_t out_size, nsktsh_solver_api_v1* out)
{
    (void)abi;
    (void)out_size;
    (void)out;
    for (;;) {
#if defined(_WIN32)
        Sleep(1000);
#else
        sleep(1);
#endif
    }
}
