# Application preparation and solver libraries

The application owns project loading, input preparation and result presentation.
A solver library implements numerical evolution through the public C ABI. The
same host path is used for an independently developed solver and a supplied
provider. HDF5 is an application storage detail; the library receives numeric
arrays, never a project container or a request to extract files.

Current UI engineering status: **VERIFICATION_IN_PROGRESS**, evidence
`out/ui-production-2026-11-06/`. The supported profile is a Windows x64 standalone
UI plus `NskTshSolverHost.exe`/PDB and optional external ABI v1/v2/v3 libraries.
Physics and structural/RF numerical algorithms are external provider work. Earlier
76/78-test records below describe their snapshots, not the new host/preflight
revision. The default package contains no physical provider DLL; SDK examples
are shipped as sources, including the ARTIFICIAL v3 conformance signal.
Current Windows durable-journal stress exposed a QSaveFile/legacy-rename
publication conflict. The final implemented Windows publisher keeps a
WRITE|DELETE staging handle with READ|DELETE sharing open through Flush and one
FileRenameInfoEx operation (REPLACE|POSIX; zero flags for create-only), marks it
published and then closes it. Bounded readers share READ|WRITE|DELETE.
ReplaceFileW is superseded because of a missing-name window; no retry/in-place
fallback is used. Focused real Store/Isolation tests passed 2/2 CTest in 41.69 s;
complete current-source CI remains pending.
The architecture
and ownership checks below describe implemented behavior, not a completed
current-source runtime acceptance. Final regression remains pending.

The installed distribution ships root README, all 15 linked MD guides and the
SDK under `share/TsunamiSimUI/solver-sdk`; local guide/SDK links are rewritten for
that layout. Source, test, CMake and simulator-detail links require the source
checkout and are not installed application assets.

## Working cycle

1. Open or import data in the application. Project data can remain external or
   be included in the project; the application chooses the container format.
2. Build an area, aligned nested grids and an optional conforming triangular
   mesh in **Domain and Runup Builder**. This preparation runs in the application
   worker and does not require an installed simulator executable.
3. Choose **Solver library** in the simulation console and explicitly select
   or check a DLL. The separate application host checks its ABI, identity and declared capabilities.
   Opening a project only restores the path; it does not load native code.
4. Start the calculation. The application resolves and verifies input assets,
   loads ASC/Z/HDF5 numeric grids and records the immutable numerical request.
   It checks the selected provider, records the input actually passed to its
   negotiated ABI and calls the DLL on a worker inside `NskTshSolverHost`.
   The GUI never loads the provider. Hierarchy, mesh and
   output requests require matching capabilities from the selected provider.
5. The library reports progress, logs and numeric results through synchronous
   callbacks. ABI v1 supplies root rasters; ABI v2 also supports requested point
   observations and native triangular fields with complete geometry epochs.
   ABI v3 adds prepared rigid-cell geometry and object force/moment samples.
   The application validates and consumes each borrowed payload before the
   callback returns. The library remains loaded only in its host until execution ends.
6. The application publishes a verified result package and uses the existing
   result layers, timeline and map. Saving a project with inputs and results
   includes those artifacts; reopening it reconstructs their application models.

If a compatible library is unavailable, calculation is disabled with an
explanation. Data preparation, project work and viewing existing results remain
available. The host does not silently switch to another execution engine.

## Isolated application host and advisory preflight

The packaged Qt Core host is part of the application. Its private bounded
JSON-lines protocol transfers control requests and progress/log/outcome messages
with a random request token, strict sequence and process identity. The child
owns application preparation, native-library lifetime and package/journal work.
Those internal requests may identify application input files; the public DLL
still receives only the prepared numerical ABI, with no project/HDF5 interface.
`--protocol-info` reports the owned protocol without loading a DLL and is a
required packaged smoke alongside the two hidden UI smokes.

Explicit library inspection runs in a child with a bounded timeout. `Check Model
and Solver` prepares a read-only advisory report of copied request metadata,
numeric grid/mesh identities and budgets, typed output, buildings, provider and
capabilities. It runs no solve and writes no job/history/result package. The GUI
rejects stale background reports. Run independently captures its sources and
rechecks the owned request; advisory readiness is not a reusable authorization.

Runs use a hard timeout of 1 second through 7 days. Cancellation first persists
the cooperative stop request for the owned child, then forces termination after
the bounded grace period if necessary. PID, process start token and executable
path bind ownership; a colliding run directory or another owner cannot be
adopted, stopped or rewritten as this run. Host parent-liveness monitoring also
prevents a noncooperative worker remaining after its UI owner exits.

Crash/forced-stop recovery verifies the owned durable journal and any published
package before accepting an outcome. Partial staging and diagnostic artifacts
may remain after abnormal exit; they are retained for diagnosis/recovery, not
silently treated as complete results or recursively removed. A pending recovery
is shown as such. Final completion remains the verified package publication.

Implementation: [SolverHostProtocol.h](../src/solver/SolverHostProtocol.h),
[owned host entry](../src/tools/SolverHostMain.cpp),
[SolverRunJob::runIsolated](../src/solver/SolverRunJob.cpp#L333),
[SolverModelPreflight](../src/solver/SolverModelPreflight.h).

## Application-owned run history

Before decoding sources or loading native code, the host creates a DLL job
under the application's durable `solver-jobs/<id>` directory. Its request
records the requested profile and project parameters. The host includes the
sources in its own project bundle, prepares from those copies, then records
the normalized numerical request in `prepared-request` before querying the
library. After capability negotiation, `prepared-input` records the effective
input passed to ABI v1, v2 or v3. For example, the accepted native basis mask is
the intersection of the requested bases and the provider's advertised bases.
This storage is entirely on the application side of the API boundary.

The snapshot contains exact little-endian float64 grid/mesh arrays, validity
masks and uint64 connectivity, with explicit shapes and SHA-256 bindings.
Registration and time values retain their floating-point bits; large counters
use decimal strings. The v2 snapshot also owns gauge IDs/coordinates, their
cadence, requested quantities/bases and required capabilities. Schema 1 remains
readable for v1 snapshots; schema 2 carries the typed v2 ports. Schema 3 also
owns the structures request, ordered objects/footprints, cell owners, exterior
faces, reference points, load cadence and geometry/root bindings. No pointer or
compiler-specific C++ layout is serialized. The execution record binds the
input archive, prepared manifest, selected ABI and actual solver library
identity and file hash. The result package carries the same binding as a
required artifact.

The worker persists progress, a bounded log and one terminal outcome before
announcing completion. Publication of a verified result package is the commit
point: a later cancellation does not undo it. If the host exits before writing
its outcome, explicit recovery checks the owner process identity and verifies
the saved evidence before admitting a published package. It never loads the
solver or terminates the process that owns another DLL run.

History distinguishes CLI and DLL jobs by provider kind and run ID. A collision
in the shared result directory is rejected. DLL history offers inspection,
verified result opening and repetition from the owned sources. Repeat opens a
new unsaved project draft, which must receive its own project filename on Save;
it does not execute the library. Restoration and heavy verification run in a
cancellable worker. There is no temporary fallback for a new DLL job when the
durable application root is unavailable.

Result opening carries the completed outcome's manifest SHA through background
verification, pending/cache selection and the actual parsed-document admission.
A self-consistent package with the same run ID is insufficient. Viewing an
already completed result does not require its original inputs or DLL; creating
a new completed/recovered outcome still verifies the owned input evidence.
Native completion carries its provider kind, so a missing journal blocks its
automatic opening instead of selecting an unbound loader path.

## Public integration surface

The standalone [SDK](../solver-sdk/README.md) is the provider integration entry.
[`nsktsh_solver_api.h`](../solver-sdk/include/nsktsh_solver_api.h) retains the
unchanged v1 contract and `nsktsh_solver_query` entry point.
[`nsktsh_solver_api_v2.h`](../solver-sdk/include/nsktsh_solver_api_v2.h)
includes that header and adds independent v2 structs and the optional
`nsktsh_solver_query_v2` entry point.
[`nsktsh_solver_api_v3.h`](../solver-sdk/include/nsktsh_solver_api_v3.h)
preserves those layouts and adds separate v3 structs and
`nsktsh_solver_query_v3`. Each query returns its versioned
descriptor, solver identity, capabilities and synchronous `solve` function.

The host prefers a valid v3 descriptor, then v2, then v1 when each newer export
is absent and the request is representable. A v3-only provider is valid; the
v3 descriptor embeds the unchanged v2 descriptor metadata and has its own solve
function. Requested structures/loads, gauges, native fields or additional typed
quantities fail before `solve` when the selected ABI cannot represent them.
A present malformed descriptor fails selection instead of falling back.
Multiple exported descriptors must identify the same solver ID and version,
and older descriptors retain their version's capability rules.

The boundary uses C structs, explicit lengths and caller-owned lifetimes.
There are no Qt/STL objects or cross-module allocation ownership. Input arrays
remain valid until `solve` returns. Returned raster, observation, geometry and
polynomial and object-load arrays remain plugin-owned and are consumed during
their callback.
All callbacks run on the thread calling `solve`. A provider using internal
workers must marshal those callbacks to that thread.

The host rejects incompatible ABI versions, malformed descriptors, capability
mismatches, invalid shapes/topology, nonfinite values, inconsistent times,
missing or duplicate requested samples, unknown mesh epochs and callbacks from
another thread. Completeness is independent of final progress and the solver's
success status. A refused callback prevents publication even if the provider
continues and returns success. The ABI cancellation callback remains cooperative
inside the owned host; the application enforces its outer timeout/grace/forced
stop policy at the process boundary. Public ABI layouts and synchronous callback
semantics are unchanged by that application-private isolation.

## Numerical input and v1 compatibility

Coordinates and spacing are Cartesian metres. Depth is positive down, missing
samples have an explicit validity mask, and grid arrays are row-major with the
northern row first. Inputs can include a root grid, an aligned hierarchy and
triangular mesh connectivity with node depths. Settings JSON contains only
calculation settings, with no input/output/project file paths.

ABI v1 result frames describe **root-grid rasters (`grid_index == 0`)**. A
provider accepting mesh or hierarchy input supplies its root raster projection
for this API version. Safe custom quantity names and units remain supported;
the host records and checks each started snapshot series, optional known static
fields and terminal diagnostics. V1 does not carry typed point observations or
native topology. ABI v2 supplies the ports described below without changing the
v1 structs. Neither ABI defines a native per-child-grid field port. Inputs whose
physical meaning is not represented, including spherical coordinates and
unsupported coastal-data ports, fail explicitly.

Canonical mode takes output settings, gauge points and cadence from the
captured canonical configuration. Project mode uses the captured project
profile and gauge definitions. The application rejects unsupported requested
output/checkpoint formats instead of silently omitting them. DLL scenarios
created by the builder omit CLI physical-storage reservation directives;
result storage policy belongs to the application.

## ABI v2 observations and native results

A nonempty gauge request contains up to 1024 ordered points with unique ASCII
IDs of 1–256 bytes matching `[a-z0-9._-]+` and a positive step interval. The
provider returns finite ETA values in metres for all requested points at step
zero, every interval multiple and the final step exactly once. Physical time is
the completed step multiplied by the
prepared timestep. Gauge cadence is independent of raster cadence. The
descriptor states whether observations use regular-grid, finest-grid or native
DG state; the host does not interpolate visualization rasters to create them.
The saved table and request must agree on point order, count, time and horizon.

Native output uses complete triangular geometry snapshots and element-major
nodal fields. Geometry includes Cartesian XY, positive-down node depths,
zero-based triangles and boundary edges/tags. Epoch zero starts at step/time
zero before any fields. Later epochs increase strictly and apply from their
first step; every field names the epoch that supplies its connectivity.
Dynamic-mesh permission allows extra epochs without requiring artificial mesh
changes. An explicit dynamic-adaptation request requires the provider's dynamic
capability; a static provider can supply only epoch zero.

The public nodal bases are P0 (one element value), P1 (three vertex values) and
P2 (three vertex values followed by the three edge-midpoint values). Private
modal or Taylor coefficients must be converted by the provider. Typed fields
cover ETA, water depth, bed elevation, X/Y discharge and X/Y velocity with the
SDK's fixed units. Every requested field follows the base snapshot cadence:
zero interval means final-only; a positive interval includes zero, interval
multiples and the final step.

The application retains the complete accepted geometry epochs and raw nodal
arrays with shape, dtype and SHA-256 bindings. It makes the declared
`root_cell_center_lagrange_v1` projection for ordinary raster layers and the
timeline; a root-cell centre on a shared edge selects the lowest element index.
A native provider must not also emit duplicate root raster callbacks. When
native output is disabled, the v2 provider supplies requested ETA and optional
X/Y velocity rasters directly. The reader validates native epoch bindings and
the actual projected raster values before replacing the visible result model.

Application-owned root provenance records the actual numerical depth/mask,
shape, origin, independent X/Y spacing, CRS, datum, units and orientation.
Requested saved bathymetry must match that numerical depth. Comparisons use
this root identity instead of a source filename, container, run ID, provider or
mesh identity, together with the selected field's quantity, physical time and
units.
Point-gauge data remains the separately received provider observation stream.

## ABI v3 rigid structures and object loads

`PreparedBuildingGeometry` compiles the captured project catalogue in the
application, separately from the terrain validity mask. The first public method,
`sealed_rigid_cells_v1`, admits one static regular root and rigid obstacles with
zero openings. Positive-area footprint intersections occupy complete cells.
The application records the original footprint, its mapped cell/face geometry,
root/catalog/geometry SHA-256 identities and CRS/datum. It rejects shared or
touching cells from different objects, boundary/NODATA intersections, invalid
terrain contact and exhausted byte/work budgets. No implicit CRS conversion is
performed. Floor elevation is interior metadata; this method has no underfloor
flow. Hierarchy, meshes/adaptation, porous walls, overtopping, moving bodies and
structural failure require another supported method and are rejected here.

Objects have stable ordered IDs, base/top elevations and a fixed world reference
point. Exterior vertical faces name their owning object, solid cell, adjacent
fluid cell, length, bottom and cardinal normal directed solid→fluid. The terrain
mask remains terrain validity; cell owners represent solids independently.
Both `NSKTSH_SOLVER_CAP_RIGID_CELLS` and `NSKTSH_SOLVER_CAP_OBJECT_LOADS` are required
for a nonempty catalogue. Legacy CLI cannot accept that catalogue and remains
blocked; unsupported objects must never be removed to obtain a runnable request.

The synchronous object-load callback returns every requested object's
`[Fx,Fy,Fz,Mx,My,Mz]` at the requested load cadence. Forces are fluid-on-building
in N; right-handed moments are in N·m about the object's fixed reference point.
X/Y are the input Cartesian world axes and Z is positive up. Zero cadence means
final only; a positive cadence includes step zero, interval multiples and final,
independently of raster/gauge output cadence. All requested samples are required
before successful publication, including when the provider reports success.
The writer and reader admit at most 100000 samples and 4000000 scalar values
across all objects and six load components; oversized schedules fail explicitly.
The panel builds at most 2000 preview points per component, retaining both
extrema per time bucket in time order and the series endpoints. CSV/graph
exports retain every recorded sample independently of that display reduction.

`hydrostatic_exterior_pressure_v1` is the first bounded load method: exterior
hydrostatic pressure on vertical faces, with `Fz=0`, fixed seawater density
1025 kg/m³ and gravity 9.81 m/s². Changing these physical constants requires a
different declared method. Basic pressure integration is described in
[OpenStax Calculus Volume 2, §2.5, Eq. 2.13](https://openstax.org/books/calculus-volume-2/pages/2-5-physical-applications).
That reference establishes the hydrostatic integral; it does not establish a
complete tsunami design load. The method omits dynamic impact, buoyancy, scour,
debris impact and structural capacity. It performs no RF compliance check.

`SolverBuildingLoadOutput` captures the full request geometry before execution,
validates/copies the borrowed samples and writes the result package.
`BuildingLoadSeries` admits result-owned geometry and loads independently of the
current project catalogue. `BuildingLoadPanel` in `AnalysisPanel` supplies object
selection, force/moment graphs and CSV/graph export. These additions are
**VERIFIED for this bounded repository cycle**; final verification evidence is
`out/buildings-cycle-2026-11-06/verification-summary.json`.

The optional real CPU FV provider is maintained in
[`tsunami-simulator/solver-plugins/coastal-structures-reference`](../../tsunami-simulator/solver-plugins/coastal-structures-reference/CMakeLists.txt).
Its identity is `coastal-structures-reference-cpu`, version `1.0.0`, and target
`NskTshCoastalStructuresReference`. The UI CMake option
`TSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE` defaults to OFF; an explicit ON build
sets `NSKTSH_SOLVER_SDK_INCLUDE_DIR`, builds the DLL/tests and allows explicit local
DLL selection. It does not add the separately licensed provider to the UI package.
`TSUNAMI_BUNDLE_COASTAL_STRUCTURES_REFERENCE` is a separate default-OFF switch;
ON requires BUILD=ON. Only explicit BUNDLE=ON adds the DLL under `bin/solvers`,
simulator LICENSE/NOTICE under `licenses/solvers/coastal-structures-reference`
and provider README under `docs/solvers/coastal-structures-reference`.
The open-source UI and public SDK remain separate from the simulator checkout's
current proprietary/internal-use [license](../../tsunami-simulator/LICENSE).
This numerical provider is distinct from SDK conformance signals. It remains an
experimental method requiring independent physical qualification; its existence
does not certify a building. See [BUILDING_WORKFLOW.md](BUILDING_WORKFLOW.md).

Domain Builder exposes **Reference buildings FV CPU (hydrostatic pressure
only)**, persists the selection in `ModelDraft` and generates the compatible
canonical configuration directly. It selects version `1.0.0`, empty solver
options, zero minimum calculation depth and ETA-only raster output. CLI output,
mesh/levels and coastal patches fail scenario generation explicitly without
discarding existing geometry. A focused canonical numeric-contract subset has
passed 3/3 CTest (12.93 s). A subsequent focused subset passed 5/5 (26.31 s),
including the real UI/DLL building workflow (17.44 s), output, prepared domain,
Builder and analytical provider checks. The final complete regression passed
76/76 CTest in 537.57 s: 64 Qt suites, 1598 PASS entries including init/cleanup,
zero failed/skipped. The final real BuildingWorkflow took 15.5067 s. The earlier
scoped reports are `numeric-focused-01.xml` and
`workflow-focused-01.xml` in the new evidence directory.
The final canonical UI build and static app-local audit have passed (118 PE,
1775 imports, zero unresolved). Explicit BUILD=ON/BUNDLE=TRUE packaging includes
the real physical provider and passed the actual ZIP audit (35 PE, 388 imports,
zero unresolved) and two isolated runtime smokes (CTest 15.86 s). The default
unbundled package subset separately passed 3/3 in 75.94 s. The local final archive
is `out/buildings-cycle-2026-11-06/TsunamiSimUI-buildings-reference.zip`.
The initial full 75/76 exposed stale unbundled metadata; metadata/verifier and
positive/negative fixtures were corrected before the clean final 76/76. An
intermediate review-interrupted run is retained as history, not a failure.
Standalone provider evidence records 12/12 named checks, including 19 negative
variants. The simulator's shared numeric-admission/source extraction builds and
passes the selected 6/6 CTest in 6.72 s; its full 136-test suite was not run.
The original simulator runtime logs are copied under
`out/buildings-cycle-2026-11-06/simulator-evidence/`.

## Local preparation

Local construction supports crop, integer refinement, an aligned hierarchy and
conforming triangular refinement by shared edge midpoints. It uses the public
core parsers/geometry validators and fresh application preparation code. It
does not execute a numerical solver. The local constructor currently admits
strict ESRI ASCII sources with up to 16,000,000 cells and 256 MiB source bytes,
and limits the prepared root to 1,000,000 cells. Other data imports and the DLL
input adapter have their own limits.

The independent C SDK examples generate deterministic API test signals. They
are **not physical tsunami solvers**. They demonstrate third-party compilation,
array exchange, gauge/native presentation and cancellation. The optional
coastal structures reference above is a separate physical implementation in the
simulator checkout; enabling it does not turn SDK examples into physical solvers.

## Compatibility and implementation map

New run profiles default to the library engine. Earlier profile schema 1 and
legacy workspaces migrate explicitly to the command-line engine. Existing CLI
request wire schemas 6/7 remain unchanged. CLI integration remains an explicit
compatibility path with its existing requests and result contracts.

| Responsibility | Application source |
|---|---|
| Local area/hierarchy construction | `src/model/LocalDomainPreparation.cpp` |
| Conforming mesh construction | `src/model/LocalPreparedMesh.cpp` |
| Constructor worker and Qt UI | `src/io/AsyncDomainPreparation.cpp`, `src/ui/DomainBuilderWidget.cpp` |
| Immutable numerical input | `src/solver/PreparedSolverInput.cpp` |
| Captured output, observation and native requests | `src/solver/PreparedSolverPorts.cpp` |
| Sealed rigid object geometry and numerical bindings | `src/solver/PreparedBuildingGeometry.cpp` |
| Persistent exact numerical snapshot | `src/model/SolverInputSnapshot.cpp` |
| DLL intent, owned sources and terminal journal | `src/model/SolverRunStore.cpp` |
| Library loading and ABI/capability checks | `src/solver/SolverLibrary.cpp` |
| Isolated inspect/run process and control protocol | `src/solver/SolverHostProtocol.cpp`, `src/tools/SolverHostMain.cpp` |
| Read-only model/provider advisory admission | `src/solver/SolverModelPreflight.cpp` |
| Worker, callbacks and cancellation | `src/solver/SolverRunJob.cpp` |
| Field validation and atomic package publication | `src/solver/SolverResultPackage.cpp` |
| Typed observation stream and reader | `src/solver/SolverGaugeOutput.cpp`, `src/model/GaugeSeries.cpp` |
| Native geometry/fields, epoch index and projection | `src/solver/SolverNativeOutput.cpp`, `src/model/NativeResultIndex.cpp` |
| Object load output and result-owned series | `src/solver/SolverBuildingLoadOutput.cpp`, `src/model/BuildingLoadSeries.cpp` |
| Object force/moment presentation and export | `src/ui/BuildingLoadPanel.cpp`, `src/ui/AnalysisPanel.cpp` |
| Numerical root identity and result admission | `src/model/SolverGridProvenance.cpp`, `src/model/ResultDataset.cpp` |
| Run selection and lifecycle | `src/ui/SimulationRunnerWidget.cpp`, `src/ui/RunProfileEditor.cpp` |
| Project profile/path persistence | `src/model/RunProfile.cpp`, `src/model/ProjectStorage.cpp` |

The SDK examples build as a separate C-only CMake project, without Qt, HDF5 or
the private simulator checkout. Main application builds install the SDK sources
and all public ABI headers for provider authors. Conformance fixtures are built
for tests and are not installed as physical solvers.
