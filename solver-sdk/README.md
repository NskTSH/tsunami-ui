# NskTSH solver SDK, C ABI v1, v2 and v3

The desktop application prepares data, calls a selected solver library, receives
numerical results and owns their persistence and visualization. A third-party
solver implements the same public contract as any bundled solver. Project
containers, HDF5, raster imports, input paths and result packages belong to the
application; a solver receives prepared arrays rather than project files.

Current UI engineering status is **VERIFICATION_IN_PROGRESS** under
`out/ui-production-2026-11-06/` in the application checkout. The supported UI
profile is Windows x64 standalone preparation/results plus an application-owned
isolated host and optional external ABI v1/v2/v3 providers. Provider physics and
scientific/structural qualification are separate work.

Explicit Check/Run loads the DLL only in `NskTshSolverHost`, not in the GUI.
Its bounded application-private process protocol does not alter the public ABI:
the host prepares/owns buffers, calls query/solve and consumes synchronous
callbacks. Internal source/project paths stay in application code; the DLL still
receives no project container, HDF5 handle or result-package path. Opening a
project merely restores provider preferences. Timeout/cancel can terminate the
owned host after a grace period; providers should still obey cooperative stop.

The complete dependency of a v1 plugin is
[`include/nsktsh_solver_api.h`](include/nsktsh_solver_api.h). The optional v2
extension is [`include/nsktsh_solver_api_v2.h`](include/nsktsh_solver_api_v2.h),
which includes the unchanged v1 declarations. Both are C headers: Qt, STL,
HDF5 and the application's C++ classes are not part of these ABIs. The independent
v3 extension is [`include/nsktsh_solver_api_v3.h`](include/nsktsh_solver_api_v3.h).
It includes unchanged v2 declarations and adds prepared rigid cells and typed
object loads; existing v1/v2 structures and entry points retain their layouts.

## Prepared rigid cells and hydrostatic loads, ABI v3

Export `nsktsh_solver_query_v3` with `NSKTSH_SOLVER_BUILD_V3` defined. Return an
exact `nsktsh_solver_api_v3` descriptor, with ABI/size 3 at its outer boundary
and ABI/size 2 in its nested `base`. `base.capabilities` carries the combined
v2 and v3 capability mask. Both `NSKTSH_SOLVER_CAP_RIGID_CELLS` (256) and
`NSKTSH_SOLVER_CAP_OBJECT_LOADS` (512) are required for this structures method.
The descriptor's own `solve` is mandatory. Its nested `base.solve` may be null
for a v3-only provider; such a provider omits an independent v2 query export.
The host does not reinterpret a v3 function as a v1/v2 function. If any exported
v3 descriptor is malformed, loading fails without falling back to older exports.
Exported versions must agree on solver identity and version.

`input_v3.base` and `host_v3.base` retain their complete v2 layouts. The nested
`input_v2.required_capabilities` contains only v2 bits; a nonempty structures
port itself requires both additional v3 capabilities. The host refuses v3
requests on older providers, including requests with buildings: geometry is
never silently removed. A disabled structures port has exact `struct_size`
and every other field zero or null, including the empty geometry-hash pointer.

The first method, `sealed_rigid_cells_v1`, uses one static root grid, no mesh
or native output. The host provides object IDs, original footprint vertices,
base/top elevations, fixed moment references, a root-cell owner map and the
complete exposed cardinal faces. Owners are zero for fluid and `i+1` for object
`i`; the root validity mask still describes terrain validity. The footprint is
already in the input Cartesian CRS in metres. The solver applies no implicit
CRS conversion or additional rotation. Owned boundary cells, absent neighboring
terrain and touching objects are rejected. Each face's outward normal points
from solid toward fluid; its bottom is the maximum of object base and terrain
elevations on both sides. The top is the object's top elevation. The immutable
geometry identity is a lowercase SHA-256; snapshot and result readers verify
it against the host's canonical owned geometry record.

`object_load_sample` returns `nsktsh_solver_object_load_sample_v3`, containing
one finite `[Fx,Fy,Fz,Mx,My,Mz]` tuple per requested object in request order.
Forces are fluid-on-building in N; moments are in N*m about the object's fixed
reference XYZ. World X/Y match the Cartesian grid and Z points upward; moments
use the right-handed convention. This port represents only
`hydrostatic_exterior_pressure_v1` on vertical exterior faces, so Fz is exactly
zero. It does not represent total tsunami impact, dynamic or debris loading,
uplift, porous structures, overtopping, structural resistance or a standards
compliance verdict. Those require independently specified numerical contracts.

Load cadence is independent of raster/gauge cadence: zero interval means final
only; a positive interval requires step zero, positive interval multiples and
the final step, without duplicates. Every sample includes all objects, and
physical time must match `completed_step * step_seconds`. Output buffers are
provider-owned only during the synchronous callback. Callback zero means stop.
Successful progress alone cannot substitute for a complete load stream.

The host owns preparation, immutable requested/effective input snapshots,
object geometry metadata, force/moment time series, checksums, history and
visualization. A provider receives numeric arrays and returns numeric samples;
it receives no project containers or result paths. The geometry method admits
at most 1024 objects, 4096 vertices per object, 65536 vertices total, one million
root cells and 100000 exposed faces. Every array and metadata allocation also
counts toward the application's existing run budgets.

## Building the independent example

The `examples` directory is a separate C-only CMake project. From a checkout:

```powershell
cmake -S solver-sdk/examples -B out/solver-sdk-example -A x64
cmake --build out/solver-sdk-example --config Release
```

On non-Visual-Studio platforms, omit `-A x64` and choose a native generator.
The resulting DLLs/shared libraries can be explicitly selected in the application:

| Binary basename | Solver ID | Role |
|---|---|---|
| `nsktsh-sdk-example` | `sdk-example` | V1 deterministic raster conformance signal |
| `nsktsh-sdk-example-v2` | `sdk-example-v2` | V2 observation/native epoch conformance signal |
| `nsktsh-sdk-example-v3` | `sdk-example-v3` | V3 ARTIFICIAL TEST SIGNAL, root ETA plus typed object-load serialization |

All use version `1.0.0`. The normal application package ships their C sources
and headers only; it does not install these DLLs as solvers. An SDK author may
build the separate examples project to exercise the API.
The current standalone Release configure/build for all three examples completed
without the app or simulator; transcripts are retained in the application
checkout's `out/ui-production-2026-11-06/sdk-configure.log` and `sdk-build.log`.
This build proof does not establish physics or final UI runtime acceptance.

**The example is an API conformance signal, not a physical solver.** It emits
`0.01 * input_depth * (1 - step / total_steps)` for valid samples, in metres,
as `water_surface_elevation`. This deliberately simple, deterministic signal
demonstrates array transfer, masking, physical timestamps, frame copying,
progress and cancellation. It makes no tsunami, propagation, runup, scientific
accuracy or production claim. It does not call a CLI or read/write any file.

### Independent ABI v3 artificial example

[`sdk_example_solver_v3.c`](examples/sdk_example_solver_v3.c) exports only the
independent v3 query. It admits one bounded static root, ETA output and optional
prepared rigid structures, with no hierarchy/mesh/gauges/native stream. It
returns deterministic step/object counters as force/moment tuples (`Fz=0`) and
an artificial root signal, following requested independent cadences and callback
stop/cancellation. Every buffer is borrowed only during its callback.

The display name and run log say **ARTIFICIAL TEST SIGNAL — NO PHYSICAL MODEL**.
The values are not hydrostatic forces, dynamic loads or structural/RF results;
typed method identifiers exercise host serialization, completeness, ownership
and presentation only. Successful run/history/project reopen demonstrates the
UI/API cycle, not numerical physics or capacity qualification. Missing DLLs or
unsupported requested ports must still fail explicitly.

## Implementing a library

Export exactly the C entry point `nsktsh_solver_query` with
`NSKTSH_SOLVER_EXPORT` and `NSKTSH_SOLVER_CALL`. Define `NSKTSH_SOLVER_BUILD`
before including the header when compiling the plugin. C++ plugins must use
the header's `extern "C"` declaration and catch all exceptions inside their
own ABI functions.

The host queries ABI 1 and provides the output structure capacity. Check the
requested version, `out_size`, the non-null output pointer and its initialized
`struct_size` before writing. For a successful query return the requested ABI,
the complete descriptor size, persistent UTF-8 identity strings, capabilities
and a non-null `solve` pointer. Query only describes the implementation; it must
not start a calculation or keep host state.

Solver IDs are case-sensitive identifiers matching
`[a-z0-9][a-z0-9._-]{0,127}`. Versions are at most 64 bytes and match
`[A-Za-z0-9][A-Za-z0-9.+_-]{0,63}`. Display names are nonempty UTF-8, at most
256 bytes, without control characters. Strings have explicit byte lengths and
need not be NUL terminated. Descriptor strings remain valid until unload.

ABI v1 requires raster-output and cooperative-cancellation capabilities, plus
at least one supported input representation. Advertise only implemented
regular-grid, nested-grid and triangular-mesh input capabilities. Unknown v1
capability bits are rejected. The application checks required capabilities
before calling `solve`; a regular-grid-only solver is never silently given a
hierarchy or mesh.

The host and DLL must use the same architecture and platform C calling
convention. Structs retain normal platform alignment; do not pack them or
change their fields. API 1 sizes are checked explicitly. Different compilers
or CRTs can be used because no C++ object or allocation ownership crosses the
boundary; a different architecture or incompatible ABI cannot be loaded.

## Prepared input

- Input pointers and strings are read-only and valid until `solve` returns.
  Do not free, resize or retain them after return.
- Grids contain finite float64 depths, positive down in metres, in row-major
  north-first order. Negative values can represent land. A separate binary
  validity mask marks absent samples; absent samples still have finite depth.
  Grid coordinates and spacing use Cartesian metres. Parent indices refer to
  earlier grid entries; `-1` denotes a root.
- Meshes contain finite interleaved Cartesian XY coordinates, one depth per
  node and zero-based triangle indices. Capabilities describe accepted inputs;
  they do not promise native unstructured output in this ABI version.
- `step_seconds`, `steps` and `snapshot_interval_steps` are explicit run
  controls. A snapshot interval of zero means **final-only output**, with no
  initial or intermediate frames. A positive interval emits the initial step,
  interval multiples and the final step. Progress and cancellation remain
  independent of frame sampling. The application preserves the canonical
  RunConfig interval; editor-profile overrides apply only to legacy inputs.
  `settings_json` is an optional UTF-8 JSON object of calculation
  settings. It carries no project/input/output paths. Numeric inputs are
  already provided through their typed buffers.

Allocate private numerical state inside the plugin and free it inside the
plugin. Never require the host to release a plugin allocation with a different
CRT. `solve` is synchronous on one application worker, and must finish every
callback before it returns. Calls to the same canonical library are serialized
by the application. An explicit inspection while that library is busy fails
promptly; a waiting worker can still be cancelled.

## Results and cancellation

Frame pointers are plugin-owned and valid only for the duration of the frame
callback. The host must copy or consume them before returning. A plugin can
reuse its frame storage afterward. ABI v1 emits **root-grid rasters only**:
`grid_index` is zero and shape matches the root grid, even when the solver also
accepts hierarchy or mesh inputs. Arrays remain row-major north-first. Native
child-grid/mesh/adaptive topology output uses the independent v2 extension
below; do not disguise native data as a v1 root raster.

Frame values and physical time must be finite. Step/time identify the sample,
and quantity and units describe the field. The host validates received data
and owns conversion to its normal result package and visualization. A callback
return of zero means stop: cancellation or host refusal. Do not emit further
frames after refusal.

For v1 compatibility, safe quantity/unit strings remain extensible. An emitted
snapshot series covers step zero, interval multiples and the final step; with
interval zero it contains the final sample only. Known static quantities can
be supplied once at step zero or the final step, and optional terminal-only
quantities can be supplied at the final step. At least one complete primary
snapshot series is required. Units stay fixed within each quantity, and the
host records the actual per-series sampling policy. Time tolerance is based
on the expected sample time, `1e-9 * max(1, abs(step * step_seconds))`, rather
than the total horizon, so a long run cannot hide an invalid early timestamp.

Poll `is_cancelled` during bounded work and propagate a stop request promptly.
Progress reports should use the requested total steps and physical seconds.
Logs are bounded UTF-8 messages and remain plugin-owned during their callback.
Return a documented status; write a NUL-terminated error within the provided
512-byte buffer. A successful return must leave `error.code` zero.

Cooperative cancellation is required for an in-process DLL. The host cannot
safely force-kill a computation or unload its executing code. It retains the
library through `solve`, callback completion and cleanup, then explicitly
releases its loader reference. Native plugins run as trusted native code;
ABI validation does not isolate arbitrary crashes or memory corruption.

## Contract checks

The main repository builds the example and dedicated wrong-ABI, missing-export
and malformed-descriptor fixtures. `SolverLibraryTests` loads real modules,
checks identity/capability validation, copies frames, cancels work, repeats
runs, releases an external owner during a callback, and completes execution
on a worker thread. Test fixtures are not solver implementations and must not
be offered as scientifically qualified providers.

The loader uses an explicit absolute library path. It does not scan project
payloads or load native code when a project is merely opened. Qt's loader
reference lifetime is handled explicitly; see the
[QLibrary documentation](https://doc.qt.io/qt-6/qlibrary.html#dtor.QLibrary).

## ABI v2 negotiation

Export `nsktsh_solver_query_v2` to implement typed gauge and native mesh output.
Define `NSKTSH_SOLVER_BUILD_V2` before including the v2 header and apply
`NSKTSH_SOLVER_V2_EXPORT` to this entry point. A dual-version provider additionally
defines `NSKTSH_SOLVER_BUILD` for its v1 export. A v2-only provider leaves that
old flag unset, so Windows does not request an undefined v1 export.
Its independent descriptor and function pointer use ABI version 2; every
embedded `base` input and `common` host still has the unchanged v1 layout and
version 1. A v2-only module is supported by the current host. Export both
entry points when older hosts must also use the module. Both descriptors must
have the same solver ID and version, and the v1 descriptor must retain only
the original v1 capability bits.

The host inspects v2 during explicit solver selection/run. A missing v2 export
permits v1 for representable requests. A present invalid v2 descriptor fails
selection; the host does not conceal it by falling back to v1. Unsupported
requested gauges, native fields or raster quantities fail before `solve`.
`required_capabilities` is a subset of the descriptor's declared capabilities;
geometry/input/output ports are also checked against their actual requests.

The v2 descriptor adds available raster quantity and native nodal-basis masks,
plus the actual gauge evaluation method. Advertising a method or capability
promises the corresponding complete stream, not just a callable function.
The gauge method describes evaluation from provider state: regular-grid state,
finest active-grid state or native DG point state. The host never creates
provider observations by interpolating its visualization raster.

## Typed gauge stream

`input.gauges` contains at most 1024 ordered points. Each point has a unique
ASCII ID of 1–256 bytes matching `[a-z0-9._-]+`, finite Cartesian coordinates
in metres and no reserved bits. Nonempty requests require a positive sample
interval. An empty request has interval zero and produces no gauge callbacks.

`host.gauge_sample` receives one finite ETA value in metres for each requested
point, in exactly that order. Samples cover step zero, interval multiples and
the final step exactly once. Physical time is `step * base.step_seconds`.
Gauge cadence is independent of raster cadence, including final-only rasters.
The host rejects missing/extra/duplicate/off-cadence samples, wrong counts,
wrong time and nonfinite values even if `solve` returns success.

Coordinates refer to the prepared numerical domain without an implicit CRS
transform. Unsupported/outside points fail before execution. Native DG shared
edges select the lowest element index. A dry-point ETA is the finite bed
elevation plus water depth; do not use NaN or an undeclared missing-value code.
Project-mode points/cadence come from the captured project; canonical-mode
points/cadence come only from the captured canonical configuration.

## Native geometry and polynomial fields

`native_output.quantity_mask == 0` disables native output; its basis mask and
dynamic flag must then be zero. Otherwise the basis mask admits one or more
of P0, P1 and P2, and the quantity mask includes every requested raster field.
`allow_dynamic_mesh` permits extra geometry epochs but does not force a static
provider to create artificial mesh changes. A provider lacking dynamic-mesh
capability emits only epoch zero.

Publish full `geometry_epoch` snapshots before their fields. The initial epoch
has ID/step/time zero. Later epoch IDs, first steps and physical times increase
strictly. At `first_step` the new epoch applies; an already accepted field
cannot be moved retroactively to another mesh. Geometry contains Cartesian XY,
positive-down node depths, zero-based triangles and boundary edges/tags. Tags
1–4 mean bottom, right, top and left of the registered rectangular root domain.
This host validates conformity, orientation, boundary coverage and registration.
Complete topology snapshots let the host retain and verify each mesh epoch.

Every native field names its epoch, quantity, step/time, nodal basis, element
count, degrees of freedom and exact flat value count. Element-major order is:

| Basis | DOFs per triangle | Value order |
|---|---:|---|
| P0 constant | 1 | element value |
| P1 Lagrange | 3 | `v0, v1, v2` |
| P2 Lagrange | 6 | `v0, v1, v2, mid01, mid12, mid20` |

For barycentric coordinates `(l0,l1,l2)`, the P2 weights in this API's order are
`l0(2l0-1), l1(2l1-1), l2(2l2-1), 4l0l1, 4l1l2, 4l2l0`.
The polynomial space and nodal evaluation are described by
[DefElement's triangular Lagrange example](https://defelement.org/elements/examples/triangle-lagrange-equispaced-2.html).
Use the explicit API order above; reference libraries can number edges
differently. Saved geometry uses the documented
[Gmsh legacy mesh format](https://gmsh.info/doc/texinfo/gmsh.html#MSH-file-format-version-2).

Quantities have fixed units: ETA/depth/bed elevation in metres, X/Y discharge
in m²/s and X/Y velocity in m/s. Values can be discontinuous across elements.
Convert private modal/Taylor coefficients inside the DLL to this public nodal
representation. Do not attach a solver-specific coefficient vector to a
different public dtype or basis.

Native fields follow the base snapshot cadence for every requested quantity.
Raster and native streams are step-major/nondecreasing across quantities;
the gauge stream has its own cadence and no global cross-port order is required.
With native output, the host makes an explicitly documented root-cell-centre
projection for the normal renderer. Native arrays remain stored and bound to
their actual epoch; observations remain the separately received provider data.
Do not also call `common.frame` in native mode. In raster mode, supply ETA and
every additionally requested velocity component; their durable names are
`water_surface_elevation`, `velocity_u` and `velocity_v`.

All new callbacks share `common.user`, run on the calling solve thread and
return zero on rejection/cancellation. Copy/consume borrowed payloads before
returning. A provider must stop after refusal. Missing geometry, missing final
fields, unknown epochs, inconsistent shapes or ignored refusals prevent
publication regardless of final progress or the provider's return status.

## Independent v2 conformance example

The same C-only CMake project also builds `nsktsh-sdk-example-v2`, ID
`sdk-example-v2`, version `1.0.0`. It exports both entry points; compile with
`NSKTSH_SOLVER_V2_ONLY` to exercise the new-host-only path. This is another
deterministic test signal, not tsunami physics or a qualified DG solver.

The example uses the first prepared mesh when supplied, otherwise two
counterclockwise triangles covering the root rectangle. It admits at most one
million source nodes/triangles as an example-local allocation limit. In current
element `e`, ETA is `100*e + x + 2*y + step`. Velocity components are
`1 + .001*x + .01*step` and `-2 + .001*y - .02*step`. P1 is preferred, then P0
or P2 if the request excludes P1. P0 uses the element-centroid constant. The
v1 compatibility export returns the same state's root raster projection.

With requested native/dynamic output and at least two steps, epoch one starts
at `max(1, floor(total_steps/2))` and refines every triangle into four by shared
edge midpoints. Children of `(a,b,c)` are `(a,ab,ca)`, `(ab,b,bc)`, `(ca,bc,c)`,
`(ab,bc,ca)`. New element numbering deliberately changes the discontinuous
signal. Gauges evaluate this exact current state at the requested point;
they differ from a cell-centre projection away from the centre. Callback
scratch buffers are overwritten/freed after return to exercise host ownership.

The calculation-only `sdk_fault` string accepts comma-separated conformance
faults: `missing_gauge`, `duplicate_gauge`, `off_cadence_gauge`,
`wrong_gauge_count`, `nonfinite_gauge`, `wrong_gauge_time`, `missing_native`,
`missing_quantity`, `wrong_epoch`, `wrong_basis`, `wrong_native_count`,
`native_nan`, `duplicate_native`, `wrong_connectivity`, `wrong_boundary_tag`,
`duplicate_epoch`, `late_epoch`, `missing_final`, `incomplete_raster`,
`missing_initial_raster`, `extra_raster`, `nonfinite_frame` and
`ignore_callback_rejection`. `unadvertised_basis` deliberately selects P0 even
when descriptor variant 15 advertises only P1. These are explicit negative-test controls.
`wrong_initial_raster_time` and `wrong_initial_progress_time` add exactly
0.25 seconds to the respective step-zero timestamp, independently of the
configured time step or total horizon. They can be combined with
`ignore_callback_rejection` to check that an invalid initial time remains a
failed protocol even when the provider returns success.
The extra `nsktsh_solver_fixture_v2_variant` export selects malformed or
restricted descriptors for negotiation tests; it is not part of the public ABI.
