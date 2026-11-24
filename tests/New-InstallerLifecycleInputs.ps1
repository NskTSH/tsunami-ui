#requires -Version 5.1
<#
.SYNOPSIS
Prepares same-version MSI lifecycle inputs from a verified old ZIP and the canonical build.
.DESCRIPTION
Creates a new bundle under this checkout's out directory. CPack builds packages;
Windows Installer COM opens only databases and privately owned transform copies.
The resulting contract-template.json needs guest identity and absolute guest paths
from the VM wrapper before admission. Failed preparations preserve their evidence.

CPack/WiX and Windows Installer references checked during implementation
https://cmake.org/cmake/help/latest/cpack_gen/wix.html
https://learn.microsoft.com/en-us/windows/win32/msi/database-generatetransform
https://learn.microsoft.com/en-us/windows/win32/msi/database-createtransformsummaryinfo
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$BuildDirectory,
    [Parameter(Mandatory = $true)][string]$PreviousVerifiedZipPath,
    [Parameter(Mandatory = $true)][ValidatePattern('^[0-9a-fA-F]{64}$')][string]$ExpectedSha256,
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [Parameter(Mandatory = $true)][string]$WixRoot,
    [Parameter(Mandatory = $true)][string]$WixExtensionsRoot
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
. (Join-Path $repository 'scripts/Test-WindowsInstallerLifecycle.ps1')

function Safe-InputPath {
    param([string]$Path, [switch]$Existing, [switch]$Directory)
    foreach ($part in $Path.Split([char[]]@('\','/'))) {
        Assert-LifecycleCondition ($part -notmatch '^(?i:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$)|(?i:\.p12)$|;' -and -not $part.Contains(']==]')) 'Unsafe CMake or device path.'
    }
    $safe = Assert-LifecyclePath $Path -Existing:$Existing -Directory:$Directory
    return $safe.TrimEnd('\','/')
}

function New-BundleFile {
    param([string]$Path, [string]$Text)
    $safe = Safe-InputPath $Path
    Assert-LifecycleCondition ($safe.StartsWith($bundle + '\', [StringComparison]::OrdinalIgnoreCase)) 'File escaped the new bundle.'
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes($Text)
    $stream = [IO.File]::Open($safe, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
    try { $stream.Write($bytes, 0, $bytes.Length) } finally { $stream.Dispose() }
}

function Invoke-PreparationProcess {
    param([string]$Executable, [string[]]$Arguments, [string]$Name)
    $quoted = @($Arguments | ForEach-Object {
        Assert-LifecycleCondition ($_ -notmatch '["\x00-\x1f]' -and -not $_.EndsWith('\')) 'Unsupported process argument.'
        '"' + $_ + '"'
    }) -join ' '
    $result = Invoke-LifecycleProcess $Executable $quoted $Name $bundle 900000
    Assert-LifecycleCondition ($result.exit_code -eq 0) "$Name exited $($result.exit_code). Inspect retained process logs."
}

function Open-PayloadArchive {
    param([IO.Stream]$Source)
    # Windows PowerShell 5.1 does not load this assembly when a child verifier
    # uses ZIP APIs. Load it in the process that constructs the archive.
    Add-Type -AssemblyName System.IO.Compression
    return [IO.Compression.ZipArchive]::new($Source, [IO.Compression.ZipArchiveMode]::Read, $true)
}

function New-BaselineAdmissionTools {
    param([object[]]$Entries, [string]$Top, [string]$AdmittedZipSha256)
    # This is authority to execute archive code, restricted to our retained R3
    # artifact. The caller has already hashed the locked whole ZIP and validated
    # every archive path, link flag, expanded size and duplicate before entry.
    Assert-LifecycleCondition ($AdmittedZipSha256 -ieq 'bd0e3f5c6024f72381c1fe0c8be7cf0dc876b9f3bc45037cd2f4b9f5bfb7ac16') 'Baseline archive code requires the pinned retained R3 ZIP.'
    $manifest = @($Entries | Where-Object { $_.entry.FullName -ceq ($Top + '/SHA256SUMS') -and -not $_.directory })
    Assert-LifecycleCondition ($manifest.Count -eq 1 -and $manifest[0].entry.Length -gt 0 -and $manifest[0].entry.Length -le 1MB) 'Baseline SHA256SUMS is missing or exceeds its bound.'
    $reader = [IO.StreamReader]::new($manifest[0].entry.Open(), [Text.UTF8Encoding]::new($false, $true))
    try {
        $hashes = @{}; $characters = 0
        while ($null -ne ($line = $reader.ReadLine())) {
            $characters += $line.Length + 1
            Assert-LifecycleCondition ($characters -le 1MB -and $line -match '^([a-fA-F0-9]{64})  (.+)$') 'Baseline SHA256SUMS has a malformed or oversized line.'
            $relative = $Matches[2]; $hash = $Matches[1].ToLowerInvariant()
            Assert-LifecycleCondition (-not $hashes.ContainsKey($relative)) 'Baseline SHA256SUMS has duplicate paths.'
            $hashes[$relative] = $hash
        }
    } finally { $reader.Dispose() }
    $tools = Safe-InputPath (Join-Path $bundle 'baseline-admission-tools')
    Assert-LifecycleCondition (-not (Test-Path -LiteralPath $tools)) 'Baseline admission tools directory must be new.'
    [void][IO.Directory]::CreateDirectory($tools)
    $record = [ordered]@{
        scope = 'retained-r3-pinned-zip-own-static-verifier-and-auditor'
        zip_sha256 = $AdmittedZipSha256.ToLowerInvariant()
    }
    foreach ($tool in @(@('verifier', 'Verify-PortableRelease.ps1'), @('auditor', 'Verify-AppLocalRuntime.ps1'))) {
        $relative = 'bin/tools/' + $tool[1]
        $source = @($Entries | Where-Object { $_.entry.FullName -ceq ($Top + '/' + $relative) -and -not $_.directory })
        Assert-LifecycleCondition ($hashes.ContainsKey($relative) -and $source.Count -eq 1 -and
            $source[0].entry.Length -gt 0 -and $source[0].entry.Length -le 1MB) 'Baseline admission tool is missing, unbound or oversized.'
        $target = Safe-InputPath (Join-Path $tools $tool[1])
        $input = $source[0].entry.Open()
        $output = [IO.File]::Open($target, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
        try {
            $buffer = [byte[]]::new(65536); $remaining = [long]$source[0].entry.Length
            while ($remaining -gt 0) {
                $read = $input.Read($buffer, 0, [int][Math]::Min($buffer.Length, $remaining))
                Assert-LifecycleCondition ($read -gt 0) 'Baseline admission tool is truncated.'
                $output.Write($buffer, 0, $read); $remaining -= $read
            }
            Assert-LifecycleCondition ($input.ReadByte() -eq -1) 'Baseline admission tool exceeds its admitted size.'
        } finally { $output.Dispose(); $input.Dispose() }
        Assert-LifecycleCondition ((Get-LifecycleHash $target) -ceq $hashes[$relative]) 'Baseline admission tool SHA-256 differs.'
        $record[$tool[0] + '_path'] = $target
        $record[$tool[0] + '_sha256'] = $hashes[$relative]
    }
    return $record
}

function Expand-VerifiedPayload {
    param([string]$Zip, [string]$Sha256, [string]$Name)
    $source = [IO.File]::Open((Safe-InputPath $Zip -Existing), [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    $archive = $null
    try {
        $hasher = [Security.Cryptography.SHA256]::Create()
        try { $actual = [BitConverter]::ToString($hasher.ComputeHash($source)).Replace('-','').ToLowerInvariant() } finally { $hasher.Dispose() }
        Assert-LifecycleCondition ($actual -eq $Sha256.ToLowerInvariant()) 'Pinned ZIP hash differs.'
        $source.Position = 0
        $archive = Open-PayloadArchive $source
        Assert-LifecycleCondition ($archive.Entries.Count -gt 0 -and $archive.Entries.Count -le 4096) 'ZIP entry count exceeds its bound.'
        $names = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
        $entries = @(); $total = [uint64]0; $top = $null
        $extract = Join-Path $bundle ($Name + '-payload')
        foreach ($entry in $archive.Entries) {
            $relative = $entry.FullName.Replace('\','/').TrimEnd('/')
            Assert-LifecycleCondition ($relative -ne '' -and -not $relative.StartsWith('/') -and -not $relative.Contains('//') -and $names.Add($relative)) 'Unsafe or duplicate ZIP entry.'
            $path = Safe-InputPath (Join-Path $extract $relative)
            Assert-LifecycleCondition ($path.StartsWith($extract + '\', [StringComparison]::OrdinalIgnoreCase)) 'ZIP entry escaped extraction.'
            Assert-LifecycleCondition ((($entry.ExternalAttributes -shr 16) -band 0xF000) -ne 0xA000 -and ($entry.ExternalAttributes -band 0x400) -eq 0) 'ZIP links are forbidden.'
            $part = $relative.Split('/')[0]
            if ($null -eq $top) { $top = $part }
            Assert-LifecycleCondition ($top -ceq $part) 'ZIP requires exactly one payload root.'
            Assert-LifecycleCondition ($entry.Length -le 1073741824) 'ZIP file exceeds 1 GiB.'
            $total += [uint64]$entry.Length
            Assert-LifecycleCondition ($total -le 4294967296) 'ZIP payload exceeds 4 GiB.'
            $entries += [pscustomobject]@{ entry = $entry; path = $path; directory = ($entry.Name.Length -eq 0) }
        }
        $selectedVerifier = $portableVerifier
        if ($Name -ceq 'baseline') {
            $admission = New-BaselineAdmissionTools $entries $top $actual
            $selectedVerifier = Assert-LifecycleInput @{ path = $admission.verifier_path; sha256 = $admission.verifier_sha256 }
            [void](Assert-LifecycleInput @{ path = $admission.auditor_path; sha256 = $admission.auditor_sha256 })
            New-BundleFile (Join-Path $bundle 'baseline-admission.json') ($admission | ConvertTo-Json -Depth 5)
        }
        Invoke-PreparationProcess $powerShell @('-NoProfile','-ExecutionPolicy','Bypass','-File',$selectedVerifier,
            '-PackagePath',$Zip,'-ExpectedSha256',$actual,'-SkipRuntimeSmoke','-EvidencePath',(Join-Path $bundle ($Name + '-verification.json'))) ($Name + '-verify')
        [void][IO.Directory]::CreateDirectory($extract)
        $buffer = [byte[]]::new(65536)
        foreach ($record in $entries) {
            if ($record.directory) { [void][IO.Directory]::CreateDirectory($record.path); continue }
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($record.path))
            $input = $record.entry.Open()
            $output = [IO.File]::Open($record.path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
            try {
                $remaining = [long]$record.entry.Length
                while ($remaining -gt 0) {
                    $read = $input.Read($buffer, 0, [int][Math]::Min($buffer.Length, $remaining))
                    Assert-LifecycleCondition ($read -gt 0) 'Extracted payload is truncated.'
                    $output.Write($buffer, 0, $read)
                    $remaining -= $read
                }
                Assert-LifecycleCondition ($input.ReadByte() -eq -1) 'Extracted payload exceeds its admitted size.'
            } finally { $output.Dispose(); $input.Dispose() }
        }
        return Safe-InputPath (Join-Path $extract $top) -Existing -Directory
    } finally { if ($null -ne $archive) { $archive.Dispose() }; $source.Dispose() }
}

function Invoke-MsiSql {
    param($Database, [string]$Sql)
    $view = $null
    try {
        $view = $Database.GetType().InvokeMember('OpenView', [Reflection.BindingFlags]::InvokeMethod, $null, $Database, @($Sql))
        [void]$view.GetType().InvokeMember('Execute', [Reflection.BindingFlags]::InvokeMethod, $null, $view, $null)
    } finally { if ($null -ne $view) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view) } }
}

function Assert-SameIdentity {
    param($Before, $After)
    foreach ($name in @('product_code','package_code','upgrade_code','version','name','allusers','language','template')) {
        Assert-LifecycleCondition ($Before.$name -ceq $After.$name) "Transform changed identity $name."
    }
}

function Write-MsiTransform {
    param($ModifiedDatabase, $OriginalDatabase, [string]$Path)
    $target = Safe-InputPath $Path
    Assert-LifecycleCondition ($target.StartsWith($bundle + '\', [StringComparison]::OrdinalIgnoreCase) -and -not (Test-Path -LiteralPath $target)) 'Transform output must be new and inside the bundle.'
    # The COM adapter marshals the database interface parameter. Reflection's
    # object[] arguments produce DISP_E_TYPEMISMATCH in Windows PowerShell 5.1.
    $generated = $ModifiedDatabase.GenerateTransform($OriginalDatabase, $target)
    Assert-LifecycleCondition ([bool]$generated) 'Failure transform contains no changes.'
    # Language, product, exact three-part version, and stable UpgradeCode.
    $ModifiedDatabase.CreateTransformSummaryInfo($OriginalDatabase, $target, [int]0, [int]2339)
}

function New-CpackConfig {
    param([string]$Name, [string]$Payload, [string]$Version)
    $path = Join-Path $bundle ($Name + '-cpack.cmake')
    $text = 'include([==[' + $cpackConfig.Replace('\','/') + ']==])' + "`n" +
        'set(CPACK_MONOLITHIC_INSTALL ON)' + "`n" +
        'set(CPACK_WIX_PRODUCT_GUID "' + [guid]::NewGuid().ToString('D').ToUpperInvariant() + '")' + "`n"
    if ($Name -eq 'baseline') {
        $parts = $Version.Split('.')
        $text += 'set(CPACK_INSTALL_CMAKE_PROJECTS "")' + "`n" +
            'set(CPACK_INSTALLED_DIRECTORIES [==[' + $Payload.Replace('\','/') + ';/' + ']==])' + "`n" +
            'set(CPACK_INSTALL_SCRIPTS "")' + "`n" +
            'set(CPACK_PACKAGE_FILE_NAME "NskTSH-TsunamiSimUI-baseline-' + $Version + '-Windows-AMD64")' + "`n" +
            'set(CPACK_PACKAGE_VERSION "' + $Version + '")' + "`n" +
            'set(CPACK_PACKAGE_VERSION_MAJOR "' + $parts[0] + '")' + "`n" +
            'set(CPACK_PACKAGE_VERSION_MINOR "' + $parts[1] + '")' + "`n" +
            'set(CPACK_PACKAGE_VERSION_PATCH "' + $parts[2] + '")' + "`n"
    }
    New-BundleFile $path $text
    return $path
}

$build = Safe-InputPath $BuildDirectory -Existing -Directory
$canonical = Safe-InputPath (Join-Path $repository 'out/build/windows-msvc-x64') -Existing -Directory
Assert-LifecycleCondition ($build -ieq $canonical) 'BuildDirectory must be the canonical Windows MSVC x64 tree.'
$previousZip = Safe-InputPath $PreviousVerifiedZipPath -Existing
$bundle = Safe-InputPath $OutputDirectory
$outRoot = Safe-InputPath (Join-Path $repository 'out') -Existing -Directory
Assert-LifecycleCondition ($bundle.StartsWith($outRoot + '\', [StringComparison]::OrdinalIgnoreCase) -and -not (Test-Path -LiteralPath $bundle)) 'OutputDirectory must be new and below repository/out.'
Assert-LifecyclePath ([IO.Path]::GetDirectoryName($bundle)) -Existing -Directory | Out-Null
$wix = Safe-InputPath $WixRoot -Existing -Directory
$extensions = Safe-InputPath $WixExtensionsRoot -Existing -Directory
Safe-InputPath (Join-Path $wix 'wix.exe') -Existing | Out-Null
Safe-InputPath (Join-Path $extensions '.wix/extensions/WixToolset.UI.wixext/4.0.4/wixext4/WixToolset.UI.wixext.dll') -Existing | Out-Null
$cpackConfig = Safe-InputPath (Join-Path $build 'CPackConfig.cmake') -Existing
$cache = Safe-InputPath (Join-Path $build 'CMakeCache.txt') -Existing
Assert-LifecycleCondition ((Get-Item -LiteralPath $cache).Length -le 16777216) 'CMakeCache exceeds 16 MiB.'
$cpackLine = @(Get-Content -LiteralPath $cache | Where-Object { $_ -match '^CMAKE_CPACK_COMMAND:INTERNAL=' })
Assert-LifecycleCondition ($cpackLine.Count -eq 1) 'Canonical CPack tool is not recorded.'
$cpack = Safe-InputPath $cpackLine[0].Substring($cpackLine[0].IndexOf('=') + 1) -Existing
$powerShell = Safe-InputPath (Join-Path $env:SystemRoot 'System32/WindowsPowerShell/v1.0/powershell.exe') -Existing
$portableVerifier = Safe-InputPath (Join-Path $repository 'scripts/Verify-PortableRelease.ps1') -Existing
$fixture = Safe-InputPath (Join-Path $build 'Release/TsunamiUiInstallerLifecycleFixture.exe') -Existing
[void](New-Item -ItemType Directory -Path $bundle)
$oldWix = $env:WIX; $oldExtensions = $env:WIX_EXTENSIONS; $oldTemp = $env:TEMP; $oldTmp = $env:TMP
$installer = $null; $original = $null; $modified = $null; $baselineDatabase = $null
try {
    $env:WIX = $wix; $env:WIX_EXTENSIONS = $extensions
    $temporary = Join-Path $bundle 'temporary'; [void][IO.Directory]::CreateDirectory($temporary)
    $env:TEMP = $temporary; $env:TMP = $temporary
    Invoke-PreparationProcess (Join-Path $wix 'wix.exe') @('--version') 'wix-version'
    Assert-LifecycleCondition ((Get-Content -LiteralPath (Join-Path $bundle 'wix-version-stdout.txt') -Raw).Trim() -match '^4\.0\.4(?:\+.*)?$') 'WiX 4.0.4 is required.'
    $previous = Expand-VerifiedPayload $previousZip $ExpectedSha256 'baseline'
    $oldInventory = Get-LifecycleTree $previous
    $baselineAdmission = Read-LifecycleJson (Join-Path $bundle 'baseline-admission.json')
    $oldMetadata = Read-LifecycleJson (Join-Path $previous 'build-provenance.json')
    Assert-LifecycleCondition ([string]$oldMetadata.version -ceq '0.1.0') 'The verified old package must retain its original 0.1.0 version.'
    $candidateConfig = New-CpackConfig 'candidate' '' ''
    Invoke-PreparationProcess $cpack @('--config',$candidateConfig,'-C','Release','-G','ZIP;WIX','-B',(Join-Path $bundle 'candidate')) 'candidate-cpack'
    $candidateDirectory = Safe-InputPath (Join-Path $bundle 'candidate') -Existing -Directory
    $candidateFiles = @(Get-ChildItem -LiteralPath $candidateDirectory -File -Filter '*.msi')
    $candidateZips = @(Get-ChildItem -LiteralPath $candidateDirectory -File -Filter '*.zip')
    Assert-LifecycleCondition ($candidateFiles.Count -eq 1 -and $candidateZips.Count -eq 1) 'CPack requires one candidate MSI and ZIP.'
    $candidate = Safe-InputPath $candidateFiles[0].FullName -Existing
    $candidatePayload = Expand-VerifiedPayload $candidateZips[0].FullName (Get-LifecycleHash $candidateZips[0].FullName) 'candidate'
    $baselineConfig = New-CpackConfig 'baseline' $previous ([string]$oldMetadata.version)
    Invoke-PreparationProcess $cpack @('--config',$baselineConfig,'-C','Release','-G','WIX','-B',(Join-Path $bundle 'baseline')) 'baseline-cpack'
    $baselineFiles = @(Get-ChildItem -LiteralPath (Safe-InputPath (Join-Path $bundle 'baseline') -Existing -Directory) -File -Filter '*.msi')
    Assert-LifecycleCondition ($baselineFiles.Count -eq 1) 'CPack requires one baseline MSI.'
    $baseline = Safe-InputPath $baselineFiles[0].FullName -Existing
    Assert-LifecycleTree $oldInventory (Get-LifecycleTree $previous)
    Assert-LifecycleCondition ((Get-LifecycleHash (Join-Path $previous 'bin/TsunamiSimUI.exe')) -ne (Get-LifecycleHash (Join-Path $candidatePayload 'bin/TsunamiSimUI.exe'))) 'Baseline and candidate executable witnesses must differ.'
    $inputHashes = @{ baseline = Get-LifecycleHash $baseline; candidate = Get-LifecycleHash $candidate }
    $installer = New-Object -ComObject WindowsInstaller.Installer
    $baselineDatabase = Open-LifecycleMsi $installer $baseline 0
    $original = Open-LifecycleMsi $installer $candidate 0
    $baselineIdentity = Get-LifecycleIdentityFromDatabase $baselineDatabase
    $candidateIdentity = Get-LifecycleIdentityFromDatabase $original
    Assert-LifecycleIdentityPair $baselineIdentity $candidateIdentity
    Assert-LifecycleCondition ($baselineIdentity.version -ceq [string]$oldMetadata.version) 'Baseline version differs from old package provenance.'
    Assert-LifecycleMsiPolicy $baselineDatabase; Assert-LifecycleMsiPolicy $original
    $private = Join-Path $bundle 'transform-source.msi'
    [IO.File]::Copy($candidate, $private, $false)
    $modified = Open-LifecycleMsi $installer $private 1
    $execute = @(Get-LifecycleMsiRows $modified 'SELECT `Sequence` FROM `InstallExecuteSequence` WHERE `Action`=''InstallExecute''' 1)
    if ($execute.Count -eq 0) { Invoke-MsiSql $modified 'INSERT INTO `InstallExecuteSequence` (`Action`,`Sequence`) VALUES (''InstallExecute'',6500)' }
    $sequences = @(Get-LifecycleMsiRows $modified 'SELECT `Action`,`Sequence` FROM `InstallExecuteSequence`' 2)
    Assert-LifecycleCondition (@($sequences | Where-Object { $_[0] -eq 'InstallExecute' -and $_[1] -eq '6500' }).Count -eq 1 -and @($sequences | Where-Object { $_[0] -eq 'InstallFinalize' -and $_[1] -eq '6600' }).Count -eq 1 -and @($sequences | Where-Object { $_[1] -eq '6520' }).Count -eq 0) 'Unexpected execute/finalize sequence.'
    if (@(Get-LifecycleMsiRows $modified 'SELECT `Name` FROM `_Tables` WHERE `Name`=''CustomAction''' 1).Count -eq 0) {
        Invoke-MsiSql $modified 'CREATE TABLE `CustomAction` (`Action` CHAR(72) NOT NULL, `Type` SHORT NOT NULL, `Source` CHAR(72), `Target` CHAR(0) LOCALIZABLE, `ExtendedType` LONG PRIMARY KEY `Action`)'
    }
    Invoke-MsiSql $modified 'INSERT INTO `CustomAction` (`Action`,`Type`,`Target`) VALUES (''NskTshLifecycleFailAfterExecute'',19,''TEST ONLY intentional rollback after InstallExecute'')'
    Invoke-MsiSql $modified 'INSERT INTO `InstallExecuteSequence` (`Action`,`Condition`,`Sequence`) VALUES (''NskTshLifecycleFailAfterExecute'',''NOT Installed AND WIX_UPGRADE_DETECTED'',6520)'
    [void]$modified.GetType().InvokeMember('Commit', [Reflection.BindingFlags]::InvokeMethod, $null, $modified, $null)
    Assert-SameIdentity $candidateIdentity (Get-LifecycleIdentityFromDatabase $modified)
    $transform = Join-Path $bundle 'failure-after-execute.mst'
    Write-MsiTransform $modified $original $transform
    Assert-LifecycleFailureTransform $installer $candidate $transform $bundle $candidateIdentity
    Assert-SameIdentity $candidateIdentity (Get-LifecycleIdentityFromDatabase $original)
    Assert-LifecycleCondition ((Get-LifecycleHash $baseline) -eq $inputHashes.baseline -and (Get-LifecycleHash $candidate) -eq $inputHashes.candidate) 'Input MSI bytes changed.'
    $tools = Join-Path $bundle 'fixture-tools'; [void][IO.Directory]::CreateDirectory($tools)
    foreach ($dll in @(Get-ChildItem -LiteralPath (Join-Path $candidatePayload 'bin') -File -Filter '*.dll')) {
        [IO.File]::Copy((Safe-InputPath $dll.FullName -Existing), (Join-Path $tools $dll.Name), $false)
    }
    [IO.File]::Copy($fixture, (Join-Path $tools 'TsunamiUiInstallerLifecycleFixture.exe'), $false)
    [IO.File]::Copy((Safe-InputPath (Join-Path $repository 'scripts/Verify-AppLocalRuntime.ps1') -Existing), (Join-Path $bundle 'Verify-AppLocalRuntime.ps1'), $false)
    $toolInventory = Get-LifecycleTree $tools
    $inputs = [ordered]@{}
    foreach ($record in @(@('baseline_msi',$baseline),@('candidate_msi',$candidate),@('failure_transform',$transform),@('runtime_auditor',(Join-Path $bundle 'Verify-AppLocalRuntime.ps1')))) {
        $inputs[$record[0]] = [ordered]@{ path = $record[1].Substring($bundle.Length + 1).Replace('\','/'); sha256 = Get-LifecycleHash $record[1] }
    }
    $contract = [ordered]@{ schema_version = 1; nonce = ''; expected_computer_name = ''; expected_vm_id = ''; expected_smbios_uuid = ''; working_root = 'C:/NskTshInstallerGate'; inputs = $inputs
        fixture_tools = [ordered]@{ directory = 'fixture-tools'; executable = 'TsunamiUiInstallerLifecycleFixture.exe'; files = @($toolInventory.Keys | Sort-Object | ForEach-Object { [ordered]@{ relative_path = $_; sha256 = $toolInventory[$_] } }) } }
    New-BundleFile (Join-Path $bundle 'contract-template.json') ($contract | ConvertTo-Json -Depth 12)
    $report = [ordered]@{ schema_version = 1; status = 'INPUTS_PREPARED'; captured_utc = [DateTime]::UtcNow.ToString('o'); previous_zip_sha256 = $ExpectedSha256.ToLowerInvariant(); baseline_admission = $baselineAdmission; baseline_identity = $baselineIdentity; candidate_identity = $candidateIdentity; original_msi_hashes = $inputHashes; failure_action = 'NskTshLifecycleFailAfterExecute'; failure_sequence = 6520; msi_inputs_unchanged = $true; baseline_payload_unchanged = $true; lifecycle_executed = $false }
    New-BundleFile (Join-Path $bundle 'preparation-evidence.json') ($report | ConvertTo-Json -Depth 8)
    Write-Output "INSTALLER_LIFECYCLE_INPUTS status=PREPARED version=$($oldMetadata.version) output=$bundle"
} catch {
    $failure = $_
    try {
        New-BundleFile (Join-Path $bundle 'preparation-failure.json') ([ordered]@{
            error = $failure.Exception.ToString(); stack = $failure.ScriptStackTrace
            position = $failure.InvocationInfo.PositionMessage
        } | ConvertTo-Json -Depth 5)
    } catch { [Console]::Error.WriteLine('Could not write preparation-failure.json: ' + $_.Exception.Message) }
    throw $failure
} finally {
    foreach ($database in @($modified,$original,$baselineDatabase,$installer)) {
        if ($null -ne $database) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($database) }
    }
    $env:WIX = $oldWix; $env:WIX_EXTENSIONS = $oldExtensions; $env:TEMP = $oldTemp; $env:TMP = $oldTmp
}
