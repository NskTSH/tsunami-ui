[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$PackagePath,

    [ValidatePattern('^[0-9A-Fa-f]{64}$')]
    [string]$ExpectedSha256,

    [switch]$RequireAuthenticode,
    [switch]$RequireCleanProvenance,
    [switch]$SkipRuntimeSmoke,
    [switch]$SkipBinaryAudit,

    [string]$EvidencePath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# Suppress operating-system loader/open-file error dialogs. Every runtime
# failure must become a bounded process exit that automation can evaluate.
Add-Type @'
using System.Runtime.InteropServices;
public static class NskTshReleaseErrorMode
{
    [DllImport("kernel32.dll")]
    public static extern uint SetErrorMode(uint mode);
}
'@
[void][NskTshReleaseErrorMode]::SetErrorMode(0x8003)

trap {
    $rootVariable = Get-Variable -Name extractRoot -ErrorAction SilentlyContinue
    $baseVariable = Get-Variable -Name temporaryBase -ErrorAction SilentlyContinue
    if ($null -ne $rootVariable -and $null -ne $baseVariable) {
        $candidate = [IO.Path]::GetFullPath([string]$rootVariable.Value)
        $base = [IO.Path]::GetFullPath([string]$baseVariable.Value)
        if ($candidate.StartsWith($base, [StringComparison]::OrdinalIgnoreCase) -and
            $candidate -ne $base -and (Test-Path -LiteralPath $candidate)) {
            Remove-Item -LiteralPath $candidate -Recurse -Force `
                -ErrorAction SilentlyContinue
        }
    }
    Write-Error ("$($_.Exception.Message)`n$($_.ScriptStackTrace)")
    exit 1
}

function Fail-Verification {
    param([Parameter(Mandatory = $true)][string]$Message)
    throw "portable_release_verification_failed: $Message"
}

function Get-Sha256 {
    param([Parameter(Mandatory = $true)][string]$Path)
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToUpperInvariant()
}

function Normalize-ArchivePath {
    param([Parameter(Mandatory = $true)][string]$Path)

    $normalized = $Path.Replace('\', '/').TrimEnd('/')
    if ([string]::IsNullOrWhiteSpace($normalized) -or
        $normalized.StartsWith('/') -or
        $normalized.Contains('//') -or
        $normalized -match '^[A-Za-z]:') {
        Fail-Verification "unsafe archive path '$Path'"
    }

    $segments = @($normalized.Split('/'))
    foreach ($segment in $segments) {
        if ([string]::IsNullOrWhiteSpace($segment) -or
            $segment -eq '.' -or $segment -eq '..' -or
            $segment.Contains(':')) {
            Fail-Verification "unsafe archive path '$Path'"
        }
    }
    return ($segments -join '/')
}

function Get-RequiredProperty {
    param(
        [Parameter(Mandatory = $true)]$Object,
        [Parameter(Mandatory = $true)][string]$Name,
        [Parameter(Mandatory = $true)][string]$Context
    )
    $property = $Object.PSObject.Properties[$Name]
    if ($null -eq $property) {
        Fail-Verification "$Context is missing '$Name'"
    }
    return $property.Value
}

function New-OrdinalIgnoreCaseSet {
    $set = [Collections.Generic.HashSet[string]]::new(
        [StringComparer]::OrdinalIgnoreCase)
    return ,$set
}

function Assert-SetEquals {
    param(
        [Parameter(Mandatory = $true)]$Expected,
        [Parameter(Mandatory = $true)]$Actual,
        [Parameter(Mandatory = $true)][string]$Context
    )
    $missing = @($Expected | Where-Object { -not $Actual.Contains($_) })
    $unexpected = @($Actual | Where-Object { -not $Expected.Contains($_) })
    if ($missing.Count -ne 0 -or $unexpected.Count -ne 0) {
        Fail-Verification (
            "$Context coverage mismatch; missing=[$($missing -join ',')]; " +
            "unexpected=[$($unexpected -join ',')]")
    }
}

function Invoke-ConsoleSmoke {
    param(
        [Parameter(Mandatory = $true)][string]$Executable,
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [Parameter(Mandatory = $true)][string]$Name,
        [string]$ExpectedMarker,
        [switch]$CleanEnvironment
    )

    foreach ($argument in $Arguments) {
        if ($argument -notmatch '^[A-Za-z0-9_.=:/+\-]+$') {
            Fail-Verification "$Name has an unsupported smoke argument"
        }
    }
    $startInfo = [Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = $Executable
    $startInfo.Arguments = $Arguments -join ' '
    $startInfo.WorkingDirectory = [IO.Path]::GetDirectoryName($Executable)
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    if ($CleanEnvironment) {
        $startInfo.EnvironmentVariables['PATH'] = ''
        [void]$startInfo.EnvironmentVariables.Remove('TSUNAMI_SIMULATOR_HOME')
        [void]$startInfo.EnvironmentVariables.Remove('TSUNAMI_TOOLCHAIN_HOME')
        $profileRoot = Join-Path $extractRoot 'runtime-profile'
        $roaming = Join-Path $profileRoot 'Roaming'
        $local = Join-Path $profileRoot 'Local'
        [void](New-Item -ItemType Directory -Force -Path $roaming)
        [void](New-Item -ItemType Directory -Force -Path $local)
        $startInfo.EnvironmentVariables['APPDATA'] = $roaming
        $startInfo.EnvironmentVariables['LOCALAPPDATA'] = $local
    }

    $process = [Diagnostics.Process]::new()
    $process.StartInfo = $startInfo
    try {
        if (-not $process.Start()) {
            Fail-Verification "$Name runtime smoke could not start"
        }
        $stdoutTask = $process.StandardOutput.ReadToEndAsync()
        $stderrTask = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(30000)) {
            $process.Kill()
            [void]$process.WaitForExit(5000)
            Fail-Verification "$Name runtime smoke timed out"
        }
        $stdout = $stdoutTask.GetAwaiter().GetResult()
        $stderr = $stderrTask.GetAwaiter().GetResult()
        $exitCode = $process.ExitCode
    } finally {
        $process.Dispose()
    }
    if ($exitCode -ne 0) {
        $bounded = ((($stdout + "`n" + $stderr) -split "`r?`n" |
            Select-Object -First 20) -join "`n")
        Fail-Verification "$Name runtime smoke exited $exitCode`: $bounded"
    }
    if (-not [string]::IsNullOrWhiteSpace($ExpectedMarker) -and
        -not $stdout.Contains($ExpectedMarker)) {
        Fail-Verification "$Name runtime smoke did not emit '$ExpectedMarker'"
    }
    return [ordered]@{
        name = $Name
        exit_code = 0
        marker = $ExpectedMarker
    }
}

function Invoke-AppLocalRuntimeAudit {
    param(
        [Parameter(Mandatory = $true)][string]$Auditor,
        [Parameter(Mandatory = $true)][string]$RuntimeRoot
    )
    $powerShell = Join-Path $PSHOME 'powershell.exe'
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = @(& $powerShell -NoProfile -ExecutionPolicy Bypass `
            -File $Auditor -RootDirectory $RuntimeRoot `
            -Profile PortableBin 2>&1)
        $exitCode = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $previousPreference
    }
    if ($exitCode -ne 0) {
        Fail-Verification (
            "app-local PE dependency audit exited $exitCode`: " +
            (($output | Select-Object -First 20) -join "`n"))
    }
    $summaries = @($output | Where-Object {
        [string]$_ -like 'APP_LOCAL_RUNTIME_AUDIT_SUMMARY status=PASS*'
    })
    if ($summaries.Count -ne 1) {
        Fail-Verification 'app-local PE dependency audit emitted no unique PASS summary'
    }
    return [ordered]@{
        status = 'pass'
        summary = [string]$summaries[0]
    }
}

$resolvedPackage = (Resolve-Path -LiteralPath $PackagePath).Path
if ([IO.Path]::GetExtension($resolvedPackage) -ine '.zip') {
    Fail-Verification 'package must be a ZIP archive'
}

$packageSha256 = Get-Sha256 -Path $resolvedPackage
if (-not [string]::IsNullOrEmpty($ExpectedSha256) -and
    $packageSha256 -ne $ExpectedSha256.ToUpperInvariant()) {
    Fail-Verification "outer package SHA-256 mismatch"
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($resolvedPackage)
$temporaryBase = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$extractRoot = [IO.Path]::Combine(
    $temporaryBase, 'nsktsh-portable-release-' + [Guid]::NewGuid().ToString('N'))
$extractRootWithSeparator = $extractRoot.TrimEnd(
    [IO.Path]::DirectorySeparatorChar,
    [IO.Path]::AltDirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar

$entryRecords = [Collections.Generic.List[object]]::new()
$entryNames = New-OrdinalIgnoreCaseSet
$totalExpandedBytes = [UInt64]0
$topLevel = $null

try {
    if ($archive.Entries.Count -eq 0 -or $archive.Entries.Count -gt 4096) {
        Fail-Verification "archive entry count is outside [1, 4096]"
    }

    foreach ($entry in $archive.Entries) {
        $normalized = Normalize-ArchivePath -Path $entry.FullName
        if (-not $entryNames.Add($normalized)) {
            Fail-Verification "duplicate archive path '$normalized'"
        }
        if ($normalized -match '(^|/)(\.env|secrets)(/|$)' -or
            $normalized -match '\.(pfx|p12|key|pem)$') {
            Fail-Verification "secret-like material is forbidden in a release archive: '$normalized'"
        }

        $unixType = (($entry.ExternalAttributes -shr 16) -band 0xF000)
        if ($unixType -eq 0xA000) {
            Fail-Verification "symbolic links are forbidden in a release archive: '$normalized'"
        }

        $segments = @($normalized.Split('/'))
        if ($null -eq $topLevel) {
            $topLevel = $segments[0]
        } elseif (-not [string]::Equals(
            $topLevel, $segments[0], [StringComparison]::OrdinalIgnoreCase)) {
            Fail-Verification 'archive must contain exactly one top-level directory'
        }

        $isDirectory = [string]::IsNullOrEmpty($entry.Name)
        if (-not $isDirectory -and $segments.Count -lt 2) {
            Fail-Verification 'files must be contained by the top-level directory'
        }
        if (-not $isDirectory) {
            if ($entry.Length -gt 1073741824) {
                Fail-Verification "archive entry exceeds 1 GiB: '$normalized'"
            }
            $totalExpandedBytes += [UInt64]$entry.Length
            if ($totalExpandedBytes -gt [UInt64]4294967296) {
                Fail-Verification 'expanded archive exceeds 4 GiB'
            }
        }
        $entryRecords.Add([pscustomobject]@{
            entry = $entry
            normalized = $normalized
            is_directory = $isDirectory
        })
    }

    [void](New-Item -ItemType Directory -Path $extractRoot)
    foreach ($record in $entryRecords) {
        $nativeRelative = $record.normalized.Replace(
            '/', [IO.Path]::DirectorySeparatorChar)
        $destination = [IO.Path]::GetFullPath(
            [IO.Path]::Combine($extractRoot, $nativeRelative))
        if (-not $destination.StartsWith(
            $extractRootWithSeparator, [StringComparison]::OrdinalIgnoreCase)) {
            Fail-Verification "archive entry escapes extraction root: '$($record.normalized)'"
        }
        if ($record.is_directory) {
            [void](New-Item -ItemType Directory -Force -Path $destination)
            continue
        }
        $parent = [IO.Path]::GetDirectoryName($destination)
        [void](New-Item -ItemType Directory -Force -Path $parent)
        $sourceStream = $record.entry.Open()
        $destinationStream = [IO.File]::Open(
            $destination, [IO.FileMode]::CreateNew,
            [IO.FileAccess]::Write, [IO.FileShare]::None)
        try {
            $sourceStream.CopyTo($destinationStream)
        } finally {
            $destinationStream.Dispose()
            $sourceStream.Dispose()
        }
    }
} finally {
    $archive.Dispose()
}

try {
    $root = Join-Path $extractRoot $topLevel
    $requiredFiles = @(
        'SHA256SUMS',
        'build-provenance.json',
        'sbom.spdx.json',
        'licenses/LICENSE',
        'licenses/NOTICE',
        'bin/TsunamiSimUI.exe',
        'bin/tsunami-ui-package-inspect.exe',
        'bin/tools/tsunami-config.exe',
        'bin/tools/tsunami-run.exe',
        'bin/tools/Verify-AppLocalRuntime.ps1',
        'bin/tools/Verify-PortableRelease.ps1',
        'bin/simulator/MacCormackProduction.exe'
    )
    $appLocalRuntimeNames = @(
        'concrt140.dll',
        'msvcp140.dll',
        'msvcp140_1.dll',
        'msvcp140_2.dll',
        'msvcp140_atomic_wait.dll',
        'msvcp140_codecvt_ids.dll',
        'vccorlib140.dll',
        'vcruntime140.dll',
        'vcruntime140_1.dll',
        'vcruntime140_threads.dll',
        'vcomp140.dll'
    )
    foreach ($directory in @('bin', 'bin/tools', 'bin/simulator')) {
        foreach ($runtime in $appLocalRuntimeNames) {
            $requiredFiles += "$directory/$runtime"
        }
    }
    $requiredFiles += @('bin/dxcompiler.dll', 'bin/dxil.dll')
    foreach ($relative in $requiredFiles) {
        $path = Join-Path $root $relative.Replace('/', [IO.Path]::DirectorySeparatorChar)
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
            Fail-Verification "required release file is missing: '$relative'"
        }
    }

    $binaryDependencyAudit = [ordered]@{ status = 'skipped'; summary = '' }
    if (-not $SkipBinaryAudit) {
        $binaryDependencyAudit = Invoke-AppLocalRuntimeAudit -Auditor (
            Join-Path $root 'bin/tools/Verify-AppLocalRuntime.ps1') `
            -RuntimeRoot (Join-Path $root 'bin')
    }

    $metadataNames = New-OrdinalIgnoreCaseSet
    [void]$metadataNames.Add('SHA256SUMS')
    [void]$metadataNames.Add('build-provenance.json')
    [void]$metadataNames.Add('sbom.spdx.json')

    $actualPayload = New-OrdinalIgnoreCaseSet
    foreach ($record in $entryRecords) {
        if ($record.is_directory) { continue }
        $prefix = $topLevel + '/'
        $relative = $record.normalized.Substring($prefix.Length)
        if (-not $metadataNames.Contains($relative)) {
            [void]$actualPayload.Add($relative)
        }
    }

    $manifestHashes = @{}
    $manifestNames = New-OrdinalIgnoreCaseSet
    $manifestPath = Join-Path $root 'SHA256SUMS'
    $manifestLines = @(Get-Content -LiteralPath $manifestPath | Where-Object {
        -not [string]::IsNullOrWhiteSpace($_)
    })
    foreach ($line in $manifestLines) {
        if ($line -notmatch '^([0-9A-Fa-f]{64})  (.+)$') {
            Fail-Verification "malformed SHA256SUMS line '$line'"
        }
        $hash = $Matches[1].ToUpperInvariant()
        $relative = Normalize-ArchivePath -Path $Matches[2]
        if (-not $manifestNames.Add($relative)) {
            Fail-Verification "duplicate SHA256SUMS path '$relative'"
        }
        $payloadPath = Join-Path $root $relative.Replace(
            '/', [IO.Path]::DirectorySeparatorChar)
        if (-not (Test-Path -LiteralPath $payloadPath -PathType Leaf)) {
            Fail-Verification "SHA256SUMS references missing file '$relative'"
        }
        $actualHash = Get-Sha256 -Path $payloadPath
        if ($actualHash -ne $hash) {
            Fail-Verification "payload SHA-256 mismatch for '$relative'"
        }
        $manifestHashes[$relative.ToLowerInvariant()] = $hash
    }
    Assert-SetEquals -Expected $actualPayload -Actual $manifestNames `
        -Context 'SHA256SUMS'

    $provenancePath = Join-Path $root 'build-provenance.json'
    $provenance = Get-Content -LiteralPath $provenancePath -Raw | ConvertFrom-Json
    $schemaVersion = Get-RequiredProperty $provenance 'schema_version' 'provenance'
    $product = Get-RequiredProperty $provenance 'product' 'provenance'
    $version = Get-RequiredProperty $provenance 'version' 'provenance'
    $sourceRevision = Get-RequiredProperty $provenance 'source_revision' 'provenance'
    $sourceDirty = Get-RequiredProperty $provenance 'source_dirty' 'provenance'
    $windowsRuntimeBundled = Get-RequiredProperty `
        $provenance 'windows_runtime_bundled' 'provenance'
    $msvcRedistVersion = Get-RequiredProperty `
        $provenance 'msvc_redist_version' 'provenance'
    $dxcRuntimeBundled = Get-RequiredProperty `
        $provenance 'dxc_runtime_bundled' 'provenance'
    $authenticodeRequired = Get-RequiredProperty `
        $provenance 'authenticode_required' 'provenance'
    if ([int]$schemaVersion -ne 1 -or $product -ne 'TsunamiSimUI' -or
        $version -notmatch '^[0-9]+\.[0-9]+\.[0-9]+([+-][0-9A-Za-z.-]+)?$' -or
        ($sourceRevision -ne 'unavailable' -and
         $sourceRevision -notmatch '^[0-9A-Fa-f]{40,64}$') -or
        $sourceDirty -isnot [bool] -or
        $windowsRuntimeBundled -isnot [bool] -or -not $windowsRuntimeBundled -or
        $msvcRedistVersion -notmatch '^\d+\.\d+\.\d+$' -or
        $dxcRuntimeBundled -isnot [bool] -or -not $dxcRuntimeBundled -or
        $authenticodeRequired -isnot [bool]) {
        Fail-Verification 'build provenance contract is invalid'
    }
    if (-not $topLevel.StartsWith(
        "NskTSH-TsunamiSimUI-$version-", [StringComparison]::Ordinal)) {
        Fail-Verification 'archive root/version does not match build provenance'
    }
    if ($RequireCleanProvenance -and
        ($sourceDirty -or $sourceRevision -eq 'unavailable')) {
        Fail-Verification 'release provenance is dirty or unavailable'
    }
    if ($RequireAuthenticode -and -not $authenticodeRequired) {
        Fail-Verification 'package provenance does not claim required Authenticode signing'
    }

    $sbomPath = Join-Path $root 'sbom.spdx.json'
    $sbom = Get-Content -LiteralPath $sbomPath -Raw | ConvertFrom-Json
    if ((Get-RequiredProperty $sbom 'spdxVersion' 'SBOM') -ne 'SPDX-2.3' -or
        (Get-RequiredProperty $sbom 'dataLicense' 'SBOM') -ne 'CC0-1.0') {
        Fail-Verification 'SBOM document contract is invalid'
    }
    $packages = @(Get-RequiredProperty $sbom 'packages' 'SBOM')
    $productPackage = @($packages | Where-Object {
        $_.name -eq 'TsunamiSimUI' -and $_.versionInfo -eq $version
    })
    if ($productPackage.Count -ne 1) {
        Fail-Verification 'SBOM product package/version does not match provenance'
    }

    $sbomNames = New-OrdinalIgnoreCaseSet
    $sbomIds = New-OrdinalIgnoreCaseSet
    $sbomHashes = @{}
    foreach ($file in @(Get-RequiredProperty $sbom 'files' 'SBOM')) {
        $spdxId = [string](Get-RequiredProperty $file 'SPDXID' 'SBOM file')
        if (-not $sbomIds.Add($spdxId)) {
            Fail-Verification "duplicate SBOM SPDXID '$spdxId'"
        }
        $fileName = [string](Get-RequiredProperty $file 'fileName' 'SBOM file')
        if (-not $fileName.StartsWith('./')) {
            Fail-Verification "SBOM fileName is not package-relative: '$fileName'"
        }
        $relative = Normalize-ArchivePath -Path $fileName.Substring(2)
        if (-not $sbomNames.Add($relative)) {
            Fail-Verification "duplicate SBOM file '$relative'"
        }
        $shaEntries = @((Get-RequiredProperty $file 'checksums' 'SBOM file') |
            Where-Object { $_.algorithm -eq 'SHA256' })
        if ($shaEntries.Count -ne 1 -or
            $shaEntries[0].checksumValue -notmatch '^[0-9A-Fa-f]{64}$') {
            Fail-Verification "SBOM SHA-256 is invalid for '$relative'"
        }
        $sbomHashes[$relative.ToLowerInvariant()] =
            $shaEntries[0].checksumValue.ToUpperInvariant()
    }
    Assert-SetEquals -Expected $manifestNames -Actual $sbomNames -Context 'SBOM'
    foreach ($relative in $manifestNames) {
        $key = $relative.ToLowerInvariant()
        if ($manifestHashes[$key] -ne $sbomHashes[$key]) {
            Fail-Verification "SBOM checksum differs from SHA256SUMS for '$relative'"
        }
    }

    $containedIds = New-OrdinalIgnoreCaseSet
    foreach ($relationship in @(Get-RequiredProperty $sbom 'relationships' 'SBOM')) {
        if ($relationship.spdxElementId -eq 'SPDXRef-Package' -and
            $relationship.relationshipType -eq 'CONTAINS') {
            [void]$containedIds.Add([string]$relationship.relatedSpdxElement)
        }
    }
    Assert-SetEquals -Expected $sbomIds -Actual $containedIds `
        -Context 'SBOM package relationships'

    $ownExecutables = @(
        'bin/TsunamiSimUI.exe',
        'bin/tsunami-ui-package-inspect.exe',
        'bin/tools/tsunami-config.exe',
        'bin/tools/tsunami-run.exe',
        'bin/simulator/MacCormackProduction.exe'
    )
    $signatureEvidence = [Collections.Generic.List[object]]::new()
    foreach ($relative in $ownExecutables) {
        $executable = Join-Path $root $relative.Replace(
            '/', [IO.Path]::DirectorySeparatorChar)
        $stem = [IO.Path]::GetFileNameWithoutExtension($executable)
        $symbols = Join-Path $root ('symbols/' + $stem + '.pdb')
        if (-not (Test-Path -LiteralPath $symbols -PathType Leaf)) {
            Fail-Verification "matching PDB is missing for '$relative'"
        }
        $signature = Get-AuthenticodeSignature -LiteralPath $executable
        $status = [string]$signature.Status
        $signatureEvidence.Add([ordered]@{ path = $relative; status = $status })
        if (($authenticodeRequired -or $RequireAuthenticode) -and
            $signature.Status -ne [Management.Automation.SignatureStatus]::Valid) {
            Fail-Verification "Authenticode signature is not valid for '$relative'"
        }
    }

    $runtimeEvidence = [Collections.Generic.List[object]]::new()
    $uiSmoke = 'skipped'
    if (-not $SkipRuntimeSmoke) {
        $runtimeEvidence.Add((Invoke-ConsoleSmoke -Executable (
            Join-Path $root 'bin/tools/tsunami-config.exe') `
            -Arguments @('--help') -Name 'tsunami-config-help' `
            -CleanEnvironment))
        $runtimeEvidence.Add((Invoke-ConsoleSmoke -Executable (
            Join-Path $root 'bin/tools/tsunami-run.exe') `
            -Arguments @('--help') -Name 'tsunami-run-help' `
            -CleanEnvironment))
        $runtimeEvidence.Add((Invoke-ConsoleSmoke -Executable (
            Join-Path $root 'bin/simulator/MacCormackProduction.exe') `
            -Arguments @('--help') -Name 'maccormack-production-help' `
            -CleanEnvironment))

        $runtimeEvidence.Add((Invoke-ConsoleSmoke -Executable (
            Join-Path $root 'bin/TsunamiSimUI.exe') `
            -Arguments @('--release-smoke') -Name 'tsunami-ui-release-smoke' `
            -ExpectedMarker 'PORTABLE_UI_RELEASE_SMOKE status=PASS' `
            -CleanEnvironment))
        $runtimeEvidence.Add((Invoke-ConsoleSmoke -Executable (
            Join-Path $root 'bin/TsunamiSimUI.exe') `
            -Arguments @('--workspace-smoke') -Name 'tsunami-ui-workspace-smoke' `
            -ExpectedMarker 'PORTABLE_UI_WORKSPACE_SMOKE status=PASS' `
            -CleanEnvironment))
        $uiSmoke = 'release-and-workspace-smoke-pass'
    }

    $evidence = [ordered]@{
        schema_version = 1
        package = [IO.Path]::GetFileName($resolvedPackage)
        package_sha256 = $packageSha256
        version = $version
        source_revision = $sourceRevision
        source_dirty = $sourceDirty
        windows_runtime_bundled = $windowsRuntimeBundled
        msvc_redist_version = $msvcRedistVersion
        dxc_runtime_bundled = $dxcRuntimeBundled
        authenticode_required = $authenticodeRequired
        archive_file_entries = $actualPayload.Count + $metadataNames.Count
        expanded_bytes = $totalExpandedBytes
        payload_files = $actualPayload.Count
        checksum_entries = $manifestNames.Count
        sbom_files = $sbomNames.Count
        signatures = @($signatureEvidence)
        binary_dependency_audit = $binaryDependencyAudit
        runtime_smoke = @($runtimeEvidence)
        ui_smoke = $uiSmoke
        verified_utc = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    }
    if (-not [string]::IsNullOrWhiteSpace($EvidencePath)) {
        $resolvedEvidence = [IO.Path]::GetFullPath($EvidencePath)
        $evidenceParent = [IO.Path]::GetDirectoryName($resolvedEvidence)
        if ([string]::IsNullOrWhiteSpace($evidenceParent)) {
            Fail-Verification 'evidence path must have a parent directory'
        }
        [void](New-Item -ItemType Directory -Force -Path $evidenceParent)
        $utf8 = [Text.UTF8Encoding]::new($false)
        [IO.File]::WriteAllText(
            $resolvedEvidence, ($evidence | ConvertTo-Json -Depth 8) + "`n", $utf8)
    }

    Write-Output (
        "PORTABLE_RELEASE_VERIFY_SUMMARY status=PASS sha256=$packageSha256 " +
        "files=$($evidence.archive_file_entries) payload=$($actualPayload.Count) " +
        "checksums=$($manifestNames.Count) sbom=$($sbomNames.Count) " +
        "binary_audit=$($binaryDependencyAudit.status) ui_smoke=$uiSmoke")
} catch {
    Write-Error ("$($_.Exception.Message)`n$($_.ScriptStackTrace)")
    exit 1
} finally {
    $candidate = [IO.Path]::GetFullPath($extractRoot)
    if ($candidate.StartsWith($temporaryBase, [StringComparison]::OrdinalIgnoreCase) -and
        $candidate -ne $temporaryBase -and
        (Test-Path -LiteralPath $candidate)) {
        Remove-Item -LiteralPath $candidate -Recurse -Force
    }
}
