[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$PackagePath,

    [ValidatePattern('^[0-9A-Fa-f]{64}$')]
    [string]$ExpectedSha256,

    [switch]$RequireAuthenticode,
    [switch]$RequireCleanProvenance,
    [switch]$RequireUiVersion,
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

function Get-UiReleaseSmokeVersion {
    param(
        [Parameter(Mandatory = $true)][AllowEmptyString()][string]$Output,
        [Parameter(Mandatory = $true)][string]$ExpectedAppVersion,
        [switch]$RequireUiVersion
    )

    # Parse complete bounded lines, never a substring or a version on a second
    # diagnostic line. Older packages may omit the field unless it is required;
    # a field that is present always has to prove the declared package version.
    if ($Output.Length -gt 65536 -or $Output.Contains([string][char]0)) {
        Fail-Verification 'UI release smoke output exceeds its bounded text contract'
    }
    $lines = @($Output -split "`r?`n")
    if (-not $Output.EndsWith("`n", [StringComparison]::Ordinal) -or $lines.Count -gt 128 -or @($lines | Where-Object {
        $_.Length -gt 8192 -or $_.Contains("`r")
    }).Count -ne 0) {
        Fail-Verification 'UI release smoke must emit bounded complete lines'
    }
    $passLines = @($lines | Where-Object { $_.Contains('PORTABLE_UI_RELEASE_SMOKE') })
    if ($passLines.Count -ne 1 -or $passLines[0] -cnotmatch (
        '\APORTABLE_UI_RELEASE_SMOKE status=PASS(?: [a-z][a-z0-9_]*=[A-Za-z0-9_.+:/-]+)*\z')) {
        Fail-Verification 'UI release smoke must emit exactly one canonical PASS line'
    }
    $tokens = @($passLines[0] -split ' ')
    $keys = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $actualVersion = $null
    foreach ($token in @($tokens | Select-Object -Skip 2)) {
        $separator = $token.IndexOf('=')
        $key = $token.Substring(0, $separator)
        if (-not $keys.Add($key)) {
            Fail-Verification "UI release smoke contains duplicate '$key' tokens"
        }
        if ($key -ceq 'app_version') { $actualVersion = $token.Substring($separator + 1) }
    }
    $versionOccurrences = [regex]::Matches($Output, 'app_version', [Text.RegularExpressions.RegexOptions]::IgnoreCase).Count
    if (($null -eq $actualVersion -and $versionOccurrences -ne 0) -or
        ($null -ne $actualVersion -and $versionOccurrences -ne 1)) {
        Fail-Verification 'UI release smoke app_version must occur once on its unique PASS line'
    }
    if ($null -eq $actualVersion) {
        if ($RequireUiVersion) { Fail-Verification 'UI release smoke is missing required app_version' }
        return $null
    }
    if ($actualVersion -cnotmatch '\A[0-9]+\.[0-9]+\.[0-9]+(?:[+-][0-9A-Za-z.-]+)?\z' -or
        $actualVersion -cne $ExpectedAppVersion) {
        Fail-Verification 'UI release smoke app_version differs from build provenance version'
    }
    return $actualVersion
}

function Invoke-ConsoleSmoke {
    param(
        [Parameter(Mandatory = $true)][string]$Executable,
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [Parameter(Mandatory = $true)][string]$Name,
        [string]$ExpectedMarker,
        [string]$ExpectedAppVersion,
        [switch]$RequireUiVersion,
        [switch]$ValidateHostProtocol,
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
        # A developer's Qt SDK/platform override must not satisfy a portable
        # runtime check or silently switch its platform to offscreen/minimal.
        foreach ($key in @($startInfo.EnvironmentVariables.Keys)) {
            if ([string]$key -match '^(QT_|QML_)|^(QTDIR|QML2_IMPORT_PATH)$') {
                [void]$startInfo.EnvironmentVariables.Remove([string]$key)
            }
        }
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
    $record = [ordered]@{
        name = $Name
        exit_code = 0
        marker = $ExpectedMarker
    }
    if (-not [string]::IsNullOrEmpty($ExpectedAppVersion) -or $RequireUiVersion) {
        if ($Name -cne 'tsunami-ui-release-smoke' -or [string]::IsNullOrEmpty($ExpectedAppVersion)) {
            Fail-Verification 'UI application version admission requires a release smoke and expected version'
        }
        $applicationVersion = Get-UiReleaseSmokeVersion -Output $stdout `
            -ExpectedAppVersion $ExpectedAppVersion -RequireUiVersion:$RequireUiVersion
        if ($null -ne $applicationVersion) { $record['application_version'] = $applicationVersion }
    }
    if ($ValidateHostProtocol) {
        $protocolLine = $stdout.Trim()
        if ($protocolLine.Length -gt 8192 -or $protocolLine.Contains("`n") -or
            $protocolLine.Contains("`r")) {
            Fail-Verification "$Name must emit one bounded protocol information line"
        }
        try {
            $protocolInfo = $protocolLine | ConvertFrom-Json -ErrorAction Stop
        } catch {
            Fail-Verification "$Name did not emit protocol information JSON"
        }
        $protocolKeys = @($protocolInfo.PSObject.Properties.Name)
        if ($protocolKeys.Count -ne 5 -or
            @($protocolKeys | Where-Object { $_ -cnotin @('format', 'schema_version',
                'application_owned', 'dll_loaded', 'protocol') }).Count -ne 0 -or
            $protocolInfo.format -cne 'nsktsh-solver-host-info' -or
            $protocolInfo.schema_version -isnot [int] -or $protocolInfo.schema_version -ne 1 -or
            $protocolInfo.application_owned -isnot [bool] -or -not $protocolInfo.application_owned -or
            $protocolInfo.dll_loaded -isnot [bool] -or $protocolInfo.dll_loaded -or
            $protocolInfo.protocol -cne 'json-lines-v1') {
            Fail-Verification "$Name returned unsupported protocol information or loaded a DLL"
        }
        $record['protocol_info'] = $protocolInfo
    }
    return $record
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

if ($RequireUiVersion -and $SkipRuntimeSmoke) {
    Fail-Verification 'RequireUiVersion requires runtime smoke'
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
    $provenancePath = Join-Path $root 'build-provenance.json'
    $provenance = Get-Content -LiteralPath $provenancePath -Raw | ConvertFrom-Json
    $schemaVersion = Get-RequiredProperty $provenance 'schema_version' 'provenance'
    if (($schemaVersion -isnot [int] -and $schemaVersion -isnot [long]) -or
        $schemaVersion -notin @(1, 2)) {
        Fail-Verification 'unsupported build provenance schema'
    }
    $toolchainLayout = if ($schemaVersion -eq 2) {
        Get-RequiredProperty $provenance 'toolchain_layout' 'provenance'
    } else { 'legacy-three-tool' }
    $legacyTools = @('bin/tools/tsunami-config.exe', 'bin/tools/tsunami-run.exe',
        'bin/simulator/MacCormackProduction.exe')
    $consolidatedTools = @('bin/simulator/tsunami-cpu.exe')
    if ($toolchainLayout -eq 'consolidated-cpu') {
        $toolExecutables = $consolidatedTools
        $forbiddenTools = $legacyTools
    } elseif ($toolchainLayout -eq 'legacy-three-tool') {
        $toolExecutables = $legacyTools
        $forbiddenTools = $consolidatedTools
    } elseif ($toolchainLayout -eq 'viewer') {
        $toolExecutables = @()
        $forbiddenTools = $legacyTools + $consolidatedTools
    } else {
        Fail-Verification 'release requires a declared UI-only or complete simulator layout'
    }
    foreach ($relative in $forbiddenTools) {
        if (Test-Path -LiteralPath (Join-Path $root $relative)) {
            Fail-Verification "mixed toolchain layout: '$relative'"
        }
    }
    $referenceStructuresBundled = Test-Path -LiteralPath (
        Join-Path $root 'bin/solvers/NskTshCoastalStructuresReference.dll') -PathType Leaf
    if ($referenceStructuresBundled -and $schemaVersion -ne 2) {
        Fail-Verification 'the reference structures module requires source-bound provenance schema 2'
    }
    $requiredFiles = @(
        'SHA256SUMS',
        'build-provenance.json',
        'sbom.spdx.json',
        'licenses/LICENSE',
        'licenses/NOTICE',
        'bin/TsunamiSimUI.exe',
        'bin/NskTshSolverHost.exe',
        'bin/tsunami-ui-package-inspect.exe',
        'bin/tools/Verify-AppLocalRuntime.ps1',
        'bin/tools/Verify-PortableRelease.ps1'
    ) + $toolExecutables
    if ($referenceStructuresBundled) {
        $requiredFiles += @('licenses/solvers/coastal-structures-reference/LICENSE',
            'licenses/solvers/coastal-structures-reference/NOTICE',
            'docs/solvers/coastal-structures-reference/README.md')
    }
    if ($schemaVersion -eq 2) {
        $requiredFiles += @('licenses/third-party/README.txt',
            'docs/RELEASE_ACCEPTANCE.md', 'docs/UPDATE_POLICY.md', 'bin/qt.conf')
        if ($toolchainLayout -eq 'viewer') {
            $requiredFiles += @('docs/SOLVER_PLUGIN_ARCHITECTURE.md',
                'include/nsktsh-solver/nsktsh_solver_api.h',
                'include/nsktsh-solver/nsktsh_solver_api_v2.h',
                'include/nsktsh-solver/nsktsh_solver_api_v3.h',
                'share/TsunamiSimUI/solver-sdk/include/nsktsh_solver_api.h',
                'share/TsunamiSimUI/solver-sdk/include/nsktsh_solver_api_v2.h',
                'share/TsunamiSimUI/solver-sdk/include/nsktsh_solver_api_v3.h',
                'share/TsunamiSimUI/solver-sdk/README.md',
                'share/TsunamiSimUI/solver-sdk/LICENSE',
                'share/TsunamiSimUI/solver-sdk/examples/CMakeLists.txt',
                'share/TsunamiSimUI/solver-sdk/examples/sdk_example_solver.c',
                'share/TsunamiSimUI/solver-sdk/examples/sdk_example_solver_v2.c',
                'share/TsunamiSimUI/solver-sdk/examples/sdk_example_solver_v3.c')
        }
    }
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
    $runtimeDirectories = @('bin') + @($toolExecutables | ForEach-Object {
        [IO.Path]::GetDirectoryName($_).Replace('\', '/')
    } | Select-Object -Unique)
    foreach ($directory in $runtimeDirectories) {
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
    $declaredExecutables = @('bin/TsunamiSimUI.exe', 'bin/NskTshSolverHost.exe',
        'bin/tsunami-ui-package-inspect.exe') + $toolExecutables
    $actualExecutables = @(Get-ChildItem -LiteralPath $root -Recurse -File |
        Where-Object { $_.Extension -ieq '.exe' } | ForEach-Object {
            $_.FullName.Substring($root.Length + 1).Replace('\', '/')
        })
    $executableSet = New-OrdinalIgnoreCaseSet
    foreach ($relative in $actualExecutables) { [void]$executableSet.Add($relative) }
    Assert-SetEquals -Expected $declaredExecutables -Actual $executableSet `
        -Context 'declared application and toolchain executables'
    if ($schemaVersion -eq 2) {
        $qtConfPath = Join-Path $root 'bin/qt.conf'
        if ((Get-Item -LiteralPath $qtConfPath).Length -gt 8192) {
            Fail-Verification 'portable Qt configuration exceeds its bounded size'
        }
        $qtPaths = @{}
        $pathsSection = $false
        foreach ($line in (Get-Content -LiteralPath $qtConfPath)) {
            $trimmed = $line.Trim()
            if ($trimmed.Length -eq 0 -or $trimmed.StartsWith('#') -or $trimmed.StartsWith(';')) { continue }
            if ($trimmed -eq '[Paths]' -and -not $pathsSection) { $pathsSection = $true; continue }
            if (-not $pathsSection -or $trimmed -notmatch '^([A-Za-z]+)\s*=\s*(.*?)\s*$') {
                Fail-Verification 'portable Qt configuration must contain one Paths section'
            }
            $key = $Matches[1]
            $value = $Matches[2]
            if ($qtPaths.ContainsKey($key) -or $value -match '[:\\]' -or $value.StartsWith('/')) {
                Fail-Verification 'portable Qt configuration contains duplicate or external paths'
            }
            if ($key -ne 'Prefix' -and @($value.Split('/') | Where-Object { $_ -eq '..' }).Count -ne 0) {
                Fail-Verification 'portable Qt configuration escapes its package prefix'
            }
            $qtPaths[$key] = $value
        }
        if (-not $pathsSection -or $qtPaths['Prefix'] -cne '..' -or
            ($qtPaths.ContainsKey('Plugins') -and $qtPaths['Plugins'] -cne 'plugins')) {
            Fail-Verification 'portable Qt configuration must use the packaged plugins directory'
        }
    }

    $binaryDependencyAudit = [ordered]@{ status = 'skipped'; summary = '' }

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
    if ($product -ne 'TsunamiSimUI' -or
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
    if ($schemaVersion -eq 2) {
        if ((Get-RequiredProperty $provenance 'source_inventory_scope' 'provenance') -ne
            'package-time-code-and-build-inputs' -or
            (Get-RequiredProperty $provenance 'qt_version' 'provenance') -notmatch '^\d+\.\d+\.\d+$') {
            Fail-Verification 'source inventory scope or Qt version is invalid'
        }
        $componentNames = New-OrdinalIgnoreCaseSet
        foreach ($component in @(Get-RequiredProperty $provenance 'source_components' 'provenance')) {
            $name = Get-RequiredProperty $component 'name' 'source component'
            $revision = Get-RequiredProperty $component 'revision' 'source component'
            $dirty = Get-RequiredProperty $component 'dirty' 'source component'
            $relative = Get-RequiredProperty $component 'source_manifest' 'source component'
            $hash = Get-RequiredProperty $component 'source_manifest_sha256' 'source component'
            if ($name -notin @('ui', 'core', 'simulator') -or
                -not $componentNames.Add($name) -or
                $relative -cne "provenance/$name-source.sha256" -or
                ($revision -ne 'unavailable' -and $revision -notmatch '^[0-9a-fA-F]{40,64}$') -or
                $dirty -isnot [bool] -or $hash -notmatch '^[0-9a-fA-F]{64}$' -or
                -not $manifestHashes.ContainsKey($relative.ToLowerInvariant()) -or
                $manifestHashes[$relative.ToLowerInvariant()] -ne $hash.ToUpperInvariant()) {
                Fail-Verification 'source component inventory is invalid'
            }
            if ($name -eq 'ui' -and ($revision -ne $sourceRevision -or $dirty -ne $sourceDirty)) {
                Fail-Verification 'UI source component disagrees with provenance'
            }
            if ($RequireCleanProvenance -and ($dirty -or $revision -eq 'unavailable')) {
                Fail-Verification "source component '$name' is dirty or unavailable"
            }
        }
        $expectedComponents = if ($toolchainLayout -eq 'viewer' -and -not $referenceStructuresBundled) {
            @('ui', 'core')
        } else { @('ui', 'core', 'simulator') }
        Assert-SetEquals -Expected $expectedComponents -Actual $componentNames -Context 'source components'
        $toolNames = New-OrdinalIgnoreCaseSet
        foreach ($tool in @(Get-RequiredProperty $provenance 'toolchain_executables' 'provenance')) {
            $relative = Get-RequiredProperty $tool 'path' 'toolchain executable'
            $hash = Get-RequiredProperty $tool 'sha256' 'toolchain executable'
            if ($relative -cnotin $toolExecutables -or -not $toolNames.Add($relative) -or
                $hash -notmatch '^[0-9a-fA-F]{64}$' -or
                $manifestHashes[$relative.ToLowerInvariant()] -ne $hash.ToUpperInvariant()) {
                Fail-Verification 'toolchain executable identity does not match package'
            }
        }
        Assert-SetEquals -Expected $toolExecutables -Actual $toolNames -Context 'toolchain executables'
        $qtVersion = $provenance.qt_version
        if (-not (Test-Path -LiteralPath (Join-Path $root "licenses/third-party/qt/qtbase-$qtVersion.spdx"))) {
            Fail-Verification 'matching Qt base SDK metadata is missing'
        }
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
        'bin/NskTshSolverHost.exe',
        'bin/tsunami-ui-package-inspect.exe'
    ) + $toolExecutables
    $signatureEvidence = [Collections.Generic.List[object]]::new()
    $ownSignatureTargets = @($ownExecutables)
    if ($referenceStructuresBundled) {
        $ownSignatureTargets += 'bin/solvers/NskTshCoastalStructuresReference.dll'
    }
    foreach ($relative in $ownSignatureTargets) {
        $executable = Join-Path $root $relative.Replace(
            '/', [IO.Path]::DirectorySeparatorChar)
        $stem = [IO.Path]::GetFileNameWithoutExtension($executable)
        $symbols = Join-Path $root ('symbols/' + $stem + '.pdb')
        if ($relative -cin $ownExecutables -and -not (Test-Path -LiteralPath $symbols -PathType Leaf)) {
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
    $solverHostSmoke = 'skipped'
    if (-not $SkipBinaryAudit) {
        # Use the trusted verifier's adjacent auditor after package validation;
        # archive content must not select a script to execute on this host.
        $trustedAuditor = Join-Path $PSScriptRoot 'Verify-AppLocalRuntime.ps1'
        if (-not (Test-Path -LiteralPath $trustedAuditor -PathType Leaf)) {
            Fail-Verification 'trusted adjacent app-local auditor is missing'
        }
        $binaryDependencyAudit = Invoke-AppLocalRuntimeAudit -Auditor $trustedAuditor `
            -RuntimeRoot (Join-Path $root 'bin')
    }
    if (-not $SkipRuntimeSmoke) {
        $runtimeEvidence.Add((Invoke-ConsoleSmoke -Executable (
            Join-Path $root 'bin/NskTshSolverHost.exe') `
            -Arguments @('--protocol-info') -Name 'solver-host-protocol-info' `
            -ValidateHostProtocol -CleanEnvironment))
        $solverHostSmoke = 'protocol-info-pass'
        if ($toolchainLayout -eq 'consolidated-cpu') {
            foreach ($command in @('config', 'run', 'maccormack')) {
                $runtimeEvidence.Add((Invoke-ConsoleSmoke -Executable (
                    Join-Path $root 'bin/simulator/tsunami-cpu.exe') `
                    -Arguments @($command, '--help') -Name "tsunami-cpu-$command-help" `
                    -CleanEnvironment))
            }
        } elseif ($toolchainLayout -eq 'legacy-three-tool') {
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
        }

        $runtimeEvidence.Add((Invoke-ConsoleSmoke -Executable (
            Join-Path $root 'bin/TsunamiSimUI.exe') `
            -Arguments @('--release-smoke', "--expected-toolchain-layout=$toolchainLayout") -Name 'tsunami-ui-release-smoke' `
            -ExpectedMarker 'PORTABLE_UI_RELEASE_SMOKE status=PASS' `
            -ExpectedAppVersion $version -RequireUiVersion:$RequireUiVersion `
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
        toolchain_layout = $toolchainLayout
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
        reference_structures_bundled = $referenceStructuresBundled
        runtime_smoke = @($runtimeEvidence)
        ui_smoke = $uiSmoke
        solver_host_smoke = $solverHostSmoke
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
