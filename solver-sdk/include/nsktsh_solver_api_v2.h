#ifndef NSKTSH_SOLVER_API_V2_H
#define NSKTSH_SOLVER_API_V2_H

/* Optional independent ABI v2. ABI v1 is unchanged. All v1 lifetime,
 * synchronous callback/thread and exception rules apply to this boundary.
 * No files, project containers, HDF5 handles or allocators cross the API. */
#include "nsktsh_solver_api.h"

/* A v2-only module can export its new entry point without asking the Windows
 * linker to export an undefined v1 declaration from the unchanged v1 header. */
#ifndef NSKTSH_SOLVER_V2_EXPORT
#if defined(_WIN32) && defined(NSKTSH_SOLVER_BUILD_V2)
#define NSKTSH_SOLVER_V2_EXPORT __declspec(dllexport)
#else
#define NSKTSH_SOLVER_V2_EXPORT NSKTSH_SOLVER_EXPORT
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define NSKTSH_SOLVER_ABI_V2 UINT32_C(2)
#define NSKTSH_SOLVER_QUERY_V2_SYMBOL "nsktsh_solver_query_v2"
#define NSKTSH_SOLVER_CAP_GAUGE_OUTPUT UINT64_C(32)
#define NSKTSH_SOLVER_CAP_NATIVE_OUTPUT UINT64_C(64)
#define NSKTSH_SOLVER_CAP_DYNAMIC_MESH UINT64_C(128)

#define NSKTSH_SOLVER_QUANTITY_ETA UINT32_C(1)
#define NSKTSH_SOLVER_QUANTITY_DEPTH UINT32_C(2)
#define NSKTSH_SOLVER_QUANTITY_DISCHARGE_X UINT32_C(3)
#define NSKTSH_SOLVER_QUANTITY_DISCHARGE_Y UINT32_C(4)
#define NSKTSH_SOLVER_QUANTITY_BED UINT32_C(5)
#define NSKTSH_SOLVER_QUANTITY_VELOCITY_X UINT32_C(6)
#define NSKTSH_SOLVER_QUANTITY_VELOCITY_Y UINT32_C(7)
#define NSKTSH_SOLVER_QUANTITY_BIT(q) (UINT64_C(1) << ((q) - UINT32_C(1)))

#define NSKTSH_SOLVER_BASIS_TRIANGLE_P0 UINT32_C(1)
#define NSKTSH_SOLVER_BASIS_TRIANGLE_P1 UINT32_C(2)
#define NSKTSH_SOLVER_BASIS_TRIANGLE_P2 UINT32_C(3)
#define NSKTSH_SOLVER_BASIS_BIT(b) (UINT64_C(1) << ((b) - UINT32_C(1)))

#define NSKTSH_SOLVER_GAUGE_REGULAR_STATE UINT32_C(1)
#define NSKTSH_SOLVER_GAUGE_FINEST_GRID_STATE UINT32_C(2)
#define NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE UINT32_C(3)

typedef struct nsktsh_solver_gauge_point_v2 {
    uint32_t struct_size;
    uint32_t reserved;
    nsktsh_solver_string_v1 id; /* Unique ASCII [a-z0-9._-], 1..256 bytes. */
    double x_m;
    double y_m;
} nsktsh_solver_gauge_point_v2;

typedef struct nsktsh_solver_gauge_request_v2 {
    uint32_t struct_size;
    uint32_t quantity; /* ETA. Empty points require interval zero. */
    const nsktsh_solver_gauge_point_v2* points;
    uint64_t point_count;
    uint64_t sample_interval_steps;
} nsktsh_solver_gauge_request_v2;

typedef struct nsktsh_solver_native_request_v2 {
    uint32_t struct_size;
    /* Permits additional geometry epochs; does not require artificial changes.
     * A provider lacking DYNAMIC_MESH may publish only epoch zero. */
    uint32_t allow_dynamic_mesh;
    uint64_t quantity_mask; /* Zero disables the native stream. */
    uint64_t basis_mask; /* Admitted nodal bases; each field declares its basis. */
} nsktsh_solver_native_request_v2;

typedef struct nsktsh_solver_input_v2 {
    uint32_t abi_version;
    uint32_t struct_size;
    nsktsh_solver_input_v1 base; /* Unchanged v1 geometry/time; abi_version == 1. */
    nsktsh_solver_gauge_request_v2 gauges;
    nsktsh_solver_native_request_v2 native_output;
    /* Root raster quantities: ETA, VELOCITY_X, VELOCITY_Y. ETA is mandatory.
     * With native output, native polynomials supply these through a documented
     * host cell-centre projection; the plugin must not also call common.frame.
     * Otherwise the provider supplies every requested raster quantity. */
    uint64_t raster_quantity_mask;
    uint64_t required_capabilities;
} nsktsh_solver_input_v2;

typedef struct nsktsh_solver_gauge_sample_v2 {
    uint32_t struct_size;
    uint32_t quantity;
    uint64_t completed_step;
    double time_seconds;
    const double* values; /* ETA metres in request point order, all finite. */
    uint64_t value_count;
} nsktsh_solver_gauge_sample_v2;

typedef struct nsktsh_solver_geometry_v2 {
    uint32_t struct_size;
    uint32_t reserved;
    uint64_t epoch_id;
    uint64_t first_step;
    double time_seconds;
    const double* xy;
    const double* node_depth; /* Positive down, one finite value per node. */
    uint64_t node_count;
    const uint64_t* triangles;
    uint64_t triangle_count;
    const uint64_t* boundary_edges;
    const uint32_t* boundary_tags; /* bottom=1, right=2, top=3, left=4. */
    uint64_t boundary_edge_count;
} nsktsh_solver_geometry_v2;

typedef struct nsktsh_solver_native_field_v2 {
    uint32_t struct_size;
    uint32_t quantity;
    uint64_t epoch_id;
    uint64_t completed_step;
    double time_seconds;
    uint32_t basis;
    uint32_t reserved;
    uint64_t element_count;
    uint64_t dofs_per_element;
    /* Element-major finite nodal values. P0: 1; P1: v0,v1,v2;
     * P2: v0,v1,v2,mid01,mid12,mid20. Connectivity fixes vertex order.
     * Units: ETA/DEPTH/BED m, DISCHARGE m2/s, VELOCITY m/s. */
    const double* values;
    uint64_t value_count;
} nsktsh_solver_native_field_v2;

typedef struct nsktsh_solver_host_v2 {
    uint32_t abi_version;
    uint32_t struct_size;
    nsktsh_solver_host_v1 common;
    int32_t (NSKTSH_SOLVER_CALL *gauge_sample)(void* user, const nsktsh_solver_gauge_sample_v2* sample);
    int32_t (NSKTSH_SOLVER_CALL *geometry_epoch)(void* user, const nsktsh_solver_geometry_v2* geometry);
    int32_t (NSKTSH_SOLVER_CALL *native_field)(void* user, const nsktsh_solver_native_field_v2* field);
} nsktsh_solver_host_v2;

typedef int32_t (NSKTSH_SOLVER_CALL *nsktsh_solver_solve_v2)(
    const nsktsh_solver_input_v2* input, const nsktsh_solver_host_v2* host,
    nsktsh_solver_error_v1* error);

typedef struct nsktsh_solver_api_v2 {
    uint32_t abi_version;
    uint32_t struct_size;
    nsktsh_solver_string_v1 solver_id;
    nsktsh_solver_string_v1 solver_version;
    nsktsh_solver_string_v1 display_name;
    uint64_t capabilities;
    uint64_t native_basis_mask;
    uint64_t raster_quantity_mask;
    uint32_t gauge_evaluation_method;
    uint32_t reserved;
    nsktsh_solver_solve_v2 solve;
} nsktsh_solver_api_v2;

typedef int32_t (NSKTSH_SOLVER_CALL *nsktsh_solver_query_v2_fn)(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v2* out);

NSKTSH_SOLVER_V2_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query_v2(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v2* out);

/* Completeness is independent of progress. Gauges: 0, positive interval
 * multiples, final. Raster/native: base snapshot policy (zero = final only).
 * Every requested quantity/point must be present exactly once at each sample.
 * Raster and native field streams are step-major/nondecreasing across their
 * quantities; gauge cadence is independent, with no global cross-port order.
 * First geometry is epoch 0, step/time 0, before fields; later epochs increase
 * monotonically and precede all fields using them. At an epoch boundary the
 * new epoch applies. Point evaluation uses native provider state, never a
 * host raster approximation. A shared triangle edge selects lowest element
 * index. Dry-point ETA is bed elevation + water depth, finite metres. */
#ifdef __cplusplus
}
#endif
#endif
