#ifndef NSKTSH_SOLVER_API_V3_H
#define NSKTSH_SOLVER_API_V3_H

/* Independent ABI v3. All v1/v2 synchronous lifetime, thread, cancellation
 * and exception rules apply. The host owns prepared geometry and persistence;
 * no project, file, HDF5 handle or allocator crosses this boundary. */
#include "nsktsh_solver_api_v2.h"

#ifndef NSKTSH_SOLVER_V3_EXPORT
#if defined(_WIN32) && defined(NSKTSH_SOLVER_BUILD_V3)
#define NSKTSH_SOLVER_V3_EXPORT __declspec(dllexport)
#else
#define NSKTSH_SOLVER_V3_EXPORT NSKTSH_SOLVER_EXPORT
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define NSKTSH_SOLVER_ABI_V3 UINT32_C(3)
#define NSKTSH_SOLVER_QUERY_V3_SYMBOL "nsktsh_solver_query_v3"
#define NSKTSH_SOLVER_CAP_RIGID_CELLS UINT64_C(256)
#define NSKTSH_SOLVER_CAP_OBJECT_LOADS UINT64_C(512)
#define NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1 UINT32_C(1)
#define NSKTSH_SOLVER_OBJECT_LOAD_HYDROSTATIC_EXTERIOR_PRESSURE_V1 UINT32_C(1)
/* Physical constants of this first load method; a different density or gravity
 * requires an explicitly versioned future method, never silent substitution. */
#define NSKTSH_SOLVER_HYDROSTATIC_V1_DENSITY_KG_M3 1025.0
#define NSKTSH_SOLVER_HYDROSTATIC_V1_GRAVITY_M_S2 9.81

typedef struct nsktsh_solver_object_v3 {
    uint32_t struct_size;
    uint32_t reserved;
    nsktsh_solver_string_v1 id; /* Unique ASCII [a-z0-9][a-z0-9._-]{0,127}. */
    const double* footprint_xy; /* [vertex_count][2], Cartesian metres. */
    uint64_t vertex_count; /* Simple polygon, no repeated closing vertex. */
    double base_elevation; /* Metres, positive up in the input vertical datum. */
    double top_elevation;
    double reference_x; /* Fixed world XYZ moment reference, metres. */
    double reference_y;
    double reference_z;
} nsktsh_solver_object_v3;

typedef struct nsktsh_solver_structure_face_v3 {
    uint32_t struct_size;
    uint32_t object_index; /* Zero-based index into request.objects. */
    uint64_t solid_cell; /* North-first root-grid row-major cell index. */
    uint64_t fluid_cell; /* Adjacent unowned valid root-grid cell. */
    double normal_x; /* Cardinal unit normal from solid toward fluid. */
    double normal_y;
    double center_x;
    double center_y;
    double length; /* Metres; corresponding root-grid edge length. */
    /* max(object.base_elevation, solid terrain, exterior fluid terrain),
     * metres positive up, strictly below object.top_elevation. */
    double bottom_elevation;
} nsktsh_solver_structure_face_v3;

typedef struct nsktsh_solver_structures_v3 {
    uint32_t struct_size;
    uint32_t method; /* NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1. */
    uint32_t grid_index; /* This method supports root grid 0 only. */
    uint32_t reserved;
    nsktsh_solver_string_v1 geometry_sha256; /* 64 lowercase hexadecimal bytes. */
    const nsktsh_solver_object_v3* objects;
    uint64_t object_count;
    const uint32_t* cell_owners; /* 0 fluid, i+1 solid owned by objects[i]. */
    uint64_t cell_owner_count; /* Exactly root.rows*root.columns when enabled. */
    const nsktsh_solver_structure_face_v3* faces;
    uint64_t face_count;
    /* Zero: final only. Positive: initial, positive multiples, and final.
     * Independent of raster/gauge cadence; every object at every sample. */
    uint64_t sample_interval_steps;
} nsktsh_solver_structures_v3;

typedef struct nsktsh_solver_input_v3 {
    uint32_t abi_version;
    uint32_t struct_size;
    nsktsh_solver_input_v2 base; /* Unchanged v2; base.abi_version == 2. */
    nsktsh_solver_structures_v3 structures;
} nsktsh_solver_input_v3;

typedef struct nsktsh_solver_object_load_sample_v3 {
    uint32_t struct_size;
    uint32_t reserved;
    uint64_t completed_step;
    double time_seconds;
    uint64_t object_count;
    /* [object_count][6]: Fx,Fy,Fz (N), Mx,My,Mz (N*m), request object order.
     * Static world axes X/Y match the Cartesian input, Z is positive up.
     * Fluid-on-building force; right-handed moments about each reference XYZ.
     * Only hydrostatic_exterior_pressure_v1 on vertical exterior faces is
     * represented. Fz is exactly zero. No total impact/dynamic/strength claim. */
    const double* values;
} nsktsh_solver_object_load_sample_v3;

typedef struct nsktsh_solver_host_v3 {
    uint32_t abi_version;
    uint32_t struct_size;
    nsktsh_solver_host_v2 base;
    int32_t (NSKTSH_SOLVER_CALL *object_load_sample)(void* user,
        const nsktsh_solver_object_load_sample_v3* sample);
} nsktsh_solver_host_v3;

typedef int32_t (NSKTSH_SOLVER_CALL *nsktsh_solver_solve_v3)(
    const nsktsh_solver_input_v3* input, const nsktsh_solver_host_v3* host,
    nsktsh_solver_error_v1* error);

typedef struct nsktsh_solver_api_v3 {
    uint32_t abi_version;
    uint32_t struct_size;
    /* Unchanged v2 layout and identity/field semantics. capabilities additionally
     * carries v3 bits. base.solve may be NULL for a v3-only module; the module
     * must then omit its independent v2 export. own solve is always required. */
    nsktsh_solver_api_v2 base;
    nsktsh_solver_solve_v3 solve;
} nsktsh_solver_api_v3;

typedef int32_t (NSKTSH_SOLVER_CALL *nsktsh_solver_query_v3_fn)(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v3* out);

NSKTSH_SOLVER_V3_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query_v3(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v3* out);

/* Enabled structures require both RIGID_CELLS and OBJECT_LOADS. The nested
 * input_v2.required_capabilities contains only v2 bits; v3 requirements follow
 * from this port. Disabled port: method/grid/reserved/interval/counts zero,
 * pointers NULL, empty geometry hash; struct_size still exact. This first
 * method is a sealed, static root-grid discretization, without nesting,
 * native mesh output, porous walls, overtopping, moving bodies or structural
 * failure. Solvers must reject unsupported requests, never omit geometry.
 * Owned cells cannot touch the root boundary. Their eight neighbors must be
 * valid and cannot belong to another object. Faces include each cardinal
 * solid-to-fluid edge exactly once. valid remains a terrain-validity mask;
 * owners is the separate obstacle map. At most 1024 objects, 4096 vertices per
 * object, 65536 vertices total, 1000000 root cells and 100000 faces are admitted.
 * Callback return zero means stop. All requested load samples are required
 * before successful return, independently of progress or other output ports. */
#ifdef __cplusplus
}
#endif
#endif
