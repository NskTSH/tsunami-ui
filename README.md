# tsunami-ui

Qt6 desktop app for the **NskTSH** tsunami stack: prepare bathymetry, nested
grids and meshes, run an optional solver library, inspect results and gauges,
compare runs, and export maps and animations. **Preparation and results viewing
work without a solver installed.** The application owns project storage,
data preparation and visualization; a solver receives prepared numerical data
through the public plugin API.

## UI roadmap and code map

The active goal is **production readiness across every UI roadmap item**.
P1 and P2 describe implementation order; they are required work, not exclusions
created by a smaller release profile. Current status: **IN_PROGRESS / NOT READY**.
[UI_ROADMAP.md](docs/UI_ROADMAP.md) owns the complete module backlog;
[UI_CODE_MAP.md](docs/UI_CODE_MAP.md) maps it to source and tests.
[PRODUCTION_READINESS.md](docs/PRODUCTION_READINESS.md) is the single measured
status/history table. Failed, running, historical and admitted records stay
distinct; earlier bounded passes do not certify current code or close later work.
[RELEASE_ACCEPTANCE.md](docs/RELEASE_ACCEPTANCE.md) defines the remaining gates.

Implemented capabilities cover shared projects and model drafts; ASC/Z/HDF5
source interpretation and metadata inspection; bounded original-source inspect/
window/crop preparation (M1.3 phase1); local regular-grid hierarchies
and generated meshes; source-cell root/child ROI and terrain building editing;
explicit model/provider preflight and isolated solver runs; owned run history;
raster/native-result display, gauges, saved analysis recipes and exports.
Rigid-building loads now include a recorded Cartesian object map, bidirectional
map/object selection, sample/component values, graphs and CSV. The map uses
immutable result geometry and remains independent of later authoring edits.
Physical-time playback follows saved physical times, with shared mode/speed/loop
settings, Undo/Save/Open and no autoplay on restore; legacy FrameIndex retains
one-frame-per-callback behavior. Async frame acknowledgements are guarded.
Native saved-DOF point/element/profile/time analysis now has a cancellable panel,
shared persisted recipes, bounded previews and atomic CSV/JSON exports.
DG discontinuity/missing-support gaps remain explicit; current width/layout
refinements in the sealed images were reviewed; newer hidden-error/control
changes remain a broader runtime verification step.
An explicit durable DLL queue prepares owned inputs, starts/pauses dispatch,
retains pending entries across close/reopen and supports queued v2/v3 inputs.
Focused14 Queue and split Dispatcher capacity/lifecycle now passed, followed by
the terminal broader runtime subset. These are scoped runtime results; the
complete current CI/package/delivery gates remain open.
Workspace schema6, typed scenario/source bindings, private compound Project
transactions and engineering request/result contracts are now integrated in the
core. Their storage, migration, retention and Undo paths have bounded measured
verification. The shared editor, application retirement barrier, Engineering UI
and canonical export/launch adapters remain separate integration work; having
the core types does not make those user flows complete.
The roadmap still requires out-of-core/GIS workflows, polygon/mesh interchange,
the complete shared-scenario workflow, child-grid output, final native UX
acceptance, cross-resolution/time-policy comparison, provider numerical
checkpoint/resume, persisted engineering assessments and reports.
These are UI requirements even when a numerical provider is developed separately.

M1.3 phase1 retains only an admitted ROI while preserving original dimensions,
registration and full encoded-source SHA. Source admission allows 72 GiB encoded
files / 4G logical cells; selected ROI is bounded to 1M cells / 16 MiB decoded
values+mask. Legacy full reads retain 512 MiB / 64M-cell limits. Text still scans
all tokens and hashes all source bytes; HDF5 reads metadata/window payload plus
the full encoded-file hash. This is not a viewport cache. The large-logical HDF5
fixture is not a physically large-file benchmark. Post-seal solver owned-array
integration and later cache/UI work still need broader runtime verification.
The current delivery target is **Windows x64 standalone UI** with optional
external ABI v1/v2/v3 providers. Preparation, projects and stored-result analysis
work without a solver. The GUI loads no selected DLL: explicit Check/Run uses
the application-owned NskTshSolverHost. The default package includes the host,
symbols, public SDK headers and example sources. The SDK v3 example is clearly
labelled ARTIFICIAL TEST SIGNAL and is not installed as a solver DLL.
The separately owned physical reference provider is default OFF for both BUILD
and BUNDLE; building it does not automatically include it in a UI distribution.
Public numerical contracts, input preparation, units/provenance, structural
interchange and result/check presentation belong to this UI. Physical and
structural/RF algorithms and their qualification belong to the solver colleague.

The Workflow menu/toolbar provides 1 Data / 2 Build Model / 3 Edit Model /
4 Run / 5 Analyze with Ctrl+Alt+1…5. Tall form docks scroll while preserving the
map. Source repair, model authoring, Run and Close settle pending edits across
shared windows; explicit Discard clears local pending ROI/analysis changes.

There is no current production PASS. Full local CI14 and its same-version
installer cycle passed for their frozen schema5/0.1.0 package. Current schema6
core16 has a separate composed regression checkpoint, and needs its own complete
clean CI and fresh package. Earlier failures remain unchanged records. The
measured table identifies the exact source/runtime for resource07, CI14,
Recovery11 and core16; none admits unfinished UI adapters. Higher-version
upgrade, downgrade rejection, exact-source hosted CI, human pilot and
signing/publication remain open gates.

The installed package includes this README, all 15 linked Markdown guides and
the SDK under share/TsunamiSimUI/solver-sdk. Guide/SDK links are local package
links. Engineering links into src/, tests/, CMake or simulator details require
the matching checkout; those source trees are not installed with the UI.
Practical building workflow: [BUILDING_WORKFLOW.md](docs/BUILDING_WORKFLOW.md);
RF authoring and result requirements: [UI_BUILDINGS_RF.md](docs/UI_BUILDINGS_RF.md).
## Screenshots
![Map & result (Japan S7)](docs/TsunamiSimulatorUI_MapAndResult_ResultS7.png)

More in [`docs/`](docs/): bathymetry view, closer result, parameters, and the simulation tab.

## Place in the NskTSH ecosystem
- Depends on [`tsunami-core`](https://github.com/NskTSH/tsunami-core) — header-only
  I/O foundation (parsers/formats/params/coord/sources). **Sibling repo** by workspace convention.
- Optional numerical solvers implement the public
  [C ABI](solver-sdk/include/nsktsh_solver_api.h). Compatible third-party DLLs
  use the same application workflow. No private simulator checkout is required
  by the UI's preparation or plugin implementation.
- Previous executable-based runs remain available through the explicit legacy
  command-line engine; older saved run profiles migrate to that engine.
- Data / results: workspace convention — see
  [`tsunami-data/WORKSPACE.md`](https://github.com/NskTSH/tsunami-data/blob/master/WORKSPACE.md).

## Requirements
- C++20 compiler (MSVC 2022 or recent Clang/GCC), CMake ≥ 3.26, Qt6
  (Core, Widgets, Network, Concurrent, Svg; Test for the test targets).
- `tsunami-core` cloned **as a sibling** (next to this repo).
- FFmpeg is optional and used only for MP4 export; viewing, analysis and PNG
  sequence export do not require it.

## Build

Product version is configured by TSUNAMI_UI_RELEASE_VERSION (default 0.1.0,
canonical three-part MSI version). It feeds executable identity, provenance,
SPDX and MSI; CI ReleaseVersion and the smoke app_version token must agree.
Version-guard checks do not prove a real higher-version package or upgrade.
The checked-in presets contain no workstation-specific Qt, compiler, Ninja or
Visual Studio paths. Clone `tsunami-core` next to this repository, expose the Qt
kit for the current process, and run the same preset used by CI:

```powershell
$env:QT_ROOT_DIR = '<path-to-Qt6-kit>'
cmake --preset windows-msvc-x64
cmake --build --preset windows-msvc-x64-release
ctest --test-dir .\out\build\windows-msvc-x64 -C Release `
  -R '^(TsunamiUi(Contract|ProjectPersistence|ParameterSet|GridDataset|ResultDataset)Tests|PortableReleaseVerifierTests|AppLocalRuntimeAuditTests)$' `
  --output-on-failure
```

On Windows, the `TsunamiSimUI` post-build step deploys Qt plugins/DLLs and the
app-local MSVC/OpenMP/DXC runtime beside the build-tree executable. The same
post-build step then parses every x64 PE import and requires the Qt UI DLLs,
`qwindows.dll` and Windows redistributables without starting the application.
Missing libraries therefore fail the build instead of surfacing later as a
sequence of modal loader dialogs.

The only authoritative Windows build tree is
`out/build/windows-msvc-x64/Release`. A stale `build/Release` directory from the
old ad-hoc workflow is not a supported artifact and must not be launched. Even
the audited authoritative build-tree executable is **not a release package**:
it does not install the simulator beside the UI; simulator tools are added to
the package install tree. Automated validation must never start `TsunamiSimUI.exe` without
arguments or use a visible window as proof of readiness.

The focused CTest command above is console/static-only and excludes
`PortableReleaseRuntimeSmoke`. Run the complete preset only when packaged
runtime execution has been explicitly requested. The verifier runs bounded
`--release-smoke` plus `--workspace-smoke`: the first creates no `MainWindow`;
the second creates two real hidden windows to verify shared data, independent
per-view rendering and close/reopen persistence, then tears them down without
showing an interactive UI.

For focused editor and multi-window regression checks, run
`ctest --test-dir out/build/windows-msvc-x64 -C Release -R '^TsunamiUi(WorkspaceRenderer|ResultSelection|RunWorkflow|WorkspaceMapTools|WorkspaceWorkflow|ScenarioEditor)Tests$' --output-on-failure`.
CTest selects Qt's `offscreen` platform; the test executable isolates settings
and application-data identity. This does not run the main application or the
packaged runtime smoke gate. CMake selects the Windows PowerShell module directory
for each verifier/test process, including when the parent shell is PowerShell 7.

For the complete Windows CI cycle, use the shared driver with both source roots
and their expected Git base revisions. The following example uses the current
paired worktrees and Qt 6.11.0. Choose a new evidence directory for every run.

```powershell
$uiRoot = 'D:/Data/Code/NskTSH/tsunami-ui'
$coreRoot = 'D:/Data/Code/NskTSH/tsunami-core'
$windowsShell = "$env:SystemRoot/System32/WindowsPowerShell/v1.0/powershell.exe"
& $windowsShell -NoProfile -ExecutionPolicy Bypass `
  -File "$uiRoot/scripts/Invoke-WindowsCi.ps1" `
  -SourceDirectory $uiRoot -CoreDirectory $coreRoot `
  -ExpectedUiRevision c147b7d782f373292567d6b51db68115ace675c1 `
  -ExpectedCoreRevision ba0a10a4e7ad5ade3a222be697fac5f79a3c9e7c `
  -QtRoot D:/Qt/6.11.0/msvc2022_64 `
  -EvidenceDirectory "$uiRoot/out/ci-evidence/acceptance-ci-01"
if ($LASTEXITCODE -ne 0) { throw 'Complete local CI failed. Inspect its retained evidence.' }
```

The driver captures tracked and untracked UI/core inputs before and after the
run, performs a clean serial build, executes the complete generated CTest graph,
and binds the fresh verified ZIP to those source hashes. It retains the registry,
JUnit, command exit codes and package diagnostics under the new evidence root.
`-PreflightOnly` produces a separate preflight record. Full local acceptance
requires `ci-summary.json` with `scope=WINDOWS_PAIRED_WORKTREE_FULL`, `status=PASS`
and `sources_unchanged=true`.

The updated local GitHub workflow calls the same driver with an exact reviewed
core commit SHA from dispatch input `core_ref` or repository variable
`TSUNAMI_UI_CORE_REF`. It has no hard-coded core fallback and rejects an absent
or malformed SHA before checkout. The local command above records the base
revision of a dirty paired core worktree; that published core base alone lacks
`DefaultParametersParser::Read(std::istream&)`,
which the current UI requires and the driver checks before configure. The local
paired core contains that pending change. The driver explicitly records
`installer_lifecycle.status=NOT_EXECUTED` for the separate real VM gate described
in `docs/RELEASE_ACCEPTANCE.md`. The last published GitHub run failed
in `PortableReleaseVerifierTests` because Windows PowerShell could not resolve
`Get-FileHash`. Exact-source hosted validation remains **NOT_EXECUTED** while the
new workflow and paired changes await publication. [GitHub run 39916454947](https://github.com/NskTSH/tsunami-ui/actions/runs/39916454947)

When configured with `TSUNAMI_CPU_EXECUTABLE`, the separate
`TsunamiUiProducerConsumerTests` integration test invokes that explicit simulator
on tiny isolated MacCormack and coastal fixtures, then loads its actual manifest,
rasters and gauge CSV through the Qt models. It is a bounded solver execution,
not a static test or a scientific validation benchmark.

The current Qt development plan is in [UI_ROADMAP.md](docs/UI_ROADMAP.md), with
source navigation in [UI_CODE_MAP.md](docs/UI_CODE_MAP.md). The original Q0–Q6
checklist and subsequent implementation journals are retained in
[QT_DEVELOPMENT_PLAN_2026-09-22.md](docs/QT_DEVELOPMENT_PLAN_2026-09-22.md).
[RELEASE_ACCEPTANCE.md](docs/RELEASE_ACCEPTANCE.md) records package and workstation
gates; [UPDATE_POLICY.md](docs/UPDATE_POLICY.md) defines delivery and rollback.

Override `TSUNAMI_CORE_DIR` or `CMAKE_PREFIX_PATH` in the ignored
`CMakeUserPresets.json` when the repositories/Qt kit are not in their conventional
locations. Compatibility preset names such as `msvc-release` remain available,
but resolve through the same portable base.

## Dependency on tsunami-core
The UI consumes the header-only target `NskTSH::tsunami-io` from `tsunami-core`
for parameter, coordinate, source and format contracts. Its common
[`RasterSource`](src/model/RasterSource.h) imports ASC/Z/HDF5 into normalized
elevations, an explicit validity mask and registered coordinates; viewer and
preparation no longer maintain independent ASC/Z readers.
CMake links it via `add_subdirectory(${TSUNAMI_CORE_DIR})`. No DLL — header-only source dependency.

## Running simulations (optional)

### Connecting a solver library

The [application/solver architecture](docs/SOLVER_PLUGIN_ARCHITECTURE.md)
describes the working cycle and the current API boundary.

New run profiles use **Solver library**. Select a compatible DLL in the
simulation panel and explicitly check it, then run with the prepared project
inputs. Missing or incompatible libraries leave calculation unavailable with a
reason; importing, preparing and viewing data remain available. The application
does not silently switch to an executable when a selected DLL is unavailable.

The application-owned host prepares/validates data on a worker and constructs
immutable arrays, grid hierarchy and mesh connectivity. The library receives that snapshot,
calculation settings and synchronous progress/log/result/cancellation callbacks.
It receives no project, HDF5 or input-file paths: the application owns project
storage, extraction, numerical preparation and result I/O. Returned fields are
validated and persisted by the application before visualization. Opening a
project or editing a stored library path does not load native code.

**Check Model and Solver** runs a cancellable, read-only advisory preflight of
the captured request. It shows effective numeric identities/output ports,
building mapping, budgets and provider capabilities; it creates no run/history
or result package. Inspection occurs in the isolated host. Run captures its
owned sources and checks them again, so an old ready report cannot authorize
changed inputs. Query/solve runs outside the GUI process; the host has
bounded inspection, hard timeout and cooperative-stop grace before forced stop.

DLL calculations also retain their own inputs and terminal outcome in History.
The application saves the source bundle, the normalized numerical request
before querying the DLL and the actual input after ABI/capability negotiation.
V1, typed v2 and structures v3 snapshots have owned arrays and checksum bindings.
Snapshot schema 3 preserves object geometry, cell owners, exterior faces and the
load request; schema 1/2 remain readable.
The owned job workspace also retains the complete `ModelDraft`, including
source import settings, the builder, buildings and RF metadata. Nondefault
source interpretation must match that saved draft; it cannot silently revert
to automatic settings during history restoration.
**Repeat with Changes** restores a new unsaved project from those owned sources;
it does not depend on the original files or load a DLL. Completed results,
including stored native epochs and gauge tables, can be viewed without the
original inputs or provider. Inspection and explicit recovery verify saved
evidence in a background worker. Calculation requires writable durable
application storage so failed and cancelled jobs remain in the same history.
Full PID/start-token/executable identity protects run ownership. Colliding jobs
or foreign journals are rejected. After crash/forced stop, partial staging and
diagnostic artifacts are retained for diagnosis/verified recovery; they are not
silently removed or presented as complete results.

The standalone [solver SDK](solver-sdk/README.md) exposes the unchanged
[`nsktsh_solver_api.h`](solver-sdk/include/nsktsh_solver_api.h) contract and the
independent [`nsktsh_solver_api_v2.h`](solver-sdk/include/nsktsh_solver_api_v2.h)
and [`nsktsh_solver_api_v3.h`](solver-sdk/include/nsktsh_solver_api_v3.h)
extensions. V1 keeps Cartesian grid/hierarchy/mesh inputs and root raster output,
including safe custom quantity names and units. V2 adds typed gauge observations,
requested ETA/velocity rasters and native triangular P0/P1/P2 nodal fields with
complete static or dynamic geometry epochs. V3 adds a sealed-rigid geometry
request and synchronous object force/moment samples; it preserves v1/v2 layouts.
The host prefers a valid `nsktsh_solver_query_v3` descriptor, then v2, then v1
when each newer export is absent and the request is representable. A malformed
present descriptor or unsupported requested port fails explicitly. Multiple
exported descriptors must agree on solver ID and version.

V2 gauges come directly from declared provider state at step zero, their own
interval multiples and the final step. Native arrays and complete geometry are
retained; the application makes a documented root-cell-centre projection for
raster presentation and verifies it against the stored native field. Gauge
observations are never reconstructed from that raster. Root provenance binds
the actual depth/mask, registration, CRS, datum and units, so comparisons use
the prepared numerical grid rather than a filename or solver identity.

The SDK's C-only examples build without Qt, HDF5 or simulator sources. They are
deterministic API conformance signals, **not physical solvers**. V3 explicitly
labels its artificial counters as ARTIFICIAL TEST SIGNAL. ABI cancellation is
cooperative inside the host; the application enforces the outer process policy.
See the SDK for exact ownership, versioning, cadence and supported ports.

### Preparing a coastal runup domain

Use **File → Prepare Domain and Runup…** (also **View → Panels → Domain and
Runup Builder**). Preparation runs locally in an application worker using the
public core I/O/geometry foundation. A solver DLL, `tsunami-cpu` or configuration
tool is not required for crop/refinement, nested grids or mesh generation.

1. Select an ASC grid, Z matrix or NskTSH numerical HDF5 raster in metres,
   and declare its existing Cartesian CRS and vertical datum. Auto interprets
   ASC as elevations upward and Z as depths downward; the source-values choice
   can make that interpretation explicit. HDF5 `bathymetry_depth` or
   `terrain_elevation` metadata determines the sign, and conflicting overrides
   are rejected. ASC accepts matching corner or centre origin headers. For
   Z/unregistered HDF5, enable registration and enter the lower-left **grid
   corner** X/Y and square cell size; matrix row zero is north. Declare Z NODATA
   explicitly if present. **Preview source raster** loads these exact options
   into the viewer. Choose a new output folder. Crop indices start at zero in the northern
   row. Refinement repeats each parent cell value; it does not add terrain
   measurements or reproject geographic coordinates.
2. Choose optional triangular mesh export. For nested regions, enable
   **Prepare a hierarchy / adaptive mesh package** on **Hierarchy and adaptation**.
   Add children to the selected parent, set its northern-row/column crop and
   refinement ratio, and optionally enable coastal-band or bed-slope criteria.
   Each child can have further children. Press **Prepare domain**.
   The backend publishes `grid.asc`, optional `mesh.msh` and
   `prepared-domain.json` atomically. Existing output folders are rejected.
   Every cell in the selected crop must be valid; masked cells outside the
   crop are allowed. The manifest retains the original source SHA and records
   its normalization separately from the prepared-grid digest.
   Cancel stops preparation; a forced process stop may leave an unpublished
   sibling `.preparing-*` directory, which is never opened as a completed domain.
3. The Geometry tab displays the admitted grid extent, mesh counts and source
   ellipse. Opening a prepared domain verifies raster/hash/registration and,
   for meshes, the actual Gmsh 2.2 coordinates, connectivity and boundary tags.
   The preview shows nested extents and actual triangle edges, bounded to
   8,000 triangles and 100×100 elevation samples; the stored geometry stays complete.
4. On Runup, choose **Legacy coastal FV (CPU)** or **Reference coastal FV
   (CPU)**, still-water level, timestep/horizon, boundaries and an optional
   raised-cosine initial wave. **Save and open run scenario…** writes canonical
   JSON and opens the scenario/run panels. Native Validate/Dry-run and launch
   admission remain authoritative, including CFL and initial wetness checks.

Source interpretation is saved as optional `raster_import` in the shared model
draft, with Save/Open and Undo/Redo. Old drafts without it retain automatic
defaults and remain unchanged until edited. Changing source interpretation or
geometry invalidates an old prepared artifact. Changing the interpretation of
an already displayed legacy input blocks Run until **Preview source raster**
reloads it. The legacy CLI cannot apply nondefault import options to a raw
parameter run: prepare the domain and save a canonical scenario first. DLL
inputs use the same normalized reader and receive numeric arrays, never HDF5.

Legacy's coupled option builds the existing two-patch runtime: western
MacCormack offshore cells and eastern wet/dry FV cells, one vertical interface,
equal X spacing, coarser western Y spacing and matching time-step ratio. The
active input row count `(rows - 2)` must be divisible by that ratio, with at
least two coarse active rows and three columns on each side. This is a
specific adjacent-patch coupling, not a general hierarchy of interior ROIs.

Reference FV publishes eight static diagnostic maps: land, inundation extent,
maximum inundation depth, time of that maximum, maximum inundation speed,
first observed arrival time, observed duration and scientific unreliability.
Qt opens maximum inundation depth by default, keeps mask scales at 0–1, and
labels accumulated time distinctly from instantaneous frames. Interpret
depth/speed/timing values together with the land and extent masks; a zero
outside the inundated land is not an observed arrival time. The reference
profile does not supply an instantaneous animation or point gauges.

Prepared domains support these executable profiles on the Runup tab:

- **Prepared hierarchy FV (CPU)** evolves the nonoverlapping active cells of
  the complete tree. Shared coarse/fine face fluxes conserve volume, and
  covered parents receive area-weighted depth and momentum. The stable time
  step is synchronous by default. **Local conservative steps** gives each
  child its own timestep, with shared integrated face fluxes and synchronization
  at root intervals. This multirate coupling is first order in time; synchronous
  mode remains SSPRK2. Up to 32 grids including the root,
  six nesting depths, ratios 2–8, 200,000 active and 300,000 stored cells are
  supported. Sibling crops must not overlap; every child stays at least one
  parent cell inside its parent's boundary.
- **Prepared mesh DG (CPU)** executes the existing P2 DG kernel on the exact
  verified mesh, including spatial refinement by nested regions, coastal band
  and slope. It supports at most 20,000 triangles and fully wet Cartesian
  propagation with reflective walls. Native admission checks the actual
  projected depth and CFL; reduce the requested timestep if it is rejected.
- **Adaptive wet/dry DG (CPU)** evolves nine P1 coefficients per triangle
  using hydrostatic HLL fluxes, positivity limiting and SSPRK2. It supports
  initially dry land and a moving shoreline. Enable **Adapt the mesh during
  the calculation** to refine wave/shoreline regions and coarsen eligible
  siblings. Transfer preserves the integrals of depth and both momenta. Set
  the interval, refinement depth, triangle budget and indicator thresholds
  in metres. The bed remains the signed constant sampled on each initial
  triangle; refinement does not add terrain measurements. CFL is limited to
  0.25, with automatic internal substeps inside the requested output interval.

Adaptive meshing during preparation remains available. A mesh that cannot
reach its requested target within the pass/triangle budget is rejected.
Runtime adaptation is a separate option of the wet/dry P1 profile. Structured
hierarchy FV executes the grids; DG executes the triangular mesh. These
developer profiles require scientific qualification before production use.
The new P1 path currently uses reflective walls without friction, gauges or
restart. Numerical contracts and qualification limits are documented in
[Dynamic mesh, local timesteps and DG runup](docs/DYNAMIC_MESH_LTS_DG.md).

These profiles publish time frames, a registered root-grid projection and
the computational geometry. Runtime adaptation publishes checksum-bound mesh
epochs; the viewer selects the geometry belonging to the selected timestep.
Use **File > Open Result Package...** to open the output
folder containing `run_manifest.json`; **Mesh / grid** toggles the verified
native geometry overlay. Native per-level FV states or per-element DG modes
remain separate artifacts in the same package.

The scenario form checks the current parameters after edits and explains why
**Save scenario** is unavailable. The check uses the already admitted domain;
it does not re-open or re-hash terrain files while typing. Saving still performs
the authoritative configuration validation.

**Run diagnostics** in the analysis panel shows the selected package's published
output/internal steps, measured CFL, local updates by grid, triangle counts,
mesh epochs, refinement/coarsening counts and water-volume errors. The summary
is checksum-checked and admitted with the package, then kept in memory. Missing
measurements are labelled **Not reported**; a reported zero remains zero.
Completion of a run does not establish scientific qualification.

CLI preparation is also available:

```powershell
tsunami-cpu prepare-domain --input terrain.asc --output-dir prepared-coast `
  --crs EPSG:32654 --vertical-datum MSL --refinement 2 --mesh
```

With `TSUNAMI_CPU_EXECUTABLE` configured, `TsunamiUiRunupWorkflowTests` executes
real prepared-slope → scenario → solver → Qt checks for both FV profiles and
the coupled patch. Its optional `--evidence-root <new-directory>` retains the
three input/config/result packages for inspection. Core mesh round-trip and
publication/storage tests live in the simulator repository.

`prepare-domain --definition hierarchy.json` reads the v2 hierarchy/adaptation
definition. `TsunamiUiHierarchyDgWorkflowTests --simulator <tsunami-cpu.exe>
--evidence-root <new-directory>` exercises preparation, canonical scenarios,
real hierarchy FV and DG execution, result loading, orientation, conservation,
and rejection of altered inputs and unsupported DG terrain. The current
implementation scope and retained verification evidence are recorded in
[development plan, section 8](docs/QT_DEVELOPMENT_PLAN_2026-09-22.md#8-иерархия-областей-адаптивная-геометрия-и-dg--2026-10-22).

### Legacy command-line toolchain and run lifecycle

The UI never requires a simulator to start. The preferred toolchain is the single
`tsunami-cpu.exe`: its configuration, runner and MacCormack backend commands fill
all three tool roles. A portable release installs it under
`bin/simulator/tsunami-cpu.exe`. Discovery checks an explicit/saved executable,
app-local tools, `$TSUNAMI_SIMULATOR_HOME` / `$TSUNAMI_TOOLCHAIN_HOME`, the sibling
simulator's canonical Windows build and `PATH`. An explicitly selected valid
backend is preserved. The older complete `tsunami-config.exe`, `tsunami-run.exe`,
`MacCormackProduction.exe` layout remains supported. **Input and tools** allows
each role to be selected explicitly; viewing keeps working when no tools exist.

The run profile offers two input modes: the project's editable parameters
imported from `.par`, or an existing canonical RunConfig JSON. It records output
cadence, checkpoint policy, tool paths and disk/memory/timeout limits. In canonical
mode the JSON supplies solver, output, checkpoint and gauge settings; resource
ceilings remain explicit runner limits. Every launch gets a new run ID and output
directory. The selected JSON is snapshotted and its asset paths are resolved
against the source document before dispatch.

**Queue Simulation** performs real configuration-tool validation and dry-run
before adding a durable request. Legacy parameters are first imported through
the configuration tool. Diagnostics appear in the Run panel and are saved as
`preflight.log`; **Cancel Preflight** stops preparation without queueing the run.
The configuration tool remains the authority on accepted solver settings. The
editor's CFL estimate is advisory and does not bypass this preflight.

Each accepted launch persists an immutable `run-request.json` (schema 7; schema 6
requests remain readable) under the platform
`AppDataLocation/requests/<run-id>`. The request records operator intent, selected
inputs, exact toolchain paths, lifecycle sidecars, timeout, staging and memory
limits. The simulator runner publishes the terminal `run_manifest.json` under
`AppDataLocation/runs/<run-id>`. That terminal manifest is authoritative for the
solver outcome; a local configuration or dispatch failure is recorded separately
as a versioned dispatch outcome and is never presented as a solver manifest.

The durable queue permits one memory/disk-heavy host run at a time. History and
recovery survive a UI restart, an authenticated process-control record allows
reattachment, queued and active runs can be cancelled, and operator telemetry
reports phase, progress, ETA, memory/staging usage, checkpoint, CFL and terminal
reason without changing terminal package authority.

History provides **Open Result**, **Inputs Folder**, **Diagnostics Folder**,
**Repeat with Changes** and **Restart from Checkpoint**. Restart verifies the
parent manifest and checkpoint artifacts before preparing the new request;
unsupported or mismatched parents fail preflight. Closing a window that owns a
run requests cancellation, while queued requests remain available to a dispatcher.

## Data & results
The workspace convention keeps large inputs under sibling `Data` and completed
packages under sibling `Results`. The current UI does not automatically resolve
`NSKTSH_DATA` / `NSKTSH_RESULTS`: select bathymetry/results explicitly. New UI
runs use the request/package split described above. An admitted terminal package
must have a strict versioned result index; numeric files are loaded atomically and
rejected on malformed numbers, ragged rows, shape mismatch, missing metadata or
checksum mismatch instead of being partially visualized.

Every admitted raster dataset is exposed as a typed workspace layer. A shared
`Project` lazily caches one verified `ResultDataset` per canonical package path,
while each view owns its own layer order, visibility, opacity, palette,
automatic/fixed range and normal/multiply/screen blend state. Reopening the same
package is idempotent and does not dirty an unchanged saved project.

## Saving projects and repairing inputs

Project documents use schema 6 and contain a complete versioned snapshot of
the editable parameters, run profile, gauge definitions, map labels, per-view
profile polylines, layers, window state and the shared **model draft**. The draft
stores unfinished Domain Builder preparation/runup settings, the building catalog
and the versioned RF design basis. **Save Project** preserves these
edits; **Undo** and **Redo** operate on document changes. The `.par` path records the import/export source; exporting
that file is a separate explicit operation. Export uses atomic replacement and
round-trip double precision. The current core parser supports ellipsoidal source
type 0; unsupported source types and invalid numbers produce an explicit error.

**Save Project As…** offers three choices for project contents: **External file
links**, **Include input data; link results**, and **Include input data and
results**. Included files remain available after their originals are moved or
removed. The application manages storage and compatibility automatically;
there is no container-format selector. Every project uses `.tsunamiproj`.
Prepared and result manifests retain their original bytes. Both opening and
saving provide background progress and cancellation. **Save Project** remembers
the data-inclusion policy.

Embedded data is mounted in a private application cache with explicit leases.
Models and workers retain their inputs; last-owner cleanup and abandoned-owner
recovery use a trusted registry. Separate opens create separate editable copies,
so reopening large embedded projects can still require extra disk space.
Storage rules, dependency coverage and limits are
described in [Project data storage](docs/PROJECT_STORAGE.md).

Bathymetry can also be opened from `.h5`/`.hdf5` files using the versioned NskTSH
raster schema, and exported with **File → Export Bathymetry as HDF5…**. Export
keeps the selected calculation input unchanged. The shared source reader accepts
metre-based `bathymetry_depth` and `terrain_elevation` rasters. The application
prepares numerical arrays for DLLs; file-format support of a selected legacy
CLI remains a separate constraint. Technical schemas and bounded I/O are described in
[HDF5 storage](docs/HDF5_STORAGE.md).

Schema 1 and older four-path projects are migrated on opening and remain marked
as changed until saved. Their original `.par` is imported once. If it cannot be
read, the project opens with an input warning and requires a successful parameter
import before parameter editing, project saving or a legacy-parameter run.
**File → Repair Project Inputs…** and
the persistent status-bar link let the operator select replacement inputs.
Relative references are resolved against the project file directory.
Schema 2–5 projects migrate to schema6 and retain their embedded parameters;
schema3 also retains its explicit per-view result selections. Schema6 adds
optional shared scenario data and typed source bindings; an older document does
not acquire invented source metadata or a fabricated prepared geometry. Older versions
receive defaults for the added run/map tools, and versions before schema 3 select
their result from the visible stack. Versions before 5 receive an empty model
draft with default RF reference metadata. Migrated documents remain changed until saved.

Use **View → Panels → Buildings and RF Design Profile** to add, duplicate,
edit or remove buildings. Enter a simple footprint as one `X Y` pair per line in
declared Cartesian metres; the panel shows a separate footprint preview. Set
CRS/datum, elevations, height, openings, material and foundation descriptions as
needed. **Apply edits to project** accepts the form as one document change; the panel
also settles valid pending edits before project saving. **Discard local edits**
reloads the current shared data. Invalid or conflicting edits remain in the form
and block saving and document Undo/Redo until resolved. Other project windows
observe accepted changes; unaccepted edits in another window are never silently
overwritten. Domain Builder settings follow the same shared draft and history.
The new terrain-map toolbar adds **Draw building / Finish / Select / Move vertex /
Move building / Remove / Cancel**. It operates on an admitted registered terrain
context; Delete removes a selected object only in an editing mode, Esc cancels
the local action. Pending map/form edits must be settled before shared document
operations or replacing bathymetry. Context changes suspend a pending gesture
without discarding its world geometry; restore the admitted context or Cancel.
Admission requires one visible nonzero-opacity Bathymetry layer whose path
matches the opened terrain, with no result/overlay presentation. The map displays
both authoring footprints and the shared
`PreparedBuildingGeometry` cell/face preview for the displayed terrain grid;
the final solver request is prepared independently and must match its root and
catalogue bindings to share the same geometry. Measured history of these bounded interactions is retained centrally in
[PRODUCTION_READINESS.md](docs/PRODUCTION_READINESS.md#measured-status-and-history). See
[the detailed map workflow](docs/BUILDING_WORKFLOW.md#31-редактирование-на-terrain-карте).
After opening a saved draft, explicitly verify its saved prepared domain before
creating a calculation scenario; merely restoring a project does not start work.

The RF profile stores selected document editions, amendments, clauses, sources,
applicability rationale, classification and design cases. The initial reference
catalog is metadata checked on 2026-11-06; applicability starts as `needs_review`
and the profile status remains `draft`. It does not perform structural checks or
certify compliance. A nonempty building catalogue can use the bounded v3 DLL
path with both rigid-cell and object-load capabilities. Legacy CLI launches
with buildings remain blocked. The optional physical provider computes
`hydrostatic_exterior_pressure_v1` on sealed exterior vertical faces and returns
forces/moments; dynamic impact, buoyancy, structural capacity and RF compliance
remain outside that method. Measured history is retained in the readiness matrix. Follow
[the building workflow](docs/BUILDING_WORKFLOW.md) and
[the buildings/RF roadmap](docs/UI_BUILDINGS_RF.md).

Unreadable or malformed project bathymetry is reported as an unresolved dependency
and blocks legacy-parameter launching until repaired. Sync and background grid imports reject partial,
ragged and non-finite input without replacing the existing grid. `RasterSource`
preserves validity independently of georegistration and sign conversion; invalid
cells are excluded from depth statistics. ASC/Z/HDF5 share Unicode-safe source
access, source-byte identity checks and normalized registration. Background
grid loading reports byte progress and checks cancellation between bounded reads
and rows. Failed or cancelled loads leave the previous grid intact; closing the
owner cancels and joins the worker before its state is destroyed.

The CFL display is an advisory estimate using loaded positive water depths, or a
clearly labelled manual assumption when no grid is loaded. Spherical and variable
grid metrics require solver validation; the editor does not present its estimate
as permission to launch a computation.

The **Parameters** panel edits scalar settings and ellipsoidal sources with
validated numeric cells. **Canonical Scenario** opens or creates RunConfig JSON
and edits grid/registration, solver and boundary settings, coastal CRS/datum and
still-water level, topobathymetry/roughness/structure assets, source provenance,
nested-patch settings and porous drag. Asset browsing and SHA-256 calculation
help bind the document to its files; the geometry preview shows the configured
grid and patch. Save the scenario before using it in the Run panel. These controls
do not imply that every combination is accepted: the selected backend's preflight
and product-profile restrictions still apply. GeoTIFF is handled by the configured
backend, not by the viewer's ASC/Z/HDF5 raster importer.

## Selecting results and time

Click a result field in **Document Layers** to select it for the current window.
The selected layer and exact indexed dataset ID are saved with that view. The
map uses the selected frame for that layer; the legend, cursor probe, profile
and Timeline use the same field and display its indexed units and physical time.
Other visible layers retain their own opacity, order and blend settings and can
be composited over the selected layer. Use the layer controls to isolate a field
when comparing its map colors with the legend. The toolbar palette applies to
the selected layer; its saved range is edited through the layer context menu.

Timeline steps through compatible indexed frames of the selected field, including
velocity fields. Sparse timesteps are ordered by their index and display the
actual `time_seconds` metadata. It does not infer missing frames. Maximum fields,
static bathymetry and single-frame fields do not enable playback. The MacCormack
producer publishes the requested snapshot series for eta and, when enabled,
both velocity components, together with the final fields, maximum eta and optional
static bathymetry. A zero snapshot interval means final-only output.

The legacy coastal FV producer publishes seven indexed companion rasters:
eta, maximum eta, X/Y velocity, water depth, wet/dry mask and bathymetry depth.
Companions use north-first display rows; coastal eta, maximum eta and standard
gauge CSV use the declared vertical datum by adding the admitted still-water
level to the native displacement. A continuation labels its maximum as a segment
maximum. These companion rasters are terminal fields; their presence does not
imply a coastal raster time series or scientific acceptance of a coastal profile.

Each window can choose a different run, field and time while sharing verified
package data. **View → Synchronize this view: camera, time and legend** opts a
window into shared view controls; independent views remain available. Hiding or removing a selected layer chooses another visible result,
or clears the tools when none remains. Coastal elevation analysis accepts water
surface elevation and its maximum; selecting a velocity or bathymetry field clears
that analysis. **File > Open Result File (Preview)...** opens a standalone text file as a local preview:
it does not replace another window's package or the project's saved selection.
Standalone text files have no authoritative time or units. Select a document
result layer to return to the saved workspace; a malformed preview preserves
the previous display.

Package admission validates every raster in a worker before publishing the new
index, with byte/dataset progress and cancellation. Uncached selected frames are
also decoded in a worker; late results from replaced selections are discarded.
Failure or cancellation preserves the admitted live dataset. The shared LRU cache
is bounded by both decoded bytes and frame count (defaults: 128 MiB and 50 frames),
with a separate 512 MiB maximum decoded frame. Admission uses its own bounded
staging cache. These limits describe cached raster payload, not total process
memory: previously displayed shared frames, staging, metadata and rendering
buffers may coexist.

## Gauges, profiles, comparisons and export

**Gauges** stores point IDs and coordinates plus a sampling interval. Use
**Place gauge** on a registered map or edit the point table; legacy-parameter
runs copy these definitions into the request. Canonical runs use their JSON's
gauges. After opening a completed package, select one or more traces to inspect
eta against its actual physical times and export the selected series as CSV.
Gauge tables are admitted separately from raster datasets. Switching packages
clears the previous traces while loading; rejected data is reported as unavailable,
and an obsolete background load cannot publish traces into the new selection.

The map toolbar also adds/edits labels, draws a profile polyline and shows source
outlines. Labels and profile geometry are saved with the project. **Compare and
Export** samples a polyline with nearest or bilinear interpolation and can show
profiles from both comparison inputs. Vertices remain zero-based column/row
samples. Verified metric root provenance gives distances in metres; other
contexts explicitly use cells without inferring registration or reprojecting CRS.
Per-view A/B/reference, interpolation, sample count and polyline are saved as an
analysis recipe with shared pending/conflict/Undo and project reopening.
The existing **Profile** and coastal histogram tools remain available beside it.

**Compare A - B** verifies both packages and requires matching field type, units,
physical time, matrix geometry, orientation, CRS, vertical datum and an identical
grid identity bound to admitted numerical root provenance. A filename or equal
matrix dimensions are insufficient. Mismatched runs are rejected; comparison performs no resampling.
The difference preview is derived data and does not replace either source run.
Comparison reports include masked L1/L2/RMS/max, support area/counts, units,
support-mask SHA, source/reference manifest SHA and the analysis recipe. Metric
weights come only from admitted grid provenance; the exact-grid rule remains.

Map export supports PNG, SVG and PDF with the active scene, legend and run/field
context. Profile and coastal graph exports support PNG, SVG, PDF and CSV; gauge
series export is CSV. **PNG sequence** writes indexed frames and a manifest of
their physical times into a new directory. **Video (FFmpeg)** additionally uses
an installed `ffmpeg` from `PATH` or an explicitly selected executable to encode
MP4, preserving the indexed intervals and holding the final frame for the previous
interval. Animation export requires at least two indexed times; it uses a fixed
active-frame value range and bounds preview images to a 4096-pixel edge. Long
comparison/animation work can be cancelled, and a failed export preserves an
existing destination. FFmpeg is not bundled in the Windows release.

## Windows release packages

Release builds produce a standalone Windows x64 UI ZIP with the public solver
SDK, Qt runtime/plugins, the complete MSVC x64 CRT, OpenMP and DXC
redistributable DLLs, symbols, SPDX SBOM, license notices, build provenance and
`SHA256SUMS`:

```powershell
cmake --preset windows-msvc-x64 `
  -DTSUNAMI_CPU_EXECUTABLE= `
  -DTSUNAMI_CONFIG_EXECUTABLE= -DTSUNAMI_RUNNER_EXECUTABLE= -DTSUNAMI_BACKEND_EXECUTABLE=
cmake --build --preset windows-msvc-x64-release --parallel 1
cpack --config .\out\build\windows-msvc-x64\CPackConfig.cmake -C Release -G ZIP
```

This package uses `toolchain_layout: viewer`; preparation and visualization
work without a solver. Users can select a compatible DLL explicitly. The SDK's
C example is a conformance signal and is not installed as a physical solver.
For an optional CLI compatibility bundle set `TSUNAMI_CPU_EXECUTABLE` to
`tsunami-cpu.exe` and `TSUNAMI_SIMULATOR_SOURCE_DIR` to its checkout, and supply
the matching adjacent simulator PDB. This installs one consolidated CPU
executable for the three tool roles. A complete legacy three-executable bundle
can be configured instead, but mixed or incomplete layouts are rejected. The
matching Qt SDK's module SBOMs and documentation under `Docs/Qt-<version>` must
be present for package attribution collection. The aggregate SPDX license fields
are `NOASSERTION`; the UI's Apache-2.0 license does not relicense dependencies.
Provenance schema 2 records UI/core source revisions, dirty state and bounded
source hashes including the solver SDK and vendored code. Bundled CLI tools
add simulator identity and tool hashes. It describes the
checkouts at packaging time and does not independently prove which source built
an externally supplied simulator executable.

Verify the archive through the same fail-closed contract used for release
evidence. Before any optional runtime smoke, the verifier statically parses all
packaged EXE/DLL imports and rejects an unresolved app-local dependency, missing
Qt UI DLL/plugin, wrong PE architecture, malformed PE or incomplete
MSVC/OpenMP/DXC runtime. It also rejects unsafe/duplicate ZIP paths, secret-like
payloads, missing or unlisted files, checksum/SBOM drift, invalid provenance and
missing PDBs. Because Windows searches the executable directory but not its
parent, CRT/OpenMP DLLs are installed beside each shipped executable directory
rather than relying on a global VC Redist.

For a static package gate that executes no packaged binary, pass
`-SkipRuntimeSmoke`:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\scripts\Verify-PortableRelease.ps1 `
  -PackagePath .\NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.zip `
  -SkipRuntimeSmoke `
  -EvidencePath .\out\release-static-evidence.json
```

Omit `-SkipRuntimeSmoke` for the full bounded package gate. Its host protocol-info
check and two hidden UI checks
and three additional CLI checks, when a CLI bundle is present, use an empty
`PATH` and isolated profile.
The package requires `NskTshSolverHost.exe` and its matching PDB. The host smoke
must report `dll_loaded=false`; it never inspects an external solver implicitly.
The UI executes `--release-smoke` and `--workspace-smoke`; the latter creates
only hidden `MainWindow` instances and must emit
`PORTABLE_UI_WORKSPACE_SMOKE status=PASS windows=2 layers=2`. Bounded execution
and suppressed system dialogs prevent a loader-error dialog from being mistaken
for success:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\scripts\Verify-PortableRelease.ps1 `
  -PackagePath .\NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.zip `
  -ExpectedSha256 '<published-sha256>' `
  -EvidencePath .\out\release-evidence.json
```

`-SkipBinaryAudit` exists only for synthetic verifier fixtures whose fake
`.exe`/`.dll` files are not PE images; it is not valid release evidence.

The same install graph can produce a WiX 4 x64 per-machine MSI. It uses the
constant UpgradeCode `DDF9FBB6-7C39-4FCF-B6D4-FD13CF2184C6`, installs into the
stable `Program Files\NskTSH\TsunamiSimUI` tree, allows a same-version repair or
replacement, and rejects downgrades. WiX must be available to CPack through its
standard `WIX` and extension-cache configuration:

```powershell
cpack --config .\out\build\windows-msvc-x64\CPackConfig.cmake `
  -C Release -G WIX

powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\scripts\Verify-WindowsInstaller.ps1 `
  -MsiPath .\NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.msi `
  -ExpectedUpgradeCode DDF9FBB6-7C39-4FCF-B6D4-FD13CF2184C6 `
  -ExpectedVersion 0.1.0 `
  -EvidencePath .\out\installer-evidence.json
```

The installer verifier reads the MSI tables, requires an all-x64 stable install
tree and MajorUpgrade policy, performs `msiexec /a` administrative extraction
into an isolated temporary directory, then feeds the extracted payload through
the portable checksum/SBOM/runtime verifier. It does **not** install the product
into the operating system and therefore is not evidence of a real in-place
upgrade, uninstall rollback, clean-machine acceptance, or publication approval.

The recorded candidate MSI
`04377e99c057169c0e42bc707879f18cac8e5cee8f75a4a2bf073148fa22bb7b`
passed the administrative verifier with 160 x64 components, 159 extracted files
and both packaged UI smokes. Its signature status is `NotSigned`. The report is
`out/ci-installer-2026-11-05/final-msi-verification.json`. Guest installation and
transaction results require the matching lifecycle report.

The reproducible installer lifecycle starts with a verified older ZIP and a
completed canonical build. This preparation command wraps the preserved R3
payload and the current candidate in separate MSI identities, and creates a
failure transform plus a guest contract template. `WixExtensionsRoot` is the
cache root containing `.wix/extensions`, with WiX 4.0.4 available at `WixRoot`.

```powershell
$uiRoot = 'D:/Data/Code/NskTSH/tsunami-ui'
$windowsShell = "$env:SystemRoot/System32/WindowsPowerShell/v1.0/powershell.exe"
$inputBundle = "$uiRoot/out/installer-inputs-acceptance-01"
& $windowsShell -NoProfile -ExecutionPolicy Bypass `
  -File "$uiRoot/tests/New-InstallerLifecycleInputs.ps1" `
  -BuildDirectory "$uiRoot/out/build/windows-msvc-x64" `
  -PreviousVerifiedZipPath "$uiRoot/out/solver-api-v2-2026-10-29/verified-package/NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.zip" `
  -ExpectedSha256 bd0e3f5c6024f72381c1fe0c8be7cf0dc876b9f3bc45037cd2f4b9f5bfb7ac16 `
  -OutputDirectory $inputBundle `
  -WixRoot "$uiRoot/.codex-tmp/wix-4.0.4" `
  -WixExtensionsRoot "$uiRoot/.codex-tmp/wix-extensions-4.0.4"
if ($LASTEXITCODE -ne 0) { throw 'Installer input preparation failed. Inspect its process logs.' }
```

Run the VM gate from an elevated 64-bit Windows PowerShell process with Hyper-V
available. The example pins the recorded Microsoft Windows 11 Enterprise
Evaluation ISO by SHA-256 and size. Its input bundle, ISO and new VM workspace
must be below this checkout's `out` directory, with the workspace parent already
present.

```powershell
& $windowsShell -NoProfile -ExecutionPolicy Bypass `
  -File "$uiRoot/scripts/Invoke-InstallerTestVm.ps1" `
  -IsoPath "$uiRoot/out/ci-installer-2026-11-05/windows11-enterprise-eval.iso" `
  -ExpectedIsoSha256 bc3f24086ebadc94489066b5ad78089e2cf5c3491e90e790bb81a2b199c10e38 `
  -ExpectedIsoBytes 8225329152 `
  -WorkDirectory "$uiRoot/out/installer-vm-acceptance-01" `
  -PreparedInputBundleDirectory $inputBundle `
  -GuestContractConfig "$inputBundle/contract-template.json"
if ($LASTEXITCODE -ne 0) { throw 'Installer VM gate did not pass. Inspect the preserved workspace.' }
```

Fresh runs handle one BCDBoot failure automatically. Recovery requires exit code
183 together with `Failed load key BCD00000000` and `c0000035` in the captured
diagnostics. The wrapper preserves partial files and constructs a new store on
its owned EFI partition with qualified bindings to the actual GPT disk and
partition GUIDs. Every BCD operation names an explicit non-system file and
requires validated readback before guest start. Other boot failures retain
their failed evidence for investigation.

Use `Resume-InstallerTestVm.ps1` only for an older prepared workspace that stopped
at that admitted collision before its first guest start. Supply the failed
report's independently recorded SHA-256, VM ID and nonce, and a new retry
directory inside the prepared workspace. Replace the placeholders below with
the retained identities.

```powershell
$uiRoot = 'D:/Data/Code/NskTSH/tsunami-ui'
$windowsShell = "$env:SystemRoot/System32/WindowsPowerShell/v1.0/powershell.exe"
$preparedWork = "$uiRoot/out/installer-vm-prepared-01"
$expectedVmId = '<recorded-vm-guid>'
$expectedNonce = '<recorded-32-character-hex-nonce>'
$failedReportSha256 = '<independently-recorded-vm-gate-evidence-sha256>'
& $windowsShell -NoProfile -ExecutionPolicy Bypass `
  -File "$uiRoot/scripts/Resume-InstallerTestVm.ps1" `
  -ResumePreparedWorkspace $preparedWork `
  -ExpectedVmId $expectedVmId -ExpectedNonce $expectedNonce `
  -ExpectedPreparedReportSha256 $failedReportSha256 `
  -RetryEvidenceDirectory "$preparedWork/resume-01"
if ($LASTEXITCODE -ne 0) { throw 'Prepared VM recovery did not pass. Inspect its new retry evidence.' }
```

The resume path validates the sealed inputs and original disk/VM identities,
repairs the private EFI store and writes `resume-evidence.json` into the new
retry directory. The original failed report stays checksum-bound. Already
booted guests and unrelated failures are refused by this entry point. Fresh
runs continue to use `Invoke-InstallerTestVm.ps1` above.

Product installation, transactional failure recovery, same-version replacement,
repair, uninstall and reinstall execute inside the new offline guest. The host
performs packaging and identity-bound image preparation. Guest execution checks
the contract hash, nonce, VM identity and SMBIOS UUID before using Windows
Installer. Collection mounts the stopped guest disk read-only and verifies the
copied evidence hashes. The VM and VHDX remain available for inspection after
success or failure. Both baseline and candidate currently retain version
`0.1.0`; higher-version upgrade and direct downgrade execution remain
**NOT_EXECUTED**. Recovery11 completed the six same-version transactions for
the frozen CI14 package, including expected fault rollback and data reopening;
it does not admit the later schema6 UI. Full current CI and versioned VM
acceptance require their own final reports.
The exact media record, required evidence and current scope are described in
[Windows release acceptance](docs/RELEASE_ACCEPTANCE.md).

For a publishable candidate also pass `-RequireAuthenticode`; when SBOM
provenance must fail closed as well, run `Verify-PortableRelease.ps1
-RequireCleanProvenance` directly, since that switch lives on the portable
verifier. Those switches fail closed; they do not sign artifacts
or turn a current-host smoke into clean-machine acceptance. The verifier itself
is included under `bin/tools/` so an unpacked release can be checked, while CI
should invoke the trusted copy from the source revision being built.

`TSUNAMI_REQUIRE_BUNDLED_SYMBOLS=ON` makes missing bundled PDBs fail the package.
`TSUNAMI_REQUIRE_BUNDLED_WINDOWS_RUNTIME=ON` fails configuration unless the
compiler installation provides the x64 CRT/OpenMP redistributables and the
Windows SDK provides `dxcompiler.dll` plus `dxil.dll` for explicit packaging.
`TSUNAMI_REQUIRE_SIGNED_RELEASE=ON` additionally requires a Windows signing
certificate thumbprint in `TSUNAMI_SIGNING_CERT_SHA1` and fails closed when the
installed release binaries are not validly signed. The ordinary developer ZIP/MSI
does not claim signing, clean-machine install, real upgrade/rollback or release
publication acceptance. Use **Help → Export Diagnostic Bundle…** to write a
bounded, versioned support artifact containing catalog state, verified telemetry,
known lifecycle identities/hashes and bounded log tails; unhandled Windows
exceptions write minidumps under the application's local crash-dump directory.

## Complex cases
### CoastHistogramTool
Coastal cells are linked into an 8-connected graph, split into connected
components, and each component large enough to keep is walked to give the
histogram its order. The walk always steps onto the most constrained unvisited
neighbour (fewest unvisited neighbours of its own, orthogonal before diagonal).
That is a greedy heuristic, not a guarantee: it keeps the walk from cutting the
diagonal corners an 8-connected contour carries, but it can still box itself in.
- **Islands / closed loops**: a smooth perimeter is emitted once, one bar per
  cell. A ragged perimeter can still dead-end and retrace, so bars may exceed
  cells there too.
- **Breaks (multiple components)**: each plotted component is ordered
  separately, and they are joined by separators so that all of them appear.
- **Coves / dead ends**: the walk retraces out of a dead end, re-emitting those
  cells, so the series stays spatially continuous. A cove is therefore walked
  twice, in and back out, as a survey along the shore would be.
- **Tiny components**: components below 5 cells are treated as coastal noise and
  are not plotted; the number dropped is reported in the tool.

Within a plotted component every cell is emitted at least once and consecutive
bars are always neighbouring cells; only the amount of retrace varies with the
shape. Components themselves are separated by an explicit separator, and cells
with no wave-height sample, or in a component below the size filter, are not
plotted at all. Because of the retrace the number of bars can exceed the number
of coastal cells. The map overlay and the reported "Coast nodes" count take each
cell once.

## License
Apache-2.0 © NskTSH — see [`LICENSE`](LICENSE) and `NOTICE`.
