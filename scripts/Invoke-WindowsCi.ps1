#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$SourceDirectory,
    [string]$CoreDirectory,
    [string]$EvidenceDirectory,
    [string]$ExpectedUiRevision,
    [string]$ExpectedCoreRevision,
    [string]$ReleaseVersion = '0.1.0',
    [string]$QtRoot = $env:QT_ROOT_DIR,
    [switch]$PreflightOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (-not $SourceDirectory) { $SourceDirectory = Split-Path -Parent $PSScriptRoot }

# Source capture includes untracked build inputs and documentation while keeping
# scientific datasets and build/cache directories outside enumeration.
$packageSourceRoots = @('CMakeLists.txt', 'CMakePresets.json', 'cmake', 'src',
    'include', 'scripts', 'solver-sdk', 'third_party', 'tests', 'tools',
    '.github/workflows', 'MacCormackSimulation', 'simulation-contract',
    'simulation-json', 'simulation-config', 'simulation-release', 'simulation-io',
    'simulation-release-io', 'simulation-cpu')
$sourceRoots = @(@('CMakeLists.txt', 'CMakePresets.json', 'CMakeUserPresets.json',
    '.gitattributes', '.gitignore', 'LICENSE', 'NOTICE', 'README.md', 'AGENT.md',
    'cmake', 'src', 'include', 'scripts', 'tests', 'tools', 'solver-sdk',
    'third_party', 'resources', 'icons', 'docs', '.github/workflows') +
    $packageSourceRoots | Select-Object -Unique)
$maximumSourceFiles = 20000
$maximumSourceFileBytes = 16MB
$maximumSourceBytes = 256MB
$maximumLogBytes = 32MB
$steps = [Collections.Generic.List[object]]::new()
$ownedEvidence = ''
$before = $null
$testStarted = $false
$exitCode = 1
$report = [ordered]@{
    schema_version = 1
    scope = $(if ($PreflightOnly) { 'PREFLIGHT_ONLY' } else { 'WINDOWS_PAIRED_WORKTREE_FULL' })
    status = 'FAILED'
    started_utc = [DateTime]::UtcNow.ToString('o')
    finished_utc = ''
    error = ''
    source_directory = ''
    core_directory = ''
    evidence_directory = ''
    build_directory = ''
    release_version = $ReleaseVersion
    source_manifest_scope = 'bounded supported build-input and documentation roots, including untracked files'
    source_roots = $sourceRoots
    sources_unchanged = $false
    steps = $steps
    registered_tests = 0
    executed_tests = 0
    package = $null
    installer_lifecycle = [ordered]@{
        status = 'NOT_EXECUTED'
        reason = 'Requires a separate guarded disposable Windows VM run through scripts/Invoke-InstallerTestVm.ps1; this CI driver does not execute MSI installation, upgrade, repair, rollback, uninstall or reinstall.'
    }
}

function Is-ExcludedComponent {
    param([string]$Name, [switch]$Directory)
    return $Name -match '^(secrets|\.env.*)$' -or $Name -match '\.(pfx|p12|key|pem)$' -or
        ($Directory -and $Name -match '^(\.git|out|build(?:[-_].*)?|CMakeFiles|\.vs|\.codex.*|node_modules)$')
}

function Get-SafePath {
    param([string]$Path, [switch]$Writing)
    if ([string]::IsNullOrWhiteSpace($Path) -or $Path -notmatch '^[A-Za-z]:[\\/]') {
        throw 'An absolute local Windows path is required.'
    }
    $absolute = [IO.Path]::GetFullPath($Path)
    if ($Writing -and $absolute -match '^W:') { throw 'The destination is read-only.' }
    foreach ($component in $absolute.Replace('\', '/').Split('/')) {
        if ($component -match '^(secrets|\.env.*)$' -or $component -match '\.(pfx|p12|key|pem)$' -or
            $component.EndsWith('.') -or $component.EndsWith(' ') -or
            $component -match '^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$)') {
            throw 'Secret, device or ambiguous path components are forbidden.'
        }
    }
    if ($absolute.Substring(2).Contains(':')) { throw 'Alternate data streams are forbidden.' }
    $current = $absolute
    while (-not [string]::IsNullOrEmpty($current)) {
        if (Test-Path -LiteralPath $current) {
            $entry = Get-Item -LiteralPath $current -Force
            if (($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
                throw 'Source and evidence paths must not traverse links or junctions.'
            }
        }
        $parent = [IO.Path]::GetDirectoryName($current)
        if ($parent -eq $current) { break }
        $current = $parent
    }
    return $absolute.TrimEnd('\', '/')
}

function Write-Json {
    param([string]$Path, $Value)
    [void](Get-SafePath $Path -Writing)
    if (Test-Path -LiteralPath $Path) { throw 'Refusing to replace an existing evidence file.' }
    [IO.File]::WriteAllText($Path, ($Value | ConvertTo-Json -Depth 20), [Text.UTF8Encoding]::new($false))
}

function Read-BoundedText {
    param([string]$Path, [long]$Limit = 2MB)
    [void](Get-SafePath $Path)
    $file = Get-Item -LiteralPath $Path -Force
    if ($file.PSIsContainer -or $file.Length -gt $Limit) { throw 'Metadata is unavailable or exceeds its byte bound.' }
    return [IO.File]::ReadAllText($file.FullName)
}

function Assert-CiReleaseVersion {
    param([string]$Version)
    if ($Version -cnotmatch '\A(?:0|[1-9][0-9]{0,2})\.(?:0|[1-9][0-9]{0,2})\.(?:0|[1-9][0-9]{0,4})\z') {
        throw 'Release version must have three canonical numeric components.'
    }
    $parts = $Version.Split('.')
    if ([int]$parts[0] -gt 255 -or [int]$parts[1] -gt 255 -or [int]$parts[2] -gt 65535) {
        throw 'Release version exceeds MSI bounds 255.255.65535.'
    }
}

function Get-StandaloneConfigureArguments {
    param([string]$Core, [string]$Version = '0.1.0')
    Assert-CiReleaseVersion $Version
    return @('--preset', 'windows-msvc-x64',
        ('-DTSUNAMI_UI_RELEASE_VERSION:STRING=' + $Version),
        ('-DTSUNAMI_CORE_DIR:PATH=' + $Core), '-DBUILD_TESTING:BOOL=ON',
        '-DTSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE:BOOL=OFF',
        '-DTSUNAMI_BUNDLE_COASTAL_STRUCTURES_REFERENCE:BOOL=OFF',
        '-DTSUNAMI_CPU_EXECUTABLE:FILEPATH=', '-DTSUNAMI_CONFIG_EXECUTABLE:FILEPATH=',
        '-DTSUNAMI_RUNNER_EXECUTABLE:FILEPATH=', '-DTSUNAMI_BACKEND_EXECUTABLE:FILEPATH=')
}

function Assert-ConfiguredReleaseVersion {
    param([string]$BuildDirectory, [string]$Version)
    Assert-CiReleaseVersion $Version
    $cache = Read-BoundedText (Join-Path $BuildDirectory 'CMakeCache.txt')
    foreach ($field in @(@('TSUNAMI_UI_RELEASE_VERSION','STRING'), @('CMAKE_PROJECT_VERSION','STATIC'))) {
        $found = [regex]::Matches($cache, ('(?m)^' + $field[0] + ':([^=\r\n]+)=([^\r\n]*)\r?$'))
        if ($found.Count -ne 1 -or $found[0].Groups[1].Value -cne $field[1] -or $found[0].Groups[2].Value -cne $Version) {
            throw 'Configured release version/cache identity differs from the requested version.'
        }
    }
    $config = Read-BoundedText (Join-Path $BuildDirectory 'CPackConfig.cmake')
    $found = [regex]::Matches($config, '(?m)^set\(CPACK_PACKAGE_VERSION "([^"\r\n]*)"\)[ \t]*\r?$')
    if ($found.Count -ne 1 -or $found[0].Groups[1].Value -cne $Version) {
        throw 'CPack product version differs from the requested release version.'
    }
}

function Capture-Sources {
    param([string]$Root)
    $pending = [Collections.Generic.Queue[string]]::new()
    foreach ($relative in $sourceRoots) {
        $candidate = Join-Path $Root $relative
        if (Test-Path -LiteralPath $candidate) { $pending.Enqueue($candidate) }
    }
    $entries = [Collections.Generic.List[object]]::new()
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    [long]$bytes = 0
    $directories = 0
    while ($pending.Count) {
        $path = $pending.Dequeue()
        if (-not $seen.Add($path)) { continue }
        $relative = $path.Substring($Root.Length + 1).Replace('\', '/')
        [void](Get-SafePath $path)
        $entry = Get-Item -LiteralPath $path -Force
        if ($entry.PSIsContainer) {
            if (++$directories -gt $maximumSourceFiles) { throw 'Source directory count exceeds 20000.' }
            foreach ($child in Get-ChildItem -LiteralPath $path -Force) {
                if (-not (Is-ExcludedComponent $child.Name -Directory:$child.PSIsContainer)) { $pending.Enqueue($child.FullName) }
            }
            continue
        }
        $bytes += $entry.Length
        if ($entries.Count -ge $maximumSourceFiles -or $entry.Length -gt $maximumSourceFileBytes -or $bytes -gt $maximumSourceBytes) {
            throw 'Source inventory exceeds 20000 files, 16 MiB per file or 256 MiB total.'
        }
        $originalSize = $entry.Length
        $originalWriteTime = $entry.LastWriteTimeUtc
        $digest = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
        $entry.Refresh()
        if (-not $entry.Exists -or $entry.Length -ne $originalSize -or $entry.LastWriteTimeUtc -ne $originalWriteTime) {
            throw 'A source changed while its inventory was being captured.'
        }
        $entries.Add([ordered]@{ path = $relative; size_bytes = $entry.Length; sha256 = $digest })
    }
    if (-not $entries.Count) { throw 'The bounded source inventory is empty.' }
    # Records are OrderedDictionary values; property-name sorting does not
    # address their keys consistently across Windows PowerShell and PowerShell.
    $entries.Sort([Comparison[object]]{
        param($left, $right)
        return [StringComparer]::Ordinal.Compare([string]($left['path']), [string]($right['path']))
    })
    return [ordered]@{ root = $Root; file_count = $entries.Count; total_bytes = $bytes; files = @($entries) }
}

function Git-Identity {
    param([string]$Root, [string]$Expected)
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $gitRoot = @(& git -C $Root rev-parse --show-toplevel 2>$null)
        $rootExit = $LASTEXITCODE
        $revision = @(& git -C $Root rev-parse HEAD 2>$null)
        $revisionExit = $LASTEXITCODE
    } finally { $ErrorActionPreference = $previousPreference }
    $available = $rootExit -eq 0 -and $revisionExit -eq 0 -and
        $gitRoot.Count -eq 1 -and $revision.Count -eq 1 -and
        [IO.Path]::GetFullPath($gitRoot[0]).TrimEnd('\', '/') -ieq $Root
    if (-not $available) {
        if (-not $PreflightOnly -or $Expected) { throw 'Full validation requires an exact Git worktree root and HEAD for each source component.' }
        return [ordered]@{ revision = 'unavailable'; dirty = $true }
    }
    if ($Expected -and ($Expected -notmatch '^[0-9a-f]{40}$' -or $revision[0] -cne $Expected)) {
        throw ('Source HEAD differs from the required revision for ' + $Root)
    }
    $changes = @(& git -C $Root status --porcelain)
    if ($LASTEXITCODE -ne 0 -or $changes.Count -gt $maximumSourceFiles) { throw 'Git worktree status is unavailable or exceeds its entry bound.' }
    return [ordered]@{ revision = [string]$revision[0]; dirty = ($changes.Count -gt 0) }
}

function Get-PackageSourcePaths {
    param($Snapshot, [string[]]$GitPaths)
    $known = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($file in $Snapshot.files) { [void]$known.Add([string]$file.path) }
    $expected = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($relative in $GitPaths) {
        $scoped = $false
        foreach ($root in $packageSourceRoots) {
            if ($relative -ceq $root -or $relative.StartsWith($root + '/', [StringComparison]::Ordinal)) {
                $scoped = $true
                break
            }
        }
        $lower = $relative.ToLowerInvariant()
        # Keep this package-time scope/filter aligned with
        # cmake/GenerateReleaseMetadata.cmake.in:capture_source_identity.
        if (-not $scoped -or $lower -match '(^|/)(secrets|\.env)(/|$)|\.(pfx|p12|key|pem)$' -or
            $relative -cnotmatch '(CMakeLists\.txt|CMakePresets\.json|\.(c|cc|cpp|cxx|h|hpp|hxx|cmake|in|ps1|py|sh|yml|yaml))$') {
            continue
        }
        if (-not $known.Contains($relative)) {
            $path = Get-SafePath (Join-Path $Snapshot.root $relative)
            # Git still lists deleted tracked files; the metadata generator also
            # omits them. An existing eligible input must be in the snapshot.
            if (Test-Path -LiteralPath $path -PathType Leaf) {
                throw ('An eligible package source was not captured: ' + $relative)
            }
            continue
        }
        [void]$expected.Add($relative)
    }
    return @($expected | Sort-Object)
}

function Capture-PackageSourcePaths {
    param($Snapshot)
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $paths = @(& git -C $Snapshot.root -c core.quotepath=false ls-files --cached --others --exclude-standard -- @packageSourceRoots 2>$null)
        $inventoryExit = $LASTEXITCODE
    } finally { $ErrorActionPreference = $previousPreference }
    if ($inventoryExit -ne 0) { throw 'The package source path inventory is unavailable.' }
    return @(Get-PackageSourcePaths $Snapshot $paths)
}

function Invoke-CiCommand {
    param([string]$Name, [string]$Executable, [string[]]$Arguments, [string]$WorkingDirectory)
    $logPath = Join-Path $ownedEvidence ($Name + '.log')
    [void](Get-SafePath $logPath -Writing)
    $record = [ordered]@{ name = $Name; executable = $Executable; arguments = $Arguments
        working_directory = $WorkingDirectory; log = [IO.Path]::GetFileName($logPath)
        started_utc = [DateTime]::UtcNow.ToString('o'); finished_utc = ''; exit_code = $null }
    $steps.Add($record)
    $writer = [IO.StreamWriter]::new($logPath, $false, [Text.UTF8Encoding]::new($false))
    $previousPreference = $ErrorActionPreference
    $previousLocation = Get-Location
    [long]$logBytes = 0
    try {
        Set-Location -LiteralPath $WorkingDirectory
        $ErrorActionPreference = 'Continue'
        $global:LASTEXITCODE = $null
        & $Executable @Arguments 2>&1 | ForEach-Object {
            $text = [string]$_
            $logBytes += [Text.Encoding]::UTF8.GetByteCount($text) + 2
            if ($logBytes -gt $maximumLogBytes) { throw ('Command log exceeds 32 MiB: ' + $Name) }
            $writer.WriteLine($text)
            [Console]::Out.WriteLine($text)
        }
        $record.exit_code = $global:LASTEXITCODE
    } finally {
        $writer.Dispose()
        $record.finished_utc = [DateTime]::UtcNow.ToString('o')
        $ErrorActionPreference = $previousPreference
        Set-Location -LiteralPath $previousLocation.Path
    }
    if ($record.exit_code -isnot [int] -or $record.exit_code -ne 0) {
        throw ('CI command failed: ' + $Name + '; exit_code=' + $record.exit_code)
    }
    return $logPath
}

function Read-ZipText {
    param($Archive, [string]$Suffix)
    $matching = @($Archive.Entries | Where-Object { $_.FullName.EndsWith('/' + $Suffix, [StringComparison]::Ordinal) })
    if ($matching.Count -ne 1 -or $matching[0].Length -gt 2MB) { throw ('Package metadata is missing or ambiguous: ' + $Suffix) }
    $reader = [IO.StreamReader]::new($matching[0].Open(), [Text.Encoding]::UTF8)
    try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
}

function Check-PackageSources {
    param([string]$Package, $Snapshots, [string]$ExpectedVersion = '0.1.0')
    Assert-CiReleaseVersion $ExpectedVersion
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($Package)
    try {
        if ($archive.Entries.Count -gt 20000) { throw 'Package entry count exceeds 20000.' }
        $provenance = Read-ZipText $archive 'build-provenance.json' | ConvertFrom-Json
        if ($provenance.version -isnot [string] -or $provenance.version -cne $ExpectedVersion) {
            throw 'Package version differs from the requested release version.'
        }
        $components = @($provenance.source_components)
        if ($components.Count -ne 2 -or
            @($components | Where-Object { $_.name -ceq 'ui' }).Count -ne 1 -or
            @($components | Where-Object { $_.name -ceq 'core' }).Count -ne 1 -or
            $provenance.toolchain_layout -cne 'viewer' -or @($provenance.toolchain_executables).Count -ne 0) {
            throw 'Standalone CI package requires exactly UI/core source components and no CLI toolchain.'
        }
        if (@($archive.Entries | Where-Object {
            $_.FullName.Replace('\', '/') -match '(?i)(^|/)bin/solvers/.*\.dll$'
        }).Count -ne 0) {
            throw 'Standalone CI package must not bundle a physical provider DLL.'
        }
        foreach ($component in @('ui', 'core')) {
            $snapshot = $Snapshots[$component]
            $declared = @($provenance.source_components | Where-Object { $_.name -ceq $component })
            if ($declared.Count -ne 1 -or $declared[0].revision -cne $snapshot.git.revision -or
                $declared[0].dirty -ne $snapshot.git.dirty) { throw ('Package source identity differs from the checked worktree: ' + $component) }
            $manifestName = 'provenance/' + $component + '-source.sha256'
            $sourceManifest = Read-ZipText $archive $manifestName
            $manifestHash = [Security.Cryptography.SHA256]::Create()
            try { $digest = [BitConverter]::ToString($manifestHash.ComputeHash([Text.Encoding]::UTF8.GetBytes($sourceManifest))).Replace('-', '').ToLowerInvariant() }
            finally { $manifestHash.Dispose() }
            if ($declared[0].source_manifest -cne $manifestName -or $declared[0].source_manifest_sha256 -cne $digest) {
                throw ('Package source manifest binding differs: ' + $component)
            }
            $known = @{}
            foreach ($file in $snapshot.files) { $known[$file.path] = $file.sha256 }
            $count = 0
            $manifestPaths = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
            foreach ($line in $sourceManifest -split '\r?\n') {
                if (-not $line) { continue }
                if ($line -notmatch '^([0-9a-f]{64})  (.+)$' -or -not $known.ContainsKey($Matches[2]) -or
                    $known[$Matches[2]] -cne $Matches[1] -or -not $manifestPaths.Add($Matches[2])) {
                    throw ('Package source hashes differ from the checked worktree: ' + $component)
                }
                $count++
            }
            $expectedPaths = @($snapshot.package_source_paths)
            if (-not $count -or $count -ne $expectedPaths.Count -or
                @(Compare-Object $expectedPaths @($manifestPaths) -CaseSensitive).Count) {
                throw ('Package source manifest path set differs from the checked worktree: ' + $component)
            }
        }
    } finally { $archive.Dispose() }
}

try {
    if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) { throw 'Windows is required.' }
    Assert-CiReleaseVersion $ReleaseVersion
    $source = Get-SafePath $SourceDirectory
    $core = if ($CoreDirectory) { Get-SafePath $CoreDirectory } else { Get-SafePath (Join-Path (Split-Path -Parent $source) 'tsunami-core') }
    if (-not (Test-Path -LiteralPath $source -PathType Container) -or -not (Test-Path -LiteralPath $core -PathType Container)) {
        throw 'Both UI and paired core source directories must exist.'
    }
    $output = if ($EvidenceDirectory) { Get-SafePath $EvidenceDirectory -Writing } else {
        Get-SafePath (Join-Path $source ('out/ci-evidence/' + [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss') + '-' + [Guid]::NewGuid().ToString('N'))) -Writing
    }
    $allowedOutput = (Join-Path $source 'out').TrimEnd('\', '/') + '\'
    if (-not $output.StartsWith($allowedOutput, [StringComparison]::OrdinalIgnoreCase) -or (Test-Path -LiteralPath $output)) {
        throw 'Evidence must use a new directory below the UI out directory.'
    }
    $buildBase = Join-Path $source 'out/build'
    if ($output -ieq $buildBase -or $output.StartsWith($buildBase + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Evidence must remain outside the canonical build tree.'
    }
    [void](New-Item -ItemType Directory -Path $output)
    $ownedEvidence = $output
    $report.source_directory = $source
    $report.core_directory = $core
    $report.evidence_directory = $output
    $report.build_directory = Join-Path $source 'out/build/windows-msvc-x64'
    Write-Json (Join-Path $output 'owner.json') ([ordered]@{ format = 'nsktsh-windows-ci-evidence-v1'; nonce = [Guid]::NewGuid().ToString('N') })
    $before = [ordered]@{ ui = (Capture-Sources $source); core = (Capture-Sources $core) }
    $before.ui.git = Git-Identity $source $ExpectedUiRevision
    $before.core.git = Git-Identity $core $ExpectedCoreRevision
    if (-not $PreflightOnly) {
        foreach ($component in @('ui', 'core')) {
            $before[$component].package_source_paths = @(Capture-PackageSourcePaths $before[$component])
        }
    }
    Write-Json (Join-Path $output 'sources-before.json') $before
    $parser = Read-BoundedText (Join-Path $core 'include/DefaultParametersParser.h')
    if ($parser -notmatch '(?m)^\s*void\s+Read\s*\(\s*std::istream\s*&') {
        throw 'Paired core is missing DefaultParametersParser::Read(std::istream&). Current UI requires the reviewed core stream-parser change before configure.'
    }
    if ($PreflightOnly) {
        $report.status = 'PREFLIGHT_PASS'
        $exitCode = 0
    } else {
        if (-not $QtRoot) { throw 'Set QT_ROOT_DIR or pass -QtRoot for the Qt 6.11.0 MSVC x64 kit.' }
        $qt = Get-SafePath $QtRoot
        $cmake = (Get-Command cmake.exe -CommandType Application -ErrorAction Stop).Source
        $ctest = (Get-Command ctest.exe -CommandType Application -ErrorAction Stop).Source
        $env:QT_ROOT_DIR = $qt
        [void](Invoke-CiCommand 'qt-version' (Join-Path $qt 'bin/qmake.exe') @('-query', 'QT_VERSION') $source)
        if ((Read-BoundedText (Join-Path $output 'qt-version.log')).Trim() -cne '6.11.0') { throw 'The validation kit must be Qt 6.11.0.' }
        [void](Invoke-CiCommand 'configure' $cmake (Get-StandaloneConfigureArguments $core $ReleaseVersion) $source)
        Assert-ConfiguredReleaseVersion $report.build_directory $ReleaseVersion
        [void](Invoke-CiCommand 'build' $cmake @('--build', '--preset', 'windows-msvc-x64-release', '--clean-first', '--parallel', '1') $source)
        $registryLog = Invoke-CiCommand 'ctest-registry' $ctest @('--preset', 'windows-msvc-x64-release', '--show-only=json-v1') $source
        $registry = Read-BoundedText $registryLog | ConvertFrom-Json
        $names = @($registry.tests | ForEach-Object { [string]$_.name })
        if (-not $names.Count -or @($names | Sort-Object -Unique).Count -ne $names.Count -or
            $names -cnotcontains 'PortableReleaseRuntimeSmoke') { throw 'CTest registry is empty, ambiguous or lacks the required package runtime test.' }
        $report.registered_tests = $names.Count
        Write-Json (Join-Path $output 'ctest-registry.json') $registry
        $packageRoot = Join-Path $report.build_directory 'package-evidence'
        $previousPackages = @{}
        if (Test-Path -LiteralPath $packageRoot) {
            foreach ($entry in Get-ChildItem -LiteralPath $packageRoot -Directory) { $previousPackages[$entry.FullName] = $true }
        }
        $testStarted = $true
        $junit = Join-Path $output 'ui-ctest.xml'
        [void](Invoke-CiCommand 'ctest' $ctest @('--preset', 'windows-msvc-x64-release', '--no-tests=error',
            '--parallel', '1', '--output-on-failure', '--output-junit', $junit) $source)
        $xml = [xml](Read-BoundedText $junit 8MB)
        $testcases = @($xml.SelectNodes('//testcase'))
        $actualNames = @($testcases | ForEach-Object { [string]$_.name })
        if ($testcases.Count -ne $names.Count -or @($actualNames | Sort-Object -Unique).Count -ne $names.Count -or
            @(Compare-Object $names $actualNames -CaseSensitive).Count -or $xml.SelectNodes('//failure|//error|//skipped').Count -or
            @($testcases | Where-Object { $_.status -cne 'run' }).Count) {
            throw 'JUnit does not prove successful execution of every registered test.'
        }
        $report.executed_tests = $testcases.Count
        $newPackages = @(Get-ChildItem -LiteralPath $packageRoot -Directory | Where-Object { -not $previousPackages.ContainsKey($_.FullName) })
        if ($newPackages.Count -ne 1) { throw 'The test run did not produce exactly one fresh package evidence directory.' }
        $runtime = Read-BoundedText (Join-Path $newPackages[0].FullName 'runtime-test-evidence.json') | ConvertFrom-Json
        if ($runtime.status -cne 'pass' -or $runtime.expected_toolchain_layout -cne 'viewer') { throw 'Fresh package runtime evidence did not pass the viewer layout.' }
        $packageDestination = Join-Path $output 'package'
        [void](New-Item -ItemType Directory -Path $packageDestination)
        $packages = @()
        if (@($runtime.files).Count -gt 16) { throw 'Package evidence file count exceeds 16.' }
        foreach ($file in $runtime.files) {
            if ([IO.Path]::GetFileName([string]$file.path) -cne [string]$file.path) { throw 'Package evidence has an unsafe filename.' }
            $artifact = Join-Path $newPackages[0].FullName $file.path
            [void](Get-SafePath $artifact)
            $info = Get-Item -LiteralPath $artifact
            if ($info.Length -ne $file.size_bytes -or (Get-FileHash -LiteralPath $artifact -Algorithm SHA256).Hash -ine $file.sha256) { throw 'Fresh package evidence file hash or size differs.' }
            $destination = Join-Path $packageDestination $file.path
            if (Test-Path -LiteralPath $destination) { throw 'Package evidence filenames are duplicated.' }
            Copy-Item -LiteralPath $artifact -Destination $destination
            if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ine $file.sha256) { throw 'Copied package evidence hash differs.' }
            if ($file.path.EndsWith('.zip', [StringComparison]::OrdinalIgnoreCase)) { $packages += $destination }
        }
        if ($packages.Count -ne 1) { throw 'The fresh package record has no unique ZIP.' }
        Check-PackageSources $packages[0] $before $ReleaseVersion
        Copy-Item -LiteralPath (Join-Path $newPackages[0].FullName 'runtime-test-evidence.json') -Destination $packageDestination
        $report.package = [ordered]@{ path = 'package/' + [IO.Path]::GetFileName($packages[0]); sha256 = (Get-FileHash -LiteralPath $packages[0] -Algorithm SHA256).Hash.ToLowerInvariant() }
        $report.status = 'PASS'
        $exitCode = 0
    }
} catch {
    $report.error = $_.Exception.Message
    [Console]::Error.WriteLine($report.error)
} finally {
    if ($ownedEvidence) {
        try {
            if ($null -ne $before) {
                $after = [ordered]@{ ui = (Capture-Sources $report.source_directory); core = (Capture-Sources $report.core_directory) }
                $after.ui.git = Git-Identity $report.source_directory $ExpectedUiRevision
                $after.core.git = Git-Identity $report.core_directory $ExpectedCoreRevision
                if (-not $PreflightOnly) {
                    foreach ($component in @('ui', 'core')) {
                        $after[$component].package_source_paths = @(Capture-PackageSourcePaths $after[$component])
                    }
                }
                Write-Json (Join-Path $ownedEvidence 'sources-after.json') $after
                $report.sources_unchanged = ($before | ConvertTo-Json -Depth 10 -Compress) -ceq ($after | ConvertTo-Json -Depth 10 -Compress)
                if (-not $report.sources_unchanged) { throw 'Source files or Git identity changed during validation.' }
            }
            if ($testStarted) {
                foreach ($relative in @('test-reports', 'Testing/Temporary')) {
                    $directory = Join-Path $report.build_directory $relative
                    if (-not (Test-Path -LiteralPath $directory -PathType Container)) { continue }
                    $target = Join-Path $ownedEvidence ($relative.Replace('/', '-'))
                    [void](New-Item -ItemType Directory -Path $target)
                    foreach ($file in Get-ChildItem -LiteralPath $directory -File) {
                        [void](Get-SafePath $file.FullName)
                        if ($file.Length -gt $maximumLogBytes) { throw 'A test report exceeds 32 MiB.' }
                        Copy-Item -LiteralPath $file.FullName -Destination $target
                    }
                }
                if ($null -eq $report.package -and (Test-Path -LiteralPath $packageRoot -PathType Container)) {
                    $failedPackages = @(Get-ChildItem -LiteralPath $packageRoot -Directory | Where-Object { -not $previousPackages.ContainsKey($_.FullName) })
                    if ($failedPackages.Count -gt 8) { throw 'Too many package failure records.' }
                    foreach ($directory in $failedPackages) {
                        [void](Get-SafePath $directory.FullName)
                        $target = Join-Path $ownedEvidence ('failed-package-records/' + $directory.Name)
                        [void](New-Item -ItemType Directory -Path $target)
                        $files = @(Get-ChildItem -LiteralPath $directory.FullName -File)
                        if ($files.Count -gt 16) { throw 'Too many files in a package failure record.' }
                        foreach ($file in $files) {
                            [void](Get-SafePath $file.FullName)
                            if ($file.Length -gt 1GB) { throw 'A package failure record exceeds 1 GiB.' }
                            Copy-Item -LiteralPath $file.FullName -Destination $target
                        }
                    }
                }
            }
        } catch {
            $report.status = 'FAILED'
            $exitCode = 1
            $report.error += '; evidence/source verification failed: ' + $_.Exception.Message
        }
        $report.finished_utc = [DateTime]::UtcNow.ToString('o')
        Write-Json (Join-Path $ownedEvidence 'ci-summary.json') $report
    }
}

Write-Output ('WINDOWS_CI_SUMMARY status=' + $report.status + ' scope=' + $report.scope + ' evidence=' + $ownedEvidence)
exit $exitCode
