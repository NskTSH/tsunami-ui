[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Cpack,

    [Parameter(Mandatory = $true)]
    [string]$CpackConfig,

    [Parameter(Mandatory = $true)]
    [string]$Verifier,

    [string]$Configuration = 'Release',

    [ValidateSet('viewer', 'consolidated-cpu', 'legacy-three-tool')]
    [string]$ExpectedToolchainLayout,

    [string]$EvidenceDirectory
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Get-PermittedOutputDirectory {
    param([Parameter(Mandatory = $true)][string]$Path)
    $absolute = [IO.Path]::GetFullPath($Path)
    if ($absolute.StartsWith('W:', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'package runtime output directory is read-only'
    }
    foreach ($part in $absolute.Replace('\', '/').Split('/')) {
        if ($part -ieq 'secrets' -or $part.StartsWith('.env', [StringComparison]::OrdinalIgnoreCase) -or
            $part -match '\.(pfx|p12|key|pem)$') {
            throw 'package runtime output directory must not contain secret-like path components'
        }
    }
    return $absolute
}

$temporaryBase = Get-PermittedOutputDirectory ([IO.Path]::GetTempPath())
$evidenceBase = if ([string]::IsNullOrWhiteSpace($EvidenceDirectory)) {
    ''
} else {
    Get-PermittedOutputDirectory $EvidenceDirectory
}
$resolvedCpack = (Resolve-Path -LiteralPath $Cpack).Path
$resolvedConfig = (Resolve-Path -LiteralPath $CpackConfig).Path
$resolvedVerifier = (Resolve-Path -LiteralPath $Verifier).Path
$testRoot = [IO.Path]::Combine(
    $temporaryBase, 'nsktsh-package-runtime-smoke-' + [Guid]::NewGuid().ToString('N'))
$retainedRoot = ''
$verificationStatus = 'failed'
$verificationError = ''
if (-not [string]::IsNullOrEmpty($evidenceBase)) {
    [void](New-Item -ItemType Directory -Path $evidenceBase -Force)
    $retainedRoot = Join-Path $evidenceBase (
        'portable-runtime-' + [Guid]::NewGuid().ToString('N'))
    [void](New-Item -ItemType Directory -Path $retainedRoot)
}

function Invoke-NativeChecked {
    param(
        [Parameter(Mandatory = $true)][string]$Executable,
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [Parameter(Mandatory = $true)][string]$Name,
        [string]$TranscriptPath
    )
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = @(& $Executable @Arguments 2>&1)
        $exitCode = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previousPreference
    }
    if (-not [string]::IsNullOrEmpty($TranscriptPath)) {
        $transcript = (@($output | ForEach-Object { [string]$_ }) -join [Environment]::NewLine) +
            [Environment]::NewLine + "EXIT_CODE=$exitCode" + [Environment]::NewLine
        [IO.File]::WriteAllText($TranscriptPath, $transcript, [Text.UTF8Encoding]::new($false))
    }
    if ($exitCode -ne 0) {
        throw "$Name exited $exitCode`: $($output -join "`n")"
    }
    return $output
}

try {
    [void](New-Item -ItemType Directory -Path $testRoot)
    [void](Invoke-NativeChecked -Executable $resolvedCpack -Name 'CPack' `
        -TranscriptPath (Join-Path $testRoot 'cpack-transcript.txt') `
        -Arguments @(
            '--config', $resolvedConfig,
            '-C', $Configuration,
            '-G', 'ZIP',
            '-B', $testRoot))

    $packages = @(Get-ChildItem -LiteralPath $testRoot -File -Filter '*.zip')
    if ($packages.Count -ne 1) {
        throw "expected exactly one ZIP from CPack, found $($packages.Count)"
    }
    $evidencePath = Join-Path $testRoot 'portable-release-evidence.json'
    $verifierOutput = Invoke-NativeChecked -Executable 'powershell.exe' `
        -Name 'portable release verifier' `
        -TranscriptPath (Join-Path $testRoot 'portable-verifier-transcript.txt') -Arguments @(
            '-NoProfile',
            '-ExecutionPolicy', 'Bypass',
            '-File', $resolvedVerifier,
            '-PackagePath', $packages[0].FullName,
            '-RequireUiVersion',
            '-EvidencePath', $evidencePath)
    $summary = @($verifierOutput | Where-Object {
        [string]$_ -like 'PORTABLE_RELEASE_VERIFY_SUMMARY status=PASS*'
    })
    if ($summary.Count -ne 1) {
        throw 'portable release verifier did not emit exactly one PASS summary'
    }
    $evidence = Get-Content -LiteralPath $evidencePath -Raw | ConvertFrom-Json
    if (-not [string]::IsNullOrEmpty($ExpectedToolchainLayout) -and
        $evidence.toolchain_layout -cne $ExpectedToolchainLayout) {
        throw 'packaged toolchain layout differs from the configured distribution'
    }
    $expectedSmokeNames = @('solver-host-protocol-info', 'tsunami-ui-release-smoke',
        'tsunami-ui-workspace-smoke')
    switch -CaseSensitive ([string]$evidence.toolchain_layout) {
        'viewer' { }
        'consolidated-cpu' {
            $expectedSmokeNames += @('tsunami-cpu-config-help', 'tsunami-cpu-run-help',
                'tsunami-cpu-maccormack-help')
        }
        'legacy-three-tool' {
            $expectedSmokeNames += @('tsunami-config-help', 'tsunami-run-help',
                'maccormack-production-help')
        }
        default { throw 'portable release evidence declares an unsupported toolchain layout' }
    }
    $actualSmokeNames = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($smoke in @($evidence.runtime_smoke)) {
        if (-not $actualSmokeNames.Add([string]$smoke.name) -or
            $smoke.name -cnotin $expectedSmokeNames -or $smoke.exit_code -ne 0) {
            throw 'portable release runtime evidence contains a duplicate, unexpected or failing smoke'
        }
        if (($smoke.name -ceq 'tsunami-ui-release-smoke' -and
             $smoke.marker -cne 'PORTABLE_UI_RELEASE_SMOKE status=PASS') -or
            ($smoke.name -ceq 'tsunami-ui-workspace-smoke' -and
             $smoke.marker -cne 'PORTABLE_UI_WORKSPACE_SMOKE status=PASS')) {
            throw 'portable release UI smoke marker is incomplete'
        }
        if ($smoke.name -ceq 'tsunami-ui-release-smoke') {
            $applicationVersion = $smoke.PSObject.Properties['application_version']
            if ($null -eq $applicationVersion -or $applicationVersion.Value -isnot [string] -or
                $applicationVersion.Value -cne [string]$evidence.version) {
                throw 'portable release UI runtime version differs from package provenance'
            }
        }
        if ($smoke.name -ceq 'solver-host-protocol-info') {
            $info = $smoke.protocol_info
            if ($info.format -cne 'nsktsh-solver-host-info' -or
                $info.schema_version -ne 1 -or
                $info.application_owned -isnot [bool] -or -not $info.application_owned -or
                $info.dll_loaded -isnot [bool] -or $info.dll_loaded -or
                $info.protocol -cne 'json-lines-v1') {
                throw 'portable release solver host smoke did not prove the application protocol without loading a DLL'
            }
        }
    }
    if ($evidence.binary_dependency_audit.status -ne 'pass' -or
        $evidence.ui_smoke -ne 'release-and-workspace-smoke-pass' -or
        $evidence.solver_host_smoke -ne 'protocol-info-pass' -or
        @($evidence.runtime_smoke).Count -ne $expectedSmokeNames.Count -or
        $actualSmokeNames.Count -ne $expectedSmokeNames.Count) {
        throw 'portable release runtime evidence is incomplete'
    }
    $verificationStatus = 'pass'
    Write-Output (
        "portable-release-runtime-smoke: PASS sha256=$($evidence.package_sha256) " +
        "files=$($evidence.archive_file_entries) smokes=$(@($evidence.runtime_smoke).Count) " +
        "evidence_dir=$retainedRoot")
} catch {
    $verificationError = $_.Exception.Message
    throw
} finally {
    try {
        if (-not [string]::IsNullOrEmpty($retainedRoot)) {
            $retainedFiles = @()
            if (Test-Path -LiteralPath $testRoot -PathType Container) {
                foreach ($file in @(Get-ChildItem -LiteralPath $testRoot -File | Where-Object {
                    $_.Extension -ieq '.zip' -or $_.Name -in @(
                        'portable-release-evidence.json', 'cpack-transcript.txt',
                        'portable-verifier-transcript.txt')
                })) {
                    $retained = Join-Path $retainedRoot $file.Name
                    Copy-Item -LiteralPath $file.FullName -Destination $retained
                    $retainedFiles += [ordered]@{
                        path = $file.Name
                        size_bytes = $file.Length
                        sha256 = (Get-FileHash -LiteralPath $retained -Algorithm SHA256).Hash.ToLowerInvariant()
                    }
                }
            }
            $runEvidence = [ordered]@{
                schema_version = 1
                status = $verificationStatus
                error = $verificationError
                expected_toolchain_layout = $ExpectedToolchainLayout
                configuration = $Configuration
                files = @($retainedFiles)
                captured_utc = [DateTime]::UtcNow.ToString('o')
            }
            [IO.File]::WriteAllText((Join-Path $retainedRoot 'runtime-test-evidence.json'),
                ($runEvidence | ConvertTo-Json -Depth 6), [Text.UTF8Encoding]::new($false))
        }
    } finally {
        $candidate = [IO.Path]::GetFullPath($testRoot)
        if ($candidate.StartsWith($temporaryBase, [StringComparison]::OrdinalIgnoreCase) -and
            $candidate -ne $temporaryBase -and
            (Test-Path -LiteralPath $candidate)) {
            Remove-Item -LiteralPath $candidate -Recurse -Force
        }
    }
}
