/* ABI v3 conformance fixture only: ARTIFICIAL TEST SIGNAL, NO PHYSICAL MODEL.
 * The typed load port uses the ABI method identifier, but these values are
 * deliberately arbitrary counters. They are not hydrostatic or design loads.
 * No input/project/output file, HDF5 object, Qt object or numerical solver is
 * used. This fixture keeps the UI API tests independent of simulator physics. */
#ifdef NSKTSH_SOLVER_BUILD
#undef NSKTSH_SOLVER_BUILD
#endif
#ifdef NSKTSH_SOLVER_BUILD_V2
#undef NSKTSH_SOLVER_BUILD_V2
#endif
#ifndef NSKTSH_SOLVER_BUILD_V3
#define NSKTSH_SOLVER_BUILD_V3
#endif
#include "nsktsh_solver_api_v3.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define ETA_BIT NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA)
#define BASE_CAPS (NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION)
#define V3_CAPS (BASE_CAPS | NSKTSH_SOLVER_CAP_RIGID_CELLS | NSKTSH_SOLVER_CAP_OBJECT_LOADS)
#define MAX_CELLS UINT64_C(1000000)
#define MAX_OBJECTS UINT64_C(1024)
#define MAX_STEPS UINT64_C(1000000)

static nsktsh_solver_string_v1 text(const char* value)
{ nsktsh_solver_string_v1 result; result.data = value; result.size = (uint64_t)strlen(value); return result; }

static int32_t failure(nsktsh_solver_error_v1* error, int32_t code, const char* message)
{
    if (error && error->struct_size == sizeof(*error)) {
        size_t count = strlen(message);
        if (count >= sizeof(error->message)) count = sizeof(error->message) - 1;
        error->code = code; memcpy(error->message, message, count); error->message[count] = '\0';
    }
    return code;
}

static int scheduled(uint64_t step, uint64_t total, uint64_t interval)
{ return step == total || (interval != 0 && step % interval == 0); }

static int cancelled(const nsktsh_solver_host_v3* host)
{ return host->base.common.is_cancelled(host->base.common.user) != 0; }

static int32_t NSKTSH_SOLVER_CALL solve(const nsktsh_solver_input_v3* input,
    const nsktsh_solver_host_v3* host, nsktsh_solver_error_v1* error)
{
    const nsktsh_solver_input_v2* v2;
    const nsktsh_solver_input_v1* base;
    const nsktsh_solver_grid_v1* root;
    const nsktsh_solver_structures_v3* structures;
    uint64_t cell, object, index, step, total_vertices = 0;
    double* raster = NULL;
    double* loads = NULL;
    int32_t status = NSKTSH_SOLVER_OK;
    if (!input || !host || input->abi_version != NSKTSH_SOLVER_ABI_V3 || input->struct_size != sizeof(*input) ||
        host->abi_version != NSKTSH_SOLVER_ABI_V3 || host->struct_size != sizeof(*host))
        return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture: invalid independent ABI layout.");
    v2 = &input->base; base = &v2->base; structures = &input->structures;
    if (v2->abi_version != NSKTSH_SOLVER_ABI_V2 || v2->struct_size != sizeof(*v2) ||
        base->abi_version != NSKTSH_SOLVER_ABI_V1 || base->struct_size != sizeof(*base) ||
        host->base.abi_version != NSKTSH_SOLVER_ABI_V2 || host->base.struct_size != sizeof(host->base) ||
        host->base.common.abi_version != NSKTSH_SOLVER_ABI_V1 || host->base.common.struct_size != sizeof(host->base.common) ||
        !host->base.common.is_cancelled || !host->base.common.progress || !host->base.common.frame)
        return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture: nested ABI or callbacks invalid.");
    if (cancelled(host)) return failure(error, NSKTSH_SOLVER_CANCELLED, "ARTIFICIAL v3 fixture cancelled.");
    if (base->grid_count != 1 || !base->grids || base->mesh_count != 0 ||
        !base->steps || base->steps > MAX_STEPS || !isfinite(base->step_seconds) || base->step_seconds <= 0 ||
        !isfinite(base->step_seconds * (double)base->steps) ||
        base->settings_json.size > UINT64_C(1048576) || (base->settings_json.size && !base->settings_json.data) ||
        v2->raster_quantity_mask != ETA_BIT || (v2->required_capabilities & ~((uint64_t)BASE_CAPS)) ||
        v2->gauges.struct_size != sizeof(v2->gauges) || v2->gauges.point_count || v2->gauges.points || v2->gauges.sample_interval_steps ||
        v2->native_output.struct_size != sizeof(v2->native_output) || v2->native_output.quantity_mask ||
        v2->native_output.basis_mask || v2->native_output.allow_dynamic_mesh)
        return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture accepts one root, ETA only, no hierarchy/mesh/gauges/native stream.");
    root = &base->grids[0];
    if (root->struct_size != sizeof(*root) || root->parent_index != -1 || !root->rows || !root->columns ||
        root->rows > MAX_CELLS / root->columns || root->value_count != root->rows * root->columns || !root->depth || !root->valid ||
        !isfinite(root->xll_corner) || !isfinite(root->yll_corner) || !isfinite(root->spacing_x) || root->spacing_x <= 0 ||
        !isfinite(root->spacing_y) || root->spacing_y <= 0 ||
        !isfinite(root->xll_corner + (double)root->columns * root->spacing_x) ||
        !isfinite(root->yll_corner + (double)root->rows * root->spacing_y))
        return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture root shape/registration exceeds its limit.");
    for (cell = 0; cell < root->value_count; ++cell) {
        if ((cell & UINT64_C(4095)) == 0 && cancelled(host))
            return failure(error, NSKTSH_SOLVER_CANCELLED, "ARTIFICIAL v3 fixture cancelled during validation.");
        if (!isfinite(root->depth[cell]) || root->valid[cell] > 1)
            return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture received a non-finite root or nonbinary mask.");
    }
    if (structures->struct_size != sizeof(*structures) || structures->grid_index || structures->reserved)
        return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture structures layout is invalid.");
    if (structures->method) {
        if (structures->method != NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1 || !host->object_load_sample ||
            !structures->objects || !structures->object_count || structures->object_count > MAX_OBJECTS ||
            !structures->cell_owners || structures->cell_owner_count != root->value_count ||
            !structures->faces || !structures->face_count || structures->face_count > root->value_count * 4 || structures->face_count > UINT64_C(100000) ||
            structures->geometry_sha256.size != 64 || !structures->geometry_sha256.data)
            return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture requires bounded complete rigid geometry and object callback.");
        for (index = 0; index < 64; ++index) {
            const char ch = structures->geometry_sha256.data[index];
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
                return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture geometry SHA is malformed.");
        }
        for (object = 0; object < structures->object_count; ++object) {
            const nsktsh_solver_object_v3* value = &structures->objects[object];
            if (value->struct_size != sizeof(*value) || value->reserved || !value->id.data || !value->id.size || value->id.size > 128 ||
                !value->footprint_xy || value->vertex_count < 3 || value->vertex_count > 4096 || value->vertex_count > UINT64_C(65536) - total_vertices ||
                !isfinite(value->base_elevation) || !isfinite(value->top_elevation) || value->top_elevation <= value->base_elevation ||
                !isfinite(value->reference_x) || !isfinite(value->reference_y) || !isfinite(value->reference_z))
                return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture object shape is invalid.");
            total_vertices += value->vertex_count;
            for (index = 0; index < value->vertex_count * 2; ++index)
                if (!isfinite(value->footprint_xy[index])) return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture footprint is not finite.");
        }
        for (cell = 0; cell < root->value_count; ++cell) {
            if ((cell & UINT64_C(4095)) == 0 && cancelled(host)) return failure(error, NSKTSH_SOLVER_CANCELLED, "ARTIFICIAL v3 fixture cancelled.");
            if (structures->cell_owners[cell] > structures->object_count || (structures->cell_owners[cell] && !root->valid[cell]))
                return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture owner is out of range or uses an absent cell.");
        }
        for (index = 0; index < structures->face_count; ++index) {
            const nsktsh_solver_structure_face_v3* face = &structures->faces[index];
            if ((index & UINT64_C(4095)) == 0 && cancelled(host)) return failure(error, NSKTSH_SOLVER_CANCELLED, "ARTIFICIAL v3 fixture cancelled.");
            if (face->struct_size != sizeof(*face) || face->object_index >= structures->object_count ||
                face->solid_cell >= root->value_count || face->fluid_cell >= root->value_count ||
                structures->cell_owners[face->solid_cell] != face->object_index + 1 || structures->cell_owners[face->fluid_cell] ||
                !root->valid[face->fluid_cell] || !isfinite(face->normal_x) || !isfinite(face->normal_y) ||
                !((fabs(face->normal_x) == 1 && face->normal_y == 0) || (face->normal_x == 0 && fabs(face->normal_y) == 1)) || !isfinite(face->center_x) || !isfinite(face->center_y) ||
                !isfinite(face->length) || face->length <= 0 || !isfinite(face->bottom_elevation))
                return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture face shape is invalid.");
        }
    } else if (structures->object_count || structures->objects || structures->cell_owner_count || structures->cell_owners ||
        structures->face_count || structures->faces || structures->sample_interval_steps || structures->geometry_sha256.size || structures->geometry_sha256.data)
        return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "ARTIFICIAL v3 fixture disabled structures must be empty.");
    raster = (double*)malloc((size_t)root->value_count * sizeof(double));
    if (structures->object_count) loads = (double*)malloc((size_t)structures->object_count * 6 * sizeof(double));
    if (!raster || (structures->object_count && !loads)) {
        status = failure(error, NSKTSH_SOLVER_FAILED, "ARTIFICIAL v3 fixture allocation failed."); goto cleanup;
    }
    if (host->base.common.log) host->base.common.log(host->base.common.user,
        text("ARTIFICIAL TEST SIGNAL sdk-example-v3: counters only; NO PHYSICAL MODEL, NO HYDROSTATIC/DYNAMIC/STRUCTURAL VALIDATION. Typed method names exercise host serialization only."));
    for (step = 0; step <= base->steps; ++step) {
        if (cancelled(host)) { status = failure(error, NSKTSH_SOLVER_CANCELLED, "ARTIFICIAL v3 fixture cancelled."); goto cleanup; }
        if (scheduled(step, base->steps, base->snapshot_interval_steps)) {
            nsktsh_solver_frame_v1 frame;
            for (cell = 0; cell < root->value_count; ++cell) {
                if ((cell & UINT64_C(4095)) == 0 && cancelled(host)) { status = failure(error, NSKTSH_SOLVER_CANCELLED, "ARTIFICIAL v3 fixture cancelled."); goto cleanup; }
                raster[cell] = root->valid[cell] ? .125 + (double)step + (double)cell / 1024.0 : 0;
                if (structures->method && structures->cell_owners[cell]) raster[cell] = -root->depth[cell];
            }
            memset(&frame, 0, sizeof(frame)); frame.struct_size = sizeof(frame); frame.quantity = text("water_surface_elevation"); frame.units = text("m");
            frame.timestep = step; frame.time_seconds = (double)step * base->step_seconds; frame.rows = root->rows; frame.columns = root->columns;
            frame.values = raster; frame.value_count = root->value_count;
            if (!host->base.common.frame(host->base.common.user, &frame)) { status = failure(error, NSKTSH_SOLVER_CANCELLED, "ARTIFICIAL v3 raster callback stopped."); goto cleanup; }
        }
        if (structures->method && scheduled(step, base->steps, structures->sample_interval_steps)) {
            nsktsh_solver_object_load_sample_v3 sample;
            for (object = 0; object < structures->object_count; ++object) {
                const double signal = 1000.0 * (double)(object + 1) + (double)step;
                loads[(size_t)object * 6] = signal + .125;
                loads[(size_t)object * 6 + 1] = -2.0 * signal - .25;
                loads[(size_t)object * 6 + 2] = 0;
                loads[(size_t)object * 6 + 3] = 3.0 * signal + .5;
                loads[(size_t)object * 6 + 4] = -4.0 * signal - .75;
                loads[(size_t)object * 6 + 5] = 5.0 * signal + 1;
            }
            memset(&sample, 0, sizeof(sample)); sample.struct_size = sizeof(sample); sample.completed_step = step;
            sample.time_seconds = (double)step * base->step_seconds; sample.object_count = structures->object_count; sample.values = loads;
            if (!host->object_load_sample(host->base.common.user, &sample)) { status = failure(error, NSKTSH_SOLVER_CANCELLED, "ARTIFICIAL v3 object callback stopped."); goto cleanup; }
        }
        if (!host->base.common.progress(host->base.common.user, step, base->steps, (double)step * base->step_seconds)) {
            status = failure(error, NSKTSH_SOLVER_CANCELLED, "ARTIFICIAL v3 progress callback stopped."); goto cleanup;
        }
    }
    status = failure(error, NSKTSH_SOLVER_OK, "");
cleanup:
    free(raster); free(loads); return status;
}

NSKTSH_SOLVER_V3_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query_v3(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v3* out)
{
    if (requested_abi != NSKTSH_SOLVER_ABI_V3 || !out || out_size < sizeof(*out) || out->struct_size != sizeof(*out))
        return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    memset(out, 0, sizeof(*out)); out->abi_version = NSKTSH_SOLVER_ABI_V3; out->struct_size = sizeof(*out);
    out->base.abi_version = NSKTSH_SOLVER_ABI_V2; out->base.struct_size = sizeof(out->base);
    out->base.solver_id = text("sdk-example-v3"); out->base.solver_version = text("1.0.0");
    out->base.display_name = text("SDK ABI v3 ARTIFICIAL TEST SIGNAL (no physical model)");
    out->base.capabilities = V3_CAPS; out->base.raster_quantity_mask = ETA_BIT; out->solve = solve;
    return NSKTSH_SOLVER_OK;
}
