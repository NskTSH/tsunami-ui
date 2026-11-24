# HDF5 implementation notes

HDF5 is an internal storage detail for newly included project data. The project
dialog exposes only three data-inclusion policies: external links, include
inputs with linked results, and include inputs with results. It has no ZIP/HDF5
selector. Existing JSON and ZIP64 projects are still detected from their bytes.
Save preserves an existing project's internal format; Save As uses HDF5 for
included data. All project files retain `.tsunamiproj`.

## Project schema 1

The root has exactly two hard links, `/manifest` and `/files`. The manifest is
a bounded uint8 vector containing canonical compact UTF-8 JSON:

```json
{
  "format": "nsktsh-project-hdf5",
  "schema_version": 1,
  "storage_mode": "embedded_inputs",
  "files": [
    {
      "path": "workspace.json",
      "dataset": "/files/000000",
      "size_bytes": 1234,
      "sha256": "..."
    }
  ]
}
```

Each declared file maps to one rank-1 uint8 dataset with an ordered six-digit
name. Nonempty datasets use gzip level 4 and Fletcher32, with chunks of at most
64 KiB. Empty files are zero-length datasets. The original workspace, source
files, prepared-domain manifests, meshes and terminal result artifacts retain
their bytes. The shared `ProjectStorage` collector applies the same dependency
and path rules to HDF5 and legacy ZIP projects.

Admission binds every generated dataset exactly once to a safe relative path,
size and SHA-256. Extraction publishes a fresh private working copy only after the
entire container and every payload have passed verification. An initial/final
bounded archive hash and filesystem fingerprint detect a changed container.
Failed extraction or workspace admission releases its unpublished copy. Projects,
models and workers retain explicit leases. Last-owner cleanup and dead-owner
recovery operate through the trusted private-cache registry. Durable project,
scenario and CLI references are copied to permanent owned assets before
publication. See `PROJECT_STORAGE.md` for ownership and quota details and
`PRODUCTION_READINESS.md` for current R4 verification status.

Waiting for HDF5 serialization is cancellable. Each bounded write/extraction
rechecks the physical disk reserve, including the final publication copy.

Workspace schema 5 also retains optional source-import metadata in
`model_draft.domain_preparation.raster_import`. This is a strict version-1
RasterImportOptions object, not a change to either HDF5 container schema.
Absent options preserve legacy automatic interpretation and the old draft
snapshot. Save/Open and Undo/Redo retain explicitly edited settings.

## Raster schema 1

A numerical raster is a separate HDF5 schema, with exactly two root hard links:

- `/metadata`: bounded uint8 canonical compact JSON, at most 8 KiB.
- `/values`: rank-2 IEEE float64, `[rows, columns]`, row-major.

Metadata has `format=nsktsh-raster-hdf5`, `schema_version=1`, rows, columns,
quantity, units, orientation, georeferenced, xll_corner, yll_corner, cell_size
and nodata_value. Georeferenced rows are north-first; unregistered grids keep
index coordinates. The raster writer uses little-endian float64, chunks
`[1,min(columns,8192)]`, shuffle, gzip level 4 and Fletcher32. Readers admit
the explicit LE/BE float64 representations, not arbitrary compound or
variable-length HDF5 types.

The application terrain importer accepts `quantity=bathymetry_depth` with
depth positive down, or `quantity=terrain_elevation` with elevation positive up;
both require `units=m`. Quantity and embedded registration are authoritative:
conflicting source-convention or registration overrides fail admission.
`RasterSource` converts valid values to positive-up metre elevations and carries
an explicit validity mask separately. The viewer derives depth values from that
normalized field; DLL preparation derives its depth/mask arrays from the same
reader. HDF5 depth values therefore do not receive an extra ASC-style negation.
NODATA applies even when a raster has only index coordinates. Explicit
registration enables preparation of an otherwise unregistered raster.

ASC and Z now enter that same reader. ASC admits matching corner or centre
registration headers and defaults to elevations upward. Z defaults to depths
downward, with optional explicit lower-left corner/cell size and NODATA; absent
NODATA does not invalidate an otherwise finite value. None of these choices
performs CRS/datum conversion.

`Hdf5Raster::readWindow` reads only the requested rectangle and adjusts the
returned lower-left origin. It does not materialize the complete raster. Full
reads default to a 512 MiB decoded-value limit. The common reader temporarily
holds normalized flat elevations and a validity mask while GridDataset builds
viewer row vectors. Its transient payload can therefore include two double
arrays plus a mask, the old live grid and other process memory. This is not a
total-process memory guarantee or tiled/out-of-core access.

**File → Open Bathymetry…** admits `.h5`/`.hdf5` rasters with this schema.
**File → Export Bathymetry as HDF5…** exports an immutable shared-row snapshot
in a worker with progress and cancellation. Replacing/closing the live grid does
not invalidate that snapshot, and export does not change the selected solver
input. Domain Builder's **Preview source raster** uses its saved import options;
ordinary opening uses matching project source options or automatic defaults.
The application prepares arrays for solver DLLs. HDF5 is not an input-format
requirement for a provider, and legacy CLI file support remains separate.

Prepared geometry is still emitted as canonical ASC grids/mesh plus a V1/V2
manifest. Its optional strict root `normalization` record binds source format,
resolved sign, metre units, north-first orientation, registration, mask sentinel
and import options. `source.sha256` remains the original file's digest, distinct
from prepared-grid hashes. Old V1/V2 manifests without normalization continue
to load. Selected-crop NODATA is rejected before preparation staging; masked
cells outside the selected rectangle are allowed. Pipeline provenance carries
the normalization into the generated canonical scenario.

Generic arbitrary HDF5 browsing, automatic scientific result conversion, direct
HDF5 solver inputs, CRS reprojection and a new scientific qualification are
outside this increment.

The 2026-11-06 M1.1/M2.1 increment is implemented and verified: 72/72 CTest,
61 Qt suites and 1421 PASS entries including init/cleanup, with no skips.
`RasterSource`, `RasterImportWorkflow`, `RasterSolverInput` and
`RasterPipelineWorkflow` contributed 65 new test scenarios (73 PASS entries
including their eight init/cleanup entries). Evidence belongs to `out/m1-raster-2026-11-06/`;
the 2026-10-28 executed results below cover their earlier source snapshot.

## Bounded I/O and publication

Every HDF5 call, including handle destruction, is serialized by the shared
`Hdf5Support::Guard`. On Windows upstream rejects its thread-safe static-library
configuration, so this application-level lock is required. Native VOL and SEC2
are selected explicitly. Custom ambient VOL/driver settings are refused before
initialization; dynamic plugin loading is disabled. UTF-8 filenames reach the
upstream Windows UTF-8-to-UTF-16 file opener.

Readers reject soft/external links at each path component, virtual datasets,
external storage, unsupported filter pipelines, oversized chunks, unexpected
objects and invalid shapes before payload reads. The allowed ordered filter
pipeline consists of optional shuffle, DEFLATE and Fletcher32.

Declared HDF5 chunk dimensions alone do not bound automatic DEFLATE allocation.
For chunked datasets `Hdf5Support::ReadSlice` therefore obtains the stored size
first, admits at most 64 KiB + 1024 bytes, and uses capacity-aware raw chunk
reads. Its own DEFLATE step has a fixed output buffer of at most 64 KiB and
requires stream completion, exact decoded length and no trailing input. Checksum
and unshuffle steps also stay bounded. Chunked payload never enters automatic
`H5Dread` decompression. Small unfiltered contiguous/compact selections use the
ordinary HDF5 read API. Failed/cancelled slices leave caller output unchanged.

Writers stream input in cooperative blocks, check disk reserve around writes
and flushes, and finalize a private same-directory temporary file. All HDF5
handles close before a bounded copy through `QSaveFile` and atomic replacement.
The second copy needs extra disk space. Cancellation and admission/source errors
preserve the prior destination. Source reads stop at the initially admitted
size, with a one-byte growth probe rather than an unbounded EOF loop.

Project budgets remain 16 GiB per payload, 64 GiB total, 20,000 entries,
8 MiB manifest and 16 MiB workspace. Physical HDF5 files have a 72 GiB ceiling.
These are admission bounds, not proof of maximum-size or total-process stress.

## Source dependencies

`cmake/Hdf5Dependency.cmake` builds static C dependencies from hash-pinned source
archives, without Git checkout, system-library discovery or additional runtime
DLL deployment:

| Dependency | Source tag | Source archive SHA-256 |
|---|---|---|
| HDF5 | 2.2.0 | `5b8d75125ae7b4fef55d3b39e8d3dbfd238cdf63b6518afd67fa69ac80f06542` |
| zlib | v1.3.2 | `b99a0b86c0ba9360ec7e78c4f1e43b1cbdf1e6936c8fa0f6835c0cd694a495a1` |

The hashes identify the declared GitHub codeload archives, which differ from the
separately published release tarballs. Upstream source is not patched. CMake
3.26+ and network access on the first fetch are required; cached sources support
subsequent builds. Standard FetchContent source-directory overrides can supply
offline sources; an override must contain the same independently verified source
archive. HDF5/zlib tools, examples, tests, language bindings, shared libraries
and package installation are excluded. Matching LICENSE files are installed in
the application notices.

Primary references: [HDF5 2.2.0 release](https://github.com/HDFGroup/hdf5/releases/tag/2.2.0),
[zlib 1.3.2 release](https://github.com/madler/zlib/releases/tag/v1.3.2),
[HDF5 zlib build integration](https://raw.githubusercontent.com/HDFGroup/hdf5/2.2.0/config/HDF5UseZLIB.cmake),
[dataset APIs](https://portal.hdfgroup.org/documentation/hdf5/latest/group___h5_d.html).

## Executed verification, 2026-10-28

The canonical Windows MSVC x64 Release build passed. All 35 selected CTest
suites passed in 64.04 seconds from a generated registry of 40 suites. The 32
full QtTest reports contain 662 PASS entries including init/cleanup and no
failures, skips or blacklisted entries. Eight focused HDF5/grid/project suites
also passed, including actual widget export/import, snapshot replacement and
Cancel-button behavior. The final static audit after all test executables were
built found 74 PE files, 1067 imports and zero unresolved imports.

Independent h5py 3.16.0, backed by its own HDF5 2.0.0 wheel, read all five
retained examples, checked typed rasters and nested raster payloads, and verified
each project size/SHA binding. Evidence and source/binary hashes are under
`out/hdf5-2026-10-28/verification-summary.json`; independent output is in
`independent-hdf5-verification.json`. Loadable project and raster examples are in
`examples-first/`. The suffix denotes the first, successful focused run.

Maximum-size stress, other operating systems, real solver integrations and a
newly packaged runtime were not executed. Scientific P1 acceptance is separate.
