# Full UI production acceptance

Updated **2026-11-07**. The active goal covers **all UI roadmap items**, including
P1/P2. Overall acceptance is OPEN. Windows x64 standalone UI is the current
delivery target, not permission to omit GIS/out-of-core, geometry interchange,
native analysis, child outputs, provider contracts or engineering UI.

[UI_ROADMAP.md](UI_ROADMAP.md) defines the required backlog.
[UI_CODE_MAP.md](UI_CODE_MAP.md) maps implementation and tests.
[PRODUCTION_READINESS.md](PRODUCTION_READINESS.md#measured-status-and-history)
is the single measured-result/history table. This document defines procedures;
it does not duplicate transient counts or convert preparation/identity/boot
records into product installation.

## Responsibility and supported architecture

The UI prepares numerical objects, owns project storage/history/results, and
presents units, provenance, capability limits and incomplete/error states.
It also owns engineering request/result interchange, load-case metadata,
check statuses and reports. Physical and structural/RF algorithms and their
qualification are external provider work. Explicitly artificial SDK/test data
is appropriate for UI contract acceptance and must remain labelled.

The default Windows package contains the UI, application-owned Qt-Core
NskTshSolverHost executable/PDB, public ABI v1/v2/v3 headers and example sources.
No example solver DLL is installed. GUI opens projects without executing a
selected provider; explicit Check/Run performs query/solve in the isolated host.
The physical reference has separate default-OFF BUILD/BUNDLE controls.

All installed guide/SDK links must work locally: root README, the 15 linked MD
guides and share/TsunamiSimUI/solver-sdk. Source/test/CMake/simulator-detail
anchors require the matching checkout; those source trees are not installed.
Projects work without a solver; unavailable/unsupported providers must explain
the missing capability without dropping model objects.

## G0: bind the actual source and environment

Record UI/core revisions and dirty/source inventories, exact build inputs,
compiler/Qt/SDK identities, runtime hashes and working roots. Preserve user WIP.
Current-source evidence must identify actual before/after source inventories,
the test registry, complete per-target reports and command exits. A generated
CTest name or summary token is not execution evidence.

Use the shared [Invoke-WindowsCi.ps1](../scripts/Invoke-WindowsCi.ps1) and the
checked-in [hosted workflow](../.github/workflows/windows-ui.yml).
A task-local diagnostic derivation must record its changes/scope and cannot be
presented as published clean-first CI. The focused14 mutable-doc exclusion is
limited to its named input scope; full CI still includes all five guides in
before/after capture and requires their freeze. CI14 completed for its frozen
schema5/0.1.0 package. Current schema6/core16 has a composed focused checkpoint,
not a full clean CI or current package admission. Hosted evidence needs an actual run ID,
exact compatible UI/core SHA and collected artifacts.

M1.3 phase1 separately admits original-source metadata and bounded ROI: source
72GiB/4G cells versus ROI1M/16MiB. Text scans/full source hashes and HDF5
metadata/window/full encoded hash are intentional. Require original-vs-window
registration/identity, cancellation, source mutation/pins and cold crop reopen.
Do not call synthetic logical-size HDF or a bounded crop a viewport-cache or
physically large-file benchmark; later owned-array/cache paths need evidence.

For resource tests record physical disk/free space, TEMP/TMP, fixture roots,
runtime/source identities and ownership. Keep memory/disk/event/cleanup budgets
unchanged unless a separately justified product requirement changes. Slow flush,
registry lock contention and terminal cleanup failure must be investigated
without labelling an unproven root cause as a logical deadlock.

## G1: all module workflows and negative controls

| Module | Required target-workstation and automated acceptance |
|---|---|
| M0 project/session | External/embedded inputs/results; JSON/HDF5/legacy migration; save/reopen/relocation/repair; shared pending forms, revision conflicts, cancel/failure and Undo/Redo across model/scenario/bindings/analysis. |
| M1 source | ASC/Z/HDF5 interpretation, mask/NODATA/registration/CRS/datum/SHA; repair/stale/cancel; tiled/out-of-core budgets; explicit GIS conversion with source/target systems and provenance. |
| M2 model construction | Grid/hierarchy/mesh quality and budgets; root/child geometry/selection/visibility; polygon holes/tags, imported mesh admission and building representations by explicit contract. |
| M3 model editing | Root/child ROI and terrain-building Draw/Select/Move/Resize/Delete/Cancel where supported; cross-window conflict/context suspension; geometry/nodes/edges/tags; exactly one coherent shared transaction. |
| M4 execution | Solver-free/absent provider; isolated ABI1/2/3 inspect/preflight/run/cancel/timeout/crash/hang/close; immutable inputs, child ownership/collision and recovery; queue/restart/checkpoint capabilities; independent child-grid outputs with exact IDs/time/registration. |
| M5 analysis | Persisted A/B/recipe/profiles, admitted metres versus cells, masked norms; native point/element/profile/time/basis/epochs; different resolution/time policies, physical-time playback and export provenance; no implicit substitution by raster projection. |
| M7 engineering | Result-owned object footprints/map selection/load curves, cases/combinations, structural request/result import/export/assets, typed check statuses/incomplete summary and an engineering report with profile/norm/provider/manifests/assumptions. |

For each cycle prove actual displayed/model/result bindings after Save/Open and
relocation. Include stale shared-window edits, replaced source/manifests,
unsupported units/method/CRS, missing capabilities, malformed/bounded inputs,
cancel and destination-preservation controls. Result geometry/loads/checks are
owned by the admitted result, not later edits to the live building catalogue.
A graph PDF is not an engineering report. Different component maxima are not
automatically a simultaneous load combination. Unknown/unexecuted checks cannot
be displayed as an overall compliant result.

Implemented recorded load maps are independent of current authoring geometry and
display selected saved samples/components; the engineering check layer/report is
still required. PhysicalTime playback, the native panel/shared persistence/export workflow and
the durable DLL queue now have scoped integration evidence. DG profile-gap
rendering is tested; later native numeric-width/layout and queue coordinator
changes still need their own acceptance. Focused14 Queue/Dispatcher and the terminal broader runtime subset now passed.
Those scopes do not admit the full CI, package or delivery lifecycle. Cross-resolution/time-policy comparison
and numerical provider checkpoint/resume remain open.
Current receipts and limits are recorded only in the readiness matrix.

Structural interchange must preserve object/case IDs, schema/method/provider
versions, units/axes/reference points, time policy, input/asset/manifests SHA and
per-check status/basis. Test malformed and tampered imports transactionally.
Numerical algorithm validation remains the provider colleague's responsibility.

## G2: fresh self-contained ZIP and SDK

Create a fresh package after affected source/scripts/docs are frozen. Record
payload/provenance hashes and verify exact declared components and dependency
closure with [Verify-AppLocalRuntime.ps1](../scripts/Verify-AppLocalRuntime.ps1)
and [Verify-PortableRelease.ps1](../scripts/Verify-PortableRelease.ps1).
Require:

- Matching UI/host binaries and symbols, SDK versioned headers/example sources,
  installed guides, applicable LICENSE/NOTICE inventory and SBOM/checksums.
- No undeclared provider/core payload or accidental developer-machine dependency.
  An optional physical bundle needs its own declared bytes/notices; default UI
  remains solver-independent.
- Actual isolated host protocol-info smoke with no DLL loaded, hidden release
  smoke and hidden shared-workspace smoke, using isolated profiles/empty PATH.
- Standalone configure/build of installed C SDK examples; artificial examples
  remain explicitly test signals and are not auto-selected.
- Source/package/metadata mutation controls and the configured signature policy.

Static PE checks, administrative extraction and packaged smokes establish their
own scopes. They do not establish full GUI use, OS installer transactions or
human acceptance. No ordinary interactive app is auto-launched as a substitute
for a controlled acceptance scenario.

## G3: actual Windows MSI lifecycle

Use the guarded [Test-WindowsInstallerLifecycle.ps1](../scripts/Test-WindowsInstallerLifecycle.ps1),
prepared [lifecycle inputs](../tests/New-InstallerLifecycleInputs.ps1) and the
owned [ISO VM controller](../scripts/Invoke-InstallerIsoVm.ps1). Record exact
VM/SMBIOS/disk/media identities, source and MSI hashes, nonce/contract identity
and generated user-data manifests. Collect bounded immutable guest evidence.

Preparation, input-copy verification, optical label identity, an identity-only
bootstrap and successful Windows boot are separate from MSI execution. Record
any manual assistance, including OS Next or offline bootstrap changes; do not
claim fully unattended OS setup. Only the terminal lifecycle receipt and actual
installer logs can admit the following transactions:

1. Initial install on the clean owned target; verify ProductCode/PackageCode/
   UpgradeCode/version, payload/shortcuts and a solver-free UI workflow.
2. Generate external/embedded projects, results, history and registry settings;
   reopen them with the installed product and hash the preserved data.
3. Execute the injected failed replacement; require real mutation plus rollback
   logs, restored baseline payload/shortcuts and preserved data.
4. Execute same-version replacement with distinct valid product/package IDs.
5. Delete only the declared repair witness, run repair and verify restored
   payload/shortcuts plus data/reopening.
6. Uninstall; verify product files/shortcuts removed and user data retained.
7. Reinstall and reopen the preserved project/result/history.

The current harness's 0.1.0 same-version sequence does not close version upgrade.
The version-scoped CMake/CI argument/app-version token and verifier admission
path now have guard-only evidence. Use a real consistent product-version build;
actual 0.1.1 package/smoke and versioned lifecycle remain unexecuted. Require:


- Baseline→higher version with consistent package/build provenance and stable
  UpgradeCode; compare resulting registered version, payload, shortcuts, settings
  and reopened projects/results/history.
- Direct newer→older install attempt must be rejected without changing installed
  state or user data. Then test the documented explicit uninstall/reinstall
  recovery with a retained prior-schema project copy.

Do not edit MSI identity/provenance to manufacture a higher-version claim.
[UPDATE_POLICY.md](UPDATE_POLICY.md) describes current policy and its historical
execution limits; update it when new real version-scoped proof exists.
A read-only identity or successfully collected postmortem cannot be re-labelled
as executed MSI steps. The failed installer07 attempts are retained centrally;
native08 proved the canonical native-path cleanup correction on the real target,
but the full sequence failed at fixture creation/verification timeout. New trace/
partial-stream guards are instrumentation, not a completed retry. Preserve child
exit/creation/verify/teardown timing separately; published fixture files alone
do not prove successful process exit or completed verification.

Core-only fixture/inspector trace verification is separate from a guest run.
Diagnostic09 later passed a bounded real guest fixture diagnostic; there is no
full six-transaction MSI09 acceptance. An old created_dirs=0 report cannot prove zero guest writes
when identity capture failed after directory creation. Keep the correction and
separate read-only directory observation; require actual before/after receipts
for subsequent file copying, not only guard counts.

Recovery11 later completed the full same-version six-transaction cycle for
frozen CI14, with actual native endings, traces, MSI logs and preserved old
evidence. Its historical package scope must remain explicit. Task10's earlier
root-parent archive failure and native08 failure remain FAILED. The result does
not qualify current schema6 UI, higher-version upgrade or downgrade. Read the
central measured table for the immutable report and independent audit status.
## G4: resources, recovery and controlled artifacts

Both frozen snapshot07 resource profiles have independent completed admission
with unchanged budgets. That result does not admit later M1/dispatcher changes,
current full CI or the remaining UI backlog; affected source paths need their
own checks. The central readiness table owns the combined receipt and metrics.

Run nominal and large complete cases, real low-disk admission/failure, cancel,
slow-storage/flush/lease diagnostics and corruption/relocation controls against
their captured runtime/source. Use separate terminal reports and retain failed
runs. Record exact cleanup timing and registry ownership; event-loop/memory/disk
success does not override a failed required cleanup.

The user-authorized generated-file cleanup completed through the safer guarded
variant after earlier rejected attempts; independent audits and the consolidated
receipt record actual execution and preservation. Exact CI03 ZIP retention has
separate correction evidence; it does not admit CI03 or a release. Use the central
measured table, and require actual action receipts rather than planned byte totals. Preserve WIP, source,
current runtimes/proof and user projects; no broad recursive cleanup of the repo.

## G5: human pilot and release admission

A named participant must exercise M0–M7 on the admitted package/target, including
solver-free work, explicit compatible provider selection, unsupported/incomplete
states, failed-run recovery, saved engineering/analysis exports and data-preserving
update/uninstall/reinstall. Record observations and fixes against the exact
package hash. Automated layout images are supporting evidence, not the pilot.

Exact-source hosted CI, named pilot, license/notices review, signing policy/
evidence and approved distribution identity remain distinct gates. Signing,
publishing, Git commits/tags/pushes and messages to others are not implied by
local implementation or verification. Overall production acceptance remains
OPEN while any required UI feature or gate is unfulfilled.

Historical results and failed attempts are retained in the central
[measured matrix](PRODUCTION_READINESS.md#measured-status-and-history), with
earlier detailed tooling context in the internal CI checkpoint of 2026-11-05
(kept outside the public repository).