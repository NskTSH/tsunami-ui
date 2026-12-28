# Project data storage

S1–S5 and H1–H6 were verified in the Windows UI scope on 2026-10-28.
Later R4 lifetime/resource records were kept in `PRODUCTION_READINESS.md` until
2026-12-28 and remain in its git history.
The M1.1/M2.1 shared-raster increment is verified: 72/72 CTest, with reports and
hashes under `out/m1-raster-2026-11-06/`. Earlier storage/P0 counts below apply
to their recorded snapshots.

## Choosing storage

Use **File → Save Project As…**, choose a `.tsunamiproj` destination, then
choose one of three storage modes:

| Mode | Inside the project | Outside the project |
|---|---|---|
| External file links | Workspace, parameter snapshot, views, layers, gauges and settings | Terrain, scenario/input files and result packages |
| Include input data; link results | Workspace plus terrain, saved canonical scenario and its input dependency closure | Result packages |
| Include input data and results | Workspace, input closure and all connected result packages | Simulator/tool installations and optional historical import locations |

**Save Project** keeps the current storage mode. **Open Project…** and recent
projects detect the format from the contents. External-link files remain the
schema-5 JSON workspace. Newly included project data uses HDF5;
existing ZIP64 containers remain readable and retain their format on Save.
The container format is managed by the application, with no format selector.
Both container implementations use a separate version-1 storage manifest;
the internal workspace is schema 5; versions 1–4 migrate on opening.

The workspace includes a versioned `model_draft`: unfinished Domain Builder
settings, buildings and the RF design-basis draft are inline metadata for every
storage policy. Valid pending editor changes are settled before capture. Invalid
or conflicting changes remain in their forms and veto project saving. Accepted
changes participate in the shared document Undo/Redo history.
The domain draft optionally stores `raster_import`: automatic/positive-up/
positive-down source interpretation, explicit grid registration and a NODATA
declaration. Workspace schema 5, ModelDraft schema 1 and domain draft schema 1
are unchanged. Missing options keep their legacy automatic meaning without
inserting a new field or changing the old draft merely by opening it. Source
settings are metadata; they do not change the bytes of an included raster.

Current parameter values are authoritative in the embedded parameter snapshot.
An original `.par` may be missing or out of date without invalidating that
snapshot. Its import/export locator is not an additional required input.
Unsaved scenario changes must be saved or project saving cancelled; saving a
project cannot silently package an older on-disk scenario. Shared windows take
part in this guard. A stale editor cannot overwrite a scenario changed by
another editor: the conflicting draft stays dirty and can be saved under
another filename. This optimistic check is not a cross-process transaction.

## Data and references

Linked JSON paths are saved relative to the destination project where possible.
Inside an archive, embedded paths are relative to the extracted workspace;
outside data uses the reserved `external:` reference tag and is resolved
against the real container's parent. Readers return ordinary absolute paths to
the existing grid, scenario and result readers. Machine executable paths are
never interpreted as embedded data and executables are not collected.

The collector follows explicit dependencies, rather than arbitrary directory
trees or every JSON field named `path`:

- A saved canonical scenario contributes its registered input files, coastal
  raster aliases and independent vertical-datum report assets. Paths are
  relocated together; expected SHA-256 bindings remain in place. Future run
  output directories remain outside the project payload.
- A prepared domain contributes its original manifest, root grid, child grids
  and computational mesh with their relative structure intact.
- The model draft's `domain_preparation.source_path` contributes the original
  terrain input, and `prepared_manifest_path` contributes the full prepared
  package closure even before a canonical scenario exists. These paths relocate
  and retain source leases just like the other explicit input dependencies.
  `output_directory` remains a future destination. Building structural references
  and normative source URLs remain metadata and are never opened as input files.
  Changing raster interpretation or geometry clears a stale prepared locator;
  saving authoring settings does not authorize reusing an old mesh.
- A result contributes `run_manifest.json` and exactly its artifact ledger.
  Native state, mesh epochs, raster index, diagnostics and gauges retain their
  original bytes and checksums.
- Provenance source URIs and the prepared domain's historical `source.path`
  are retained as provenance. They do not automatically copy the original
  source repository or full DEM outside the actual run dependencies.

The canonical scenario JSON is relocated; prepared and completed-result
manifests are not rewritten. Repeated references to the same payload are
shared in the container.

## Container and I/O

The storage manifest declares the format, version, storage mode and exact
entry paths, uncompressed sizes and SHA-256 values. `workspace.json` is one of
the declared entries. Format-specific checksums and SHA cover the extracted
bytes before publication. Payload and ledger entries must agree exactly.

Compression and extraction run in a worker using 64 KiB I/O chunks and
Unicode-safe Qt file callbacks. Save uses `QSaveFile` with direct overwrite
fallback disabled. Cancellation, input changes during capture/write, corruption
or resource failures preserve the previous destination and live project. Once
the codec has sealed its snapshot, later edits to original inputs belong to a
future save. GUI publication
happens on the owner thread. Workspace edits newer than the save snapshot
remain dirty after the saved snapshot is published.

Admission bounds include 20,000 ZIP entries, 16 GiB per payload file, 64 GiB
total uncompressed data, an 8 MiB storage manifest, and the existing 16 MiB
workspace limit. Miniz's allocations are bounded to 64 MiB before central
directory parsing; this is not a bound on total UI process memory. Extraction
requires payload disk space plus a reserve. Unsafe paths, duplicate/colliding
names, unsupported ZIP features, symlinks and unlisted entries are rejected.
The reserve is rechecked during bounded writes and extraction. A guarded save
can temporarily require the old destination and two new compressed copies.

The pinned ZIP dependency is [miniz 3.1.2](https://github.com/richgel999/miniz/releases/tag/3.1.2),
commit `77d0dce8627735138c51770d1799a1ef48f2117d`. Source hashes and upstream
license are retained in `third_party/miniz/`; the static dependency's license
is included in installation notices.

## Private working copies and permanent assets

Each open creates a separate editable working copy. Verified copies are held
by the project, scenario/result models and background operations. Releasing the
last owner schedules cleanup. The cache tracks process creation identities to
recover abandoned copies after a crash, preserves unknown ownership, and applies
a default 128 GiB quota plus a 64 MiB physical disk reserve. A trusted registry
outside decoded payloads establishes cleanup authority. Legacy unmarked
directories require separate operator management.

Before an external project, scenario or CLI request is published, any required
private dependencies are copied into an owned `tsunami-assets-UUID` directory
beside the saved document. Registered references point to the permanent copy.
Prepared/result manifests preserve their bytes and package layout. Published
asset generations and run history have permanent ownership and separate storage
from the automatic cache. CLI promotion finishes before validation and dry-run.

Scenario saves run on a worker with progress and cancellation. Newer editor
changes stay dirty after an older snapshot finishes. Separate opens keep
independent editable scenarios. User exports and saved project containers use
destinations outside private working copies.

## HDF5

HDF5 stores the same original payload bytes in generated chunked byte datasets,
preserving prepared/result bindings. A separate versioned raster schema stores
float64 values, georeferencing and NODATA and supports bounded window reads.
The shared `RasterSource` reads ASC/Z/HDF5 and produces positive-up metre
elevations, an explicit mask, registration and original-source SHA for viewer,
builder and application-owned DLL input preparation. A prepared manifest may
contain a strict version-1 root `normalization` record; older V1/V2 manifests
without that optional record remain readable. The manifest bytes and SHA
bindings are preserved when packaged. A selected legacy CLI has its own file
format constraints and requires a prepared canonical scenario for nondefault
source import settings. Solver DLLs receive arrays, not a project or HDF5 handle.
The UI exposes project contents rather than its packing format. Technical
schemas, source pins, raw-chunk decoding, import/export and current limits are
documented in [HDF5 storage](HDF5_STORAGE.md).

DLL History retains the complete ModelDraft in the owned job workspace, alongside
the numerical snapshots. Repeat restores the same source interpretation with
builder, building catalogue and RF draft from those owned sources. This remains
application metadata and introduces no HDF5 dependency in the plugin API.

## Verification and example

The initial S1–S5 Windows MSVC x64 Release build and static PE audit passed. The
generated CTest registry contains 36 suites; 31 selected UI/tooling suites passed
in 55.94 seconds. Their 28 full Qt reports have 535 PASS entries (including
init/cleanup), with no failures, skips or blacklisted entries. The five focused
project/scenario suites also passed. Independent .NET `ZipArchive` read both
retained ZIP64 containers and verified every manifest-bound size and SHA-256.

A small loadable project is retained at
`out/project-storage-2026-10-28/portable-examples-final/example-embedded-terrain.tsunamiproj`.
It contains a 2×2 ASC terrain and parameter snapshot. The test moved the
container, deleted the original terrain, reopened it through `Project`, checked
the original payload bytes and loaded coordinates/depth values, and saved it
again before retaining the example.

Evidence is in `out/project-storage-2026-10-28/verification-summary.json`,
`ui-regressions.xml`, full `test-reports/`, `*-standard-zip.json` and `review.md`.
Maximum-size stress, Linux/macOS, real-simulator integrations and a newly
packaged runtime were not executed. Storage tests do not close scientific P1
acceptance or change solver qualification.

The HDF5 extension was subsequently verified with 35/35 selected CTest suites
from a registry of 40, 8/8 focused suites and five independent h5py reads. The
dialog exposes only data-inclusion policies; its labels do not mention container
formats. Current HDF5 evidence is under `out/hdf5-2026-10-28/`, including a
loadable `examples-first/example-hdf5-project.tsunamiproj` with a typed raster
inside. Full verification details and limits are in [HDF5 storage](HDF5_STORAGE.md).
