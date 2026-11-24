#requires -Version 5.1
[CmdletBinding()]
param([string]$Builder, [string]$CMake)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if ([string]::IsNullOrWhiteSpace($Builder)) { $Builder = Join-Path $PSScriptRoot 'New-InstallerLifecycleInputs.ps1' }
$Builder = [IO.Path]::GetFullPath($Builder)
if ([string]::IsNullOrWhiteSpace($CMake)) { $CMake = (Get-Command cmake -CommandType Application).Source }
. (Join-Path $repository 'scripts/Test-WindowsInstallerLifecycle.ps1')
$tokens = $null; $errors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile([IO.Path]::GetFullPath($Builder), [ref]$tokens, [ref]$errors)
Assert-LifecycleCondition ($errors.Count -eq 0) 'Input builder does not parse.'
# Import function definitions only. The packaging entry point never executes.
foreach ($definition in @($ast.FindAll({ param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] }, $false))) {
    . ([scriptblock]::Create($definition.Extent.Text))
}
$checks = 0
function Assert-Refused {
    param([scriptblock]$Action)
    $failed = $false
    try { & $Action | Out-Null } catch { $failed = $true }
    Assert-LifecycleCondition $failed 'Unsafe input was accepted.'
    $script:checks += 1
}

foreach ($path in @('W:/uncreated','w:\uncreated','relative/path','\\server\share\input',
        'C:/never-created/secrets/input','C:/never-created/.env.local','C:/never-created/input.pem',
        'C:/never-created/input.p12','C:/never-created/CON','C:/never-created/name.',
        'C:/never-created/a;b','C:/never-created/name]==]')) {
    Assert-Refused { Safe-InputPath $path }
}
$bundle = Safe-InputPath (Join-Path $repository ('out/installer-input-contract-' + [guid]::NewGuid().ToString('N')))
Assert-LifecycleCondition (-not (Test-Path -LiteralPath $bundle)) 'Test directory already exists.'
[void](New-Item -ItemType Directory -Path $bundle)
$target = Join-Path $bundle 'retained.txt'
New-BundleFile $target 'original bytes'
Assert-Refused { New-BundleFile $target 'overwritten' }
Assert-LifecycleCondition ([IO.File]::ReadAllText($target) -ceq 'original bytes') 'Existing output was replaced.'
$checks += 1
Assert-Refused { New-BundleFile (Join-Path $repository 'uncreated-input-builder-test.txt') 'escape' }
$cpackConfig = Join-Path $bundle 'fixture-cpack.cmake'
New-BundleFile $cpackConfig @'
set(CPACK_PACKAGE_VERSION "0.1.0")
set(CPACK_INSTALL_CMAKE_PROJECTS "original-cmake-project")
set(CPACK_PACKAGE_FILE_NAME "original-candidate-name")
'@
$payload = Join-Path $bundle 'original-payload'
$baseline = New-CpackConfig 'baseline' $payload '0.1.0'
$candidate = New-CpackConfig 'candidate' '' ''
$nativeBaseline = $baseline.Replace('\','/')
$nativeCandidate = $candidate.Replace('\','/')
$nativePayload = $payload.Replace('\','/')
$script = 'include([==[' + $nativeBaseline + ']==])' + "`n" +
    'if(NOT CPACK_PACKAGE_VERSION STREQUAL "0.1.0" OR NOT CPACK_INSTALL_CMAKE_PROJECTS STREQUAL "" OR NOT CPACK_INSTALLED_DIRECTORIES STREQUAL "' + $nativePayload + ';/")' + "`n" +
    'message(FATAL_ERROR "Baseline must keep genuine payload and original version")' + "`nendif()`n" +
    'set(_baseline_guid "${CPACK_WIX_PRODUCT_GUID}")' + "`n" +
    'include([==[' + $nativeCandidate + ']==])' + "`n" + @'
if(NOT CPACK_PACKAGE_VERSION STREQUAL "0.1.0" OR NOT CPACK_INSTALL_CMAKE_PROJECTS STREQUAL "original-cmake-project" OR NOT CPACK_PACKAGE_FILE_NAME STREQUAL "original-candidate-name")
  message(FATAL_ERROR "Candidate settings changed")
endif()
if(CPACK_WIX_PRODUCT_GUID STREQUAL _baseline_guid OR NOT CPACK_MONOLITHIC_INSTALL)
  message(FATAL_ERROR "Distinct product identity and monolithic packaging are required")
endif()
message(STATUS "INSTALLER_INPUT_CMAKE_CONTRACT status=PASS")
'@
$checkPath = Join-Path $bundle 'check-cpack-contract.cmake'
New-BundleFile $checkPath $script
Invoke-PreparationProcess (Safe-InputPath $CMake -Existing) @('-P',$checkPath) 'cmake-contract'
$checks += 1
$zipPath = Join-Path $bundle 'fresh-process.zip'
# One stored entry, payload/witness.txt. Creating the bytes requires no ZIP
# assembly in this process or in the separate Windows PowerShell process.
$zipBytes = [Convert]::FromBase64String('UEsDBBQAAAAAAFWPZV30f9zVGQAAABkAAAATAAAAcGF5bG9hZC93aXRuZXNzLnR4dGZyZXNoLXByb2Nlc3MtemlwLXdpdG5lc3NQSwECFAAUAAAAAABVj2Vd9H/c1RkAAAAZAAAAEwAAAAAAAAAAAAAAAAAAAAAAcGF5bG9hZC93aXRuZXNzLnR4dFBLBQYAAAAAAQABAEEAAABKAAAAAAA=')
$zipOutput = [IO.File]::Open($zipPath, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
try { $zipOutput.Write($zipBytes, 0, $zipBytes.Length) } finally { $zipOutput.Dispose() }
$childPath = Join-Path $bundle 'fresh-zip-process.ps1'
New-BundleFile $childPath @'
param([string]$Builder, [string]$ZipPath)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSVersion.Major -ne 5 -or $PSVersionTable.PSVersion.Minor -ne 1) { throw 'Expected a fresh Windows PowerShell 5.1 process.' }
$loadedBefore = @([AppDomain]::CurrentDomain.GetAssemblies() | Where-Object { $_.GetName().Name -eq 'System.IO.Compression' }).Count -gt 0
$tokens = $null; $errors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile($Builder, [ref]$tokens, [ref]$errors)
if ($errors.Count -ne 0) { throw 'Builder parse failed.' }
$helper = @($ast.FindAll({ param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Open-PayloadArchive' }, $false))
if ($helper.Count -ne 1) { throw 'Production ZIP opener is missing.' }
. ([scriptblock]::Create($helper[0].Extent.Text))
$source = [IO.File]::Open($ZipPath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
$archive = $null; $reader = $null
try {
    $archive = Open-PayloadArchive $source
    if ($archive.Entries.Count -ne 1 -or $archive.Entries[0].FullName -cne 'payload/witness.txt') { throw 'ZIP entry differs.' }
    $reader = [IO.StreamReader]::new($archive.Entries[0].Open())
    if ($reader.ReadToEnd() -cne 'fresh-process-zip-witness') { throw 'ZIP content differs.' }
} finally {
    if ($null -ne $reader) { $reader.Dispose() }
    if ($null -ne $archive) { $archive.Dispose() }
    $source.Dispose()
}
Write-Output "INSTALLER_INPUT_ZIP_FRESH_PS51 status=PASS assembly_loaded_before=$loadedBefore"
'@
$windowsPowerShell = Safe-InputPath (Join-Path $env:SystemRoot 'System32/WindowsPowerShell/v1.0/powershell.exe') -Existing
Invoke-PreparationProcess $windowsPowerShell @('-NoProfile','-ExecutionPolicy','Bypass','-File',$childPath,'-Builder',$Builder,'-ZipPath',$zipPath) 'fresh-zip-ps51'
Assert-LifecycleCondition ((Get-Content -LiteralPath (Join-Path $bundle 'fresh-zip-ps51-stdout.txt') -Raw).Contains('INSTALLER_INPUT_ZIP_FRESH_PS51 status=PASS')) 'Fresh-process ZIP witness is missing.'
$checks += 1

# Admission copies, but never executes, these deliberately throwing archive
# scripts. Whole-ZIP pin/path validation is the caller's precondition; this unit
# exercises the additional exact-file/hash gate before any archive code runs.
$admissionTestRoot = $bundle
Add-Type -AssemblyName System.IO.Compression
function Invoke-AdmissionFixture {
    param([string]$Name, [string]$Defect = '')
    $archivePath = Join-Path $admissionTestRoot ('admission-' + $Name + '.zip')
    $content = [ordered]@{
        'bin/tools/Verify-PortableRelease.ps1' = "throw 'Archive fixture must never execute.'"
        'bin/tools/Verify-AppLocalRuntime.ps1' = "throw 'Auditor fixture must never execute.'"
    }
    $manifestLines = @()
    foreach ($relative in $content.Keys) {
        $algorithm = [Security.Cryptography.SHA256]::Create()
        try { $hash = [BitConverter]::ToString($algorithm.ComputeHash([Text.Encoding]::UTF8.GetBytes($content[$relative]))).Replace('-','').ToLowerInvariant() }
        finally { $algorithm.Dispose() }
        if ($Defect -ceq 'missing-hash' -and $relative.EndsWith('Verify-AppLocalRuntime.ps1')) { continue }
        $manifestLines += $hash + '  ' + $relative
    }
    if ($Defect -ceq 'duplicate-hash') { $manifestLines += $manifestLines[0] }
    if ($Defect -ceq 'changed-verifier') { $content['bin/tools/Verify-PortableRelease.ps1'] += '# changed' }
    if ($Defect -ceq 'changed-auditor') { $content['bin/tools/Verify-AppLocalRuntime.ps1'] += '# changed' }
    if ($Defect -ceq 'missing-verifier') { $content.Remove('bin/tools/Verify-PortableRelease.ps1') }
    if ($Defect -ceq 'missing-auditor') { $content.Remove('bin/tools/Verify-AppLocalRuntime.ps1') }
    $output = [IO.File]::Open($archivePath, [IO.FileMode]::CreateNew, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
    $archive = [IO.Compression.ZipArchive]::new($output, [IO.Compression.ZipArchiveMode]::Create, $true)
    try {
        $items = [ordered]@{ 'SHA256SUMS' = ($manifestLines -join "`n") + "`n" }
        foreach ($relative in $content.Keys) { $items[$relative] = $content[$relative] }
        foreach ($relative in $items.Keys) {
            $entry = $archive.CreateEntry('payload/' + $relative)
            $writer = [IO.StreamWriter]::new($entry.Open(), [Text.UTF8Encoding]::new($false))
            try { $writer.Write($items[$relative]) } finally { $writer.Dispose() }
        }
    } finally { $archive.Dispose(); $output.Dispose() }
    $input = [IO.File]::OpenRead($archivePath); $archive = Open-PayloadArchive $input
    try {
        $bundle = Safe-InputPath (Join-Path $admissionTestRoot ('admission-output-' + $Name))
        [void][IO.Directory]::CreateDirectory($bundle)
        $records = @($archive.Entries | ForEach-Object { [pscustomobject]@{entry = $_; directory = $false} })
        $pin = if ($Defect -ceq 'wrong-pin') { '0' * 64 } else { 'bd0e3f5c6024f72381c1fe0c8be7cf0dc876b9f3bc45037cd2f4b9f5bfb7ac16' }
        return New-BaselineAdmissionTools $records 'payload' $pin
    } finally { $archive.Dispose(); $input.Dispose() }
}
$admittedTools = Invoke-AdmissionFixture 'valid'
Assert-LifecycleCondition ($admittedTools.scope -ceq 'retained-r3-pinned-zip-own-static-verifier-and-auditor' -and
    (Get-LifecycleHash $admittedTools.verifier_path) -ceq $admittedTools.verifier_sha256 -and
    (Get-LifecycleHash $admittedTools.auditor_path) -ceq $admittedTools.auditor_sha256) 'Baseline tools lost their exact payload binding.'
$checks += 1
foreach ($defect in @('wrong-pin','missing-verifier','missing-auditor','missing-hash',
        'duplicate-hash','changed-verifier','changed-auditor')) {
    Assert-Refused { Invoke-AdmissionFixture $defect $defect }
}
[IO.File]::WriteAllText($admittedTools.verifier_path, '# Changed immediately before execution.', [Text.UTF8Encoding]::new($false))
Assert-Refused { Assert-LifecycleInput @{path = $admittedTools.verifier_path; sha256 = $admittedTools.verifier_sha256} }

$databasePath = Join-Path $bundle 'com-original.msi'
$modifiedPath = Join-Path $bundle 'com-modified.msi'
$appliedPath = Join-Path $bundle 'com-applied.msi'
$transformPath = Join-Path $bundle 'com-regression.mst'
$installer = $null; $originalDatabase = $null; $modifiedDatabase = $null; $appliedDatabase = $null; $summary = $null
try {
    # A tiny MSI database exercises the production COM interface marshalling.
    # Only these new database files are opened writable.
    $installer = New-Object -ComObject WindowsInstaller.Installer
    $originalDatabase = Open-LifecycleMsi $installer $databasePath 3
    Invoke-MsiSql $originalDatabase 'CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) LOCALIZABLE PRIMARY KEY `Property`)'
    $properties = [ordered]@{
        ProductCode = '{' + [guid]::NewGuid().ToString('D') + '}'
        UpgradeCode = '{DDF9FBB6-7C39-4FCF-B6D4-FD13CF2184C6}'
        ProductVersion = '0.1.0'; ProductName = 'NskTSH-TsunamiSimUI'; ALLUSERS = '1'; ProductLanguage = '1033'; Witness = 'before'
    }
    foreach ($property in $properties.Keys) {
        Invoke-MsiSql $originalDatabase ('INSERT INTO `Property` (`Property`,`Value`) VALUES (''' + $property + ''',''' + $properties[$property] + ''')')
    }
    $summary = $originalDatabase.GetType().InvokeMember('SummaryInformation', [Reflection.BindingFlags]::GetProperty, $null, $originalDatabase, @([int]20))
    [void]$summary.GetType().InvokeMember('Property', [Reflection.BindingFlags]::SetProperty, $null, $summary, @([int]7,'x64;1033'))
    [void]$summary.GetType().InvokeMember('Property', [Reflection.BindingFlags]::SetProperty, $null, $summary, @([int]9,('{' + [guid]::NewGuid().ToString('D') + '}')))
    $summary.Persist()
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($summary); $summary = $null
    $originalDatabase.Commit()
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($originalDatabase); $originalDatabase = $null
    Assert-LifecycleCondition ((Get-Item -LiteralPath $databasePath).Length -le 1048576) 'COM fixture exceeds 1 MiB.'
    $beforeBytes = [IO.File]::ReadAllBytes($databasePath)
    [IO.File]::Copy($databasePath, $modifiedPath, $false)
    [IO.File]::Copy($databasePath, $appliedPath, $false)
    $originalDatabase = Open-LifecycleMsi $installer $databasePath 0
    $identity = Get-LifecycleIdentityFromDatabase $originalDatabase
    $modifiedDatabase = Open-LifecycleMsi $installer $modifiedPath 1
    Invoke-MsiSql $modifiedDatabase 'UPDATE `Property` SET `Value`=''after'' WHERE `Property`=''Witness'''
    $modifiedDatabase.Commit()
    Write-MsiTransform $modifiedDatabase $originalDatabase $transformPath
    Assert-SameIdentity $identity (Get-LifecycleIdentityFromDatabase $modifiedDatabase)
    $appliedDatabase = Open-LifecycleMsi $installer $appliedPath 1
    $appliedDatabase.ApplyTransform($transformPath, [int]0)
    Assert-SameIdentity $identity (Get-LifecycleIdentityFromDatabase $appliedDatabase)
    $witness = @(Get-LifecycleMsiRows $appliedDatabase 'SELECT `Value` FROM `Property` WHERE `Property`=''Witness''' 1)
    Assert-LifecycleCondition ($witness.Count -eq 1 -and $witness[0][0] -ceq 'after') 'COM transform did not apply its actual change.'
    Assert-LifecycleCondition ([Convert]::ToBase64String([IO.File]::ReadAllBytes($databasePath)) -ceq [Convert]::ToBase64String($beforeBytes)) 'Original MSI bytes changed.'
    New-BundleFile (Join-Path $bundle 'com-transform-evidence.json') ([ordered]@{
        status = 'PASS'; engine = $PSVersionTable.PSVersion.ToString(); identity_unchanged = $true
        original_msi_unchanged = $true; transformed_value = $witness[0][0]; summary_validation_flags = 2339
    } | ConvertTo-Json -Depth 5)
    $checks += 1
} finally {
    foreach ($database in @($summary,$appliedDatabase,$modifiedDatabase,$originalDatabase,$installer)) {
        if ($null -ne $database) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($database) }
    }
}
Write-Output "INSTALLER_LIFECYCLE_INPUT_CONTRACTS status=PASS checks=$checks installer_processes_started=0 evidence=$bundle"
