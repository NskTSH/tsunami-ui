[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Auditor,

    [Parameter(Mandatory = $true)]
    [string]$RuntimeRoot
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$resolvedAuditor = (Resolve-Path -LiteralPath $Auditor).Path
$resolvedRuntime = (Resolve-Path -LiteralPath $RuntimeRoot).Path
$temporaryBase = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$testRoot = [IO.Path]::Combine(
    $temporaryBase,
    'nsktsh-app-local-runtime-audit-' + [Guid]::NewGuid().ToString('N'))
$checks = 0

function Invoke-Auditor {
    param([string]$Root, [string]$Profile)
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass `
            -File $resolvedAuditor -RootDirectory $Root -Profile $Profile 2>&1)
        $exitCode = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $previousPreference
    }
    return [pscustomobject]@{ exit_code = $exitCode; output = @($output) }
}

function Assert-Exit {
    param(
        [string]$Name,
        $Result,
        [int]$Expected,
        [string]$ExpectedText = ''
    )
    $script:checks++
    if ($Result.exit_code -ne $Expected) {
        throw "$Name expected exit $Expected but got $($Result.exit_code): $($Result.output -join "`n")"
    }
    if (-not [string]::IsNullOrWhiteSpace($ExpectedText) -and
        -not (($Result.output -join "`n").Contains($ExpectedText))) {
        throw "$Name did not emit expected text '$ExpectedText'"
    }
}

try {
    [void](New-Item -ItemType Directory -Path $testRoot)

    Assert-Exit 'complete runtime' (
        Invoke-Auditor $resolvedRuntime 'UiBuildTree') 0 `
        'APP_LOCAL_RUNTIME_AUDIT_SUMMARY status=PASS'

    $isolated = Join-Path $testRoot 'isolated-executable'
    [void](New-Item -ItemType Directory -Path $isolated)
    [IO.File]::Copy(
        (Join-Path $resolvedRuntime 'TsunamiSimUI.exe'),
        (Join-Path $isolated 'TsunamiSimUI.exe'))
    Assert-Exit 'missing imported Qt runtime' (
        Invoke-Auditor $isolated 'Generic') 1 'unresolved PE imports'

    $malformed = Join-Path $testRoot 'malformed-pe'
    [void](New-Item -ItemType Directory -Path $malformed)
    [IO.File]::WriteAllText(
        (Join-Path $malformed 'broken.dll'),
        'not-a-portable-executable',
        [Text.UTF8Encoding]::new($false))
    Assert-Exit 'malformed PE' (
        Invoke-Auditor $malformed 'Generic') 1 'is not a valid PE file'

    # CPack deploys application DLLs below bin but Qt plugins below the package
    # root. Exercise that distinction independently of a real package build so
    # a future path simplification cannot silently reintroduce a loader dialog.
    $portable = Join-Path $testRoot 'portable'
    $portableBin = Join-Path $portable 'bin'
    $portablePlugin = Join-Path $portable 'plugins\platforms'
    foreach ($directory in @(
        $portableBin,
        (Join-Path $portableBin 'tools'),
        (Join-Path $portableBin 'simulator'),
        $portablePlugin)) {
        [void](New-Item -ItemType Directory -Path $directory -Force)
    }
    Get-ChildItem -LiteralPath $resolvedRuntime -File -Filter '*.dll' |
        ForEach-Object {
            [IO.File]::Copy($_.FullName, (Join-Path $portableBin $_.Name))
        }
    [IO.File]::Copy(
        (Join-Path $resolvedRuntime 'TsunamiSimUI.exe'),
        (Join-Path $portableBin 'TsunamiSimUI.exe'))
    $systemOnlyPe = Join-Path $resolvedRuntime 'D3Dcompiler_47.dll'
    foreach ($relative in @(
        'NskTshSolverHost.exe',
        'tsunami-ui-package-inspect.exe',
        'tools\tsunami-config.exe',
        'tools\tsunami-run.exe',
        'simulator\MacCormackProduction.exe')) {
        [IO.File]::Copy($systemOnlyPe, (Join-Path $portableBin $relative))
    }
    $portableQWindows = Join-Path $portablePlugin 'qwindows.dll'
    [IO.File]::Copy(
        (Join-Path $resolvedRuntime 'platforms\qwindows.dll'),
        $portableQWindows)
    Assert-Exit 'portable sibling plugin layout' (
        Invoke-Auditor $portableBin 'PortableBin') 0 `
        'APP_LOCAL_RUNTIME_AUDIT_SUMMARY status=PASS'

    $hostPath = Join-Path $portableBin 'NskTshSolverHost.exe'
    [IO.File]::Delete($hostPath)
    Assert-Exit 'portable UI requires its app-owned solver host' (
        Invoke-Auditor $portableBin 'PortableBin') 1 `
        "required app-local runtime file is missing: 'NskTshSolverHost.exe'"
    [IO.File]::Copy($systemOnlyPe, $hostPath)
    $unknownHelper = Join-Path $portableBin 'NskTshSolverHostFallback.exe'
    [IO.File]::Copy($systemOnlyPe, $unknownHelper)
    Assert-Exit 'portable UI rejects an undeclared helper executable' (
        Invoke-Auditor $portableBin 'PortableBin') 1 'unexpected portable executable'
    [IO.File]::Delete($unknownHelper)

    # The build-tree profile also requires the host, but allows test executables.
    $buildProfile = Join-Path $testRoot 'build-profile-missing-host'
    [void](New-Item -ItemType Directory -Path $buildProfile)
    [IO.File]::Copy((Join-Path $resolvedRuntime 'TsunamiSimUI.exe'),
        (Join-Path $buildProfile 'TsunamiSimUI.exe'))
    Assert-Exit 'build-tree requires its app-owned solver host' (
        Invoke-Auditor $buildProfile 'UiBuildTree') 1 `
        "required app-local runtime file is missing: 'NskTshSolverHost.exe'"

    [IO.File]::Copy($systemOnlyPe, (Join-Path $portableBin 'simulator/tsunami-cpu.exe'))
    Assert-Exit 'mixed toolchain rejected' (
        Invoke-Auditor $portableBin 'PortableBin') 1 'mixed consolidated and legacy'
    foreach ($relative in @('tools/tsunami-config.exe', 'tools/tsunami-run.exe',
            'simulator/MacCormackProduction.exe')) {
        [IO.File]::Delete((Join-Path $portableBin $relative))
    }
    Assert-Exit 'consolidated toolchain closure' (
        Invoke-Auditor $portableBin 'PortableBin') 0 `
        'APP_LOCAL_RUNTIME_AUDIT_SUMMARY status=PASS'

    [IO.File]::Delete((Join-Path $portableBin 'simulator/tsunami-cpu.exe'))
    Assert-Exit 'standalone UI closure without solver' (
        Invoke-Auditor $portableBin 'PortableBin') 0 `
        'APP_LOCAL_RUNTIME_AUDIT_SUMMARY status=PASS'
    [IO.File]::Copy($systemOnlyPe, (Join-Path $portableBin 'tools/tsunami-run.exe'))
    Assert-Exit 'partial legacy toolchain remains rejected' (
        Invoke-Auditor $portableBin 'PortableBin') 1 `
        'required app-local runtime file is missing'
    [IO.File]::Delete((Join-Path $portableBin 'tools/tsunami-run.exe'))

    [IO.File]::Delete($portableQWindows)
    Assert-Exit 'portable missing sibling platform plugin' (
        Invoke-Auditor $portableBin 'PortableBin') 1 `
        'required Qt platform plugin is missing'

    Write-Output "app-local-runtime-audit-tests: $checks checks, 0 failures"
}
finally {
    $candidate = [IO.Path]::GetFullPath($testRoot)
    if ($candidate.StartsWith(
            $temporaryBase,
            [StringComparison]::OrdinalIgnoreCase) -and
        $candidate -ne $temporaryBase -and
        (Test-Path -LiteralPath $candidate)) {
        Remove-Item -LiteralPath $candidate -Recurse -Force
    }
}
