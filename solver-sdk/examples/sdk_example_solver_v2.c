/* Deterministic ABI conformance example, not a physical/scientific solver.
 * Both exports describe the same piecewise affine test field. No file I/O. */
#ifndef NSKTSH_SOLVER_BUILD_V2
#define NSKTSH_SOLVER_BUILD_V2
#endif
#ifdef NSKTSH_SOLVER_V2_ONLY
#ifdef NSKTSH_SOLVER_BUILD
#undef NSKTSH_SOLVER_BUILD
#endif
#else
#ifndef NSKTSH_SOLVER_BUILD
#define NSKTSH_SOLVER_BUILD
#endif
#endif
#include "nsktsh_solver_api_v2.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define ETA_BIT NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA)
#define RASTER_BITS (ETA_BIT | NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X) | NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y))
#define BASIS_BITS UINT64_C(7)
#define ALL_CAPS UINT64_C(255)
#define MAX_SOURCE_COUNT UINT64_C(1000000)

typedef struct example_mesh {
    double* xy;
    double* depth;
    uint64_t* triangles;
    uint64_t* boundary;
    uint32_t* tags;
    uint64_t nodes;
    uint64_t elements;
    uint64_t boundary_count;
} example_mesh;

typedef struct example_edge {
    uint64_t a;
    uint64_t b;
    uint64_t midpoint;
    unsigned count;
} example_edge;

/* Mutable descriptor variants are isolated to this conformance example. They
 * let a host prove that a malformed present v2 cannot hide behind valid v1. */
static uint32_t descriptor_variant = 0;
NSKTSH_SOLVER_V2_EXPORT void NSKTSH_SOLVER_CALL nsktsh_solver_fixture_v2_variant(uint32_t variant)
{ descriptor_variant = variant; }

static nsktsh_solver_string_v1 text(const char* value)
{
    nsktsh_solver_string_v1 result;
    result.data = value;
    result.size = (uint64_t)strlen(value);
    return result;
}

static int32_t failure(nsktsh_solver_error_v1* error, int32_t code, const char* message)
{
    if (error && error->struct_size == sizeof(*error)) {
        size_t length = strlen(message);
        if (length >= sizeof(error->message)) length = sizeof(error->message) - 1;
        error->code = code;
        memcpy(error->message, message, length);
        error->message[length] = '\0';
    }
    return code;
}

static int contains(const nsktsh_solver_input_v1* input, const char* name)
{
    uint64_t index;
    const size_t length = strlen(name);
    if (!input->settings_json.data || input->settings_json.size < length) return 0;
    for (index = 0; index <= input->settings_json.size - length; ++index)
        if (memcmp(input->settings_json.data + (size_t)index, name, length) == 0) return 1;
    return 0;
}

static int fault(const nsktsh_solver_input_v1* input, const char* name)
{ return contains(input, "sdk_fault") && contains(input, name); }

static int accepted(int32_t result, const nsktsh_solver_input_v1* input)
{ return result != 0 || fault(input, "ignore_callback_rejection"); }

static int scheduled(uint64_t step, uint64_t total, uint64_t interval)
{ return step == total || (interval && (step == 0 || step % interval == 0)); }

static void mesh_free(example_mesh* mesh)
{
    free(mesh->xy); free(mesh->depth); free(mesh->triangles);
    free(mesh->boundary); free(mesh->tags);
    memset(mesh, 0, sizeof(*mesh));
}

static int edge_compare(const void* left, const void* right)
{
    const example_edge* a = (const example_edge*)left;
    const example_edge* b = (const example_edge*)right;
    if (a->a != b->a) return a->a < b->a ? -1 : 1;
    return a->b == b->b ? 0 : a->b < b->b ? -1 : 1;
}

static example_edge* mesh_edges(const example_mesh* mesh, uint64_t* unique_count)
{
    uint64_t element, index, output = 0;
    const uint64_t count = mesh->elements * 3;
    example_edge* edges;
    if (!count || count > (uint64_t)(SIZE_MAX / sizeof(example_edge))) return NULL;
    edges = (example_edge*)calloc((size_t)count, sizeof(example_edge));
    if (!edges) return NULL;
    for (element = 0; element < mesh->elements; ++element) {
        unsigned side;
        for (side = 0; side < 3; ++side) {
            uint64_t a = mesh->triangles[(size_t)element * 3 + side];
            uint64_t b = mesh->triangles[(size_t)element * 3 + (side + 1) % 3];
            if (a > b) { const uint64_t temporary = a; a = b; b = temporary; }
            edges[(size_t)element * 3 + side].a = a;
            edges[(size_t)element * 3 + side].b = b;
        }
    }
    qsort(edges, (size_t)count, sizeof(example_edge), edge_compare);
    for (index = 0; index < count;) {
        uint64_t next = index + 1;
        while (next < count && edge_compare(&edges[(size_t)index], &edges[(size_t)next]) == 0) ++next;
        if (next - index > 2) { free(edges); return NULL; }
        edges[(size_t)output] = edges[(size_t)index];
        edges[(size_t)output].count = (unsigned)(next - index);
        edges[(size_t)output].midpoint = mesh->nodes + output;
        ++output; index = next;
    }
    *unique_count = output;
    return edges;
}

static int mesh_boundary(example_mesh* mesh, const nsktsh_solver_grid_v1* root)
{
    uint64_t count = 0, index, boundary = 0;
    example_edge* edges = mesh_edges(mesh, &count);
    const double xmax = root->xll_corner + (double)root->columns * root->spacing_x;
    const double ymax = root->yll_corner + (double)root->rows * root->spacing_y;
    const double tolerance = 1e-9 * fmax(1.0, fmax(xmax - root->xll_corner, ymax - root->yll_corner));
    if (!edges) return 0;
    for (index = 0; index < count; ++index) if (edges[(size_t)index].count == 1) ++boundary;
    if (!boundary || boundary > (uint64_t)(SIZE_MAX / (2 * sizeof(uint64_t)))) { free(edges); return 0; }
    mesh->boundary = (uint64_t*)malloc((size_t)boundary * 2 * sizeof(uint64_t));
    mesh->tags = (uint32_t*)malloc((size_t)boundary * sizeof(uint32_t));
    if (!mesh->boundary || !mesh->tags) { free(edges); return 0; }
    mesh->boundary_count = 0;
    for (index = 0; index < count; ++index) if (edges[(size_t)index].count == 1) {
        const uint64_t a = edges[(size_t)index].a, b = edges[(size_t)index].b;
        const double ax = mesh->xy[(size_t)a * 2], ay = mesh->xy[(size_t)a * 2 + 1];
        const double bx = mesh->xy[(size_t)b * 2], by = mesh->xy[(size_t)b * 2 + 1];
        uint32_t tag = 0;
        if (fabs(ay - root->yll_corner) <= tolerance && fabs(by - root->yll_corner) <= tolerance) tag = 1;
        else if (fabs(ax - xmax) <= tolerance && fabs(bx - xmax) <= tolerance) tag = 2;
        else if (fabs(ay - ymax) <= tolerance && fabs(by - ymax) <= tolerance) tag = 3;
        else if (fabs(ax - root->xll_corner) <= tolerance && fabs(bx - root->xll_corner) <= tolerance) tag = 4;
        if (!tag) { free(edges); return 0; }
        mesh->boundary[(size_t)mesh->boundary_count * 2] = a;
        mesh->boundary[(size_t)mesh->boundary_count * 2 + 1] = b;
        mesh->tags[(size_t)mesh->boundary_count] = tag;
        ++mesh->boundary_count;
    }
    free(edges);
    return 1;
}

static int mesh_initial(example_mesh* mesh, const nsktsh_solver_input_v1* input)
{
    const nsktsh_solver_grid_v1* root = &input->grids[0];
    uint64_t index;
    mesh->nodes = input->mesh_count ? input->meshes[0].node_count : 4;
    mesh->elements = input->mesh_count ? input->meshes[0].triangle_count : 2;
    if (!mesh->nodes || mesh->nodes > MAX_SOURCE_COUNT || !mesh->elements || mesh->elements > MAX_SOURCE_COUNT ||
        mesh->nodes > (uint64_t)(SIZE_MAX / (2 * sizeof(double))) ||
        mesh->elements > (uint64_t)(SIZE_MAX / (3 * sizeof(uint64_t)))) return 0;
    mesh->xy = (double*)malloc((size_t)mesh->nodes * 2 * sizeof(double));
    mesh->depth = (double*)malloc((size_t)mesh->nodes * sizeof(double));
    mesh->triangles = (uint64_t*)malloc((size_t)mesh->elements * 3 * sizeof(uint64_t));
    if (!mesh->xy || !mesh->depth || !mesh->triangles) return 0;
    if (input->mesh_count) {
        const nsktsh_solver_mesh_v1* source = &input->meshes[0];
        if (source->struct_size != sizeof(*source) || source->reserved || !source->xy || !source->node_depth || !source->triangles) return 0;
        memcpy(mesh->xy, source->xy, (size_t)mesh->nodes * 2 * sizeof(double));
        memcpy(mesh->depth, source->node_depth, (size_t)mesh->nodes * sizeof(double));
        memcpy(mesh->triangles, source->triangles, (size_t)mesh->elements * 3 * sizeof(uint64_t));
    } else {
        const double xmax = root->xll_corner + (double)root->columns * root->spacing_x;
        const double ymax = root->yll_corner + (double)root->rows * root->spacing_y;
        const double xy[8] = {root->xll_corner, root->yll_corner, xmax, root->yll_corner, xmax, ymax, root->xll_corner, ymax};
        const uint64_t triangles[6] = {0, 1, 2, 0, 2, 3};
        memcpy(mesh->xy, xy, sizeof(xy)); memcpy(mesh->triangles, triangles, sizeof(triangles));
        mesh->depth[0] = root->depth[(size_t)((root->rows - 1) * root->columns)];
        mesh->depth[1] = root->depth[(size_t)(root->value_count - 1)];
        mesh->depth[2] = root->depth[(size_t)(root->columns - 1)];
        mesh->depth[3] = root->depth[0];
    }
    for (index = 0; index < mesh->nodes; ++index)
        if (!isfinite(mesh->xy[(size_t)index * 2]) || !isfinite(mesh->xy[(size_t)index * 2 + 1]) || !isfinite(mesh->depth[(size_t)index])) return 0;
    for (index = 0; index < mesh->elements * 3; ++index) if (mesh->triangles[(size_t)index] >= mesh->nodes) return 0;
    return mesh_boundary(mesh, root);
}

static uint64_t midpoint(const example_edge* edges, uint64_t count, uint64_t a, uint64_t b)
{
    uint64_t low = 0, high = count;
    example_edge key;
    memset(&key, 0, sizeof(key));
    key.a = a < b ? a : b; key.b = a < b ? b : a;
    while (low < high) {
        const uint64_t middle = low + (high - low) / 2;
        const int order = edge_compare(&edges[(size_t)middle], &key);
        if (order == 0) return edges[(size_t)middle].midpoint;
        if (order < 0) low = middle + 1; else high = middle;
    }
    return UINT64_MAX;
}

static int mesh_refine(example_mesh* mesh, const nsktsh_solver_grid_v1* root)
{
    example_mesh refined;
    uint64_t count = 0, index;
    example_edge* edges = mesh_edges(mesh, &count);
    memset(&refined, 0, sizeof(refined));
    if (!edges || mesh->nodes > UINT64_MAX - count || mesh->elements > UINT64_MAX / 4) { free(edges); return 0; }
    refined.nodes = mesh->nodes + count; refined.elements = mesh->elements * 4;
    if (refined.nodes > (uint64_t)(SIZE_MAX / (2 * sizeof(double))) || refined.elements > (uint64_t)(SIZE_MAX / (3 * sizeof(uint64_t)))) { free(edges); return 0; }
    refined.xy = (double*)malloc((size_t)refined.nodes * 2 * sizeof(double));
    refined.depth = (double*)malloc((size_t)refined.nodes * sizeof(double));
    refined.triangles = (uint64_t*)malloc((size_t)refined.elements * 3 * sizeof(uint64_t));
    if (!refined.xy || !refined.depth || !refined.triangles) { free(edges); mesh_free(&refined); return 0; }
    memcpy(refined.xy, mesh->xy, (size_t)mesh->nodes * 2 * sizeof(double));
    memcpy(refined.depth, mesh->depth, (size_t)mesh->nodes * sizeof(double));
    for (index = 0; index < count; ++index) {
        const example_edge* edge = &edges[(size_t)index];
        refined.xy[(size_t)edge->midpoint * 2] = mesh->xy[(size_t)edge->a * 2] * 0.5 + mesh->xy[(size_t)edge->b * 2] * 0.5;
        refined.xy[(size_t)edge->midpoint * 2 + 1] = mesh->xy[(size_t)edge->a * 2 + 1] * 0.5 + mesh->xy[(size_t)edge->b * 2 + 1] * 0.5;
        refined.depth[(size_t)edge->midpoint] = mesh->depth[(size_t)edge->a] * 0.5 + mesh->depth[(size_t)edge->b] * 0.5;
    }
    for (index = 0; index < mesh->elements; ++index) {
        const uint64_t a = mesh->triangles[(size_t)index * 3], b = mesh->triangles[(size_t)index * 3 + 1], c = mesh->triangles[(size_t)index * 3 + 2];
        const uint64_t ab = midpoint(edges, count, a, b), bc = midpoint(edges, count, b, c), ca = midpoint(edges, count, c, a);
        const uint64_t triangles[12] = {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca};
        if (ab == UINT64_MAX || bc == UINT64_MAX || ca == UINT64_MAX) { free(edges); mesh_free(&refined); return 0; }
        memcpy(refined.triangles + (size_t)index * 12, triangles, sizeof(triangles));
    }
    free(edges);
    if (!mesh_boundary(&refined, root)) { mesh_free(&refined); return 0; }
    mesh_free(mesh); *mesh = refined;
    return 1;
}

static double scalar(uint32_t quantity, uint64_t element, double x, double y, double depth, uint64_t step)
{
    switch (quantity) {
    case NSKTSH_SOLVER_QUANTITY_ETA: return 100.0 * (double)element + x + 2.0 * y + (double)step;
    case NSKTSH_SOLVER_QUANTITY_DEPTH: return 100.0 * (double)element + x + 2.0 * y + (double)step + depth;
    case NSKTSH_SOLVER_QUANTITY_DISCHARGE_X: return 2.0 + 0.1 * x + (double)step;
    case NSKTSH_SOLVER_QUANTITY_DISCHARGE_Y: return -3.0 + 0.2 * y - (double)step;
    case NSKTSH_SOLVER_QUANTITY_BED: return -depth;
    case NSKTSH_SOLVER_QUANTITY_VELOCITY_X: return 1.0 + 0.001 * x + 0.01 * (double)step;
    case NSKTSH_SOLVER_QUANTITY_VELOCITY_Y: return -2.0 + 0.001 * y - 0.02 * (double)step;
    default: return NAN;
    }
}

static int evaluate(const example_mesh* mesh, uint32_t quantity, uint32_t basis,
                    double x, double y, uint64_t step, double* value)
{
    uint64_t element;
    for (element = 0; element < mesh->elements; ++element) {
        const uint64_t a = mesh->triangles[(size_t)element * 3], b = mesh->triangles[(size_t)element * 3 + 1], c = mesh->triangles[(size_t)element * 3 + 2];
        const double ax = mesh->xy[(size_t)a * 2], ay = mesh->xy[(size_t)a * 2 + 1];
        const double bx = mesh->xy[(size_t)b * 2], by = mesh->xy[(size_t)b * 2 + 1];
        const double cx = mesh->xy[(size_t)c * 2], cy = mesh->xy[(size_t)c * 2 + 1];
        const double area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        double u, v, w, depth;
        if (!isfinite(area) || area == 0.0) return 0;
        v = ((x - ax) * (cy - ay) - (y - ay) * (cx - ax)) / area;
        w = ((bx - ax) * (y - ay) - (by - ay) * (x - ax)) / area;
        u = 1.0 - v - w;
        if (u < -1e-10 || v < -1e-10 || w < -1e-10) continue;
        if (basis == NSKTSH_SOLVER_BASIS_TRIANGLE_P0) {
            x = (ax + bx + cx) / 3.0; y = (ay + by + cy) / 3.0;
            depth = (mesh->depth[(size_t)a] + mesh->depth[(size_t)b] + mesh->depth[(size_t)c]) / 3.0;
        } else depth = u * mesh->depth[(size_t)a] + v * mesh->depth[(size_t)b] + w * mesh->depth[(size_t)c];
        *value = scalar(quantity, element, x, y, depth, step);
        return isfinite(*value) ? 1 : 0;
    }
    return 0;
}

static int geometry(const nsktsh_solver_input_v2* input, const nsktsh_solver_host_v2* host,
                    const example_mesh* mesh, uint64_t epoch, uint64_t step)
{
    nsktsh_solver_geometry_v2 value;
    example_mesh copy;
    int32_t result;
    memset(&value, 0, sizeof(value)); memset(&copy, 0, sizeof(copy));
    copy.xy = (double*)malloc((size_t)mesh->nodes * 2 * sizeof(double));
    copy.depth = (double*)malloc((size_t)mesh->nodes * sizeof(double));
    copy.triangles = (uint64_t*)malloc((size_t)mesh->elements * 3 * sizeof(uint64_t));
    copy.boundary = (uint64_t*)malloc((size_t)mesh->boundary_count * 2 * sizeof(uint64_t));
    copy.tags = (uint32_t*)malloc((size_t)mesh->boundary_count * sizeof(uint32_t));
    if (!copy.xy || !copy.depth || !copy.triangles || !copy.boundary || !copy.tags) { mesh_free(&copy); return 0; }
    memcpy(copy.xy, mesh->xy, (size_t)mesh->nodes * 2 * sizeof(double));
    memcpy(copy.depth, mesh->depth, (size_t)mesh->nodes * sizeof(double));
    memcpy(copy.triangles, mesh->triangles, (size_t)mesh->elements * 3 * sizeof(uint64_t));
    memcpy(copy.boundary, mesh->boundary, (size_t)mesh->boundary_count * 2 * sizeof(uint64_t));
    memcpy(copy.tags, mesh->tags, (size_t)mesh->boundary_count * sizeof(uint32_t));
    value.struct_size = (uint32_t)sizeof(value); value.epoch_id = epoch; value.first_step = step;
    value.time_seconds = (double)step * input->base.step_seconds;
    value.xy = copy.xy; value.node_depth = copy.depth; value.node_count = mesh->nodes;
    value.triangles = copy.triangles; value.triangle_count = mesh->elements;
    value.boundary_edges = copy.boundary; value.boundary_tags = copy.tags; value.boundary_edge_count = mesh->boundary_count;
    if (fault(&input->base, "wrong_connectivity")) copy.triangles[0] = mesh->nodes;
    if (fault(&input->base, "wrong_boundary_tag")) copy.tags[0] = 99;
    result = host->geometry_epoch(host->common.user, &value);
    memset(copy.xy, 0xFF, (size_t)mesh->nodes * 2 * sizeof(double));
    memset(copy.triangles, 0xFF, (size_t)mesh->elements * 3 * sizeof(uint64_t));
    mesh_free(&copy);
    return accepted(result, &input->base);
}

static int native_fields(const nsktsh_solver_input_v2* input, const nsktsh_solver_host_v2* host,
                         const example_mesh* mesh, uint64_t epoch, uint64_t step, uint32_t basis)
{
    const uint64_t dofs = basis == NSKTSH_SOLVER_BASIS_TRIANGLE_P0 ? 1 : basis == NSKTSH_SOLVER_BASIS_TRIANGLE_P1 ? 3 : 6;
    const uint64_t count = mesh->elements * dofs;
    uint32_t quantity;
    double* values;
    if (count > (uint64_t)(SIZE_MAX / sizeof(double))) return 0;
    values = (double*)malloc((size_t)count * sizeof(double));
    if (!values) return 0;
    for (quantity = 1; quantity <= 7; ++quantity) if ((input->native_output.quantity_mask & NSKTSH_SOLVER_QUANTITY_BIT(quantity)) != 0) {
        uint64_t element;
        nsktsh_solver_native_field_v2 field;
        if (fault(&input->base, "missing_native") || (fault(&input->base, "missing_quantity") && quantity == NSKTSH_SOLVER_QUANTITY_VELOCITY_Y)) continue;
        for (element = 0; element < mesh->elements; ++element) {
            uint64_t dof;
            const uint64_t a = mesh->triangles[(size_t)element * 3], b = mesh->triangles[(size_t)element * 3 + 1], c = mesh->triangles[(size_t)element * 3 + 2];
            const double x[3] = {mesh->xy[(size_t)a * 2], mesh->xy[(size_t)b * 2], mesh->xy[(size_t)c * 2]};
            const double y[3] = {mesh->xy[(size_t)a * 2 + 1], mesh->xy[(size_t)b * 2 + 1], mesh->xy[(size_t)c * 2 + 1]};
            const double depth[3] = {mesh->depth[(size_t)a], mesh->depth[(size_t)b], mesh->depth[(size_t)c]};
            if ((element & UINT64_C(1023)) == 0 && host->common.is_cancelled(host->common.user)) { free(values); return 0; }
            for (dof = 0; dof < dofs; ++dof) {
                double px, py, pd;
                if (basis == NSKTSH_SOLVER_BASIS_TRIANGLE_P0) {
                    px = (x[0] + x[1] + x[2]) / 3.0; py = (y[0] + y[1] + y[2]) / 3.0; pd = (depth[0] + depth[1] + depth[2]) / 3.0;
                } else if (dof < 3) { px = x[(size_t)dof]; py = y[(size_t)dof]; pd = depth[(size_t)dof]; }
                else {
                    const unsigned first = (unsigned)(dof - 3), second = (first + 1) % 3;
                    px = x[first] * 0.5 + x[second] * 0.5; py = y[first] * 0.5 + y[second] * 0.5; pd = depth[first] * 0.5 + depth[second] * 0.5;
                }
                values[(size_t)(element * dofs + dof)] = scalar(quantity, element, px, py, pd, step);
            }
        }
        memset(&field, 0, sizeof(field));
        field.struct_size = (uint32_t)sizeof(field); field.quantity = quantity;
        field.epoch_id = fault(&input->base, "wrong_epoch") ? UINT64_C(99) : epoch;
        field.completed_step = step; field.time_seconds = (double)step * input->base.step_seconds;
        field.basis = fault(&input->base, "wrong_basis") ? UINT32_C(99) : basis;
        field.element_count = mesh->elements; field.dofs_per_element = dofs; field.values = values; field.value_count = count;
        if (fault(&input->base, "wrong_native_count")) ++field.value_count;
        if (fault(&input->base, "native_nan")) values[0] = NAN;
        if (!accepted(host->native_field(host->common.user, &field), &input->base)) { free(values); return 0; }
        if (fault(&input->base, "duplicate_native") && !accepted(host->native_field(host->common.user, &field), &input->base)) { free(values); return 0; }
        memset(values, 0xFF, (size_t)count * sizeof(double));
    }
    free(values);
    return 1;
}

static int rasters(const nsktsh_solver_input_v2* input, const nsktsh_solver_host_v2* host,
                   const example_mesh* mesh, uint64_t step, uint32_t basis)
{
    const nsktsh_solver_grid_v1* root = &input->base.grids[0];
    double* values = (double*)malloc((size_t)root->value_count * sizeof(double));
    uint32_t quantity;
    if (!values) return 0;
    for (quantity = 1; quantity <= 7; ++quantity) if ((input->raster_quantity_mask & NSKTSH_SOLVER_QUANTITY_BIT(quantity)) != 0) {
        uint64_t row, column;
        nsktsh_solver_frame_v1 frame;
        if (fault(&input->base, "missing_quantity") && quantity == NSKTSH_SOLVER_QUANTITY_VELOCITY_Y) continue;
        for (row = 0; row < root->rows; ++row) for (column = 0; column < root->columns; ++column) {
            const uint64_t index = row * root->columns + column;
            const double x = root->xll_corner + ((double)column + 0.5) * root->spacing_x;
            const double y = root->yll_corner + ((double)(root->rows - row) - 0.5) * root->spacing_y;
            if ((index & UINT64_C(1023)) == 0 && host->common.is_cancelled(host->common.user)) { free(values); return 0; }
            if (!root->valid[(size_t)index]) values[(size_t)index] = 0;
            else if (!evaluate(mesh, quantity, basis, x, y, step, &values[(size_t)index])) { free(values); return 0; }
        }
        memset(&frame, 0, sizeof(frame)); frame.struct_size = (uint32_t)sizeof(frame);
        frame.quantity = text(quantity == NSKTSH_SOLVER_QUANTITY_ETA ? "water_surface_elevation" : quantity == NSKTSH_SOLVER_QUANTITY_VELOCITY_X ? "velocity_u" : "velocity_v");
        frame.units = text(quantity == NSKTSH_SOLVER_QUANTITY_ETA ? "m" : "m/s");
        frame.timestep = step; frame.time_seconds = (double)step * input->base.step_seconds;
        if (step == 0 && fault(&input->base, "wrong_initial_raster_time")) frame.time_seconds += 0.25;
        frame.rows = root->rows; frame.columns = root->columns; frame.values = values; frame.value_count = root->value_count;
        if (fault(&input->base, "nonfinite_frame")) values[0] = NAN;
        if (!accepted(host->common.frame(host->common.user, &frame), &input->base)) { free(values); return 0; }
        memset(values, 0xFF, (size_t)root->value_count * sizeof(double));
    }
    free(values);
    return 1;
}

static int gauges(const nsktsh_solver_input_v2* input, const nsktsh_solver_host_v2* host,
                  const example_mesh* mesh, uint64_t step, uint32_t basis)
{
    uint64_t index;
    double values[1024];
    nsktsh_solver_gauge_sample_v2 sample;
    if (fault(&input->base, "missing_gauge")) return 1;
    for (index = 0; index < input->gauges.point_count; ++index) {
        const nsktsh_solver_gauge_point_v2* point = &input->gauges.points[(size_t)index];
        if (!evaluate(mesh, NSKTSH_SOLVER_QUANTITY_ETA, basis, point->x_m, point->y_m, step, &values[(size_t)index])) return 0;
    }
    memset(&sample, 0, sizeof(sample)); sample.struct_size = (uint32_t)sizeof(sample); sample.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
    sample.completed_step = step; sample.time_seconds = (double)step * input->base.step_seconds;
    sample.values = values; sample.value_count = input->gauges.point_count;
    if (fault(&input->base, "wrong_gauge_count")) ++sample.value_count;
    if (fault(&input->base, "nonfinite_gauge")) values[0] = NAN;
    if (fault(&input->base, "wrong_gauge_time")) sample.time_seconds += input->base.step_seconds * 0.5;
    if (!accepted(host->gauge_sample(host->common.user, &sample), &input->base)) return 0;
    if (fault(&input->base, "duplicate_gauge") && !accepted(host->gauge_sample(host->common.user, &sample), &input->base)) return 0;
    memset(values, 0xFF, sizeof(values));
    return 1;
}

static int32_t NSKTSH_SOLVER_CALL solve_v2(const nsktsh_solver_input_v2* input,
    const nsktsh_solver_host_v2* host, nsktsh_solver_error_v1* error)
{
    example_mesh mesh;
    uint64_t step, epoch = 0, change_step;
    uint32_t basis = NSKTSH_SOLVER_BASIS_TRIANGLE_P1;
    int32_t status = NSKTSH_SOLVER_CANCELLED;
    const nsktsh_solver_input_v1* base;
    memset(&mesh, 0, sizeof(mesh));
    if (!input || input->abi_version != NSKTSH_SOLVER_ABI_V2 || input->struct_size != sizeof(*input) ||
        !host || host->abi_version != NSKTSH_SOLVER_ABI_V2 || host->struct_size != sizeof(*host))
        return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "Invalid ABI v2 input/host.");
    base = &input->base;
    if (base->abi_version != NSKTSH_SOLVER_ABI_V1 || base->struct_size != sizeof(*base) || !base->grids || !base->grid_count ||
        base->grid_count > 1024 || base->mesh_count > 1024 || (base->mesh_count && !base->meshes) ||
        !base->steps || !isfinite(base->step_seconds) || base->step_seconds <= 0.0 || !isfinite(base->step_seconds * (double)base->steps) ||
        host->common.abi_version != NSKTSH_SOLVER_ABI_V1 || host->common.struct_size != sizeof(host->common) ||
        !host->common.is_cancelled || !host->common.progress || !host->common.frame ||
        input->gauges.struct_size != sizeof(input->gauges) || input->gauges.quantity != NSKTSH_SOLVER_QUANTITY_ETA ||
        input->gauges.point_count > 1024 || (input->gauges.point_count && (!host->gauge_sample || !input->gauges.points || !input->gauges.sample_interval_steps)) ||
        (!input->gauges.point_count && input->gauges.sample_interval_steps) ||
        input->native_output.struct_size != sizeof(input->native_output) || input->native_output.allow_dynamic_mesh > 1 ||
        (input->native_output.quantity_mask & ~UINT64_C(127)) || (input->native_output.basis_mask & ~BASIS_BITS) ||
        (input->raster_quantity_mask & ~RASTER_BITS) || !(input->raster_quantity_mask & ETA_BIT) ||
        (input->required_capabilities & ~ALL_CAPS) ||
        (input->native_output.quantity_mask && (!host->geometry_epoch || !host->native_field || !input->native_output.basis_mask ||
            (input->native_output.quantity_mask & input->raster_quantity_mask) != input->raster_quantity_mask)))
        return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "Invalid prepared fields or callbacks.");
    {
        const nsktsh_solver_grid_v1* root = &base->grids[0];
        uint64_t index;
        if (root->struct_size != sizeof(*root) || !root->rows || !root->columns || root->rows > UINT64_C(64000000) / root->columns ||
            root->value_count != root->rows * root->columns || root->value_count > (uint64_t)(SIZE_MAX / sizeof(double)) ||
            !root->depth || !root->valid || !isfinite(root->xll_corner) || !isfinite(root->yll_corner) ||
            !isfinite(root->spacing_x) || !isfinite(root->spacing_y) || root->spacing_x <= 0.0 || root->spacing_y <= 0.0)
            return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "Invalid root grid.");
        for (index = 0; index < root->value_count; ++index)
            if (!isfinite(root->depth[(size_t)index]) || root->valid[(size_t)index] > 1)
                return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "Nonfinite depth or invalid mask.");
    }
    if (host->common.is_cancelled(host->common.user)) return failure(error, NSKTSH_SOLVER_CANCELLED, "Cancelled.");
    {
        uint64_t index;
        for (index = 0; index < input->gauges.point_count; ++index) {
            const nsktsh_solver_gauge_point_v2* point = &input->gauges.points[(size_t)index];
            if (point->struct_size != sizeof(*point) || point->reserved || !point->id.data || !point->id.size || point->id.size > 256 ||
                !isfinite(point->x_m) || !isfinite(point->y_m))
                return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "Invalid gauge request point.");
        }
    }
    if (input->native_output.quantity_mask && !(input->native_output.basis_mask & NSKTSH_SOLVER_BASIS_BIT(basis)))
        basis = (input->native_output.basis_mask & NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P0)) ? NSKTSH_SOLVER_BASIS_TRIANGLE_P0 : NSKTSH_SOLVER_BASIS_TRIANGLE_P2;
    if (fault(base, "unadvertised_basis")) basis = NSKTSH_SOLVER_BASIS_TRIANGLE_P0;
    if (!mesh_initial(&mesh, base)) { mesh_free(&mesh); return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "Example requires an admissible full rectangular triangular mesh."); }
    if (host->common.log) host->common.log(host->common.user, text("ABI v2 piecewise polynomial conformance signal; not a physical solver."));
    if (input->native_output.quantity_mask && !geometry(input, host, &mesh, 0, 0)) goto cleanup;
    change_step = base->steps / 2;
    if (!change_step) change_step = 1;
    for (step = 0;; ++step) {
        const int change = input->native_output.quantity_mask && input->native_output.allow_dynamic_mesh && base->steps >= 2 && step == change_step;
        const int late = fault(base, "late_epoch");
        const double progress_time = (double)step * base->step_seconds +
            ((step == 0 && fault(base, "wrong_initial_progress_time")) ? 0.25 : 0.0);
        if (host->common.is_cancelled(host->common.user) || !accepted(host->common.progress(host->common.user, step, base->steps, progress_time), base)) goto cleanup;
        if (input->native_output.quantity_mask && step == 1 && fault(base, "duplicate_epoch") && !geometry(input, host, &mesh, 0, 0)) goto cleanup;
        if (change && !late) {
            if (!mesh_refine(&mesh, &base->grids[0])) { status = NSKTSH_SOLVER_FAILED; goto cleanup; }
            ++epoch;
            if (!geometry(input, host, &mesh, epoch, step)) goto cleanup;
        }
        if (!(step == base->steps && fault(base, "missing_final"))) {
            if (input->gauges.point_count && (scheduled(step, base->steps, input->gauges.sample_interval_steps) || (step == 1 && fault(base, "off_cadence_gauge"))))
                if (!gauges(input, host, &mesh, step, basis)) goto cleanup;
            if (scheduled(step, base->steps, base->snapshot_interval_steps) || (step == 1 && fault(base, "extra_raster"))) {
                if (!(step == 0 && fault(base, "missing_initial_raster"))) {
                    if (input->native_output.quantity_mask) { if (!native_fields(input, host, &mesh, epoch, step, basis)) goto cleanup; }
                    else if (!fault(base, "incomplete_raster") || step != base->steps) { if (!rasters(input, host, &mesh, step, basis)) goto cleanup; }
                }
            }
        }
        if (change && late) {
            if (!mesh_refine(&mesh, &base->grids[0])) { status = NSKTSH_SOLVER_FAILED; goto cleanup; }
            ++epoch;
            if (!geometry(input, host, &mesh, epoch, step)) goto cleanup;
        }
        if (step == base->steps) break;
    }
    status = NSKTSH_SOLVER_OK;
cleanup:
    mesh_free(&mesh);
    return failure(error, status, status == NSKTSH_SOLVER_OK ? "" : status == NSKTSH_SOLVER_CANCELLED ? "Host rejected a callback or cancelled." : "Example allocation or mesh refinement failed.");
}

#ifndef NSKTSH_SOLVER_V2_ONLY
static int32_t NSKTSH_SOLVER_CALL solve_v1(const nsktsh_solver_input_v1* input,
    const nsktsh_solver_host_v1* host, nsktsh_solver_error_v1* error)
{
    nsktsh_solver_input_v2 upgraded;
    nsktsh_solver_host_v2 callbacks;
    if (!input || !host) return failure(error, NSKTSH_SOLVER_INVALID_INPUT, "Missing v1 input or host.");
    memset(&upgraded, 0, sizeof(upgraded)); memset(&callbacks, 0, sizeof(callbacks));
    upgraded.abi_version = NSKTSH_SOLVER_ABI_V2; upgraded.struct_size = (uint32_t)sizeof(upgraded); upgraded.base = *input;
    upgraded.gauges.struct_size = (uint32_t)sizeof(upgraded.gauges); upgraded.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
    upgraded.native_output.struct_size = (uint32_t)sizeof(upgraded.native_output); upgraded.raster_quantity_mask = ETA_BIT;
    callbacks.abi_version = NSKTSH_SOLVER_ABI_V2; callbacks.struct_size = (uint32_t)sizeof(callbacks); callbacks.common = *host;
    return solve_v2(&upgraded, &callbacks, error);
}

NSKTSH_SOLVER_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v1* out)
{
    if (requested_abi != NSKTSH_SOLVER_ABI_V1) return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    if (!out || out_size < sizeof(*out) || out->struct_size != sizeof(*out)) return NSKTSH_SOLVER_INVALID_INPUT;
    memset(out, 0, sizeof(*out)); out->abi_version = NSKTSH_SOLVER_ABI_V1; out->struct_size = (uint32_t)sizeof(*out);
    out->solver_id = text("sdk-example-v2"); out->solver_version = text("1.0.0"); out->display_name = text("SDK v1/v2 conformance example (not physics)");
    out->capabilities = UINT64_C(31); out->solve = solve_v1;
    return NSKTSH_SOLVER_OK;
}
#endif

NSKTSH_SOLVER_V2_EXPORT int32_t NSKTSH_SOLVER_CALL nsktsh_solver_query_v2(
    uint32_t requested_abi, uint32_t out_size, nsktsh_solver_api_v2* out)
{
    if (requested_abi != NSKTSH_SOLVER_ABI_V2) return NSKTSH_SOLVER_UNSUPPORTED_ABI;
    if (!out || out_size < sizeof(*out) || out->struct_size != sizeof(*out)) return NSKTSH_SOLVER_INVALID_INPUT;
    memset(out, 0, sizeof(*out)); out->abi_version = NSKTSH_SOLVER_ABI_V2; out->struct_size = (uint32_t)sizeof(*out);
    out->solver_id = text("sdk-example-v2"); out->solver_version = text("1.0.0"); out->display_name = text("SDK v2 polynomial conformance example (not physics)");
    out->capabilities = ALL_CAPS; out->native_basis_mask = BASIS_BITS; out->raster_quantity_mask = RASTER_BITS;
    out->gauge_evaluation_method = NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE; out->solve = solve_v2;
    switch (descriptor_variant) {
    case 1: out->abi_version = NSKTSH_SOLVER_ABI_V1; break;
    case 2: --out->struct_size; break;
    case 3: out->capabilities |= UINT64_C(1) << 40; break;
    case 4: out->solver_id = text("different-v2-id"); break;
    case 5: out->solver_version = text("2.0.0"); break;
    case 6: out->solve = NULL; break;
    case 7: out->native_basis_mask = UINT64_C(8); break;
    case 8: out->gauge_evaluation_method = UINT32_C(99); break;
    case 9: out->reserved = 1; break;
    case 10: out->raster_quantity_mask = 0; break;
    case 11: out->capabilities &= ~NSKTSH_SOLVER_CAP_NATIVE_OUTPUT; out->native_basis_mask = 0; break;
    case 12: out->capabilities &= ~NSKTSH_SOLVER_CAP_GAUGE_OUTPUT; out->gauge_evaluation_method = 0; break;
    case 13: out->capabilities &= ~(NSKTSH_SOLVER_CAP_NATIVE_OUTPUT | NSKTSH_SOLVER_CAP_DYNAMIC_MESH); out->native_basis_mask = 0; break;
    case 14: out->raster_quantity_mask = ETA_BIT; break;
    case 15: out->native_basis_mask = NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P1); break;
    default: break;
    }
    return NSKTSH_SOLVER_OK;
}
