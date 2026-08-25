[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Verifier
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$resolvedVerifier = (Resolve-Path -LiteralPath $Verifier).Path
$temporaryBase = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$testRoot = [IO.Path]::Combine(
    $temporaryBase, 'nsktsh-release-verifier-tests-' + [Guid]::NewGuid().ToString('N'))
$utf8 = [Text.UTF8Encoding]::new($false)
$checks = 0

function Write-Utf8 {
    param([string]$Path, [string]$Content)
    $parent = [IO.Path]::GetDirectoryName($Path)
    [void](New-Item -ItemType Directory -Force -Path $parent)
    [IO.File]::WriteAllText($Path, $Content, $utf8)
}

function Get-Sha256 {
    param([string]$Path)
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function New-Fixture {
    param([string]$Name, [scriptblock]$MutateBeforeZip)
    $caseRoot = Join-Path $testRoot $Name
    $top = Join-Path $caseRoot 'NskTSH-TsunamiSimUI-1.2.3-Windows-AMD64'
    [void](New-Item -ItemType Directory -Force -Path $top)
    $payload = @(
        'licenses/LICENSE',
        'licenses/NOTICE',
        'bin/TsunamiSimUI.exe',
        'bin/tsunami-ui-package-inspect.exe',
        'bin/tools/tsunami-config.exe',
        'bin/tools/tsunami-run.exe',
        'bin/tools/Verify-AppLocalRuntime.ps1',
        'bin/tools/Verify-PortableRelease.ps1',
        'bin/simulator/MacCormackProduction.exe',
        'symbols/TsunamiSimUI.pdb',
        'symbols/tsunami-ui-package-inspect.pdb',
        'symbols/tsunami-config.pdb',
        'symbols/tsunami-run.pdb',
        'symbols/MacCormackProduction.pdb'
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
            $payload += "$directory/$runtime"
        }
    }
    $payload += @('bin/dxcompiler.dll', 'bin/dxil.dll')
    foreach ($relative in $payload) {
        Write-Utf8 -Path (Join-Path $top $relative) -Content "fixture:$relative`n"
    }

    $manifestLines = [Collections.Generic.List[string]]::new()
    $spdxFiles = [Collections.Generic.List[object]]::new()
    $relationships = [Collections.Generic.List[object]]::new()
    $index = 0
    foreach ($relative in $payload) {
        $index++
        $hash = Get-Sha256 -Path (Join-Path $top $relative)
        $manifestLines.Add("$hash  $relative")
        $id = "SPDXRef-File-$index"
        $spdxFiles.Add([ordered]@{
            SPDXID = $id
            fileName = "./$relative"
            checksums = @([ordered]@{ algorithm = 'SHA256'; checksumValue = $hash })
        })
        $relationships.Add([ordered]@{
            spdxElementId = 'SPDXRef-Package'
            relationshipType = 'CONTAINS'
            relatedSpdxElement = $id
        })
    }
    Write-Utf8 -Path (Join-Path $top 'SHA256SUMS') `
        -Content (($manifestLines -join "`n") + "`n")
    $provenance = [ordered]@{
        schema_version = 1
        product = 'TsunamiSimUI'
        version = '1.2.3'
        source_revision = ('a' * 40)
        source_dirty = $true
        generator = 'fixture'
        compiler = 'fixture'
        system = 'Windows AMD64'
        windows_runtime_bundled = $true
        msvc_redist_version = '14.44.35112'
        dxc_runtime_bundled = $true
        created_utc = '2026-08-04T00:00:00Z'
        authenticode_required = $false
    }
    Write-Utf8 -Path (Join-Path $top 'build-provenance.json') `
        -Content (($provenance | ConvertTo-Json -Depth 8) + "`n")
    $sbom = [ordered]@{
        spdxVersion = 'SPDX-2.3'
        dataLicense = 'CC0-1.0'
        SPDXID = 'SPDXRef-DOCUMENT'
        name = 'NskTSH-TsunamiSimUI-1.2.3'
        documentNamespace = 'https://example.invalid/spdx/fixture'
        creationInfo = [ordered]@{
            created = '2026-08-04T00:00:00Z'
            creators = @('Tool: fixture')
        }
        packages = @([ordered]@{
            name = 'TsunamiSimUI'
            SPDXID = 'SPDXRef-Package'
            versionInfo = '1.2.3'
        })
        files = @($spdxFiles)
        relationships = @($relationships)
    }
    Write-Utf8 -Path (Join-Path $top 'sbom.spdx.json') `
        -Content (($sbom | ConvertTo-Json -Depth 12) + "`n")

    if ($null -ne $MutateBeforeZip) {
        & $MutateBeforeZip $top
    }
    $zip = Join-Path $testRoot "$Name.zip"
    [IO.Compression.ZipFile]::CreateFromDirectory($caseRoot, $zip)
    return $zip
}

function Invoke-Verifier {
    param([string]$Package, [string[]]$ExtraArguments)
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass `
            -File $resolvedVerifier -PackagePath $Package -SkipRuntimeSmoke `
            -SkipBinaryAudit `
            @ExtraArguments 2>&1)
        $exitCode = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previousPreference
    }
    return [pscustomobject]@{ exit_code = $exitCode; output = $output }
}

function Assert-Exit {
    param([string]$Name, $Result, [int]$Expected)
    $script:checks++
    if ($Result.exit_code -ne $Expected) {
        throw "$Name expected exit $Expected but got $($Result.exit_code): $($Result.output -join "`n")"
    }
}

try {
    [void](New-Item -ItemType Directory -Path $testRoot)

    $valid = New-Fixture -Name 'valid' -MutateBeforeZip $null
    Assert-Exit 'valid fixture' (Invoke-Verifier $valid @()) 0

    $validHash = (Get-FileHash -LiteralPath $valid -Algorithm SHA256).Hash
    Assert-Exit 'outer hash' (Invoke-Verifier $valid @('-ExpectedSha256', $validHash)) 0
    Assert-Exit 'outer hash mismatch' (
        Invoke-Verifier $valid @('-ExpectedSha256', ('0' * 64))) 1

    $tampered = New-Fixture -Name 'tampered' -MutateBeforeZip {
        param($top)
        Write-Utf8 -Path (Join-Path $top 'bin/TsunamiSimUI.exe') -Content 'tampered'
    }
    Assert-Exit 'tampered payload' (Invoke-Verifier $tampered @()) 1

    $extra = New-Fixture -Name 'extra' -MutateBeforeZip {
        param($top)
        Write-Utf8 -Path (Join-Path $top 'bin/untracked.dll') -Content 'extra'
    }
    Assert-Exit 'untracked payload' (Invoke-Verifier $extra @()) 1

    $missingRuntime = New-Fixture -Name 'missing-runtime' -MutateBeforeZip {
        param($top)
        Remove-Item -LiteralPath (
            Join-Path $top 'bin/simulator/vcomp140.dll') -Force
    }
    Assert-Exit 'missing required runtime' (
        Invoke-Verifier $missingRuntime @()) 1

    Assert-Exit 'dirty provenance gate' (
        Invoke-Verifier $valid @('-RequireCleanProvenance')) 1
    Assert-Exit 'signature policy gate' (
        Invoke-Verifier $valid @('-RequireAuthenticode')) 1

    $traversal = New-Fixture -Name 'traversal' -MutateBeforeZip $null
    $archive = [IO.Compression.ZipFile]::Open(
        $traversal, [IO.Compression.ZipArchiveMode]::Update)
    try {
        $entry = $archive.CreateEntry('../escape.txt')
        $writer = [IO.StreamWriter]::new($entry.Open())
        try { $writer.Write('escape') } finally { $writer.Dispose() }
    } finally {
        $archive.Dispose()
    }
    Assert-Exit 'path traversal' (Invoke-Verifier $traversal @()) 1

    $duplicate = New-Fixture -Name 'duplicate' -MutateBeforeZip $null
    $archive = [IO.Compression.ZipFile]::Open(
        $duplicate, [IO.Compression.ZipArchiveMode]::Update)
    try {
        $entry = $archive.CreateEntry(
            'NskTSH-TsunamiSimUI-1.2.3-Windows-AMD64/bin/TSUNAMISIMUI.EXE')
        $writer = [IO.StreamWriter]::new($entry.Open())
        try { $writer.Write('duplicate') } finally { $writer.Dispose() }
    } finally {
        $archive.Dispose()
    }
    Assert-Exit 'case-insensitive duplicate' (Invoke-Verifier $duplicate @()) 1

    Write-Output "portable-release-verifier: $checks checks, 0 failures"
} finally {
    $candidate = [IO.Path]::GetFullPath($testRoot)
    if ($candidate.StartsWith($temporaryBase, [StringComparison]::OrdinalIgnoreCase) -and
        $candidate -ne $temporaryBase -and
        (Test-Path -LiteralPath $candidate)) {
        Remove-Item -LiteralPath $candidate -Recurse -Force
    }
}
