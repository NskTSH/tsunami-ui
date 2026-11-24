#requires -Version 5.1
<#
Runs only from Windows Setup ErrorHandler.cmd in the pinned disposable guest.
ImportStoreWithFlags and the default-store read below are deliberately guest
only. Machine identity, sealed input, physical GPT identity, exact Setup error
and all three copied BCD device bindings must pass before either operation.
https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/add-a-custom-script-to-windows-setup
https://learn.microsoft.com/en-us/previous-versions/windows/desktop/bcd/copyobjects-bcdstore
https://learn.microsoft.com/en-us/previous-versions/windows/desktop/bcd/importstorewithflags-bcdstore
#>
[CmdletBinding()]
param(
    [guid]$ExpectedVmId, [guid]$ExpectedBiosUuid,
    [string]$ExpectedNonce, [string]$ExpectedContractSha256,
    [guid]$ExpectedDiskGuid, [guid]$ExpectedEfiPartitionGuid, [guid]$ExpectedOsPartitionGuid
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Assert-GuestRepair {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw ('installer_guest_boot_repair_refused: ' + $Message) }
}
function Assert-GuestRepairMachine {
    param($Machine, $Pins)
    Assert-GuestRepair ($Pins.vm_id -ne [guid]::Empty -and $Pins.bios_uuid -ne [guid]::Empty -and $Pins.nonce -cmatch '^[a-f0-9]{32}$' -and $Pins.contract_sha256 -cmatch '^[a-fA-F0-9]{64}$') 'External guest bindings are incomplete.'
    Assert-GuestRepair ($Machine.sid -ceq 'S-1-5-18' -and $Machine.is_64_bit -and $Machine.elevated -and $Machine.windows_root -ieq 'C:\Windows') 'The setup Local System context in 64-bit Windows is required.'
    Assert-GuestRepair ($Machine.manufacturer -ceq 'Microsoft Corporation' -and $Machine.model -ceq 'Virtual Machine' -and [guid]$Machine.bios_uuid -eq $Pins.bios_uuid -and [guid]$Machine.vm_id -eq $Pins.vm_id) 'This machine is not the pinned Hyper-V guest.'
}
function Get-GuestRepairMachine {
    # Refuse a normal host invocation before touching guest files or BCD.
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    Assert-GuestRepair ($identity.User.Value -ceq 'S-1-5-18' -and [Environment]::Is64BitProcess -and $PSVersionTable.PSEdition -ceq 'Desktop') 'Only the guest Setup Local System process may execute this entry point.'
    $system = @(Get-CimInstance Win32_ComputerSystem -ErrorAction Stop)
    $product = @(Get-CimInstance Win32_ComputerSystemProduct -ErrorAction Stop)
    Assert-GuestRepair ($system.Count -eq 1 -and $product.Count -eq 1) 'Machine identity is ambiguous.'
    $kvp = Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Virtual Machine\Guest\Parameters' -Name VirtualMachineId -ErrorAction Stop
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    return [pscustomobject]@{ sid = $identity.User.Value; is_64_bit = [Environment]::Is64BitProcess; elevated = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator); windows_root = $env:SystemRoot; manufacturer = $system[0].Manufacturer; model = $system[0].Model; bios_uuid = $product[0].UUID; vm_id = $kvp.VirtualMachineId }
}
function Assert-GuestRepairPath {
    param([string]$Path)
    Assert-GuestRepair ($Path -cmatch '^C:\\' -and $Path -notmatch '[\x00-\x1f<>|?*]' -and -not $Path.Substring(2).Contains(':')) 'An explicit local guest C: path is required.'
    foreach ($part in $Path.Substring(3).Split('\')) {
        Assert-GuestRepair ($part -notmatch '^\.\.?$|(?i)^secrets$|(?i)^\.env|(?i)\.(key|pem|pfx|p12)$|[. ]$') 'Forbidden guest path component.'
    }
    $current = 'C:\'
    foreach ($part in $Path.Substring(3).Split('\')) {
        $current = [IO.Path]::Combine($current, $part)
        try { $attributes = [IO.File]::GetAttributes($current) }
        catch [IO.FileNotFoundException] { continue }
        catch [IO.DirectoryNotFoundException] { continue }
        Assert-GuestRepair (-not $attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) 'Guest path contains a reparse point.'
    }
    return $Path
}
function Read-GuestRepairText {
    param([string]$Path)
    [void](Assert-GuestRepairPath $Path)
    $stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        Assert-GuestRepair ($stream.Length -le 16MB) 'Guest diagnostic/input exceeds its byte bound.'
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $true, 65536, $true)
        try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}
function Write-GuestRepairNewJson {
    param([string]$Path, $Value)
    [void](Assert-GuestRepairPath $Path)
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes(($Value | ConvertTo-Json -Depth 12))
    $stream = [IO.File]::Open($Path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
    try { $stream.Write($bytes, 0, $bytes.Length); $stream.Flush($true) } finally { $stream.Dispose() }
}
function Assert-GuestRepairContract {
    param($Contract, $Pins)
    Assert-GuestRepair ($Contract.schema_version -eq 1 -and $Contract.nonce -ceq $Pins.nonce -and [guid]$Contract.expected_vm_id -eq $Pins.vm_id -and [guid]$Contract.expected_smbios_uuid -eq $Pins.bios_uuid -and ([string]$Contract.working_root).Replace('/', '\') -ceq 'C:\NskTshInstallerGate') 'Sealed guest contract identity differs.'
}
function Assert-GuestRepairFailure {
    param([string]$Text)
    foreach ($fragment in @('File is not system store.', '\EFI\Microsoft\Boot\BCD', 'Sysprep_Specialize_Bcd', 'Sysprep_Online_Specialize_Bcd', '0xC0000098')) {
        Assert-GuestRepair ($Text.IndexOf($fragment, [StringComparison]::OrdinalIgnoreCase) -ge 0) 'Setup did not report the admitted BCD system-store failure.'
    }
}
function Get-GuestRepairPartitions {
    param($Pins)
    Assert-GuestRepair ($Pins.disk_guid -ne [guid]::Empty -and $Pins.efi_guid -ne [guid]::Empty -and $Pins.os_guid -ne [guid]::Empty -and $Pins.efi_guid -ne $Pins.os_guid) 'Explicit distinct GPT partition pins are required.'
    $disks = @(Storage\Get-Disk -ErrorAction Stop | Where-Object { [string]$_.Guid -and [guid]$_.Guid -eq $Pins.disk_guid })
    Assert-GuestRepair ($disks.Count -eq 1 -and [string]$disks[0].PartitionStyle -ceq 'GPT') 'Pinned physical guest GPT disk is absent or ambiguous.'
    $parts = @(Storage\Get-Partition -DiskNumber $disks[0].Number -ErrorAction Stop)
    $efi = @($parts | Where-Object { [guid]$_.Guid -eq $Pins.efi_guid })
    $os = @($parts | Where-Object { [guid]$_.Guid -eq $Pins.os_guid })
    Assert-GuestRepair ($efi.Count -eq 1 -and $os.Count -eq 1 -and [string]$efi[0].GptType -ieq '{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}' -and [string]$os[0].GptType -ieq '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}' -and [string]$os[0].DriveLetter -ceq 'C') 'Pinned EFI/OS guest partitions differ.'
    $volumes = @($efi[0] | Storage\Get-Volume -ErrorAction Stop)
    Assert-GuestRepair ($volumes.Count -eq 1 -and [string]$volumes[0].FileSystemType -ceq 'FAT32' -and [string]$volumes[0].Path -cmatch '^\\\\\?\\Volume\{[0-9a-fA-F-]{36}\}\\$') 'Owned guest EFI volume is ambiguous.'
    return [pscustomobject]@{ disk_number = $disks[0].Number; efi_root = [string]$volumes[0].Path }
}
function Assert-GuestRepairStorePath {
    param([string]$Returned, [string]$Expected)
    $native = if ($Expected.StartsWith('\\?\Volume{', [StringComparison]::OrdinalIgnoreCase)) { '\??\' + $Expected.Substring(4) } else { '\??\' + $Expected }
    Assert-GuestRepair (-not [string]::IsNullOrEmpty($Expected) -and
        ($Returned.Equals($Expected, [StringComparison]::OrdinalIgnoreCase) -or
        $Returned.Equals($native, [StringComparison]::OrdinalIgnoreCase))) 'BCD provider returned a different explicit store.'
}
function Open-GuestRepairObject {
    param([string]$StorePath, [guid]$ObjectId)
    Assert-GuestRepair (($StorePath -ceq 'C:\NskTshInstallerInput\boot-repair\source-copy.bcd' -or $StorePath -cmatch '^\\\\\?\\Volume\{[0-9a-fA-F-]{36}\}\\EFI\\Microsoft\\Boot\\BCD$') -and $ObjectId -ne [guid]::Empty) 'Only the owned repair copy or explicit EFI BCD may be opened here.'
    $opened = Invoke-CimMethod -Namespace root/WMI -ClassName BcdStore -MethodName OpenStore -Arguments @{ File = $StorePath } -OperationTimeoutSec 30 -ErrorAction Stop
    Assert-GuestRepair ($opened.ReturnValue -is [bool] -and $opened.ReturnValue) 'Cannot open the explicit repair copy.'
    Assert-GuestRepairStorePath ([string]$opened.Store.FilePath) $StorePath
    $result = Invoke-CimMethod -InputObject $opened.Store -MethodName OpenObject -Arguments @{ Id = $ObjectId.ToString('B') } -OperationTimeoutSec 30 -ErrorAction Stop
    Assert-GuestRepair ($result.ReturnValue -is [bool] -and $result.ReturnValue -and [guid]$result.Object.Id -eq $ObjectId) 'Repair-copy object identity differs.'
    Assert-GuestRepairStorePath ([string]$result.Object.StoreFilePath) $StorePath
    return $result.Object
}
function Assert-GuestRepairDevice {
    param($Element, [guid]$ObjectId, [uint32]$Type, [guid]$DiskGuid, [guid]$PartitionGuid)
    Assert-GuestRepair ([guid]$Element.ObjectId -eq $ObjectId -and [uint32]$Element.Type -eq $Type -and $Element.Device.CimClass.CimClassName -ceq 'BcdDeviceQualifiedPartitionData' -and [uint32]$Element.Device.DeviceType -eq 6 -and [uint32]$Element.Device.PartitionStyle -eq 1 -and [guid]$Element.Device.DiskSignature -eq $DiskGuid -and [guid]$Element.Device.PartitionIdentifier -eq $PartitionGuid -and [string]::IsNullOrEmpty([string]$Element.Device.AdditionalOptions)) 'BCD device is not the exact pinned physical GPT partition.'
}

function Assert-GuestRepairSystemStoreProof {
    param($Proof)
    Assert-GuestRepair ($Proof.system_kind -ceq 'DWord' -and $Proof.system -is [int] -and $Proof.system -eq 1) 'Loaded guest BCD is not classified as the system store.'
    Assert-GuestRepair ($Proof.efi_native_device -cmatch '^\\Device\\HarddiskVolume[0-9]+$' -and
        $Proof.hive_native_path -ieq ($Proof.efi_native_device + '\EFI\Microsoft\Boot\BCD')) 'Loaded guest BCD is not backed by the pinned EFI partition.'
}

function Get-GuestRepairSystemStoreProof {
    param($Pins, [string]$EfiRoot)
    # Only these exact two registry keys/three value names are read, and only
    # after revalidating the disposable guest. No hive enumeration/load/unload.
    Assert-GuestRepairMachine (Get-GuestRepairMachine) $Pins
    $actual = Get-GuestRepairPartitions $Pins
    Assert-GuestRepair ($actual.efi_root -ceq $EfiRoot -and $EfiRoot -cmatch '^\\\\\?\\Volume\{[0-9a-fA-F-]{36}\}\\$') 'EFI volume changed before system-store proof.'
    if ($null -eq ('NskTsh.InstallerGuestRepair.DosDevice' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
namespace NskTsh.InstallerGuestRepair {
    public static class DosDevice {
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        public static extern UInt32 QueryDosDeviceW(string name, [Out] char[] target, UInt32 length);
    }
}
'@
    }
    $buffer = New-Object char[] 32768
    $length = [NskTsh.InstallerGuestRepair.DosDevice]::QueryDosDeviceW($EfiRoot.Substring(4).TrimEnd('\'), $buffer, [uint32]$buffer.Length)
    Assert-GuestRepair ($length -gt 0 -and $length -lt $buffer.Length) 'Cannot resolve the pinned EFI volume native device.'
    $targets = @(([string]::new($buffer, 0, [int]$length)).Split([char]0) | Where-Object { $_.Length -gt 0 })
    Assert-GuestRepair ($targets.Count -eq 1) 'EFI volume has an ambiguous DOS-device binding.'
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
    $description = $null; $hives = $null
    try {
        $description = $base.OpenSubKey('BCD00000000\Description', $false)
        $hives = $base.OpenSubKey('SYSTEM\CurrentControlSet\Control\hivelist', $false)
        Assert-GuestRepair ($null -ne $description -and $null -ne $hives) 'Guest BCD classification/backing proof is unavailable.'
        $proof = [pscustomobject]@{
            system = $description.GetValue('System', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            system_kind = [string]$description.GetValueKind('System')
            treat_as_system = $description.GetValue('TreatAsSystem', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            hive_native_path = [string]$hives.GetValue('\REGISTRY\MACHINE\BCD00000000', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            efi_native_device = [string]$targets[0]
            efi_volume = $EfiRoot
        }
        Assert-GuestRepairSystemStoreProof $proof
        return $proof
    } finally {
        if ($null -ne $description) { $description.Dispose() }
        if ($null -ne $hives) { $hives.Dispose() }
        $base.Dispose()
    }
}

function Invoke-InstallerGuestBootRepair {
    param($Pins)
    # Nothing below the machine guard, especially ImportStore/default-store
    # access or a shutdown request, is reachable in a normal host invocation.
    Assert-GuestRepairMachine (Get-GuestRepairMachine) $Pins
    $contractPath = Assert-GuestRepairPath 'C:\NskTshInstallerInput\guest-contract.json'
    Assert-GuestRepair ((Get-FileHash -LiteralPath $contractPath -Algorithm SHA256).Hash -ieq $Pins.contract_sha256) 'Guest contract SHA differs.'
    $contract = Read-GuestRepairText $contractPath | ConvertFrom-Json
    Assert-GuestRepairContract $contract $Pins
    $partitions = Get-GuestRepairPartitions $Pins
    $setupError = Read-GuestRepairText 'C:\Windows\Panther\setuperr.log'
    Assert-GuestRepairFailure $setupError
    foreach ($path in @('C:\NskTshInstallerInput\boot','C:\NskTshInstallerGate')) {
        [void](Assert-GuestRepairPath $path)
        Assert-GuestRepair (-not [IO.Directory]::Exists($path) -and -not [IO.File]::Exists($path)) 'The bootstrap/lifecycle already ran.'
    }
    $root = Assert-GuestRepairPath 'C:\NskTshInstallerInput\boot-repair'
    $marker = $root + '\attempt.json'
    if ([IO.File]::Exists($marker)) { Write-Output 'INSTALLER_GUEST_BOOT_REPAIR previous_attempt_preserved=true'; return 0 }
    Assert-GuestRepair (-not [IO.Directory]::Exists($root) -and -not [IO.File]::Exists($root)) 'Unknown repair directory is preserved.'
    [void][IO.Directory]::CreateDirectory($root)
    Write-GuestRepairNewJson $marker @{ schema_version = 1; nonce = $Pins.nonce; vm_id = $Pins.vm_id.ToString('D'); started_utc = [DateTime]::UtcNow.ToString('o') }
    $report = [ordered]@{ schema_version = 1; status = 'FAILED'; nonce = $Pins.nonce; vm_id = $Pins.vm_id.ToString('D'); bios_uuid = $Pins.bios_uuid.ToString('D'); disk_guid = $Pins.disk_guid.ToString('D'); import_returned = $false; reboot_requested = $false; error = '' }
    try {
        $source = $partitions.efi_root + 'EFI\Microsoft\Boot\BCD'
        $current = $partitions.efi_root
        foreach ($component in @('EFI','Microsoft','Boot','BCD')) {
            $current = [IO.Path]::Combine($current, $component)
            Assert-GuestRepair (-not [IO.File]::GetAttributes($current).HasFlag([IO.FileAttributes]::ReparsePoint)) 'EFI BCD source has an unsafe ancestor.'
        }
        $copy = $root + '\source-copy.bcd'
        $created = Invoke-CimMethod -Namespace root/WMI -ClassName BcdStore -MethodName CreateStore -Arguments @{ File = $copy } -OperationTimeoutSec 30 -ErrorAction Stop
        Assert-GuestRepair ($created.ReturnValue -is [bool] -and $created.ReturnValue) 'Cannot create a new guest repair copy.'
        Assert-GuestRepairStorePath ([string]$created.Store.FilePath) $copy
        $copied = Invoke-CimMethod -InputObject $created.Store -MethodName CopyObjects -Arguments @{ SourceStoreFile = $source; Type = [uint32]0; Flags = [uint32]0 } -OperationTimeoutSec 30 -ErrorAction Stop
        Assert-GuestRepair ($copied.ReturnValue -is [bool] -and $copied.ReturnValue) 'Explicit EFI store object copy failed.'
        $bootManager = [guid]'{9dea862c-5cdd-4e70-acc1-f32b344d4795}'
        $manager = Open-GuestRepairObject $copy $bootManager
        $default = Invoke-CimMethod -InputObject $manager -MethodName GetElementWithFlags -Arguments @{ Type = [uint32]0x23000003; Flags = [uint32]1 } -OperationTimeoutSec 30 -ErrorAction Stop
        Assert-GuestRepair ($default.ReturnValue -is [bool] -and $default.ReturnValue) 'Guest BCD has no default OS loader.'
        Assert-GuestRepairStorePath ([string]$default.Element.StoreFilePath) $copy
        Assert-GuestRepair ([guid]$default.Element.ObjectId -eq $bootManager -and [uint32]$default.Element.Type -eq [uint32]0x23000003 -and [guid]$default.Element.Id -ne [guid]::Empty -and [guid]$default.Element.Id -ne $bootManager) 'Guest BCD has no distinct bound default OS loader.'
        $loader = [guid]$default.Element.Id
        $bindings = @(
            [pscustomobject]@{ id = $bootManager; type = [uint32]0x11000001; partition = $Pins.efi_guid }
            [pscustomobject]@{ id = $loader; type = [uint32]0x11000001; partition = $Pins.os_guid }
            [pscustomobject]@{ id = $loader; type = [uint32]0x21000001; partition = $Pins.os_guid }
        )
        $report.qualified_devices = @()
        foreach ($binding in $bindings) {
            $object = Open-GuestRepairObject $copy $binding.id
            $read = Invoke-CimMethod -InputObject $object -MethodName GetElementWithFlags -Arguments @{ Type = $binding.type; Flags = [uint32]1 } -OperationTimeoutSec 30 -ErrorAction Stop
            Assert-GuestRepair ($read.ReturnValue -is [bool] -and $read.ReturnValue) 'Copied BCD qualified readback failed.'
            Assert-GuestRepairStorePath ([string]$read.Element.StoreFilePath) $copy
            Assert-GuestRepairDevice $read.Element $binding.id $binding.type $Pins.disk_guid $binding.partition
            $report.qualified_devices += @{ object_id = $binding.id.ToString('D'); element_type = $binding.type; partition_guid = $binding.partition.ToString('D') }
        }
        $report.source_store_path = $source
        $report.source_copy_method = 'BcdStore.CopyObjects-Type0-Flags0-preserve-identifiers'
        $report.source_copy_sha256 = (Get-FileHash -LiteralPath $copy -Algorithm SHA256).Hash.ToLowerInvariant()
        # ImportStoreWithFlags documents marking the SPECIFIED store as the
        # system store. Therefore the original, pinned EFI file is the target;
        # the logical C: copy above is a preserved backup, never the target.
        Assert-GuestRepairMachine (Get-GuestRepairMachine) $Pins
        Assert-GuestRepair ((Get-GuestRepairPartitions $Pins).efi_root -ceq $partitions.efi_root) 'EFI source changed before import.'
        foreach ($binding in $bindings) {
            $object = Open-GuestRepairObject $source $binding.id
            $read = Invoke-CimMethod -InputObject $object -MethodName GetElementWithFlags -Arguments @{ Type = $binding.type; Flags = [uint32]1 } -OperationTimeoutSec 30 -ErrorAction Stop
            Assert-GuestRepair ($read.ReturnValue -is [bool] -and $read.ReturnValue) 'Original EFI BCD qualified readback failed.'
            Assert-GuestRepairStorePath ([string]$read.Element.StoreFilePath) $source
            Assert-GuestRepairDevice $read.Element $binding.id $binding.type $Pins.disk_guid $binding.partition
        }
        Assert-GuestRepairMachine (Get-GuestRepairMachine) $Pins
        Assert-GuestRepair ((Get-GuestRepairPartitions $Pins).efi_root -ceq $partitions.efi_root) 'EFI changed immediately before import.'
        $report.import_source_path = $source
        $imported = Invoke-CimMethod -Namespace root/WMI -ClassName BcdStore -MethodName ImportStoreWithFlags -Arguments @{ File = $source; Flags = [uint32]0 } -OperationTimeoutSec 30 -ErrorAction Stop
        $report.import_returned = $imported.ReturnValue
        Assert-GuestRepair ($imported.ReturnValue -is [bool] -and $imported.ReturnValue) 'Guest-only system-store import failed.'
        # Empty File is permitted only here, after the guest-only identity,
        # contract, GPT, diagnostic and three-device proofs above.
        Assert-GuestRepairMachine (Get-GuestRepairMachine) $Pins
        $systemStore = Invoke-CimMethod -Namespace root/WMI -ClassName BcdStore -MethodName OpenStore -Arguments @{ File = '' } -OperationTimeoutSec 30 -ErrorAction Stop
        Assert-GuestRepair ($systemStore.ReturnValue -is [bool] -and $systemStore.ReturnValue -and [string]::IsNullOrEmpty([string]$systemStore.Store.FilePath)) 'Guest system store did not become available after import.'
        foreach ($binding in $bindings) {
            $opened = Invoke-CimMethod -InputObject $systemStore.Store -MethodName OpenObject -Arguments @{ Id = $binding.id.ToString('B') } -OperationTimeoutSec 30 -ErrorAction Stop
            Assert-GuestRepair ($opened.ReturnValue -is [bool] -and $opened.ReturnValue -and [guid]$opened.Object.Id -eq $binding.id -and [string]::IsNullOrEmpty([string]$opened.Object.StoreFilePath)) 'Imported guest system-store object identity differs.'
            $read = Invoke-CimMethod -InputObject $opened.Object -MethodName GetElementWithFlags -Arguments @{ Type = $binding.type; Flags = [uint32]1 } -OperationTimeoutSec 30 -ErrorAction Stop
            Assert-GuestRepair ($read.ReturnValue -is [bool] -and $read.ReturnValue -and [string]::IsNullOrEmpty([string]$read.Element.StoreFilePath)) 'Imported guest system-store readback failed.'
            Assert-GuestRepairDevice $read.Element $binding.id $binding.type $Pins.disk_guid $binding.partition
        }
        $report.source_copy_sha256_after = (Get-FileHash -LiteralPath $copy -Algorithm SHA256).Hash.ToLowerInvariant()
        Assert-GuestRepair ($report.source_copy_sha256_after -ceq $report.source_copy_sha256) 'Preserved logical backup changed during import.'
        $report.system_store_proof = Get-GuestRepairSystemStoreProof $Pins $partitions.efi_root
        $report.system_store_open = $true
        $report.status = 'SYSTEM_STORE_VERIFIED'
        Write-GuestRepairNewJson ($root + '\reboot-requested.json') @{ nonce = $Pins.nonce; vm_id = $Pins.vm_id.ToString('D'); delay_seconds = 5; utc = [DateTime]::UtcNow.ToString('o') }
        Assert-GuestRepairMachine (Get-GuestRepairMachine) $Pins
        & 'C:\Windows\System32\shutdown.exe' /r /t 5 /d p:4:1 /c 'NskTSH disposable guest BCD repair completed'
        $report.shutdown_exit_code = [int]$LASTEXITCODE
        Assert-GuestRepair ($report.shutdown_exit_code -eq 0) 'Guest reboot request failed.'
        $report.reboot_requested = $true
    } catch { $report.status = 'FAILED'; $report.error = $_.Exception.Message; $report.stack = $_.ScriptStackTrace }
    $report.finished_utc = [DateTime]::UtcNow.ToString('o')
    Write-GuestRepairNewJson ($root + '\repair-evidence.json') $report
    if ($report.reboot_requested) { return 0 }
    return 1
}

if ($MyInvocation.InvocationName -ne '.') {
    foreach ($name in @('ExpectedVmId','ExpectedBiosUuid','ExpectedNonce','ExpectedContractSha256','ExpectedDiskGuid','ExpectedEfiPartitionGuid','ExpectedOsPartitionGuid')) {
        if (-not $PSBoundParameters.ContainsKey($name)) { Write-Output ('INSTALLER_GUEST_BOOT_REPAIR required_parameter_missing=' + $name); exit 3 }
    }
    $pins = [pscustomobject]@{ vm_id = $ExpectedVmId; bios_uuid = $ExpectedBiosUuid; nonce = $ExpectedNonce; contract_sha256 = $ExpectedContractSha256; disk_guid = $ExpectedDiskGuid; efi_guid = $ExpectedEfiPartitionGuid; os_guid = $ExpectedOsPartitionGuid }
    exit (Invoke-InstallerGuestBootRepair $pins)
}
