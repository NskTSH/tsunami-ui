# tsunami-ui

Qt6 desktop app for the **NskTSH** tsunami stack: load bathymetry grids, view
results, inspect coastal wave histograms / profiles over a map, and (optionally)
launch simulations. **Works standalone as a results viewer** — no simulator
required to open and analyze results.

## Screenshots
![Map & result (Japan S7)](docs/TsunamiSimulatorUI_MapAndResult_ResultS7.png)

More in [`docs/`](docs/): bathymetry view, closer result, parameters, and the simulation tab.

## Place in the NskTSH ecosystem
- Depends on [`tsunami-core`](https://github.com/NskTSH/tsunami-core) — header-only
  I/O foundation (parsers/formats/params/coord/sources). **Sibling repo** by workspace convention.
- Optionally runs `tsunami-simulator` (private) — the SWE solver,
  launched as an external `.exe` (discovered lazily; not required to start the UI).
- Data / results: workspace convention — see
  [`tsunami-data/WORKSPACE.md`](https://github.com/NskTSH/tsunami-data/blob/master/WORKSPACE.md).

## Requirements
- C++20 compiler (MSVC 2022 or recent Clang/GCC), CMake ≥ 3.20, Qt6 (Widgets, Network, Concurrent).
- `tsunami-core` cloned **as a sibling** (next to this repo).

## Build

The checked-in presets contain no workstation-specific Qt, compiler, Ninja or
Visual Studio paths. Clone `tsunami-core` next to this repository, expose the Qt
kit for the current process, and run the same preset used by CI:

```powershell
$env:QT_ROOT_DIR = '<path-to-Qt6-kit>'
cmake --preset windows-msvc-x64
cmake --build --preset windows-msvc-x64-release
ctest --test-dir .\out\build\windows-msvc-x64 -C Release `
  -R '^(TsunamiUiContractTests|PortableReleaseVerifierTests|AppLocalRuntimeAuditTests)$' `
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
it intentionally has no bundled `tsunami-config`, `tsunami-run`, or production
backend. Automated validation must never start `TsunamiSimUI.exe` without
arguments or use a visible window as proof of readiness.

The focused CTest command above is console/static-only and excludes
`PortableReleaseRuntimeSmoke`. Run the complete preset only when packaged
runtime execution has been explicitly requested. The verifier runs bounded
`--release-smoke` plus `--workspace-smoke`: the first creates no `MainWindow`;
the second creates two real hidden windows to verify shared data, independent
per-view rendering and close/reopen persistence, then tears them down without
showing an interactive UI.

Override `TSUNAMI_CORE_DIR` or `CMAKE_PREFIX_PATH` in the ignored
`CMakeUserPresets.json` when the repositories/Qt kit are not in their conventional
locations. Compatibility preset names such as `msvc-release` remain available,
but resolve through the same portable base.

## Dependency on tsunami-core
The UI consumes the header-only target `NskTSH::tsunami-io` from `tsunami-core` (parsers/formats:
`ASCParser`, `ZDataParser`, `DefaultParametersParser`, `EllipsoidalSource`, `CoordSystem`).
CMake links it via `add_subdirectory(${TSUNAMI_CORE_DIR})`. No DLL — header-only source dependency.

## Running simulations (optional)
The UI never requires a simulator to start. The Run tab auto-discovers
`tsunami-simulator` in this order: saved setting → app-local `simulator/` →
`$TSUNAMI_SIMULATOR_HOME` → sibling `tsunami-simulator` build → `PATH`. If none is
found, viewing keeps working; you can also point to a backend via **Browse…**.
Launching additionally requires a compatible `tsunami-config` / `tsunami-run`
toolchain, discovered app-locally, from `$TSUNAMI_TOOLCHAIN_HOME`, from a sibling
build, or from `PATH`.

Each launch persists an immutable `run-request.json` (schema 6) under the platform
`AppDataLocation/requests/<run-id>`. The request records operator intent, selected
inputs, exact toolchain paths, lifecycle sidecars, timeout, staging and memory
limits; `tsunami-config` remains the sole owner of solver configuration semantics.
`tsunami-run` publishes the terminal `run_manifest.json` under
`AppDataLocation/runs/<run-id>`. That terminal manifest is authoritative for the
solver outcome; a local configuration or dispatch failure is recorded separately
as a versioned dispatch outcome and is never presented as a solver manifest.

The durable queue permits one memory/disk-heavy host run at a time. History and
recovery survive a UI restart, an authenticated process-control record allows
reattachment, queued and active runs can be cancelled, and operator telemetry
reports phase, progress, ETA, memory/staging usage, checkpoint, CFL and terminal
reason without changing terminal package authority.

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

## Windows release packages

Release builds can produce a Windows x64 ZIP with the UI, compatible simulator
tools/backend, Qt runtime/plugins, the complete MSVC x64 CRT, OpenMP and DXC
redistributable DLLs, symbols, SPDX SBOM, license notices, build provenance and
`SHA256SUMS`:

```powershell
cmake --build --preset windows-msvc-x64-release
cpack --config .\out\build\windows-msvc-x64\CPackConfig.cmake -C Release -G ZIP
```

Verify the archive through the same fail-closed contract used for release
evidence. Before any optional runtime smoke, the verifier statically parses all
packaged EXE/DLL imports and rejects an unresolved app-local dependency, missing
Qt UI DLL/plugin, wrong PE architecture, malformed PE or incomplete
MSVC/OpenMP/DXC runtime. It also rejects unsafe/duplicate ZIP paths, secret-like
payloads, missing or unlisted files, checksum/SBOM drift, invalid provenance and
missing PDBs. Because Windows searches the executable directory but not its
parent, CRT/OpenMP DLLs are installed beside `bin`, `bin/tools` and
`bin/simulator` executables rather than relying on a global VC Redist.

For a static package gate that executes no packaged binary, pass
`-SkipRuntimeSmoke`:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\scripts\Verify-PortableRelease.ps1 `
  -PackagePath .\NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.zip `
  -SkipRuntimeSmoke `
  -EvidencePath .\out\release-static-evidence.json
```

Only after explicit authorization, omit `-SkipRuntimeSmoke` for the full bounded
package gate. Its five child checks use an empty `PATH` and isolated profile.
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
