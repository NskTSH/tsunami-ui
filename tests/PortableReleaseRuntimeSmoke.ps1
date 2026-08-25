[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Cpack,

    [Parameter(Mandatory = $true)]
    [string]$CpackConfig,

    [Parameter(Mandatory = $true)]
    [string]$Verifier,

    [string]$Configuration = 'Release'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$resolvedCpack = (Resolve-Path -LiteralPath $Cpack).Path
$resolvedConfig = (Resolve-Path -LiteralPath $CpackConfig).Path
$resolvedVerifier = (Resolve-Path -LiteralPath $Verifier).Path
$temporaryBase = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$testRoot = [IO.Path]::Combine(
    $temporaryBase, 'nsktsh-package-runtime-smoke-' + [Guid]::NewGuid().ToString('N'))

function Invoke-NativeChecked {
    param(
        [Parameter(Mandatory = $true)][string]$Executable,
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [Parameter(Mandatory = $true)][string]$Name
    )
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = @(& $Executable @Arguments 2>&1)
        $exitCode = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previousPreference
    }
    if ($exitCode -ne 0) {
        throw "$Name exited $exitCode`: $($output -join "`n")"
    }
    return $output
}

try {
    [void](New-Item -ItemType Directory -Path $testRoot)
    [void](Invoke-NativeChecked -Executable $resolvedCpack -Name 'CPack' `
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
        -Name 'portable release verifier' -Arguments @(
            '-NoProfile',
            '-ExecutionPolicy', 'Bypass',
            '-File', $resolvedVerifier,
            '-PackagePath', $packages[0].FullName,
            '-EvidencePath', $evidencePath)
    $summary = @($verifierOutput | Where-Object {
        [string]$_ -like 'PORTABLE_RELEASE_VERIFY_SUMMARY status=PASS*'
    })
    if ($summary.Count -ne 1) {
        throw 'portable release verifier did not emit exactly one PASS summary'
    }
    $evidence = Get-Content -LiteralPath $evidencePath -Raw | ConvertFrom-Json
    if ($evidence.binary_dependency_audit.status -ne 'pass' -or
        $evidence.ui_smoke -ne 'release-and-workspace-smoke-pass' -or
        @($evidence.runtime_smoke).Count -ne 5) {
        throw 'portable release runtime evidence is incomplete'
    }
    Write-Output (
        "portable-release-runtime-smoke: PASS sha256=$($evidence.package_sha256) " +
        "files=$($evidence.archive_file_entries) smokes=$(@($evidence.runtime_smoke).Count)")
} finally {
    $candidate = [IO.Path]::GetFullPath($testRoot)
    if ($candidate.StartsWith($temporaryBase, [StringComparison]::OrdinalIgnoreCase) -and
        $candidate -ne $temporaryBase -and
        (Test-Path -LiteralPath $candidate)) {
        Remove-Item -LiteralPath $candidate -Recurse -Force
    }
}
