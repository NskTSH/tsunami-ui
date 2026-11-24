# Dynamic mesh, local timesteps and DG runup

Implementation and verification record for D1–D6, 2026-10-22. Verification
results are recorded in the development plan after the common native/Qt build.
Existing H1–H6 and N1–N5 packages are preserved.

## User workflow

1. Open **File → Prepare Domain and Runup…**. Prepare or open a hash-verified
   Cartesian elevation grid with a triangular mesh. Heights are positive up;
   declare the real horizontal CRS and vertical datum.
2. For nested structured grids choose **Prepared hierarchy FV (CPU)** and
   **Local conservative steps**. Each child takes the product of the ratios
   along its parent path in local updates per root interval.
3. For DG runup choose **Adaptive wet/dry DG (CPU)**. Set still-water level,
   initial wave, output interval and number of intervals. The solver selects
   smaller internal steps as necessary. CFL must be in `(0, 0.25]`.
4. Enable runtime adaptation if needed. Its interval is in output steps;
   maximum refinement depth counts binary bisections from an initial
   triangle. Thresholds are depth variation/surface jumps in metres, with
   a separate wet-front criterion. The coarsening threshold must be lower
   than the refinement threshold.
5. Save/open the scenario, validate, dry-run and launch through the canonical
   run panel. Open the completed output folder containing `run_manifest.json`.
   Use **Mesh / grid** and the timeline to inspect the changing native mesh.
   Select inundation maps alongside their land/extent masks.

The dry threshold classifies the wet front and activates the near-dry
momentum-mode limiter. It influences the evolution but never deletes a
positive amount of water from the numerical state. Arrival time `-1` means
the land sample was not reached; duration is accumulated at accepted internal
step endpoints. Raster fields sample root cell centres and are not integrals
over root cells. Native P1 coefficients and the regrid ledger are separate
artifacts for conservation analysis.

## Numerical contracts

| Profile | Numerical method | Geometry and time |
|---|---|---|
| `prepared-hierarchy-fv-cpu`, synchronous | Existing HR/HLL FV, SSPRK2 | All active grids share the stable step |
| `prepared-hierarchy-fv-cpu`, local | HR/HLL FV, shared integrated face registers | True per-grid updates; first-order temporal coupling |
| `prepared-mesh-dg-cpu` | Existing P2/CN DG | Fixed supplied mesh, fully wet domain |
| `prepared-adaptive-dg-cpu` | P1 DG, HR/HLL, SSPRK2 and positivity limiting | Fixed or dynamically refined/coarsened mesh; wetting and drying |

LTS evaluates each shared face at the least common multiple of its owners'
frequencies. The same integrated mass flux enters opposite registers. A
grid commits only at its own endpoint. The whole root interval is atomic:
CFL, non-finite state, budget or cancellation failure preserves its preceding
state and statistics. Diagnostics record actual updates by level, flux
evaluations and measured mass/interface residuals. The first-order coupling
uses held coarse states; it does not claim second-order multirate accuracy.
The reported local CFL is the maximum accepted cell update's accumulated
face signal integral divided by its area. It includes the real face
subintervals and is the same dimensionless quantity checked before commit;
rejected or cancelled root intervals cannot change its published maximum.

The new DG state is `(h0,hx,hy,hu0,hux,huy,hv0,hvx,hvy)`, with physical
gradients about the triangle centroid. It evolves all nine coefficients.
Vertex positivity scaling preserves means and applies after each SSPRK
stage; a negative mean rejects the step. Near dry vertices, momentum slopes
are made consistent with the limited depth while retaining both momentum
means. This is distinct from the existing fully wet P2 implementation.

A further mean-preserving velocity limiter acts on momentum gradients
relative to the cell mean velocity: `grad(m) - u_mean * grad(h)` receives
one common scale for both components. At vertices its norm is bounded by
the local depth times a velocity radius built from neighbouring mean
velocities and gravity-wave speeds. It leaves the entire depth polynomial
and all three conservative means unchanged. This prevents nearly dry
vertex reconstructions from generating unphysical velocities and vanishing
CFL steps. The cone constraint is rotationally invariant and the operation
does not increase integrated kinetic energy; these properties do not imply
entropy stability of the complete solver or of its other limiters.

Bathymetry is a signed constant on each original triangle. Children inherit
that exact constant; coarsening returns only original sibling families.
Thus adaptation does not resample the DEM or introduce a changing bed
source. A finer solution mesh cannot recover unresolved terrain. Terrain
convergence requires generating a finer initial mesh/terrain representation.
The onshore scenario carries a complete coastal-data declaration: CRS,
vertical datum, axis order, resolution, still-water level and dry threshold
must agree with the verified prepared terrain. The `bathymetry` and
`topobathymetry` inputs must identify identical bytes; relocated aliases
are independently hash-checked before execution.

The persistent binary forest uses conforming shared-edge bisection. Refining
restricts a parent P1 polynomial exactly to its children. Coarsening uses an
L2 projection followed by mean-preserving positivity control. Coarsening
closure must remove all uses of a midpoint; protected/finer neighbours may
prune the request. Candidate topology, state, conservation and raster
coverage are checked before replacing the accepted state.

The numerical design follows mean-preserving DG positivity principles
described by [Xing and Zhang](https://www.math.purdue.edu/~zhan1966/research/paper/xz2012.pdf).
The distinction between general linear-bottom wet/dry DG and this profile's
element-constant bed is deliberate; see the additional shoreline treatments
in [Vater, Beisiegel and Behrens](https://preprint.math.uni-hamburg.de/public/papers/hbam/hbam2017-20.pdf).
Analytic wet/dry test references include the
[SWASHES collection](https://arxiv.org/abs/1110.0288).

## Publication and limits

Result geometry schema 2 contains ordered mesh epochs beginning at step/time
zero. Every epoch names a distinct artifact ID and its SHA-256. Repeated
geometry hashes are allowed after coarsening. The top-level binding names
the final epoch; schema 1 remains supported. Qt verifies all epochs before
publishing a new dataset, checks their times against frames and shares
identical immutable edge arrays rather than copying them per frame.

The wet/dry backend admits one deterministic CPU thread, Cartesian float64,
reflective walls, no friction/structures, at most 20,000 active triangles,
100,000 output intervals, 512 raster frames and 64 mesh epochs. Internal
CFL updates and retained mesh bytes have additional bounds. Exceeding a
bound fails the run explicitly; no successful terminal result is fabricated.
Mesh transfer and numerical steps are transactional. Cancellation is checked
inside computational loops and at artifact boundaries.

These limits and engineering tests do not establish scientific production
acceptance. This version does not support restart, gauges, open boundary
forcing, CUDA or MPI for the new P1 profile. Laboratory runup benchmarks,
terrain/solution convergence on intended sites, uncertainty bounds and long
production workloads remain qualification requirements. The backend remains
`developer`; production mode is rejected rather than silently admitted.

## Independent source review

The review found and corrected boundary-tag loss on DG initialization,
unstable ownership of raster samples lying exactly on original triangle
edges after refinement, and an understated diagnostic CFL that omitted the
second SSP stage. It also tightened public kernel admission against duplicate
triangles sharing a directed edge. Regression cases cover these failures.
The mathematical review checked the actual nine-mode evolution, shared LTS
flux registers and the quadratic moments used in L2 coarsening. Execution
results, rather than source review alone, determine acceptance below.
