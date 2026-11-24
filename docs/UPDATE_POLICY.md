# Delivery, update and recovery policy

The first delivery mechanism is an operator-applied, versioned ZIP or MSI from
an explicitly admitted release record. There is no background updater, remote
update endpoint, automatic installation, or silent project migration on download.
Publication and signing remain separate authorized release actions.

## Admission and staging

Each release record identifies the product version, architecture, supported
project/request/result schema versions, UI/core/simulator identities, immutable
package URL, SHA-256, signature expectations, verification evidence and notices.
The operator obtains this record from the established distribution channel,
downloads into a new staging directory, and runs the trusted source-revision
copy of `Verify-PortableRelease.ps1` with `-ExpectedSha256`. Public release
admission additionally requires `-RequireAuthenticode -RequireCleanProvenance`.
A checksum detects changed bytes; it is not an independent publisher identity.

Do not run helpers from an unverified archive to decide that it is trusted.
The source verifier performs the archive/checksum checks before launching its
trusted adjacent static auditor or bounded packaged runtime commands. Review the package identity
and source/build evidence before accepting it. Never replace the installation
while an application or its runner is using it.

## Portable ZIP apply and rollback

1. Preserve the current verified application directory and package evidence.
   Extract the new verified version to a separate versioned directory. Do not
   overlay a running or previous installation.
2. Finish/cancel active work using the application and close its windows. Back up
   project documents **before** opening and saving them in the newer version.
3. Back up the application's settings and durable metadata. The Windows settings
   identity is `PostGS/TsunamiSimUI`; durable application data comes from Qt's
   `AppDataLocation` and contains requests/run history. Large result packages can
   remain at their recorded paths. Retain them; updates do not delete them.
4. Point the operator's launcher to the new directory and perform the small
   workstation scenario in `RELEASE_ACCEPTANCE.md`.
5. On failure, close the new version and restore the launcher to the prior
   verified directory. Open a **copy** of the previous-schema project backup.
   Do not overwrite a newer document or erase newer history to make an older
   version accept it. Preserve the failure log and both package identities.

The settings repository dual-writes selected legacy aliases for one-version
settings rollback. That does not guarantee backward compatibility of project,
request, catalog or result schemas. Every admitted version must document its
read/write schema ranges; unsupported newer documents must be refused explicitly.

## MSI apply and rollback

The MSI uses stable UpgradeCode `DDF9FBB6-7C39-4FCF-B6D4-FD13CF2184C6`, x64
per-machine scope, and `Program Files/NskTSH/TsunamiSimUI`. Its existing policy
allows same-version replacement/repair and blocks downgrades. The verifier checks
the MajorUpgrade tables and transaction schedule. These static checks do not
prove operating-system installation or recovery behavior.

Use the Windows Installer transaction for an admitted upgrade after preserving
the same user-data/project backups. If an applied update must be rolled back to
an older version, the operator must explicitly uninstall the newer product and
reinstall the retained older package; direct downgrade installation is blocked.
Restore a separate prior-schema project copy when necessary. Installation and
uninstallation must leave application data and external result packages intact.
Verify that behavior on a disposable clean target before release admission.

Never force a version change, bypass a signature or verification failure, edit
MSI product identity to defeat downgrade checks, or delete user data as a recovery
step. Failed verification leaves the active installation unchanged. Retain the
previous verified package until the new version passes workstation acceptance.

The manual delivery mechanism now has a shared local CI driver and an isolated
installer test path. The 2026-11-05 paired-source cycle completed a clean build
and 63/63 tests, followed by a final 63/63 regression with source-bound package
evidence. Its exact roots, package hashes and later host-script revisions are
recorded in the internal CI checkpoint of 2026-11-05 (kept outside the public
repository).
Exact-source hosted CI remains NOT_EXECUTED. The existing published run failed,
and the required paired-core stream API is still a local change.

The current installer experiment wraps the retained older R3 ZIP and the current
candidate as two distinct MSI identities. Both versions remain 0.1.0. Input
preparation records unchanged input MSI bytes, the preserved baseline payload
and a checksum-bound failure transform. Its `INPUTS_PREPARED` record has
`lifecycle_executed=false`. The planned guest sequence exercises initial install,
transactional rollback after an injected replacement failure, same-version
replacement, repair, uninstall and reinstall while checking generated user data,
history, settings, payload and shortcut identities.

At the 2026-11-05 checkpoint, two real offline Hyper-V deployment attempts had
stopped before the guest MSI sequence. The second applied the admitted Windows
11 Enterprise Evaluation image and stopped during private EFI boot-store
creation. Both failed records preserve their VM/VHDX and confirm detached host
mounts. Work continues on identity-bound recovery of the owned second VM.
Subsequent evidence collection uses a read-only mount after guest shutdown.
Host preparation performs packaging and controlled offline image operations.
Product installation, repair and removal belong to the guarded guest harness.

Higher-version upgrade and direct downgrade execution remain NOT_EXECUTED.
Their production admission requires actual version-scoped target evidence in
addition to the MSI table policy. Human pilot and approved distribution identity
remain NO-GO. Signing, publication and scientific qualification of physical
solver providers retain their explicit acceptance requirements.
