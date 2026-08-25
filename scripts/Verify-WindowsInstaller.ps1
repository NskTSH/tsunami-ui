[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$MsiPath,

    [Parameter(Mandatory = $true)]
    [ValidatePattern('^[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}$')]
    [string]$ExpectedUpgradeCode,

    [Parameter(Mandatory = $true)]
    [ValidatePattern('^[0-9]+\.[0-9]+\.[0-9]+$')]
    [string]$ExpectedVersion,

    [string]$PortableVerifier,
    [string]$EvidencePath,
    [switch]$RequireAuthenticode,
    [switch]$SkipRuntimeSmoke
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ([string]::IsNullOrWhiteSpace($PortableVerifier)) {
    $PortableVerifier = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) `
        'Verify-PortableRelease.ps1'
}

Add-Type @'
using System.Runtime.InteropServices;
public static class NskTshInstallerErrorMode
{
    [DllImport("kernel32.dll")]
    public static extern uint SetErrorMode(uint mode);
}
'@
[void][NskTshInstallerErrorMode]::SetErrorMode(0x8003)

function Fail-Verification {
    param([Parameter(Mandatory = $true)][string]$Message)
    throw "windows_installer_verification_failed: $Message"
}

function Normalize-Guid {
    param([Parameter(Mandatory = $true)][string]$Value)
    return $Value.Trim().TrimStart('{').TrimEnd('}').ToUpperInvariant()
}

function Get-Sha256 {
    param([Parameter(Mandatory = $true)][string]$Path)
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToUpperInvariant()
}

function Open-MsiDatabase {
    param(
        [Parameter(Mandatory = $true)]$Installer,
        [Parameter(Mandatory = $true)][string]$Path
    )
    return $Installer.GetType().InvokeMember(
        'OpenDatabase', [Reflection.BindingFlags]::InvokeMethod,
        $null, $Installer, @($Path, 0))
}

function Get-MsiRows {
    param(
        [Parameter(Mandatory = $true)]$Database,
        [Parameter(Mandatory = $true)][string]$Query,
        [Parameter(Mandatory = $true)][int]$ColumnCount
    )
    $view = $Database.GetType().InvokeMember(
        'OpenView', [Reflection.BindingFlags]::InvokeMethod,
        $null, $Database, @($Query))
    [void]$view.GetType().InvokeMember(
        'Execute', [Reflection.BindingFlags]::InvokeMethod,
        $null, $view, $null)
    $rows = [Collections.Generic.List[object]]::new()
    while ($true) {
        $record = $view.GetType().InvokeMember(
            'Fetch', [Reflection.BindingFlags]::InvokeMethod,
            $null, $view, $null)
        if ($null -eq $record) { break }
        $properties = [ordered]@{}
        for ($column = 1; $column -le $ColumnCount; ++$column) {
            $properties["c$column"] = [string]$record.GetType().InvokeMember(
                'StringData', [Reflection.BindingFlags]::GetProperty,
                $null, $record, @($column))
        }
        $rows.Add([pscustomobject]$properties)
    }
    return @($rows)
}

function Start-AdministrativeExtraction {
    param(
        [Parameter(Mandatory = $true)][string]$Msi,
        [Parameter(Mandatory = $true)][string]$Target,
        [Parameter(Mandatory = $true)][string]$Log
    )
    $processInfo = [Diagnostics.ProcessStartInfo]::new()
    $processInfo.FileName = Join-Path $env:SystemRoot 'System32\msiexec.exe'
    $processInfo.Arguments =
        "/a `"$Msi`" /qn TARGETDIR=`"$Target`" /l*v `"$Log`""
    $processInfo.WorkingDirectory = $Target
    $processInfo.UseShellExecute = $false
    $processInfo.CreateNoWindow = $true
    $process = [Diagnostics.Process]::Start($processInfo)
    if (-not $process.WaitForExit(120000)) {
        $process.Kill()
        Fail-Verification 'administrative extraction timed out and was terminated'
    }
    if ($process.ExitCode -notin @(0, 3010)) {
        $tail = if (Test-Path -LiteralPath $Log) {
            (Get-Content -LiteralPath $Log -Tail 80) -join [Environment]::NewLine
        } else { 'Windows Installer log was not created' }
        Fail-Verification (
            "administrative extraction exited $($process.ExitCode): $tail")
    }
    return $process.ExitCode
}

$resolvedMsi = [IO.Path]::GetFullPath($MsiPath)
$msiInfo = [IO.FileInfo]::new($resolvedMsi)
if (-not $msiInfo.Exists -or $msiInfo.Extension -ne '.msi' -or
    $msiInfo.Length -le 0 -or $msiInfo.Attributes.HasFlag(
        [IO.FileAttributes]::ReparsePoint)) {
    Fail-Verification 'MSI path is missing, empty, unsafe, or has the wrong extension'
}
$resolvedVerifier = [IO.Path]::GetFullPath($PortableVerifier)
if (-not (Test-Path -LiteralPath $resolvedVerifier -PathType Leaf)) {
    Fail-Verification 'portable release verifier is missing'
}

$installer = New-Object -ComObject WindowsInstaller.Installer
$database = Open-MsiDatabase -Installer $installer -Path $resolvedMsi
$properties = @{}
foreach ($row in @(Get-MsiRows -Database $database -ColumnCount 2 -Query (
        'SELECT `Property`,`Value` FROM `Property`'))) {
    $properties[$row.c1] = $row.c2
}
foreach ($required in @(
        'ProductCode', 'ProductName', 'ProductVersion', 'UpgradeCode', 'ALLUSERS')) {
    if (-not $properties.ContainsKey($required)) {
        Fail-Verification "MSI property '$required' is missing"
    }
}
if ($properties.ProductName -ne 'NskTSH-TsunamiSimUI' -or
    $properties.ProductVersion -ne $ExpectedVersion -or
    $properties.ALLUSERS -ne '1') {
    Fail-Verification 'product identity, version, or per-machine scope is invalid'
}
$normalizedUpgrade = Normalize-Guid $properties.UpgradeCode
if ($normalizedUpgrade -ne (Normalize-Guid $ExpectedUpgradeCode)) {
    Fail-Verification 'UpgradeCode does not match the stable product contract'
}
$normalizedProduct = Normalize-Guid $properties.ProductCode
if ($normalizedProduct -notmatch '^[0-9A-F]{8}-(?:[0-9A-F]{4}-){3}[0-9A-F]{12}$' -or
    $normalizedProduct -eq $normalizedUpgrade) {
    Fail-Verification 'ProductCode is invalid or aliases UpgradeCode'
}

$componentRows = @(Get-MsiRows -Database $database -ColumnCount 2 -Query (
    'SELECT `Component`,`Attributes` FROM `Component`'))
$win64Components = @($componentRows | Where-Object {
    ([int]$_.c2 -band 256) -ne 0
})
if ($componentRows.Count -eq 0 -or
    $win64Components.Count -ne $componentRows.Count) {
    Fail-Verification 'not every MSI component is explicitly x64'
}

$directoryRows = @(Get-MsiRows -Database $database -ColumnCount 3 -Query (
    'SELECT `Directory`,`Directory_Parent`,`DefaultDir` FROM `Directory`'))
$installRoot = @($directoryRows | Where-Object { $_.c1 -eq 'INSTALL_ROOT' })
if ($installRoot.Count -ne 1 -or
    $installRoot[0].c3.Split('|')[-1] -ne 'TsunamiSimUI') {
    Fail-Verification 'stable TsunamiSimUI install root is missing'
}
$vendorRoot = @($directoryRows | Where-Object {
    $_.c1 -eq $installRoot[0].c2
})
if ($vendorRoot.Count -ne 1 -or
    $vendorRoot[0].c3.Split('|')[-1] -ne 'NskTSH') {
    Fail-Verification 'stable NskTSH vendor install root is missing'
}
$programFilesAlias = @($directoryRows | Where-Object {
    $_.c1 -eq $vendorRoot[0].c2
})
if ($programFilesAlias.Count -ne 1 -or
    $programFilesAlias[0].c2 -ne 'ProgramFiles64Folder') {
    Fail-Verification 'installer is not rooted in ProgramFiles64Folder'
}
if (@($directoryRows | Where-Object {
        $_.c3 -match [Regex]::Escape($ExpectedVersion) -or
        $_.c3 -match 'Windows-AMD64'
    }).Count -ne 0) {
    Fail-Verification 'versioned package directory leaked into the MSI install path'
}

$upgradeRows = @(Get-MsiRows -Database $database -ColumnCount 5 -Query (
    'SELECT `UpgradeCode`,`VersionMin`,`VersionMax`,`Attributes`,`ActionProperty` FROM `Upgrade`'))
if ($upgradeRows.Count -ne 2 -or
    @($upgradeRows | Where-Object {
        (Normalize-Guid $_.c1) -ne $normalizedUpgrade
    }).Count -ne 0) {
    Fail-Verification 'MajorUpgrade table does not use exactly one stable UpgradeCode'
}
$upgradeDetected = @($upgradeRows | Where-Object {
    $_.c5 -eq 'WIX_UPGRADE_DETECTED'
})
$downgradeDetected = @($upgradeRows | Where-Object {
    $_.c5 -eq 'WIX_DOWNGRADE_DETECTED'
})
if ($upgradeDetected.Count -ne 1 -or
    $upgradeDetected[0].c3 -ne $ExpectedVersion -or
    [int]$upgradeDetected[0].c4 -ne 513 -or
    $downgradeDetected.Count -ne 1 -or
    $downgradeDetected[0].c2 -ne $ExpectedVersion -or
    [int]$downgradeDetected[0].c4 -ne 2) {
    Fail-Verification 'same-version upgrade or downgrade rejection policy is invalid'
}
$removeExisting = @(Get-MsiRows -Database $database -ColumnCount 2 -Query (
    'SELECT `Action`,`Sequence` FROM `InstallExecuteSequence` WHERE `Action`=''RemoveExistingProducts'''))
if ($removeExisting.Count -ne 1 -or [int]$removeExisting[0].c2 -ne 1501) {
    Fail-Verification 'RemoveExistingProducts is absent or outside the expected transaction schedule'
}
$shortcuts = @(Get-MsiRows -Database $database -ColumnCount 4 -Query (
    'SELECT `Directory_`,`Name`,`Target`,`Arguments` FROM `Shortcut`'))
$applicationShortcut = @($shortcuts | Where-Object {
    $_.c1 -eq 'PROGRAM_MENU_FOLDER' -and $_.c3 -match 'TsunamiSimUI\.exe'
})
if ($applicationShortcut.Count -ne 1) {
    Fail-Verification 'Start Menu application shortcut is missing or ambiguous'
}

$signature = Get-AuthenticodeSignature -LiteralPath $resolvedMsi
if ($RequireAuthenticode -and
    $signature.Status -ne [Management.Automation.SignatureStatus]::Valid) {
    Fail-Verification 'MSI Authenticode signature is not valid'
}

$temporaryBase = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$workRoot = Join-Path $temporaryBase (
    'nsktsh-msi-verify-' + [Guid]::NewGuid().ToString('N'))
$adminRoot = Join-Path $workRoot 'admin-image'
$logPath = Join-Path $workRoot 'admin-extract.log'
$portableEvidencePath = Join-Path $workRoot 'portable-evidence.json'
$portableZip = Join-Path $workRoot 'admin-image.zip'
$administrativeExitCode = -1
$installedFileCount = 0
$portableEvidence = $null

try {
    [void](New-Item -ItemType Directory -Force -Path $adminRoot)
    $administrativeExitCode = Start-AdministrativeExtraction `
        -Msi $resolvedMsi -Target $adminRoot -Log $logPath

    $candidateRoots = [Collections.Generic.List[string]]::new()
    foreach ($candidate in @(Get-ChildItem -LiteralPath $adminRoot -Recurse -File `
            -Filter 'TsunamiSimUI.exe')) {
        if ($candidate.Directory.Name -ne 'bin') { continue }
        $root = $candidate.Directory.Parent.FullName
        if ((Test-Path -LiteralPath (Join-Path $root 'SHA256SUMS') -PathType Leaf) -and
            (Test-Path -LiteralPath (Join-Path $root 'bin\tools\tsunami-run.exe') -PathType Leaf) -and
            (Test-Path -LiteralPath (Join-Path $root 'bin\simulator\MacCormackProduction.exe') -PathType Leaf)) {
            $candidateRoots.Add($root)
        }
    }
    if ($candidateRoots.Count -ne 1) {
        Fail-Verification 'administrative image has no unique release payload root'
    }
    $installedRoot = $candidateRoots[0]
    $installedFileCount = @(Get-ChildItem -LiteralPath $installedRoot -Recurse -File).Count

    $archiveRootName = "NskTSH-TsunamiSimUI-$ExpectedVersion-Windows-AMD64"
    $archiveRoot = Join-Path $workRoot $archiveRootName
    [void](New-Item -ItemType Directory -Force -Path $archiveRoot)
    foreach ($item in @(Get-ChildItem -LiteralPath $installedRoot -Force)) {
        Copy-Item -LiteralPath $item.FullName -Destination $archiveRoot `
            -Recurse -Force
    }
    Compress-Archive -Path $archiveRoot -DestinationPath $portableZip `
        -CompressionLevel Optimal

    $verifyArguments = @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $resolvedVerifier,
        '-PackagePath', $portableZip, '-EvidencePath', $portableEvidencePath)
    if ($RequireAuthenticode) { $verifyArguments += '-RequireAuthenticode' }
    if ($SkipRuntimeSmoke) { $verifyArguments += '-SkipRuntimeSmoke' }
    $verifyOutput = & (Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe') `
        @verifyArguments 2>&1
    $verifyExitCode = $LASTEXITCODE
    $verifyOutput | ForEach-Object { Write-Output $_ }
    if ($verifyExitCode -ne 0 -or
        -not (Test-Path -LiteralPath $portableEvidencePath -PathType Leaf)) {
        Fail-Verification "portable payload verifier exited $verifyExitCode"
    }
    $portableEvidence = Get-Content -LiteralPath $portableEvidencePath -Raw |
        ConvertFrom-Json

    $evidence = [ordered]@{
        schema_version = 1
        msi = $msiInfo.Name
        msi_sha256 = Get-Sha256 $resolvedMsi
        product_name = $properties.ProductName
        product_version = $properties.ProductVersion
        product_code = $normalizedProduct
        upgrade_code = $normalizedUpgrade
        install_scope = 'perMachine'
        architecture = 'x64'
        component_count = $componentRows.Count
        win64_component_count = $win64Components.Count
        remove_existing_products_sequence = 1501
        same_version_upgrades = $true
        downgrades_blocked = $true
        msi_authenticode_status = [string]$signature.Status
        administrative_extract_exit_code = $administrativeExitCode
        administrative_image_files = $installedFileCount
        portable_release = $portableEvidence
        verified_utc = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    }
    if (-not [string]::IsNullOrWhiteSpace($EvidencePath)) {
        $resolvedEvidence = [IO.Path]::GetFullPath($EvidencePath)
        $evidenceParent = [IO.Path]::GetDirectoryName($resolvedEvidence)
        if ([string]::IsNullOrWhiteSpace($evidenceParent)) {
            Fail-Verification 'evidence path must have a parent directory'
        }
        [void](New-Item -ItemType Directory -Force -Path $evidenceParent)
        [IO.File]::WriteAllText(
            $resolvedEvidence,
            ($evidence | ConvertTo-Json -Depth 12),
            [Text.UTF8Encoding]::new($false))
    }
    Write-Output (
        'WINDOWS_INSTALLER_VERIFY_SUMMARY status=PASS ' +
        "sha256=$($evidence.msi_sha256) product_code=$normalizedProduct " +
        "upgrade_code=$normalizedUpgrade components=$($componentRows.Count) " +
        "win64_components=$($win64Components.Count) " +
        "admin_files=$installedFileCount ui_smoke=$($portableEvidence.ui_smoke) " +
        "msi_signature=$($signature.Status)")
} finally {
    if (Test-Path -LiteralPath $workRoot) {
        $resolvedWork = [IO.Path]::GetFullPath($workRoot)
        if ($resolvedWork.StartsWith(
                $temporaryBase, [StringComparison]::OrdinalIgnoreCase) -and
            $resolvedWork -ne $temporaryBase) {
            Remove-Item -LiteralPath $resolvedWork -Recurse -Force `
                -ErrorAction SilentlyContinue
        }
    }
}
