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
    param([string]$Name, [scriptblock]$MutateBeforeZip,
        [ValidateSet('legacy-three-tool', 'consolidated-cpu', 'viewer')]
        [string]$Layout = 'legacy-three-tool', [int]$SchemaVersion = 2,
        [switch]$BundleStructures, [string[]]$OmitPayload = @(),
        [string[]]$AdditionalPayload = @())
    $caseRoot = Join-Path $testRoot $Name
    $top = Join-Path $caseRoot 'NskTSH-TsunamiSimUI-1.2.3-Windows-AMD64'
    [void](New-Item -ItemType Directory -Force -Path $top)
    $payload = @(
        'licenses/LICENSE',
        'licenses/NOTICE',
        'bin/TsunamiSimUI.exe',
        'bin/NskTshSolverHost.exe',
        'bin/tsunami-ui-package-inspect.exe',
        'bin/tools/Verify-AppLocalRuntime.ps1',
        'bin/tools/Verify-PortableRelease.ps1',
        'symbols/TsunamiSimUI.pdb',
        'symbols/NskTshSolverHost.pdb',
        'symbols/tsunami-ui-package-inspect.pdb'
    )
    $tools = if ($Layout -eq 'consolidated-cpu') {
        @('bin/simulator/tsunami-cpu.exe')
    } elseif ($Layout -eq 'legacy-three-tool') {
        @('bin/tools/tsunami-config.exe', 'bin/tools/tsunami-run.exe',
            'bin/simulator/MacCormackProduction.exe')
    } else {
        @()
    }
    $tools = @($tools)
    $components = if ($Layout -eq 'viewer' -and -not $BundleStructures) { @('ui', 'core') } else { @('ui', 'core', 'simulator') }
    $payload += $tools
    foreach ($tool in $tools) {
        $payload += 'symbols/' + [IO.Path]::GetFileNameWithoutExtension($tool) + '.pdb'
    }
    if ($SchemaVersion -eq 2) {
        $payload += @('bin/qt.conf', 'licenses/third-party/README.txt',
            'licenses/third-party/qt/qtbase-6.11.0.spdx',
            'docs/RELEASE_ACCEPTANCE.md', 'docs/UPDATE_POLICY.md',
            'provenance/ui-source.sha256', 'provenance/core-source.sha256')
        if ($Layout -ne 'viewer' -or $BundleStructures) { $payload += 'provenance/simulator-source.sha256' }
        if ($BundleStructures) {
            $payload += @('bin/solvers/NskTshCoastalStructuresReference.dll',
                'licenses/solvers/coastal-structures-reference/LICENSE',
                'licenses/solvers/coastal-structures-reference/NOTICE',
                'docs/solvers/coastal-structures-reference/README.md')
        }
        if ($Layout -eq 'viewer') {
            $payload += @('docs/SOLVER_PLUGIN_ARCHITECTURE.md',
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
    $runtimeDirectories = @('bin') + @($tools | ForEach-Object {
        [IO.Path]::GetDirectoryName($_).Replace('\', '/')
    } | Select-Object -Unique)
    foreach ($directory in $runtimeDirectories) {
        foreach ($runtime in $appLocalRuntimeNames) {
            $payload += "$directory/$runtime"
        }
    }
    $payload += @('bin/dxcompiler.dll', 'bin/dxil.dll')
    $payload = @($payload | Where-Object { $_ -cnotin $OmitPayload }) + $AdditionalPayload
    foreach ($relative in $payload) {
        $content = if ($relative -eq 'bin/qt.conf') { "[Paths]`nPrefix = ..`n" } else { "fixture:$relative`n" }
        Write-Utf8 -Path (Join-Path $top $relative) -Content $content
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
        schema_version = $SchemaVersion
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
    if ($SchemaVersion -eq 2) {
        $provenance.source_inventory_scope = 'package-time-code-and-build-inputs'
        $provenance.qt_version = '6.11.0'
        $provenance.toolchain_layout = $Layout
        $provenance.source_components = @($components | ForEach-Object {
            [ordered]@{ name = $_; revision = ('a' * 40); dirty = $true
                source_manifest = "provenance/$_-source.sha256"
                source_manifest_sha256 = Get-Sha256 (Join-Path $top "provenance/$_-source.sha256") }
        })
        $provenance.toolchain_executables = @($tools | ForEach-Object {
            [ordered]@{ path = $_; sha256 = Get-Sha256 (Join-Path $top $_) }
        })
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
    param([string]$Name, $Result, [int]$Expected, [string]$ExpectedText = '')
    $script:checks++
    if ($Result.exit_code -ne $Expected) {
        throw "$Name expected exit $Expected but got $($Result.exit_code): $($Result.output -join "`n")"
    }
    if (-not [string]::IsNullOrEmpty($ExpectedText)) {
        # PowerShell may wrap native stderr inside individual words.
        $actual = ($Result.output -join ' ') -replace '\s+', ''
        if (-not $actual.Contains(($ExpectedText -replace '\s+', ''))) {
            throw "$Name did not fail at the expected policy: $($Result.output -join "`n")"
        }
    }
}

function Import-SmokeVerifierFunctions {
    # Load only these exact trusted definitions. Dot-sourcing the complete
    # verifier would run package admission and its top-level cleanup trap.
    $tokens = $null
    $errors = $null
    $ast = [Management.Automation.Language.Parser]::ParseFile($resolvedVerifier, [ref]$tokens, [ref]$errors)
    if (@($errors).Count -ne 0) { throw 'Verifier must parse before testing its smoke functions.' }
    foreach ($name in @('Fail-Verification', 'Get-UiReleaseSmokeVersion', 'Invoke-ConsoleSmoke')) {
        $definitions = @($ast.FindAll({
            param($node)
            $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -ceq $name
        }, $true))
        if ($definitions.Count -ne 1) { throw "Expected exactly one trusted smoke function '$name'." }
        # Script scope keeps the imported implementation available to the tests
        # after this helper returns, without duplicating its parser logic.
        Set-Item -Path "Function:script:$name" -Value $definitions[0].Body.GetScriptBlock()
    }
}

function Assert-SmokeVersion {
    param([string]$Name, [AllowEmptyString()][string]$Output, [string]$ExpectedVersion,
        [bool]$Required, [AllowNull()]$ExpectedValue, [string]$ExpectedError = '')
    $script:checks++
    $actual = $null
    $errorMessage = ''
    try { $actual = Get-UiReleaseSmokeVersion -Output $Output -ExpectedAppVersion $ExpectedVersion -RequireUiVersion:$Required }
    catch { $errorMessage = $_.Exception.Message }
    if (-not [string]::IsNullOrEmpty($ExpectedError)) {
        if (-not $errorMessage.Contains($ExpectedError)) { throw "$Name expected '$ExpectedError', got '$errorMessage'." }
    } elseif (-not [string]::IsNullOrEmpty($errorMessage) -or
        ($null -eq $ExpectedValue -and $null -ne $actual) -or
        ($null -ne $ExpectedValue -and $actual -cne $ExpectedValue)) {
        throw "$Name expected version '$ExpectedValue', got '$actual', error '$errorMessage'."
    }
}

function Assert-ConsoleSmokeVersion {
    param([string]$Name, [string]$Executable, [string]$Mode, [string]$ExpectedVersion,
        [bool]$Required, [AllowNull()]$ExpectedValue, [string]$ExpectedError = '')
    $script:checks++
    $record = $null
    $errorMessage = ''
    try {
        $record = Invoke-ConsoleSmoke -Executable $Executable -Arguments @($Mode) `
            -Name 'tsunami-ui-release-smoke' -ExpectedMarker 'PORTABLE_UI_RELEASE_SMOKE status=PASS' `
            -ExpectedAppVersion $ExpectedVersion -RequireUiVersion:$Required
    } catch { $errorMessage = $_.Exception.Message }
    if (-not [string]::IsNullOrEmpty($ExpectedError)) {
        if (-not $errorMessage.Contains($ExpectedError)) { throw "$Name expected '$ExpectedError', got '$errorMessage'." }
        return
    }
    if (-not [string]::IsNullOrEmpty($errorMessage) -or $null -eq $record -or $record.exit_code -ne 0) {
        throw "$Name failed to admit the actual mock console: $errorMessage"
    }
    if (($null -eq $ExpectedValue -and $record.Contains('application_version')) -or
        ($null -ne $ExpectedValue -and (-not $record.Contains('application_version') -or
            $record.application_version -cne $ExpectedValue))) {
        throw "$Name did not retain exactly the admitted application version in runtime evidence."
    }
}

function Test-UiVersionAdmission {
    Import-SmokeVerifierFunctions
    $prefix = 'PORTABLE_UI_RELEASE_SMOKE status=PASS'
    $legacy = "$prefix toolchain_layout=viewer solver_required=false`n"
    foreach ($version in @('0.1.0', '0.1.1')) {
        $line = "$prefix app_version=$version toolchain_layout=viewer solver_required=false`n"
        Assert-SmokeVersion "pure required matching $version" $line $version $true $version
        Assert-SmokeVersion "pure optional present matching $version" $line $version $false $version
    }
    Assert-SmokeVersion 'pure CRLF line' "$prefix app_version=0.1.1`r`n" '0.1.1' $true '0.1.1'
    Assert-SmokeVersion 'pure legacy omission compatibility' $legacy '0.1.1' $false $null
    Assert-SmokeVersion 'pure required omission' $legacy '0.1.1' $true $null 'missing required app_version'
    Assert-SmokeVersion 'pure actual old version cannot prove new' "$prefix app_version=0.1.0`n" '0.1.1' $false $null 'differs from build provenance'
    Assert-SmokeVersion 'pure actual new version cannot prove old' "$prefix app_version=0.1.1`n" '0.1.0' $true $null 'differs from build provenance'
    Assert-SmokeVersion 'pure duplicated identical token' "$prefix app_version=0.1.1 app_version=0.1.1`n" '0.1.1' $false $null "duplicate 'app_version'"
    Assert-SmokeVersion 'pure duplicated differing token' "$prefix app_version=0.1.1 app_version=0.1.0`n" '0.1.1' $true $null "duplicate 'app_version'"
    Assert-SmokeVersion 'pure duplicated PASS line' "$prefix app_version=0.1.1`n$prefix app_version=0.1.1`n" '0.1.1' $true $null 'exactly one canonical PASS line'
    Assert-SmokeVersion 'pure version on injected line' "$legacy`napp_version=0.1.1`n" '0.1.1' $false $null 'must occur once on its unique PASS line'
    Assert-SmokeVersion 'pure version split across lines' "$prefix app_version=0.1.`n1`n" '0.1.1' $true $null 'differs from build provenance'
    Assert-SmokeVersion 'pure truncated version' "$prefix app_version=0.1`n" '0.1.1' $true $null 'differs from build provenance'
    Assert-SmokeVersion 'pure unterminated PASS line' "$prefix app_version=0.1.1" '0.1.1' $true $null 'bounded complete lines'
    Assert-SmokeVersion 'pure empty token' "$prefix app_version=`n" '0.1.1' $false $null 'exactly one canonical PASS line'
    Assert-SmokeVersion 'pure quoted token' "$prefix app_version=`"0.1.1`"`n" '0.1.1' $true $null 'exactly one canonical PASS line'
    Assert-SmokeVersion 'pure uppercase token' "$prefix APP_VERSION=0.1.1`n" '0.1.1' $false $null 'exactly one canonical PASS line'
    Assert-SmokeVersion 'pure PASS substring is insufficient' "prefix $prefix app_version=0.1.1`n" '0.1.1' $true $null 'exactly one canonical PASS line'
    Assert-SmokeVersion 'pure oversized line' ("$prefix app_version=" + ('1' * 8192) + "`n") '0.1.1' $false $null 'bounded complete lines'
    Assert-SmokeVersion 'pure excessive lines' ($legacy + ("note`n" * 128)) '0.1.1' $false $null 'bounded complete lines'
    Assert-SmokeVersion 'pure oversized output' ($legacy + ('x' * 65536)) '0.1.1' $false $null 'bounded text contract'
    Assert-SmokeVersion 'pure NUL token injection' ("$prefix app_version=0.1.1" + [char]0 + "`n") '0.1.1' $false $null 'bounded text contract'

    $mock = Join-Path $testRoot 'release-smoke-console-fixture.exe'
    Add-Type -OutputAssembly $mock -OutputType ConsoleApplication -TypeDefinition @'
using System;
public static class NskTshReleaseSmokeConsoleFixture
{
    public static int Main(string[] args)
    {
        const string marker = "PORTABLE_UI_RELEASE_SMOKE status=PASS";
        if (args.Length != 1) return 64;
        switch (args[0])
        {
            case "v010": Console.WriteLine(marker + " app_version=0.1.0 toolchain_layout=viewer solver_required=false"); break;
            case "v011": Console.WriteLine(marker + " app_version=0.1.1 toolchain_layout=viewer solver_required=false"); break;
            case "legacy": Console.WriteLine(marker + " toolchain_layout=viewer solver_required=false"); break;
            case "duplicate": Console.WriteLine(marker + " app_version=0.1.1 app_version=0.1.1"); break;
            case "duplicate-line": Console.WriteLine(marker + " app_version=0.1.1"); Console.WriteLine(marker + " app_version=0.1.1"); break;
            case "newline": Console.WriteLine(marker); Console.WriteLine("app_version=0.1.1"); break;
            case "truncated": Console.WriteLine(marker + " app_version=0.1"); break;
            case "unterminated": Console.Write(marker + " app_version=0.1.1"); break;
            case "host": Console.WriteLine("{\"format\":\"nsktsh-solver-host-info\",\"schema_version\":1,\"application_owned\":true,\"dll_loaded\":false,\"protocol\":\"json-lines-v1\"}"); break;
            case "workspace": Console.WriteLine("PORTABLE_UI_WORKSPACE_SMOKE status=PASS windows=2 layers=2"); break;
            case "exit-failure": Console.WriteLine(marker + " app_version=0.1.1"); return 3;
            default: return 64;
        }
        return 0;
    }
}
'@
    Assert-ConsoleSmokeVersion 'console matching old version' $mock 'v010' '0.1.0' $true '0.1.0'
    Assert-ConsoleSmokeVersion 'console matching current version' $mock 'v011' '0.1.1' $true '0.1.1'
    Assert-ConsoleSmokeVersion 'console optional token still records version' $mock 'v011' '0.1.1' $false '0.1.1'
    Assert-ConsoleSmokeVersion 'console old cannot prove current' $mock 'v010' '0.1.1' $false $null 'differs from build provenance'
    Assert-ConsoleSmokeVersion 'console current cannot prove old' $mock 'v011' '0.1.0' $true $null 'differs from build provenance'
    Assert-ConsoleSmokeVersion 'console legacy remains compatible' $mock 'legacy' '0.1.1' $false $null
    Assert-ConsoleSmokeVersion 'console required version missing' $mock 'legacy' '0.1.1' $true $null 'missing required app_version'
    Assert-ConsoleSmokeVersion 'console duplicate token' $mock 'duplicate' '0.1.1' $false $null "duplicate 'app_version'"
    Assert-ConsoleSmokeVersion 'console duplicate PASS lines' $mock 'duplicate-line' '0.1.1' $true $null 'exactly one canonical PASS line'
    Assert-ConsoleSmokeVersion 'console injected version line' $mock 'newline' '0.1.1' $false $null 'must occur once on its unique PASS line'
    Assert-ConsoleSmokeVersion 'console truncated token' $mock 'truncated' '0.1.1' $true $null 'differs from build provenance'
    Assert-ConsoleSmokeVersion 'console unterminated PASS line' $mock 'unterminated' '0.1.1' $true $null 'bounded complete lines'
    Assert-ConsoleSmokeVersion 'console exit failure remains fatal' $mock 'exit-failure' '0.1.1' $true $null 'runtime smoke exited 3'
    $hostRecord = Invoke-ConsoleSmoke -Executable $mock -Arguments @('host') -Name 'solver-host-protocol-info' -ValidateHostProtocol
    if ($hostRecord.protocol_info.dll_loaded -or $hostRecord.Contains('application_version')) {
        throw 'UI version admission changed the host protocol contract.'
    }
    $script:checks++
    $workspaceRecord = Invoke-ConsoleSmoke -Executable $mock -Arguments @('workspace') -Name 'tsunami-ui-workspace-smoke' `
        -ExpectedMarker 'PORTABLE_UI_WORKSPACE_SMOKE status=PASS'
    if ($workspaceRecord.Contains('application_version')) { throw 'UI version admission leaked into workspace smoke.' }
    $script:checks++
}

try {
    [void](New-Item -ItemType Directory -Path $testRoot)

    Test-UiVersionAdmission

    $valid = New-Fixture -Name 'valid' -MutateBeforeZip $null
    Assert-Exit 'valid fixture' (Invoke-Verifier $valid @()) 0
    Assert-Exit 'required runtime version cannot be skipped' (Invoke-Verifier $valid @('-RequireUiVersion')) 1 `
        'RequireUiVersion requires runtime smoke'
    $legacyV1 = New-Fixture -Name 'legacy-v1' -SchemaVersion 1
    Assert-Exit 'legacy schema compatibility' (Invoke-Verifier $legacyV1 @()) 0
    $consolidated = New-Fixture -Name 'consolidated' -Layout 'consolidated-cpu'
    Assert-Exit 'consolidated toolchain' (Invoke-Verifier $consolidated @()) 0
    $viewer = New-Fixture -Name 'viewer' -Layout 'viewer'
    $viewerEvidence = Join-Path $testRoot 'viewer-evidence.json'
    Assert-Exit 'standalone UI with public SDK and no solver' (Invoke-Verifier $viewer @('-EvidencePath', $viewerEvidence)) 0
    $viewerSignatures = @((Get-Content -LiteralPath $viewerEvidence -Raw | ConvertFrom-Json).signatures)
    $expectedViewerSignatures = @('bin/TsunamiSimUI.exe', 'bin/NskTshSolverHost.exe',
        'bin/tsunami-ui-package-inspect.exe')
    if ($viewerSignatures.Count -ne $expectedViewerSignatures.Count -or
        @($viewerSignatures | Where-Object { $_.path -cnotin $expectedViewerSignatures }).Count -ne 0 -or
        @($viewerSignatures | Where-Object { $_.path -ceq 'bin/NskTshSolverHost.exe' }).Count -ne 1) {
        throw 'The app-owned solver host must have exactly one Authenticode evidence entry in a UI-only package.'
    }
    $viewerMissingHost = New-Fixture -Name 'viewer-missing-host' -Layout 'viewer' `
        -OmitPayload @('bin/NskTshSolverHost.exe')
    Assert-Exit 'standalone UI requires the app-owned solver host' (Invoke-Verifier $viewerMissingHost @()) 1 `
        "required release file is missing: 'bin/NskTshSolverHost.exe'"
    $viewerWrongHost = New-Fixture -Name 'viewer-wrong-host-location' -Layout 'viewer' `
        -OmitPayload @('bin/NskTshSolverHost.exe') -AdditionalPayload @('bin/simulator/NskTshSolverHost.exe')
    Assert-Exit 'solver host must be adjacent to UI rather than a provider' (Invoke-Verifier $viewerWrongHost @()) 1 `
        "required release file is missing: 'bin/NskTshSolverHost.exe'"
    $viewerMissingHostSymbols = New-Fixture -Name 'viewer-missing-host-symbols' -Layout 'viewer' `
        -OmitPayload @('symbols/NskTshSolverHost.pdb')
    Assert-Exit 'solver host requires its named PDB in the exact payload' (Invoke-Verifier $viewerMissingHostSymbols @()) 1 `
        "matching PDB is missing for 'bin/NskTshSolverHost.exe'"
    $viewerWrongHelper = New-Fixture -Name 'viewer-undeclared-helper' -Layout 'viewer' `
        -AdditionalPayload @('bin/NskTshSolverHostFallback.exe')
    Assert-Exit 'checksummed unknown helper does not expand the executable whitelist' (Invoke-Verifier $viewerWrongHelper @()) 1 `
        'declared application and toolchain executables coverage mismatch'
    $viewerTamperedHost = New-Fixture -Name 'viewer-tampered-host' -Layout 'viewer' -MutateBeforeZip {
        param($top)
        Write-Utf8 (Join-Path $top 'bin/NskTshSolverHost.exe') 'replaced host'
    }
    Assert-Exit 'solver host is bound by exact payload checksum' (Invoke-Verifier $viewerTamperedHost @()) 1 `
        'payload SHA-256 mismatch'
    $viewerWithStructures = New-Fixture -Name 'viewer-reference-structures' -Layout 'viewer' -BundleStructures
    $bundleEvidence = Join-Path $testRoot 'reference-bundle-evidence.json'
    Assert-Exit 'reference DLL carries simulator source provenance and its own notices' (Invoke-Verifier $viewerWithStructures @('-EvidencePath', $bundleEvidence)) 0
    $bundleSignatures = (Get-Content -LiteralPath $bundleEvidence -Raw | ConvertFrom-Json).signatures
    if (@($bundleSignatures | Where-Object { $_.path -ceq 'bin/solvers/NskTshCoastalStructuresReference.dll' }).Count -ne 1) {
        throw 'The owned reference DLL must be included in Authenticode verification evidence.'
    }
    $viewerStructuresNoSource = New-Fixture -Name 'viewer-reference-no-source' -Layout 'viewer' -BundleStructures -MutateBeforeZip {
        param($top)
        $path = Join-Path $top 'build-provenance.json'
        $data = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
        $data.source_components = @($data.source_components | Where-Object { $_.name -ne 'simulator' })
        Write-Utf8 $path (($data | ConvertTo-Json -Depth 8) + "`n")
    }
    Assert-Exit 'bundled reference module requires simulator source provenance' (Invoke-Verifier $viewerStructuresNoSource @()) 1
    $viewerStructuresNoNotice = New-Fixture -Name 'viewer-reference-no-notice' -Layout 'viewer' -BundleStructures -MutateBeforeZip {
        param($top)
        Remove-Item -LiteralPath (Join-Path $top 'licenses/solvers/coastal-structures-reference/NOTICE')
    }
    Assert-Exit 'bundled reference module requires its own notice' (Invoke-Verifier $viewerStructuresNoNotice @()) 1
    $undeclaredCpu = New-Fixture -Name 'viewer-undeclared-cpu' -Layout 'viewer' -MutateBeforeZip {
        param($top)
        Write-Utf8 (Join-Path $top 'bin/simulator/tsunami-cpu.exe') 'undeclared solver'
    }
    Assert-Exit 'UI-only cannot hide a consolidated tool' (Invoke-Verifier $undeclaredCpu @()) 1
    $undeclaredLegacy = New-Fixture -Name 'viewer-undeclared-legacy' -Layout 'viewer' -MutateBeforeZip {
        param($top)
        Write-Utf8 (Join-Path $top 'bin/tools/tsunami-config.exe') 'undeclared partial legacy solver'
    }
    Assert-Exit 'UI-only cannot hide a partial legacy tool' (Invoke-Verifier $undeclaredLegacy @()) 1
    $viewerNoSdk = New-Fixture -Name 'viewer-missing-sdk' -Layout 'viewer' -MutateBeforeZip {
        param($top)
        Remove-Item -LiteralPath (Join-Path $top 'include/nsktsh-solver/nsktsh_solver_api.h')
    }
    Assert-Exit 'UI-only requires the public solver contract' (Invoke-Verifier $viewerNoSdk @()) 1
    $viewerNoLocalHeader = New-Fixture -Name 'viewer-missing-sdk-local-header' -Layout 'viewer' -MutateBeforeZip {
        param($top)
        Remove-Item -LiteralPath (Join-Path $top 'share/TsunamiSimUI/solver-sdk/include/nsktsh_solver_api.h')
    }
    Assert-Exit 'standalone SDK needs its own relative include' (Invoke-Verifier $viewerNoLocalHeader @()) 1
    $viewerNoV2Header = New-Fixture -Name 'viewer-missing-sdk-v2-header' -Layout 'viewer' -MutateBeforeZip {
        param($top)
        Remove-Item -LiteralPath (Join-Path $top 'share/TsunamiSimUI/solver-sdk/include/nsktsh_solver_api_v2.h')
    }
    Assert-Exit 'standalone SDK requires the typed v2 contract' (Invoke-Verifier $viewerNoV2Header @()) 1
    $viewerNoV3Header = New-Fixture -Name 'viewer-missing-sdk-v3-header' -Layout 'viewer' -MutateBeforeZip {
        param($top)
        Remove-Item -LiteralPath (Join-Path $top 'share/TsunamiSimUI/solver-sdk/include/nsktsh_solver_api_v3.h')
    }
    Assert-Exit 'standalone SDK requires the building v3 contract' (Invoke-Verifier $viewerNoV3Header @()) 1
    $viewerNoV3Source = New-Fixture -Name 'viewer-missing-sdk-v3-source' -Layout 'viewer' `
        -OmitPayload @('share/TsunamiSimUI/solver-sdk/examples/sdk_example_solver_v3.c')
    Assert-Exit 'standalone SDK requires every source used by its independent CMake project' (Invoke-Verifier $viewerNoV3Source @()) 1 `
        "required release file is missing: 'share/TsunamiSimUI/solver-sdk/examples/sdk_example_solver_v3.c'"
    $viewerNoQtConf = New-Fixture -Name 'viewer-missing-qt-conf' -Layout 'viewer' -MutateBeforeZip {
        param($top)
        Remove-Item -LiteralPath (Join-Path $top 'bin/qt.conf')
    }
    Assert-Exit 'standalone UI requires deployed Qt path configuration' (Invoke-Verifier $viewerNoQtConf @()) 1
    $viewerExternalQtConf = New-Fixture -Name 'viewer-external-qt-conf' -Layout 'viewer' -MutateBeforeZip {
        param($top)
        Write-Utf8 (Join-Path $top 'bin/qt.conf') "[Paths]`nPrefix = ..`nPlugins = C:/external/plugins`n"
    }
    $externalQtResult = Invoke-Verifier $viewerExternalQtConf @()
    Assert-Exit 'portable Qt cannot resolve plugins from another installation' $externalQtResult 1
    # Windows PowerShell may hard-wrap native stderr inside individual words.
    $externalQtMessage = ($externalQtResult.output -join ' ') -replace '\s+', ''
    if (-not $externalQtMessage.Contains('portableQtconfigurationcontainsduplicateorexternalpaths')) {
        throw "External Qt path fixture was not rejected by the Qt path policy: $externalQtMessage"
    }
    $viewerWrongSources = New-Fixture -Name 'viewer-wrong-sources' -Layout 'viewer' -MutateBeforeZip {
        param($top)
        $path = Join-Path $top 'build-provenance.json'
        $data = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
        $data.source_components = @($data.source_components | Where-Object { $_.name -ne 'core' })
        Write-Utf8 $path ($data | ConvertTo-Json -Depth 8)
    }
    Assert-Exit 'UI-only still requires core source identity' (Invoke-Verifier $viewerWrongSources @()) 1
    $missingCpu = New-Fixture -Name 'missing-cpu' -Layout 'consolidated-cpu' -MutateBeforeZip {
        param($top)
        Remove-Item -LiteralPath (Join-Path $top 'bin/simulator/tsunami-cpu.exe')
    }
    Assert-Exit 'missing consolidated executable' (Invoke-Verifier $missingCpu @()) 1
    $mixed = New-Fixture -Name 'mixed' -Layout 'consolidated-cpu' -MutateBeforeZip {
        param($top)
        Write-Utf8 (Join-Path $top 'bin/tools/tsunami-run.exe') 'unexpected legacy tool'
    }
    Assert-Exit 'mixed toolchain rejected' (Invoke-Verifier $mixed @()) 1
    $wrongIdentity = New-Fixture -Name 'wrong-identity' -Layout 'consolidated-cpu' -MutateBeforeZip {
        param($top)
        $path = Join-Path $top 'build-provenance.json'
        $data = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
        $data.toolchain_executables[0].sha256 = '0' * 64
        Write-Utf8 $path ($data | ConvertTo-Json -Depth 8)
    }
    Assert-Exit 'tool identity hash rejected' (Invoke-Verifier $wrongIdentity @()) 1
    $missingComponent = New-Fixture -Name 'missing-source-component' -MutateBeforeZip {
        param($top)
        $path = Join-Path $top 'build-provenance.json'
        $data = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
        $data.source_components = @($data.source_components | Where-Object { $_.name -ne 'simulator' })
        Write-Utf8 $path ($data | ConvertTo-Json -Depth 8)
    }
    Assert-Exit 'missing source identity rejected' (Invoke-Verifier $missingComponent @()) 1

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
