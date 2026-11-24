#ifndef NSKTSH_SOLVER_API_H
#define NSKTSH_SOLVER_API_H

/* Public C ABI v1. No Qt, STL, file I/O or allocator crosses this boundary.
 * All structs use the platform C ABI (no packing). Host and library must share
 * architecture/calling convention. UTF-8 strings have explicit byte lengths.
 * Input pointers are read-only and valid until solve returns. Output pointers
 * remain plugin-owned and are valid only during the synchronous callback.
 * No exceptions may cross this ABI. Callbacks run synchronously on the thread
 * calling solve, and must finish before solve returns. Internal solver worker
 * threads must marshal their reports back to that calling thread.
 */
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define NSKTSH_SOLVER_CALL __cdecl
#if defined(NSKTSH_SOLVER_BUILD)
#define NSKTSH_SOLVER_EXPORT __declspec(dllexport)
#else
#define NSKTSH_SOLVER_EXPORT
#endif
#else
#define NSKTSH_SOLVER_CALL
#define NSKTSH_SOLVER_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define NSKTSH_SOLVER_ABI_V1 UINT32_C(1)
#define NSKTSH_SOLVER_QUERY_SYMBOL "nsktsh_solver_query"
#define NSKTSH_SOLVER_CAP_REGULAR_GRID UINT64_C(1)
#define NSKTSH_SOLVER_CAP_GRID_HIERARCHY UINT64_C(2)
#define NSKTSH_SOLVER_CAP_TRIANGLE_MESH UINT64_C(4)
#define NSKTSH_SOLVER_CAP_RASTER_OUTPUT UINT64_C(8)
#define NSKTSH_SOLVER_CAP_CANCELLATION UINT64_C(16)

#define NSKTSH_SOLVER_OK INT32_C(0)
#define NSKTSH_SOLVER_CANCELLED INT32_C(1)
#define NSKTSH_SOLVER_INVALID_INPUT INT32_C(2)
#define NSKTSH_SOLVER_FAILED INT32_C(3)
#define NSKTSH_SOLVER_UNSUPPORTED_ABI INT32_C(4)

typedef struct nsktsh_solver_string_v1 {
    const char* data;
    uint64_t size;
} nsktsh_solver_string_v1;

typedef struct nsktsh_solver_grid_v1 {
    uint32_t struct_size;
    int32_t parent_index; /* -1 root; otherwise an earlier grid index. */
    nsktsh_solver_string_v1 id;
    uint64_t rows;
    uint64_t columns;
    /* ABI v1 coordinates/spacings are Cartesian metres; no implicit CRS transform. */
    double xll_corner;
    double yll_corner;
    double spacing_x;
    double spacing_y;
    /* Row-major north-first, metres, depth positive down. Land may be negative.
     * valid[i]==0 marks an absent sample; depth[i] is finite even then. */
    const double* depth;
    const uint8_t* valid;
    uint64_t value_count;
} nsktsh_solver_grid_v1;

typedef struct nsktsh_solver_mesh_v1 {
    uint32_t struct_size;
    uint32_t reserved;
    nsktsh_solver_string_v1 id;
    const double* xy; /* [x0,y0,x1,y1,...], finite Cartesian coordinates. */
    const double* node_depth; /* metres, positive down; one per node. */
    uint64_t node_count;
    const uint64_t* triangles; /* zero-based node indices [a,b,c,...]. */
    uint64_t triangle_count;
} nsktsh_solver_mesh_v1;

typedef struct nsktsh_solver_input_v1 {
    uint32_t abi_version;
    uint32_t struct_size;
    const nsktsh_solver_grid_v1* grids;
    uint64_t grid_count;
    const nsktsh_solver_mesh_v1* meshes;
    uint64_t mesh_count;
    /* Calculation settings only. UTF-8 JSON contains no project/input/output
     * paths. Host-owned numeric arrays above are the source of geometry/data. */
    nsktsh_solver_string_v1 settings_json;
    double step_seconds;
    uint64_t steps;
    /* Zero: emit only the final step (no initial/intermediate frames).
     * Positive: initial, interval multiples, and final step. Progress and
     * cancellation callbacks remain active independently of frame sampling. */
    uint64_t snapshot_interval_steps;
} nsktsh_solver_input_v1;

typedef struct nsktsh_solver_frame_v1 {
    uint32_t struct_size;
    /* ABI v1 visualization accepts raster output on root grid 0 only. A
     * hierarchy/mesh solver supplies that root-grid raster projection. Native
     * child-grid or unstructured output requires a future ABI extension. */
    uint32_t grid_index;
    nsktsh_solver_string_v1 quantity; /* e.g. water_surface_elevation. */
    nsktsh_solver_string_v1 units; /* e.g. m or m/s. */
    uint64_t timestep;
    double time_seconds;
    uint64_t rows;
    uint64_t columns;
    const double* values; /* row-major north-first, finite float64. */
    uint64_t value_count;
} nsktsh_solver_frame_v1;

typedef struct nsktsh_solver_host_v1 {
    uint32_t abi_version;
    uint32_t struct_size;
    void* user;
    int32_t (NSKTSH_SOLVER_CALL *is_cancelled)(void* user);
    /* Return 0 from a callback means stop: host rejected data or cancelled. */
    int32_t (NSKTSH_SOLVER_CALL *progress)(void* user, uint64_t step, uint64_t total, double time_seconds);
    int32_t (NSKTSH_SOLVER_CALL *frame)(void* user, const nsktsh_solver_frame_v1* frame);
    void (NSKTSH_SOLVER_CALL *log)(void* user, nsktsh_solver_string_v1 message);
} nsktsh_solver_host_v1;

typedef struct nsktsh_solver_error_v1 {
    uint32_t struct_size;
    int32_t code;
    char message[512]; /* NUL-terminated UTF-8; plugin must respect capacity. */
} nsktsh_solver_error_v1;

typedef int32_t (NSKTSH_SOLVER_CALL *nsktsh_solver_solve_v1)(
    const nsktsh_solver_input_v1* input, const nsktsh_solver_host_v1* host,
    nsktsh_solver_error_v1* error);

typedef struct nsktsh_solver_api_v1 {
    uint32_t abi_version;
    uint32_t struct_size;
    nsktsh_solver_string_v1 solver_id;
    nsktsh_solver_string_v1 solver_version;
    nsktsh_solver_string_v1 display_name;
    uint64_t capabilities;
    nsktsh_solver_solve_v1 solve;
} nsktsh_solver_api_v1;

/* The host initializes out->struct_size. Query must not write beyond out_size.
 * Descriptor strings remain valid until library unload. A successful query
 * returns exactly the requested ABI, a complete descriptor and non-NULL solve.
 * Solve runs on one host worker. Poll is_cancelled during bounded work; never
 * keep host/input/callback pointers after returning. The host owns persistence.
 */
typedef int32_t (NSKTSH_SOLVER_CALL *nsktsh_solver_query_fn)(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v1* out);

NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v1* out);

#ifdef __cplusplus
}
#endif
#endif
