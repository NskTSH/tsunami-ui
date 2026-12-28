# UI readiness: current status

Updated **2026-12-28**. The plan — what works, what remains and what waits for a
release — is in [UI_ROADMAP.md](UI_ROADMAP.md). This page records only the
current state of the checks. Earlier archived evidence through 2026-11-07
(receipts, resource profiles, installer VM runs) is in the git history of this
file, up to commit 2462870.

**Status.** Model preparation is covered by workflow tests. An offscreen Qt UI
driver opened the real Japan Sea inputs and results. Launches through ABI
v1/v2/v3 were exercised with the test DLLs of the SDK. The combined run still
has dispatcher and process-isolation failures. Not released: the last full
installer cycle passed on 2026-11-07 for frozen CI14 0.1.0.

## Measured status and history

| Check | Result | Date |
|---|---|---|
| Everyday test run (`tests/SharedBuild.cmake`, `-DTESTS=. -DEXCLUDE_LABEL="manual\|slow"`) | 118 of 118 passed | 2026-12-15 |
| Full run with `slow` included and `manual` excluded | 127 of 130 CTest entries passed in 954.83 s, with other agents loading the machine. `TsunamiUiSolverDispatcherTests` failed on mount-registry contention ("Mount registry is busy") and an ownership assertion; `TsunamiUiSolverProcessIsolationTests` failed the owner PID assertion in `hang-solve`. Both passed in isolated reruns. `WindowsInstallerLifecycleTests` reproduced its late-exit assertion failure in isolation; its fixture uses a 750 ms child deadline, a 1.2 s child sleep and a 2.5 s injected delay in writing the start receipt, while starting Windows PowerShell measured 2.0–4.9 s that day | 2026-12-28 |
| Portable release runtime smoke (test ZIP built through CPack) | Passed in the full run above | 2026-12-28 |
| Real data (offscreen Qt UI driver, 150 %, one map) | Opened JapanSea.asc (4801×3601), three S7 result packages and the computational-mesh overlay. Across three 30-step pans the worst event gap was 186–188 ms with the unstructured mesh hidden and 305–456 ms with it shown; the whole measured operation took 237–242 ms and 390–536 ms | 2026-12-15 |
| Installer, same version | Recovery11 passed all six same-version MSI steps (install, failed replacement with rollback, replacement, repair, uninstall, reinstall) for frozen CI14 0.1.0, project schema 5, on an owned Hyper-V machine. The MSI cycle of a current candidate has not been run | 2026-11-07 |
| Hosted CI (`.github/workflows/windows-ui.yml`) | All five push-triggered runs from 2026-11-24 through 2026-12-15 failed paired-source validation before checkout. No repository variable `TSUNAMI_UI_CORE_REF` was set on 2026-12-28. A passing run with compatible pinned UI/core revisions is still pending | 2026-12-28 |

## Release checks still pending

Upgrade from the previous version to a newer one, rejection of an older
version installed over a newer one with data preserved, a pilot with a named
user, signing and publication. Version configuration and its guards are
already checked by local tests.
