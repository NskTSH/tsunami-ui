#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$Driver,
    [string]$EvidenceDirectory
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot)).TrimEnd('\', '/')
if (-not $Driver) { $Driver = Join-Path $repo 'scripts/Invoke-WindowsCi.ps1' }
$driverPath = (Resolve-Path -LiteralPath $Driver).Path
$root = if ($EvidenceDirectory) { [IO.Path]::GetFullPath($EvidenceDirectory) } else {
    Join-Path $repo ('out/ci-driver-contracts/' + [Guid]::NewGuid().ToString('N'))
}
if (-not $root.StartsWith((Join-Path $repo 'out') + '\', [StringComparison]::OrdinalIgnoreCase) -or
    (Test-Path -LiteralPath $root)) { throw 'Contract evidence must use a new directory below the UI out directory.' }
$ancestor = $root
while ($ancestor) {
    if ((Test-Path -LiteralPath $ancestor) -and
        ((Get-Item -LiteralPath $ancestor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Contract evidence must not traverse links.'
    }
    $ancestor = [IO.Path]::GetDirectoryName($ancestor)
}
[void](New-Item -ItemType Directory -Path $root)
$fixtureUi = Join-Path $root 'ui'
$fixtureCore = Join-Path $root 'core'
[void](New-Item -ItemType Directory -Path (Join-Path $fixtureUi 'src'))
[void](New-Item -ItemType Directory -Path (Join-Path $fixtureCore 'include'))
[IO.File]::WriteAllText((Join-Path $fixtureUi 'CMakeLists.txt'), '# preflight fixture, never configured')
[IO.File]::WriteAllText((Join-Path $fixtureUi 'src/input.cpp'), '// first captured source')
[void][IO.Directory]::CreateDirectory((Join-Path $fixtureUi 'src/nested'))
[IO.File]::WriteAllText((Join-Path $fixtureUi 'src/z-last.cpp'), '// shallow file visited before nested file by BFS')
[IO.File]::WriteAllText((Join-Path $fixtureUi 'src/nested/a-first.cpp'), '// lexically precedes shallow z-last.cpp')
[IO.File]::WriteAllText((Join-Path $fixtureCore 'CMakeLists.txt'), '# paired core fixture, never configured')
$header = Join-Path $fixtureCore 'include/DefaultParametersParser.h'
[IO.File]::WriteAllText($header, 'void Read(const std::string& filename);')
$shell = Join-Path $env:SystemRoot 'System32/WindowsPowerShell/v1.0/powershell.exe'
$cases = [Collections.Generic.List[object]]::new()

function Require {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw $Message }
}

function Invoke-Preflight {
    param([string]$Name, [int]$ExpectedExit)
    $output = Join-Path $fixtureUi ('out/' + $Name)
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $transcript = @(& $shell -NoProfile -ExecutionPolicy Bypass -File $driverPath `
            -SourceDirectory $fixtureUi -CoreDirectory $fixtureCore -EvidenceDirectory $output -PreflightOnly 2>&1)
        $observedExit = $LASTEXITCODE
    } finally { $ErrorActionPreference = $previousPreference }
    [IO.File]::WriteAllText((Join-Path $root ($Name + '.log')), ($transcript -join [Environment]::NewLine))
    Require ($observedExit -eq $ExpectedExit) ('Unexpected exit code for ' + $Name + ': ' + $observedExit)
    $summary = Get-Content -LiteralPath (Join-Path $output 'ci-summary.json') -Raw | ConvertFrom-Json
    Require ($summary.scope -ceq 'PREFLIGHT_ONLY' -and $summary.status -cne 'PASS' -and
        @($summary.steps).Count -eq 0 -and $summary.executed_tests -eq 0 -and $null -eq $summary.package) 'Preflight was misrepresented as a full engineering run.'
    Require ($summary.installer_lifecycle.status -ceq 'NOT_EXECUTED' -and
        $summary.installer_lifecycle.reason.Contains('guarded disposable Windows VM') -and
        $summary.installer_lifecycle.reason.Contains('scripts/Invoke-InstallerTestVm.ps1')) 'Preflight claimed an executed MSI lifecycle or omitted the separate guarded VM requirement.'
    $cases.Add([ordered]@{ name = $Name; exit_code = $observedExit; reported_status = $summary.status
        installer_lifecycle_status = $summary.installer_lifecycle.status; passed = $true })
    return $summary
}

$missing = Invoke-Preflight 'missing-core-overload' 1
Require ($missing.error.Contains('Read(std::istream&)')) 'Missing paired core API did not get its specific diagnostic.'
[IO.File]::WriteAllText($header, "class DefaultParametersParser {`r`n    void Read(std::istream& source);`r`n};`r`n")
$valid = Invoke-Preflight 'valid-preflight' 0
Require ($valid.status -ceq 'PREFLIGHT_PASS' -and $valid.sources_unchanged) 'Valid preflight did not bind unchanged UI/core sources.'

$initialManifest = Get-Content -LiteralPath (Join-Path $fixtureUi 'out/valid-preflight/sources-before.json') -Raw | ConvertFrom-Json
$capturedPaths = @($initialManifest.ui.files | ForEach-Object { [string]$_.path })
Require ($capturedPaths -ccontains 'src/nested/a-first.cpp' -and $capturedPaths -ccontains 'src/z-last.cpp') 'Source-order fixture did not capture nested and shallow inputs.'
for ($index = 1; $index -lt $capturedPaths.Count; ++$index) {
    Require ([StringComparer]::Ordinal.Compare($capturedPaths[$index - 1], $capturedPaths[$index]) -lt 0) 'Source inventory is not strictly ordered by ordinal path.'
}
$cases.Add([ordered]@{ name = 'source-inventory-ordinal-order-across-directory-depth'; passed = $true })
[IO.File]::WriteAllText((Join-Path $fixtureUi 'src/input.cpp'), '// changed captured source')
[void](Invoke-Preflight 'changed-source' 0)
$changedManifest = Get-Content -LiteralPath (Join-Path $fixtureUi 'out/changed-source/sources-before.json') -Raw | ConvertFrom-Json
$initialHash = @($initialManifest.ui.files | Where-Object { $_.path -ceq 'src/input.cpp' })[0].sha256
$changedHash = @($changedManifest.ui.files | Where-Object { $_.path -ceq 'src/input.cpp' })[0].sha256
Require ($initialHash -cne $changedHash) 'Source capture did not observe a changed untracked build input.'

$occupiedSummary = Join-Path $fixtureUi 'out/valid-preflight/ci-summary.json'
$occupiedHash = (Get-FileHash -LiteralPath $occupiedSummary -Algorithm SHA256).Hash
$previousPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
try {
    $occupiedOutput = @(& $shell -NoProfile -ExecutionPolicy Bypass -File $driverPath `
        -SourceDirectory $fixtureUi -CoreDirectory $fixtureCore -EvidenceDirectory (Split-Path -Parent $occupiedSummary) -PreflightOnly 2>&1)
    $occupiedExit = $LASTEXITCODE
} finally { $ErrorActionPreference = $previousPreference }
Require ($occupiedExit -ne 0 -and (Get-FileHash -LiteralPath $occupiedSummary -Algorithm SHA256).Hash -ceq $occupiedHash) 'Driver changed pre-existing evidence.'
$cases.Add([ordered]@{ name = 'occupied-evidence-preserved'; passed = $true })

$junction = Join-Path $fixtureUi 'src/linked-core'
try {
    [void](New-Item -ItemType Junction -Path $junction -Value $fixtureCore)
    $linked = Invoke-Preflight 'linked-source' 1
    Require ($linked.error.Contains('links or junctions')) 'A linked source was not rejected.'
} finally {
    if (Test-Path -LiteralPath $junction) {
        $entry = Get-Item -LiteralPath $junction -Force
        Require (($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0 -and
            $entry.FullName.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) 'Junction ownership changed.'
        [IO.Directory]::Delete($junction)
    }
}
Require (Test-Path -LiteralPath $header -PathType Leaf) 'Junction cleanup changed its target.'

$oversized = Join-Path $fixtureUi 'src/oversized.cpp'
$stream = [IO.File]::Open($oversized, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
try { $stream.SetLength(16MB + 1) } finally { $stream.Dispose() }
try {
    $bounded = Invoke-Preflight 'oversized-source' 1
    Require ($bounded.error.Contains('16 MiB per file')) 'An oversized source was not refused before hashing.'
} finally { [IO.File]::Delete($oversized) }

# Import only these utility definitions. No orchestration, configure, build or
# CTest command from the driver executes in this contract fixture.
$tokens = $null
$parseErrors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile($driverPath, [ref]$tokens, [ref]$parseErrors)
Require (@($parseErrors).Count -eq 0) 'Driver contains PowerShell parse errors.'
$packageRootDefinitions = @($ast.FindAll({ param($node)
    $node -is [Management.Automation.Language.AssignmentStatementAst] -and
    $node.Left -is [Management.Automation.Language.VariableExpressionAst] -and
    $node.Left.VariablePath.UserPath -ceq 'packageSourceRoots'
}, $true))
Require ($packageRootDefinitions.Count -eq 1) 'Missing package source scope definition.'
. ([scriptblock]::Create($packageRootDefinitions[0].Extent.Text))
foreach ($name in @('Get-SafePath', 'Is-ExcludedComponent', 'Git-Identity',
        'Get-PackageSourcePaths', 'Read-ZipText', 'Check-PackageSources', 'Invoke-CiCommand',
        'Assert-CiReleaseVersion', 'Read-BoundedText', 'Assert-ConfiguredReleaseVersion', 'Get-StandaloneConfigureArguments')) {
    $definitions = @($ast.FindAll({ param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq $name }, $true))
    Require ($definitions.Count -eq 1) ('Missing utility definition: ' + $name)
    . ([scriptblock]::Create($definitions[0].Extent.Text))
}
$standaloneArguments = @(Get-StandaloneConfigureArguments $fixtureCore)
Require ($standaloneArguments -ccontains ('-DTSUNAMI_CORE_DIR:PATH=' + $fixtureCore) -and
    $standaloneArguments -ccontains '-DTSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE:BOOL=OFF' -and
    $standaloneArguments -ccontains '-DTSUNAMI_BUNDLE_COASTAL_STRUCTURES_REFERENCE:BOOL=OFF' -and
    @($standaloneArguments | Where-Object { $_ -cmatch '^-DTSUNAMI_(BUILD|BUNDLE)_COASTAL_STRUCTURES_REFERENCE:BOOL=' }).Count -eq 2) 'Standalone configure can inherit cached physical-provider flags.'
foreach ($tool in @('CPU', 'CONFIG', 'RUNNER', 'BACKEND')) {
    Require ($standaloneArguments -ccontains ('-DTSUNAMI_' + $tool + '_EXECUTABLE:FILEPATH=')) 'Standalone configure can inherit a cached CLI bundle.'
}
$cases.Add([ordered]@{ name = 'standalone-configure-overrides-cached-provider-and-cli'; passed = $true })
Require ($standaloneArguments -ccontains '-DTSUNAMI_UI_RELEASE_VERSION:STRING=0.1.0') 'Default CI configure can inherit a stale release version.'
$higherVersionArguments = @(Get-StandaloneConfigureArguments $fixtureCore '0.1.1')
Require ($higherVersionArguments -ccontains '-DTSUNAMI_UI_RELEASE_VERSION:STRING=0.1.1' -and
    @($higherVersionArguments | Where-Object { $_ -cmatch '^-DTSUNAMI_UI_RELEASE_VERSION:' }).Count -eq 1) 'Explicit product version was lost or duplicated in configure.'
Require ($valid.release_version -ceq '0.1.0') 'Preflight evidence did not bind the requested release version.'
$cases.Add([ordered]@{ name = 'explicit-default-and-higher-configure-release-version'; passed = $true })
foreach ($invalidVersion in @('01.1.0','0.1','0.1.0.1','0.1.0-beta','256.0.0','0.256.0','0.1.65536',"0.1.0`n",'0.1.0 ')) {
    $rejected = $false
    try { [void](Get-StandaloneConfigureArguments $fixtureCore $invalidVersion) } catch { $rejected = $_.Exception.Message.Contains('Release version') }
    Require $rejected 'Invalid release version reached native configure arguments.'
}
$cases.Add([ordered]@{ name = 'invalid-release-version-rejected-before-native-configure'; passed = $true })
$versionRoot = Join-Path $root 'configured-version'
[void][IO.Directory]::CreateDirectory($versionRoot)
$versionCache = Join-Path $versionRoot 'CMakeCache.txt'
$versionCpack = Join-Path $versionRoot 'CPackConfig.cmake'
function Set-VersionCacheFixture([string]$Type, [string]$Cached, [string]$Project, [string]$Package) {
    [IO.File]::WriteAllText($versionCache, "TSUNAMI_UI_RELEASE_VERSION:${Type}=$Cached`r`nCMAKE_PROJECT_VERSION:STATIC=$Project`r`n")
    [IO.File]::WriteAllText($versionCpack, ('set(CPACK_PACKAGE_VERSION "' + $Package + '")' + "`r`n"))
}
Set-VersionCacheFixture 'STRING' '0.1.1' '0.1.1' '0.1.1'
Assert-ConfiguredReleaseVersion $versionRoot '0.1.1'
foreach ($mutation in @(@('STRING','0.1.0','0.1.1','0.1.1'), @('PATH','0.1.1','0.1.1','0.1.1'), @('STRING','0.1.1','0.1.0','0.1.1'), @('STRING','0.1.1','0.1.1','0.1.0'))) {
    Set-VersionCacheFixture $mutation[0] $mutation[1] $mutation[2] $mutation[3]
    $rejected = $false
    try { Assert-ConfiguredReleaseVersion $versionRoot '0.1.1' } catch { $rejected = $_.Exception.Message.Contains('version') }
    Require $rejected 'Inconsistent cache, project or CPack release version was accepted.'
}
$cases.Add([ordered]@{ name = 'cache-project-cpack-release-version-binding'; passed = $true })
foreach ($name in @('secrets', '.env', '.env.test', 'sample.pfx', 'sample.key', 'sample.pem', 'out', 'build-old')) {
    Require (Is-ExcludedComponent $name -Directory) ('Sensitive/cache component is not excluded: ' + $name)
}
Require (-not (Is-ExcludedComponent 'BuildInput.cpp')) 'A build-related source filename was excluded.'
$denied = $false
try { [void](Get-SafePath 'W:/never-created-ci-evidence' -Writing) } catch { $denied = $true }
Require $denied 'Read-only W destination was not rejected before filesystem access.'
$cases.Add([ordered]@{ name = 'lexical-secret-and-readonly-policy'; passed = $true })

$maximumSourceFiles = 20000
$PreflightOnly = $true
$wrongRevision = $false
try { [void](Git-Identity $repo ('0' * 40)) }
catch { $wrongRevision = $_.Exception.Message.Contains('differs from the required revision') }
Require $wrongRevision 'Driver accepted a different source HEAD from the requested commit.'
$cases.Add([ordered]@{ name = 'expected-revision-mismatch'; passed = $true })

$ownedEvidence = Join-Path $root 'native-exit-codes'
[void](New-Item -ItemType Directory -Path $ownedEvidence)
$maximumLogBytes = 32MB
$steps = [Collections.Generic.List[object]]::new()
$failed = $false
try { [void](Invoke-CiCommand 'exit-7' $shell @('-NoLogo', '-NoProfile', '-NonInteractive', '-Command', 'exit 7') $root) }
catch { $failed = $_.Exception.Message.Contains('exit_code=7') }
Require ($failed -and $steps[0].exit_code -eq 7) 'A native failure was accepted or its exit code was lost.'
[void](Invoke-CiCommand 'exit-0' $shell @('-NoLogo', '-NoProfile', '-NonInteractive', '-Command', 'exit 0') $root)
Require ($steps[1].exit_code -eq 0) 'A native success was rejected or its exit code was lost.'
$cases.Add([ordered]@{ name = 'native-nonzero-exit-propagation'; passed = $true })

# Use real ZIP metadata and the production binding function. The negative cases
# deliberately recompute provenance's manifest SHA, so a self-consistent partial
# source manifest must fail because its path set is incomplete.
$bindingRoot = Join-Path $root 'package-source-binding'
[void][IO.Directory]::CreateDirectory($bindingRoot)
$snapshots = [ordered]@{}
foreach ($component in @('ui', 'core')) {
    $sourceRoot = Join-Path $bindingRoot $component
    [void][IO.Directory]::CreateDirectory($sourceRoot)
    $paths = if ($component -ceq 'ui') {
        @('CMakeLists.txt', 'src/main.cpp', 'third_party/vendor/include/dependency.h',
            'src/ignored.cpp', 'docs/example.cpp', 'docs/README.md', 'README.md')
    } else {
        @('CMakeLists.txt', 'include/DefaultParametersParser.h', 'README.md')
    }
    $files = @()
    foreach ($relative in $paths) {
        $path = Join-Path $sourceRoot $relative
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))
        [IO.File]::WriteAllText($path, ('package binding fixture ' + $relative), [Text.UTF8Encoding]::new($false))
        $files += [ordered]@{ path = $relative; sha256 = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() }
    }
    $snapshot = [ordered]@{ root = $sourceRoot; files = $files; git = @{ revision = ('a' * 40); dirty = $true } }
    $gitPaths = @($paths | Where-Object { $_ -cne 'src/ignored.cpp' })
    $snapshot.package_source_paths = @(Get-PackageSourcePaths $snapshot $gitPaths)
    $snapshots[$component] = $snapshot
}
Require ($snapshots.ui.package_source_paths.Count -eq 3 -and
    $snapshots.ui.package_source_paths -ccontains 'third_party/vendor/include/dependency.h' -and
    $snapshots.ui.package_source_paths -ccontains 'src/main.cpp' -and
    $snapshots.core.package_source_paths.Count -eq 2 -and
    $snapshots.core.package_source_paths -ccontains 'include/DefaultParametersParser.h') 'Expected package source scope lost eligible code or included documentation/ignored files.'

function Get-FixtureTextHash {
    param([string]$Text)
    $hasher = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($hasher.ComputeHash([Text.Encoding]::UTF8.GetBytes($Text))).Replace('-', '').ToLowerInvariant() }
    finally { $hasher.Dispose() }
}

function New-SourceBindingZip {
    param([string]$Name, [string]$OmittedComponent, [string]$OmittedPath,
        [string]$ExtraComponent = '', [switch]$WithProvider,
        [string]$Layout = 'viewer', [string]$Version = '0.1.0')
    $payload = Join-Path $bindingRoot ($Name + '/payload')
    [void][IO.Directory]::CreateDirectory((Join-Path $payload 'provenance'))
    $components = @()
    $changedHash = $false
    foreach ($component in @('ui', 'core')) {
        $snapshot = $snapshots[$component]
        $known = @{}
        foreach ($file in $snapshot.files) { $known[$file.path] = $file.sha256 }
        $fullManifest = (@($snapshot.package_source_paths | ForEach-Object { $known[$_] + '  ' + $_ }) -join "`n") + "`n"
        $paths = @($snapshot.package_source_paths | Where-Object { $component -cne $OmittedComponent -or $_ -cne $OmittedPath })
        $manifest = (@($paths | ForEach-Object { $known[$_] + '  ' + $_ }) -join "`n") + "`n"
        $manifestPath = 'provenance/' + $component + '-source.sha256'
        [IO.File]::WriteAllText((Join-Path $payload $manifestPath), $manifest, [Text.UTF8Encoding]::new($false))
        $manifestHash = Get-FixtureTextHash $manifest
        if ($component -ceq $OmittedComponent) { $changedHash = $manifestHash -cne (Get-FixtureTextHash $fullManifest) }
        $components += [ordered]@{ name = $component; revision = $snapshot.git.revision; dirty = $snapshot.git.dirty
            source_manifest = $manifestPath; source_manifest_sha256 = $manifestHash }
    }
    if ($ExtraComponent) { $components += [ordered]@{ name = $ExtraComponent } }
    if ($WithProvider) {
        $provider = Join-Path $payload 'bin/solvers/custom-provider.dll'
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($provider))
        [IO.File]::WriteAllText($provider, 'A source-binding fixture, never loaded.')
    }
    [IO.File]::WriteAllText((Join-Path $payload 'build-provenance.json'),
        (@{ version = $Version; source_components = $components; toolchain_layout = $Layout; toolchain_executables = @() } | ConvertTo-Json -Depth 8), [Text.UTF8Encoding]::new($false))
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = Join-Path $bindingRoot ($Name + '.zip')
    $archive = [IO.Compression.ZipFile]::Open($zip, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($file in Get-ChildItem -LiteralPath $payload -File -Recurse) {
            $relative = $file.FullName.Substring($payload.Length + 1).Replace('\', '/')
            $entry = $archive.CreateEntry('fixture/' + $relative)
            $input = [IO.File]::OpenRead($file.FullName)
            $output = $entry.Open()
            try { $input.CopyTo($output) } finally { $output.Dispose(); $input.Dispose() }
        }
    } finally { $archive.Dispose() }
    return [pscustomobject]@{ path = $zip; recomputed_manifest_hash_differs = $changedHash }
}

$complete = New-SourceBindingZip 'complete' '' ''
Check-PackageSources $complete.path $snapshots
$cases.Add([ordered]@{ name = 'complete-package-source-manifests'; passed = $true })
$higherVersion = New-SourceBindingZip 'higher-version' '' '' -Version '0.1.1'
Check-PackageSources $higherVersion.path $snapshots '0.1.1'
$rejected = $false
try { Check-PackageSources $higherVersion.path $snapshots '0.1.0' } catch { $rejected = $_.Exception.Message.Contains('Package version differs') }
Require $rejected 'A self-consistent package from another product version was accepted.'
$cases.Add([ordered]@{ name = 'package-release-version-binding'; passed = $true })
foreach ($defect in @('simulator-component', 'unknown-component', 'provider-dll', 'cli-layout')) {
    $extra = if ($defect -ceq 'simulator-component') { 'simulator' } elseif ($defect -ceq 'unknown-component') { 'unknown' } else { '' }
    $layout = if ($defect -ceq 'cli-layout') { 'consolidated-cpu' } else { 'viewer' }
    $unexpected = New-SourceBindingZip -Name $defect -ExtraComponent $extra -WithProvider:($defect -ceq 'provider-dll') -Layout $layout
    $rejected = $false
    try { Check-PackageSources $unexpected.path $snapshots }
    catch { $rejected = $_.Exception.Message.Contains('Standalone CI package') }
    Require $rejected ('Standalone CI accepted an out-of-profile package: ' + $defect)
    $cases.Add([ordered]@{ name = ($defect + '-rejected'); passed = $true })
}
foreach ($mutation in @(@('ui', 'src/main.cpp'), @('core', 'include/DefaultParametersParser.h'))) {
    $partial = New-SourceBindingZip ('missing-' + $mutation[0]) $mutation[0] $mutation[1]
    Require $partial.recomputed_manifest_hash_differs 'Mutation did not update the provenance manifest binding.'
    $rejected = $false
    try { Check-PackageSources $partial.path $snapshots }
    catch { $rejected = $_.Exception.Message.Contains('Package source manifest path set differs from the checked worktree: ' + $mutation[0]) }
    Require $rejected ('A self-consistent partial package source manifest was accepted: ' + $mutation[1])
    $cases.Add([ordered]@{ name = ('incomplete-' + $mutation[0] + '-source-manifest-rejected'); omitted_source = $mutation[1]; recomputed_manifest_hash = $true; passed = $true })
}

$result = [ordered]@{ schema_version = 1; scope = 'DRIVER_CONTRACT_ONLY'; status = 'CONTRACT_PASS'
    driver_sha256 = (Get-FileHash -LiteralPath $driverPath -Algorithm SHA256).Hash.ToLowerInvariant()
    powershell_version = $PSVersionTable.PSVersion.ToString(); cases = @($cases); native_steps = @($steps) }
[IO.File]::WriteAllText((Join-Path $root 'contract-summary.json'), ($result | ConvertTo-Json -Depth 10), [Text.UTF8Encoding]::new($false))
Write-Output ('WINDOWS_CI_DRIVER_CONTRACT status=PASS scope=DRIVER_CONTRACT_ONLY cases=' + $cases.Count + ' evidence=' + $root)
