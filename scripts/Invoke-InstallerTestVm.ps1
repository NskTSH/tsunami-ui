#requires -Version 5.1
<#
.SYNOPSIS
Deploys and runs the installer lifecycle gate in one new offline Hyper-V guest.
.DESCRIPTION
Requires an elevated 64-bit Windows PowerShell process. WorkDirectory must be a
NEW child of this checkout's out directory. The ISO is pinned by size/SHA256,
mounted read-only, and its Microsoft signature/image metadata are admitted
before a new disk is initialized. Every Storage mutation is bound to the disk
returned for this script's new dynamic VHDX and independently correlated by
backing-file identity, VHD identifier, disk number, and MSFT_Disk identity.

Only the newly created VM ID can be configured, started, or stopped. It has no
network adapters. Audit mode supplies the built-in guest account without an
answer-file password. No host application is installed. The VM/VHDX are retained
for inspection on success and failure. Only owned mounts are detached.

Exit 0 = verified guest PASS, 1 = failed execution, 3 = not executed/admission.
Dot-sourcing defines admission helpers without mounting disks or creating VMs.

Primary API references, checked 2026-11-05
https://learn.microsoft.com/en-us/powershell/module/hyper-v/new-vhd
https://learn.microsoft.com/en-us/powershell/module/hyper-v/mount-vhd
https://learn.microsoft.com/en-us/windows-hardware/drivers/storage/msft-disk
https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/configure-uefigpt-based-hard-drive-partitions
https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/bcdboot-command-line-options-techref-di
https://learn.microsoft.com/en-us/windows/win32/hyperv_v2/msvm-virtualsystemsettingdata
https://learn.microsoft.com/en-us/windows-hardware/customize/desktop/unattend/microsoft-windows-deployment-reseal
https://learn.microsoft.com/en-us/windows-hardware/customize/desktop/unattend/microsoft-windows-deployment-runsynchronous
https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/boot-windows-to-audit-mode-or-oobe
https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getvolumeinformationw
https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ni-winioctl-ioctl_disk_create_disk
https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/bcdedit
https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/bcd-system-store-settings-for-uefi
https://learn.microsoft.com/en-us/previous-versions/windows/desktop/bcd/setqualifiedpartitiondeviceelement-bcdobject
https://learn.microsoft.com/en-us/previous-versions/windows/desktop/bcd/getelementwithflags-bcdobject
#>
[CmdletBinding()]
param(
    [string]$IsoPath,
    [ValidatePattern('^[0-9a-fA-F]{64}$')][string]$ExpectedIsoSha256,
    [string]$WorkDirectory,
    [string]$PreparedInputBundleDirectory,
    [string]$GuestContractConfig,
    [ValidateRange(1073741824, 17179869184)][long]$ExpectedIsoBytes = 8225329152,
    [ValidateRange(300, 2700)][int]$TimeoutSeconds = 2700
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Assert-VmGateCondition {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw "installer_vm_gate_failed: $Message" }
}

function Get-VmGatePath {
    param([string]$Path)
    Assert-VmGateCondition (-not [string]::IsNullOrWhiteSpace($Path) -and $Path -match '^[A-Za-z]:[\\/]' -and $Path -notmatch '[\x00-\x1f<>"|?*\[\]]') 'Expected a plain absolute local path.'
    $full = [IO.Path]::GetFullPath($Path).TrimEnd('\', '/')
    Assert-VmGateCondition ($full -notmatch '^W:' -and -not $full.Substring(2).Contains(':')) 'Read-only drives and alternate streams are forbidden.'
    foreach ($part in $Path.Replace('\', '/').Split('/')) {
        Assert-VmGateCondition ($part -ine 'secrets' -and -not $part.StartsWith('.env', [StringComparison]::OrdinalIgnoreCase) -and $part -notmatch '\.(pfx|p12|key|pem)$') 'Secret-like paths are forbidden.'
        Assert-VmGateCondition (-not $part.EndsWith('.') -and -not $part.EndsWith(' ') -and $part -notmatch '^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$)') 'Device names and ambiguous components are forbidden.'
    }
    $current = $full
    for ($depth = 0; $depth -lt 1024; ++$depth) {
        try { $item = Get-Item -LiteralPath $current -Force -ErrorAction Stop }
        catch [Management.Automation.ItemNotFoundException] { $item = $null }
        if ($null -ne $item) { Assert-VmGateCondition (-not $item.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) 'Reparse paths are forbidden.' }
        $parent = [IO.Path]::GetDirectoryName($current)
        if ([string]::IsNullOrEmpty($parent) -or $parent -eq $current) { return $full }
        $current = $parent
    }
    throw 'installer_vm_gate_failed: Path exceeds its ancestor limit.'
}

function Assert-VmGateChild {
    param([string]$Path, [string]$Parent)
    Assert-VmGateCondition ($Path.StartsWith($Parent.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) 'Path escaped its explicitly owned parent.'
}

function Get-VmGateRelativePath {
    param([string]$Relative)
    Assert-VmGateCondition (-not [string]::IsNullOrWhiteSpace($Relative) -and $Relative -notmatch '(^|/)\.\.?(/|$)|[:\\]|^/|//|/$|[\x00-\x1f<>"|?*\[\]]') 'Expected a confined slash-separated relative path.'
    foreach ($part in $Relative.Split('/')) {
        Assert-VmGateCondition ($part -ine 'secrets' -and -not $part.StartsWith('.env', [StringComparison]::OrdinalIgnoreCase) -and $part -notmatch '\.(pfx|p12|key|pem)$|[. ]$|^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$)') 'Forbidden relative path component.'
    }
    return $Relative
}

function Get-VmGateInputRelative {
    param([string]$GuestPath)
    $normalized = $GuestPath.Replace('\', '/')
    $prefix = 'C:/NskTshInstallerInput/'
    Assert-VmGateCondition ($normalized.StartsWith($prefix, [StringComparison]::Ordinal)) 'Guest inputs must be below C:/NskTshInstallerInput.'
    return Get-VmGateRelativePath $normalized.Substring($prefix.Length)
}

function Write-VmGateNewText {
    param([string]$Path, [string]$Text)
    [void](Get-VmGatePath $Path)
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes($Text)
    $stream = [IO.File]::Open($Path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
    try { $stream.Write($bytes, 0, $bytes.Length); $stream.Flush() } finally { $stream.Dispose() }
}

function Read-VmGateJson {
    param([string]$Path)
    $safe = Get-VmGatePath $Path
    $item = Get-Item -LiteralPath $safe -Force -ErrorAction Stop
    Assert-VmGateCondition (-not $item.PSIsContainer -and $item.Length -gt 0 -and $item.Length -le 16777216) 'JSON input exceeds its bound or has an unexpected type.'
    return [IO.File]::ReadAllText($safe) | ConvertFrom-Json
}

function Initialize-VmGateNative {
    if ('NskTsh.InstallerVm.FileIdentity' -as [type]) { return }
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;
namespace NskTsh.InstallerVm {
    public sealed class FileIdentity {
        public string Id; public uint Links;
        [StructLayout(LayoutKind.Sequential)] struct Info {
            public uint Attributes; public System.Runtime.InteropServices.ComTypes.FILETIME Creation, Access, Write;
            public uint Volume, SizeHigh, SizeLow, Links, IndexHigh, IndexLow;
        }
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, ExactSpelling=true, SetLastError=true)]
        static extern SafeFileHandle CreateFileW(string path, uint access, uint share, IntPtr security,
            uint disposition, uint flags, IntPtr template);
        [DllImport("kernel32.dll", SetLastError=true)] static extern bool GetFileInformationByHandle(SafeFileHandle handle, out Info info);
        public static FileIdentity Read(string path) {
            using (var handle = CreateFileW(path, 0, (uint)(FileShare.ReadWrite | FileShare.Delete), IntPtr.Zero, 3, 0x00200000, IntPtr.Zero)) {
                if (handle.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
                Info info; if (!GetFileInformationByHandle(handle, out info)) throw new Win32Exception(Marshal.GetLastWin32Error());
                if ((info.Attributes & 0x410) != 0) throw new IOException("Expected a regular non-reparse file.");
                return new FileIdentity { Links=info.Links, Id=info.Volume.ToString("x8")+":"+info.IndexHigh.ToString("x8")+info.IndexLow.ToString("x8") };
            }
        }
    }
    public sealed class VolumeInformation {
        public string FileSystem; public uint SerialNumber; public uint Flags;
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, ExactSpelling=true, SetLastError=true)]
        static extern bool GetVolumeInformationW(string root, StringBuilder label, uint labelSize,
            out uint serialNumber, out uint maximumComponentLength, out uint flags,
            StringBuilder fileSystem, uint fileSystemSize);
        [DllImport("kernel32.dll", SetLastError=true)] static extern bool SetThreadErrorMode(uint mode, out uint previousMode);
        public static VolumeInformation Read(string root) {
            if (String.IsNullOrEmpty(root) || !root.EndsWith(@"\", StringComparison.Ordinal))
                throw new ArgumentException("An explicit trailing-slash volume root is required.");
            var fileSystem = new StringBuilder(261);
            uint serial, componentLength, flags, previousMode;
            if (!SetThreadErrorMode(0x8003, out previousMode)) throw new Win32Exception(Marshal.GetLastWin32Error());
            try {
                if (!GetVolumeInformationW(root, null, 0, out serial, out componentLength, out flags, fileSystem, (uint)fileSystem.Capacity))
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                return new VolumeInformation { FileSystem=fileSystem.ToString(), SerialNumber=serial, Flags=flags };
            } finally { uint ignored; SetThreadErrorMode(previousMode, out ignored); }
        }
    }
}
'@
}

function Assert-VmGateOpticalFileSystem {
    param($NativeVolume)
    Assert-VmGateCondition ([string]$NativeVolume.FileSystem -cin @('UDF','CDFS') -and ([uint32]$NativeVolume.Flags -band 0x00080000) -ne 0) 'Bound ISO volume must have a read-only UDF or CDFS filesystem.'
}

function Read-VmGateCopiedBcdDescription {
    param([string]$Path, [string]$OwnedDirectory, [string]$ExpectedSha256, [string]$ExpectedFileId)
    $directory = Get-VmGatePath $OwnedDirectory
    $repo = Get-VmGatePath (Split-Path -Parent $PSScriptRoot)
    Assert-VmGateChild $directory (Join-Path $repo 'out')
    $copy = Get-VmGatePath $Path
    Assert-VmGateChild $copy $directory
    Assert-VmGateCondition ($ExpectedSha256 -cmatch '^[a-fA-F0-9]{64}$' -and $ExpectedFileId -cmatch '^[a-f0-9]{8}:[a-f0-9]{16}$') 'Copied BCD requires explicit byte and file identity bindings.'
    Initialize-VmGateNative
    $identity = [NskTsh.InstallerVm.FileIdentity]::Read($copy)
    Assert-VmGateCondition ($identity.Links -eq 1 -and $identity.Id -ceq $ExpectedFileId) 'Copied BCD file identity differs.'
    # The application-hive loader opens the copy exclusively even with KEY_READ.
    # Verify the private copy before and after the call, without retaining a
    # conflicting filesystem handle while its process-private key is open.
    $stream = [IO.File]::Open($copy, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    try {
        Assert-VmGateCondition ($stream.Length -ge 4096 -and $stream.Length -le 16MB -and (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash -ieq $ExpectedSha256) 'Copied BCD byte count or SHA differs.'
        if (-not ('NskTsh.InstallerVm.CopiedBcdDescription' -as [type])) {
            Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
namespace NskTsh.InstallerVm {
    public sealed class CopiedBcdDescription {
        public bool HasSystem; public uint System;
        public bool HasTreatAsSystem; public uint TreatAsSystem;
        [DllImport("advapi32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
        static extern int RegLoadAppKeyW(string file, out IntPtr result, uint desired, uint options, uint reserved);
        [DllImport("advapi32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
        static extern int RegOpenKeyExW(IntPtr key, string subkey, uint options, uint desired, out IntPtr result);
        [DllImport("advapi32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
        static extern int RegQueryValueExW(IntPtr key, string name, IntPtr reserved, out uint type, byte[] data, ref uint length);
        [DllImport("advapi32.dll", ExactSpelling=true)] static extern int RegCloseKey(IntPtr key);
        static bool ReadDword(IntPtr description, string name, out uint value) {
            var bytes = new byte[4]; uint length = 4, type;
            int status = RegQueryValueExW(description, name, IntPtr.Zero, out type, bytes, ref length);
            value = 0;
            if (status == 2) return false;
            if (status != 0) throw new Win32Exception(status);
            if (type != 4 || length != 4) throw new IOException("Copied BCD description flag is not a DWORD.");
            value = BitConverter.ToUInt32(bytes, 0); return true;
        }
        public static CopiedBcdDescription Read(string file) {
            IntPtr root = IntPtr.Zero, description = IntPtr.Zero;
            try {
                // KEY_READ, REG_PROCESS_APPKEY. No predefined registry root,
                // writable access, RegLoadKey or RegUnLoadKey is used.
                int status = RegLoadAppKeyW(file, out root, 0x20019, 1, 0);
                if (status != 0) throw new Win32Exception(status);
                status = RegOpenKeyExW(root, "Description", 0, 0x20019, out description);
                if (status == 2) return new CopiedBcdDescription();
                if (status != 0) throw new Win32Exception(status);
                var result = new CopiedBcdDescription();
                result.HasSystem = ReadDword(description, "System", out result.System);
                result.HasTreatAsSystem = ReadDword(description, "TreatAsSystem", out result.TreatAsSystem);
                return result;
            } finally {
                if (description != IntPtr.Zero) RegCloseKey(description);
                if (root != IntPtr.Zero) RegCloseKey(root);
            }
        }
    }
}
'@
        }
        $stream.Dispose()
        $description = [NskTsh.InstallerVm.CopiedBcdDescription]::Read($copy)
        $stream = [IO.File]::Open($copy, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
        Assert-VmGateCondition ((Get-FileHash -InputStream $stream -Algorithm SHA256).Hash -ieq $ExpectedSha256 -and [NskTsh.InstallerVm.FileIdentity]::Read($copy).Id -ceq $ExpectedFileId) 'Copied BCD changed during read-only application-hive inspection.'
        return [ordered]@{ path = $copy; sha256 = $ExpectedSha256.ToLowerInvariant(); file_id = $ExpectedFileId; system_present = $description.HasSystem; system = $description.System; treat_as_system_present = $description.HasTreatAsSystem; treat_as_system = $description.TreatAsSystem; access = 'KEY_READ'; process_private = $true }
    } finally { $stream.Dispose() }
}

function Assert-VmGateOwner {
    [void](Get-VmGatePath $script:VmGate.work)
    $owner = Read-VmGateJson $script:VmGate.owner_path
    Assert-VmGateCondition ($owner.format -ceq 'nsktsh-disposable-installer-vm' -and $owner.nonce -ceq $script:VmGate.nonce -and $owner.work_directory -ceq $script:VmGate.work -and $owner.vhd_path -ceq $script:VmGate.vhd_path -and $owner.vm_name -ceq $script:VmGate.vm_name) 'Workspace ownership changed.'
}

function Write-VmGateEvent {
    param([string]$Name, $Details)
    if ($null -eq $script:VmGate.journal) { return }
    $event = [ordered]@{ utc = [DateTime]::UtcNow.ToString('o'); event = $Name; details = $Details }
    $script:VmGate.journal.WriteLine(($event | ConvertTo-Json -Depth 10 -Compress))
    $script:VmGate.journal.Flush()
    Write-Host ('INSTALLER_VM event=' + $Name)
}

function Get-VmGateDiskRecord {
    param($Disk)
    return [ordered]@{ number = [uint32]$Disk.Number; unique_id = [string]$Disk.UniqueId; path = [string]$Disk.Path; object_id = [string]$Disk.ObjectId; size = [uint64]$Disk.Size; partition_style = [string]$Disk.PartitionStyle; partition_count = [uint32]$Disk.NumberOfPartitions; bus_type_value = [uint16]$Disk.CimInstanceProperties['BusType'].Value; is_boot = [bool]$Disk.IsBoot; is_system = [bool]$Disk.IsSystem; is_read_only = [bool]$Disk.IsReadOnly }
}

function Get-VmGateExpectedParent {
    param([hashtable]$Context)
    if (-not $Context.ContainsKey('expected_parent')) { return $null }
    $parent = $Context.expected_parent
    Assert-VmGateCondition ($null -ne $parent) 'An explicitly supplied parent binding cannot be empty.'
    $path = Get-VmGatePath ([string]$parent.path)
    $work = Get-VmGatePath ([string]$Context.work)
    Assert-VmGateChild $path $work
    Assert-VmGateCondition ($path -ceq [string]$parent.path -and $path -ine (Get-VmGatePath ([string]$Context.vhd_path)) -and
        [string]$parent.file_id -cmatch '^[a-f0-9]{8}:[a-f0-9]{16}$' -and [guid]$parent.vhd_identifier -ne [guid]::Empty -and
        [long]$parent.length -gt 0 -and [long]$parent.last_write_utc_ticks -gt 0 -and [long]$parent.last_write_utc_ticks -le [DateTime]::MaxValue.Ticks) 'Parent binding is incomplete, noncanonical or refers to the child.'
    return $parent
}

function Assert-VmGateVhdRecord {
    param($Vhd, [string]$Path, [string]$ExpectedIdentifier, $ExpectedParent = $null)
    Assert-VmGateCondition ((Get-VmGatePath ([string]$Vhd.Path)) -ieq $Path -and [string]$Vhd.DiskIdentifier -ceq $ExpectedIdentifier -and [guid]$ExpectedIdentifier -ne [guid]::Empty -and [uint64]$Vhd.Size -eq 64GB -and [string]$Vhd.VhdFormat -ceq 'VHDX') 'VHD metadata differs from the owned disk.'
    if ($null -eq $ExpectedParent) {
        Assert-VmGateCondition ([string]$Vhd.VhdType -ceq 'Dynamic' -and [string]::IsNullOrEmpty([string]$Vhd.ParentPath)) 'An ordinary owned VHD must be dynamic and have no parent.'
    } else {
        Assert-VmGateCondition ([string]$Vhd.VhdType -ceq 'Differencing' -and -not [string]::IsNullOrEmpty([string]$Vhd.ParentPath) -and
            (Get-VmGatePath ([string]$Vhd.ParentPath)) -ieq [string]$ExpectedParent.path) 'Child VHD does not have the exact pinned direct parent.'
    }
}

function Assert-VmGateParentVhdRecord {
    param($Expected, $Vhd, $Identity, $File)
    Assert-VmGateCondition ($Identity.Links -eq 1 -and $Identity.Id -ceq $Expected.file_id -and [long]$File.Length -eq [long]$Expected.length -and [long]$File.LastWriteTimeUtc.Ticks -eq [long]$Expected.last_write_utc_ticks) 'Preserved parent file identity, length or modification time changed.'
    Assert-VmGateCondition ((Get-VmGatePath ([string]$Vhd.Path)) -ieq [string]$Expected.path -and [string]$Vhd.DiskIdentifier -ceq [string]$Expected.vhd_identifier -and
        [uint64]$Vhd.Size -eq 64GB -and [string]$Vhd.VhdFormat -ceq 'VHDX' -and [string]$Vhd.VhdType -ceq 'Dynamic' -and [string]::IsNullOrEmpty([string]$Vhd.ParentPath)) 'Preserved parent is not the exact unchained dynamic 64 GiB VHDX.'
}

function Assert-VmGateVhd {
    Assert-VmGateOwner
    $path = Get-VmGatePath $script:VmGate.vhd_path
    Assert-VmGateChild $path $script:VmGate.work
    $identity = [NskTsh.InstallerVm.FileIdentity]::Read($path)
    Assert-VmGateCondition ($identity.Links -eq 1 -and $identity.Id -ceq $script:VmGate.vhd_file_id) 'Backing file identity changed.'
    $parent = Get-VmGateExpectedParent $script:VmGate
    $vhds = @(Hyper-V\Get-VHD -Path $path -ErrorAction Stop)
    Assert-VmGateCondition ($vhds.Count -eq 1) 'VHD lookup is ambiguous.'
    $vhd = $vhds[0]
    Assert-VmGateVhdRecord $vhd $path $script:VmGate.vhd_identifier $parent
    if ($null -ne $parent) {
        $parentIdentity = [NskTsh.InstallerVm.FileIdentity]::Read($parent.path)
        $parentFile = [IO.FileInfo]::new($parent.path)
        $parentVhds = @(Hyper-V\Get-VHD -Path $parent.path -ErrorAction Stop)
        Assert-VmGateCondition ($parentVhds.Count -eq 1) 'Direct parent VHD lookup is ambiguous.'
        Assert-VmGateParentVhdRecord $parent $parentVhds[0] $parentIdentity $parentFile
    }
    return $vhd
}

function Assert-VmGateDisk {
    param([switch]$Raw, [switch]$ReadOnly)
    $vhd = Assert-VmGateVhd
    $record = $script:VmGate.disk
    Assert-VmGateCondition ($vhd.Attached -and [uint32]$vhd.DiskNumber -eq $record.number) 'VHD is not mounted on its recorded disk.'
    $reverse = @(Hyper-V\Get-VHD -DiskNumber $record.number -ErrorAction Stop)
    $bound = @($vhd | Storage\Get-Disk -ErrorAction Stop)
    $numbers = @(Storage\Get-Disk -Number $record.number -ErrorAction Stop)
    Assert-VmGateCondition ($reverse.Count -eq 1 -and $bound.Count -eq 1 -and $numbers.Count -eq 1 -and (Get-VmGatePath ([string]$reverse[0].Path)) -ieq $script:VmGate.vhd_path -and [string]$reverse[0].DiskIdentifier -ceq $script:VmGate.vhd_identifier) 'Independent VHD/disk lookup differs.'
    $disk = $numbers[0]
    Assert-VmGateCondition ($script:VmGate.previous_disk_numbers -notcontains [uint32]$disk.Number -and @($script:VmGate.previous_disks | Where-Object { $_.unique_id -ceq [string]$disk.UniqueId -or $_.path -ceq [string]$disk.Path -or $_.object_id -ceq [string]$disk.ObjectId }).Count -eq 0) 'The mounted disk existed before this invocation.'
    foreach ($property in @('UniqueId','Path','ObjectId')) {
        Assert-VmGateCondition (-not [string]::IsNullOrWhiteSpace([string]$disk.$property) -and [string]$disk.$property -ceq [string]$bound[0].$property) 'Mounted disk identity is empty or ambiguous.'
    }
    Assert-VmGateCondition ([string]$disk.UniqueId -ceq $record.unique_id -and [string]$disk.Path -ceq $record.path -and [string]$disk.ObjectId -ceq $record.object_id -and [uint32]$bound[0].Number -eq $record.number -and [uint64]$disk.Size -eq 64GB -and [uint16]$disk.CimInstanceProperties['BusType'].Value -eq 15 -and -not $disk.IsBoot -and -not $disk.IsSystem -and -not $disk.IsOffline -and [bool]$disk.IsReadOnly -eq $ReadOnly.IsPresent) 'Disk is not the recorded non-system file-backed volume.'
    if ($Raw) { Assert-VmGateCondition ([string]$disk.PartitionStyle -ceq 'RAW' -and [uint32]$disk.NumberOfPartitions -eq 0) 'Only a new empty RAW disk may be initialized.' }
    return $disk
}

function Mount-VmGateVhd {
    param([switch]$ReadOnly)
    $vhd = Assert-VmGateVhd
    Assert-VmGateCondition (-not $vhd.Attached) 'Owned VHD is already attached.'
    $script:VmGate.previous_disks = @(Storage\Get-Disk -ErrorAction Stop | ForEach-Object { Get-VmGateDiskRecord $_ })
    $script:VmGate.previous_disk_numbers = @($script:VmGate.previous_disks | ForEach-Object { $_.number })
    $mounts = @(Hyper-V\Mount-VHD -Path $script:VmGate.vhd_path -NoDriveLetter -ReadOnly:$ReadOnly.IsPresent -PassThru -ErrorAction Stop)
    $script:VmGate.vhd_mounted = $true
    Assert-VmGateCondition ($mounts.Count -eq 1 -and (Get-VmGatePath ([string]$mounts[0].Path)) -ieq $script:VmGate.vhd_path -and [string]$mounts[0].DiskIdentifier -ceq $script:VmGate.vhd_identifier) 'Mount returned an unexpected VHD.'
    $disks = @($mounts[0] | Storage\Get-Disk -ErrorAction Stop)
    Assert-VmGateCondition ($disks.Count -eq 1 -and [uint32]$disks[0].Number -eq [uint32]$mounts[0].DiskNumber) 'Mount did not bind one visible disk.'
    $script:VmGate.disk = Get-VmGateDiskRecord $disks[0]
    [void](Assert-VmGateDisk -ReadOnly:$ReadOnly.IsPresent)
}

function Dismount-VmGateVhd {
    if (-not $script:VmGate.vhd_mounted) { return }
    [void](Assert-VmGateVhd)
    [void](Hyper-V\Dismount-VHD -Path $script:VmGate.vhd_path -ErrorAction Stop)
    Assert-VmGateCondition (-not (Assert-VmGateVhd).Attached) 'Owned VHD dismount was not confirmed.'
    $script:VmGate.vhd_mounted = $false
    Write-VmGateEvent 'owned-vhd-detached' @{}
}

function Get-VmGateFreeLetters {
    $used = @()
    $used += @(Storage\Get-Volume -ErrorAction Stop | ForEach-Object { [string]$_.DriveLetter })
    $used += @(Get-PSDrive -PSProvider FileSystem | ForEach-Object { [string]$_.Name })
    $used += @(Get-CimInstance Win32_LogicalDisk -ErrorAction Stop | ForEach-Object { [string]$_.DeviceID.TrimEnd(':') })
    return @([char[]]'FGHIJKLMNOPQRSTUV' | Where-Object { $used -notcontains [string]$_ } | ForEach-Object { [string]$_ })
}

function Assert-VmGatePartition {
    param($Record, [switch]$ReadOnly)
    [void](Assert-VmGateDisk -ReadOnly:$ReadOnly.IsPresent)
    $parts = @(Storage\Get-Partition -DiskNumber $script:VmGate.disk.number -PartitionNumber $Record.number -ErrorAction Stop)
    Assert-VmGateCondition ($parts.Count -eq 1) 'Partition lookup is ambiguous.'
    $part = $parts[0]
    Assert-VmGateCondition ([uint32]$part.DiskNumber -eq $script:VmGate.disk.number -and [string]$part.Guid -ieq $Record.guid -and [string]$part.GptType -ieq $Record.gpt_type -and [uint64]$part.Offset -eq $Record.offset -and [uint64]$part.Size -eq $Record.size -and -not $part.IsBoot -and -not $part.IsSystem) 'Partition is not the newly created owned partition.'
    if (-not [string]::IsNullOrEmpty([string]$Record.letter)) {
        $letters = @(Storage\Get-Partition -DriveLetter $Record.letter -ErrorAction Stop)
        Assert-VmGateCondition ($letters.Count -eq 1 -and [string]$letters[0].Guid -ieq $Record.guid -and [uint32]$letters[0].DiskNumber -eq $script:VmGate.disk.number -and [string]$part.DriveLetter -ieq $Record.letter) 'Partition drive letter was reassigned.'
    }
    return $part
}

function New-VmGatePartitionRecord {
    param($Partition, [string]$GptType, [string]$Letter = '')
    Assert-VmGateCondition ([uint32]$Partition.DiskNumber -eq $script:VmGate.disk.number -and [guid]$Partition.Guid -ne [guid]::Empty -and [string]$Partition.GptType -ieq $GptType) 'New partition identity differs.'
    return [ordered]@{ number = [uint32]$Partition.PartitionNumber; guid = [string]$Partition.Guid; gpt_type = $GptType; offset = [uint64]$Partition.Offset; size = [uint64]$Partition.Size; letter = $Letter }
}

function Get-VmGateInitialMsr {
    param($Disk, [object[]]$Partitions = @())
    # The caller has just initialized its independently bound new RAW VHD.
    # Windows can create an MSR during GPT initialization. Preserve that exact
    # partition instead of assuming initialization produced an empty layout.
    Assert-VmGateCondition ([string]$Disk.PartitionStyle -ceq 'GPT' -and -not $Disk.IsBoot -and -not $Disk.IsSystem -and -not $Disk.IsOffline -and -not $Disk.IsReadOnly) 'Freshly initialized disk is not a writable non-system GPT disk.'
    $parts = @($Partitions)
    Assert-VmGateCondition ($parts.Count -le 1 -and [uint32]$Disk.NumberOfPartitions -eq $parts.Count) 'Fresh GPT layout has unexpected or inconsistently reported partitions.'
    if ($parts.Count -eq 0) { return $null }
    $msr = $parts[0]
    Assert-VmGateCondition ([uint32]$msr.DiskNumber -eq [uint32]$Disk.Number -and [uint32]$msr.PartitionNumber -gt 0 -and [guid]$msr.Guid -ne [guid]::Empty -and [guid]$msr.GptType -eq [guid]'{e3c9e316-0b5c-4db8-817d-f92df00215ae}') 'Initial partition is not an identified MSR on the owned disk.'
    # Observed Windows initialization starts the MSR at LBA 34 and ends it
    # exactly at 16 MiB. Admit that specific header-shortened extent too.
    $headerShortenedMsr = [uint64]$msr.Offset -eq 17408 -and [uint64]$msr.Size -eq 16759808
    Assert-VmGateCondition (([uint64]$msr.Size -in @(16MB, 128MB) -or $headerShortenedMsr) -and [uint64]$Disk.Size -ge [uint64]$msr.Size -and [uint64]$msr.Offset -ge 17408 -and [uint64]$msr.Offset % 512 -eq 0 -and [uint64]$msr.Offset -le [uint64]$Disk.Size - [uint64]$msr.Size) 'Initial MSR has an unexpected size or extent.'
    $letter = [string]$msr.DriveLetter
    Assert-VmGateCondition (([string]::IsNullOrEmpty($letter) -or $letter -ceq [string][char]0) -and -not $msr.IsBoot -and -not $msr.IsSystem -and -not $msr.IsOffline -and -not $msr.IsReadOnly) 'Initial MSR has an access letter or an unsafe state.'
    return $msr
}

function Assert-VmGateMachine {
    Assert-VmGateOwner
    Assert-VmGateCondition ($script:VmGate.vm_id -ne [guid]::Empty) 'No created VM identity is available.'
    $machines = @(Hyper-V\Get-VM -Id $script:VmGate.vm_id -ErrorAction Stop)
    Assert-VmGateCondition ($machines.Count -eq 1) 'Created VM lookup is ambiguous.'
    $vm = $machines[0]
    Assert-VmGateCondition ($vm.Id -eq $script:VmGate.vm_id -and $script:VmGate.previous_vm_ids -notcontains $vm.Id -and $vm.Name -ceq $script:VmGate.vm_name -and [int]$vm.Generation -eq 2 -and [string]$vm.Notes -ceq $script:VmGate.nonce) 'VM identity differs from the new owned machine.'
    Assert-VmGateChild (Get-VmGatePath ([string]$vm.ConfigurationLocation)) $script:VmGate.work
    return $vm
}

function Quote-VmGateNativeArgument {
    param([string]$Value)
    Assert-VmGateCondition ($Value -notmatch '[\x00\r\n]') 'Native argument contains a control character.'
    $quoted = [regex]::Replace($Value, '(\\*)"', '$1$1\"')
    return '"' + [regex]::Replace($quoted, '(\\+)$', '$1$1') + '"'
}

function Invoke-VmGateNative {
    param([string]$Executable, [string[]]$Arguments, [string]$Name, [int]$MaximumSeconds = 1800,
        [int[]]$AllowedExitCodes = @(0), [switch]$PassThru)
    Assert-VmGateOwner
    $exe = Get-VmGatePath $Executable
    $signature = Get-AuthenticodeSignature -LiteralPath $exe
    Assert-VmGateCondition ($signature.Status -eq 'Valid' -and $signature.SignerCertificate.Subject -match 'O=Microsoft Corporation') 'A signed Microsoft deployment executable is required.'
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = $exe; $info.Arguments = ($Arguments | ForEach-Object { Quote-VmGateNativeArgument $_ }) -join ' '
    $outputDirectory = $script:VmGate.work
    if ($script:VmGate.ContainsKey('evidence_directory')) {
        $outputDirectory = Get-VmGatePath $script:VmGate.evidence_directory
        Assert-VmGateChild $outputDirectory $script:VmGate.work
    }
    $info.WorkingDirectory = $outputDirectory; $info.UseShellExecute = $false; $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true; $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::new(); $process.StartInfo = $info
    $started = $false
    try {
        Assert-VmGateCondition ($process.Start()) 'Cannot start deployment command.'
        $started = $true
        $handle = $process.Handle
        Assert-VmGateCondition ($handle -ne [IntPtr]::Zero) 'Cannot pin deployment process identity.'
        $stdout = $process.StandardOutput.ReadToEndAsync(); $stderr = $process.StandardError.ReadToEndAsync()
        $timer = [Diagnostics.Stopwatch]::StartNew()
        while (-not $process.WaitForExit(1000)) {
            if ($timer.Elapsed.TotalSeconds -ge $MaximumSeconds) {
                $process.Kill(); Assert-VmGateCondition ($process.WaitForExit(10000)) 'Deployment process termination could not be confirmed.'
                throw 'installer_vm_gate_failed: Deployment command timed out.'
            }
            if ([int]$timer.Elapsed.TotalSeconds % 20 -eq 0) { Write-Host ('INSTALLER_VM command=' + $Name + ' elapsed_seconds=' + [int]$timer.Elapsed.TotalSeconds) }
        }
        Write-VmGateNewText (Join-Path $outputDirectory ($Name + '-stdout.txt')) $stdout.Result
        Write-VmGateNewText (Join-Path $outputDirectory ($Name + '-stderr.txt')) $stderr.Result
        Write-VmGateEvent ('command-' + $Name) @{ executable = $exe; arguments = $Arguments; pid = $process.Id; exit_code = $process.ExitCode }
        Assert-VmGateCondition ($AllowedExitCodes -contains [int]$process.ExitCode) ('Deployment command failed: ' + $Name + ', exit=' + $process.ExitCode)
        if ($PassThru) {
            return [pscustomobject]@{ exit_code = [int]$process.ExitCode; pid = $process.Id; stdout_path = Join-Path $outputDirectory ($Name + '-stdout.txt'); stderr_path = Join-Path $outputDirectory ($Name + '-stderr.txt') }
        }
    } finally {
        if ($started -and -not $process.HasExited) {
            $process.Kill()
            Assert-VmGateCondition ($process.WaitForExit(10000)) 'Deployment process termination could not be confirmed.'
        }
        $process.Dispose()
    }
}

function Test-VmGateBcdCollision {
    param([int]$ExitCode, [string]$Output)
    if ($ExitCode -eq 0) { return $false }
    Assert-VmGateCondition ($ExitCode -eq 183 -and $Output -match 'Failed load key BCD00000000' -and $Output -match 'c0000035') 'BCDBoot failure is not the admitted offline store-name collision.'
    return $true
}

function Get-VmGatePrivateBcdPlan {
    param([string]$StorePath, [string]$EfiLetter, [string]$OsLetter, [guid]$LoaderId)
    Assert-VmGateCondition ($EfiLetter -cmatch '^[F-V]$' -and $OsLetter -cmatch '^[F-V]$' -and $EfiLetter -cne $OsLetter -and $LoaderId -ne [guid]::Empty) 'BCD plan requires distinct explicitly owned EFI/OS letters.'
    Assert-VmGateCondition ($StorePath -cmatch ('^' + $EfiLetter + ':\\EFI\\Microsoft\\Boot\\BCD\.pending-[0-9a-f]{32}$')) 'BCD store is outside the new owned EFI filename.'
    $loader = $LoaderId.ToString('B')
    $commands = @(
        ,@('/createstore', $StorePath)
        ,@('/store', $StorePath, '/create', '{bootmgr}', '/d', 'Windows Boot Manager')
        ,@('/store', $StorePath, '/set', '{bootmgr}', 'path', '\EFI\Microsoft\Boot\bootmgfw.efi')
        ,@('/store', $StorePath, '/create', $loader, '/d', 'Windows 11 Enterprise Evaluation', '/application', 'osloader')
        ,@('/store', $StorePath, '/set', $loader, 'path', '\Windows\System32\winload.efi')
        ,@('/store', $StorePath, '/set', $loader, 'systemroot', '\Windows')
        ,@('/store', $StorePath, '/default', $loader)
        ,@('/store', $StorePath, '/displayorder', $loader)
        ,@('/store', $StorePath, '/timeout', '0')
        ,@('/store', $StorePath, '/enum', 'all', '/v')
    )
    return ,$commands
}

function Assert-VmGateBcdStoreIdentity {
    param([string]$ReturnedPath, [string]$ExpectedPath)
    Assert-VmGatePrivateBcdArguments @('/store', $ExpectedPath, '/enum', 'all') $ExpectedPath
    # The BCD provider returns the NT path form for an explicitly opened file.
    # Compare only these two spellings of this one expected store.
    Assert-VmGateCondition (-not [string]::IsNullOrEmpty($ReturnedPath) -and
        ($ReturnedPath.Equals($ExpectedPath, [StringComparison]::OrdinalIgnoreCase) -or
        $ReturnedPath.Equals('\??\' + $ExpectedPath, [StringComparison]::OrdinalIgnoreCase))) 'BCD provider returned another store or the default system store.'
}

function Get-VmGateQualifiedBcdBindings {
    param([guid]$DiskGuid, [guid]$EfiGuid, [guid]$OsGuid, [guid]$LoaderGuid)
    $bootManager = [guid]'{9dea862c-5cdd-4e70-acc1-f32b344d4795}'
    Assert-VmGateCondition ($DiskGuid -ne [guid]::Empty -and $EfiGuid -ne [guid]::Empty -and $OsGuid -ne [guid]::Empty -and $EfiGuid -ne $OsGuid -and $LoaderGuid -ne [guid]::Empty -and $LoaderGuid -ne $bootManager) 'Qualified BCD bindings require an actual GPT disk and distinct owned partitions.'
    return @(
        [pscustomobject]@{ object_id = $bootManager.ToString('B'); element_type = [uint32]0x11000001; disk_guid = $DiskGuid.ToString('B'); partition_guid = $EfiGuid.ToString('B') }
        [pscustomobject]@{ object_id = $LoaderGuid.ToString('B'); element_type = [uint32]0x11000001; disk_guid = $DiskGuid.ToString('B'); partition_guid = $OsGuid.ToString('B') }
        [pscustomobject]@{ object_id = $LoaderGuid.ToString('B'); element_type = [uint32]0x21000001; disk_guid = $DiskGuid.ToString('B'); partition_guid = $OsGuid.ToString('B') }
    )
}

function Open-VmGatePrivateBcdObject {
    param([string]$StorePath, [guid]$ObjectId)
    Assert-VmGatePrivateBcdArguments @('/store', $StorePath, '/enum', 'all') $StorePath
    Assert-VmGateCondition ($ObjectId -ne [guid]::Empty) 'An explicit BCD object ID is required.'
    $opened = Invoke-CimMethod -Namespace root/WMI -ClassName BcdStore -MethodName OpenStore -Arguments @{ File = $StorePath } -OperationTimeoutSec 30 -ErrorAction Stop
    Assert-VmGateCondition ($opened.ReturnValue -is [bool] -and $opened.ReturnValue) 'Cannot open the explicitly named private BCD store.'
    Assert-VmGateBcdStoreIdentity ([string]$opened.Store.FilePath) $StorePath
    $result = Invoke-CimMethod -InputObject $opened.Store -MethodName OpenObject -Arguments @{ Id = $ObjectId.ToString('B') } -OperationTimeoutSec 30 -ErrorAction Stop
    Assert-VmGateCondition ($result.ReturnValue -is [bool] -and $result.ReturnValue -and [guid]$result.Object.Id -eq $ObjectId) 'Private BCD object identity differs.'
    Assert-VmGateBcdStoreIdentity ([string]$result.Object.StoreFilePath) $StorePath
    return $result.Object
}

function Get-VmGatePrivateBcdDefaultLoader {
    param([string]$StorePath)
    $bootManager = [guid]'{9dea862c-5cdd-4e70-acc1-f32b344d4795}'
    $object = Open-VmGatePrivateBcdObject $StorePath $bootManager
    $read = Invoke-CimMethod -InputObject $object -MethodName GetElementWithFlags -Arguments @{ Type = [uint32]0x23000003; Flags = [uint32]1 } -OperationTimeoutSec 30 -ErrorAction Stop
    Assert-VmGateCondition ($read.ReturnValue -is [bool] -and $read.ReturnValue) 'Explicit BCD default-loader read failed.'
    Assert-VmGateBcdStoreIdentity ([string]$read.Element.StoreFilePath) $StorePath
    Assert-VmGateCondition ([guid]$read.Element.ObjectId -eq $bootManager -and [uint32]$read.Element.Type -eq [uint32]0x23000003 -and [guid]$read.Element.Id -ne [guid]::Empty -and [guid]$read.Element.Id -ne $bootManager) 'Explicit BCD default-loader binding is invalid.'
    return [guid]$read.Element.Id
}

function Assert-VmGateQualifiedBcdElement {
    param($Element, $Binding, [string]$StorePath)
    Assert-VmGateBcdStoreIdentity ([string]$Element.StoreFilePath) $StorePath
    Assert-VmGateCondition ([guid]$Element.ObjectId -eq [guid]$Binding.object_id -and [uint32]$Element.Type -eq [uint32]$Binding.element_type) 'Qualified BCD element identity differs.'
    $device = $Element.Device
    Assert-VmGateCondition ($device.CimClass.CimClassName -ceq 'BcdDeviceQualifiedPartitionData' -and [uint32]$device.DeviceType -eq 6 -and [uint32]$device.PartitionStyle -eq 1 -and [string]::IsNullOrEmpty([string]$device.AdditionalOptions) -and [guid]$device.DiskSignature -eq [guid]$Binding.disk_guid -and [guid]$device.PartitionIdentifier -eq [guid]$Binding.partition_guid) 'BCD device is not the exact owned GPT qualified partition.'
}

function Get-VmGateQualifiedBcdEvidence {
    param([string]$StorePath, $Binding)
    $object = Open-VmGatePrivateBcdObject $StorePath ([guid]$Binding.object_id)
    $read = Invoke-CimMethod -InputObject $object -MethodName GetElementWithFlags -Arguments @{ Type = [uint32]$Binding.element_type; Flags = [uint32]1 } -OperationTimeoutSec 30 -ErrorAction Stop
    Assert-VmGateCondition ($read.ReturnValue -is [bool] -and $read.ReturnValue) 'Qualified BCD element readback failed.'
    Assert-VmGateQualifiedBcdElement $read.Element $Binding $StorePath
    return [ordered]@{ store_path = $StorePath; object_id = $Binding.object_id; element_type = $Binding.element_type; device_type = 6; partition_style = 1; disk_guid = $Binding.disk_guid; partition_guid = $Binding.partition_guid }
}

function Assert-VmGatePrivateBcdArguments {
    param([string[]]$Arguments, [string]$StorePath)
    Assert-VmGateCondition ($StorePath -cmatch '^[F-V]:\\EFI\\Microsoft\\Boot\\BCD(?:\.pending-[0-9a-f]{32})?$') 'Explicit BCD target is outside the owned EFI path.'
    if ($Arguments.Count -eq 2 -and $Arguments[0] -ceq '/createstore') {
        Assert-VmGateCondition ($Arguments[1] -ceq $StorePath -and $StorePath.Contains('.pending-')) 'CreateStore must name the new pending file.'
        return
    }
    Assert-VmGateCondition ($Arguments.Count -ge 4 -and $Arguments[0] -ceq '/store' -and $Arguments[1] -ceq $StorePath -and $Arguments[2] -cin @('/create','/set','/default','/displayorder','/timeout','/enum')) 'BCD command omitted its explicit private store or uses an unsupported operation.'
    foreach ($argument in $Arguments) {
        Assert-VmGateCondition ($argument -cnotin @('/sysstore','/export','/import','/bootsequence')) 'A system-store or firmware operation is forbidden.'
    }
}

function Get-VmGateBootFileEvidence {
    param($EfiPartition, $OsPartition)
    [void](Assert-VmGatePartition $EfiPartition)
    [void](Assert-VmGatePartition $OsPartition)
    $osRoot = $OsPartition.letter + ':\'
    $efiRoot = $EfiPartition.letter + ':\'
    $source = Get-VmGatePath (Join-Path $osRoot 'Windows/Boot/EFI/bootmgfw.efi')
    $sourceSignature = Get-AuthenticodeSignature -LiteralPath $source
    Assert-VmGateCondition ($sourceSignature.Status -eq 'Valid' -and $sourceSignature.SignerCertificate.Subject -match 'O=Microsoft Corporation') 'Offline OS boot manager is not Microsoft signed.'
    $sourceHash = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
    $files = @()
    foreach ($relative in @('EFI/Microsoft/Boot/bootmgfw.efi','EFI/Boot/bootx64.efi')) {
        $path = Get-VmGatePath (Join-Path $efiRoot $relative)
        $signature = Get-AuthenticodeSignature -LiteralPath $path
        $hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
        Assert-VmGateCondition ($signature.Status -eq 'Valid' -and $signature.SignerCertificate.Subject -match 'O=Microsoft Corporation' -and $hash -ceq $sourceHash) 'Owned EFI boot file differs from the signed offline OS source.'
        $files += [ordered]@{ relative_path = $relative; sha256 = $hash.ToLowerInvariant(); signer = $signature.SignerCertificate.Subject }
    }
    $loader = Get-VmGatePath (Join-Path $osRoot 'Windows/System32/winload.efi')
    $loaderSignature = Get-AuthenticodeSignature -LiteralPath $loader
    Assert-VmGateCondition ($loaderSignature.Status -eq 'Valid' -and $loaderSignature.SignerCertificate.Subject -match 'O=Microsoft Corporation') 'Offline OS loader is not Microsoft signed.'
    $files += [ordered]@{ relative_path = 'Windows/System32/winload.efi'; sha256 = (Get-FileHash -LiteralPath $loader -Algorithm SHA256).Hash.ToLowerInvariant(); signer = $loaderSignature.SignerCertificate.Subject }
    return ,$files
}

function Repair-VmGatePrivateBcd {
    param($EfiPartition, $OsPartition)
    $bootFiles = Get-VmGateBootFileEvidence $EfiPartition $OsPartition
    $recoveryNonce = [guid]::NewGuid().ToString('N')
    $directory = Get-VmGatePath (Join-Path ($EfiPartition.letter + ':\') 'EFI/Microsoft/Boot')
    $pending = Join-Path $directory ('BCD.pending-' + $recoveryNonce)
    $final = Join-Path $directory 'BCD'
    Assert-VmGateCondition (-not (Test-Path -LiteralPath $pending)) 'Private BCD pending filename is occupied.'
    $preserved = @()
    foreach ($name in @('BCD','BCD.LOG','BCD.LOG1','BCD.LOG2')) {
        [void](Assert-VmGatePartition $EfiPartition)
        $path = Get-VmGatePath (Join-Path $directory $name)
        if (-not (Test-Path -LiteralPath $path)) { continue }
        $item = Get-Item -LiteralPath $path -Force -ErrorAction Stop
        $identity = [NskTsh.InstallerVm.FileIdentity]::Read($path)
        Assert-VmGateCondition (-not $item.PSIsContainer -and $item.Length -le 16MB -and $identity.Links -eq 1) 'Partial BCD file has an unsafe type or size.'
        $hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
        $archive = Get-VmGatePath ($path + '.failed-' + $recoveryNonce)
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $archive)) 'Partial BCD archive filename is occupied.'
        [IO.File]::Move($path, $archive)
        [void](Assert-VmGatePartition $EfiPartition)
        [void](Get-VmGatePath $archive)
        $archived = Get-Item -LiteralPath $archive -Force -ErrorAction Stop
        $archiveIdentity = [NskTsh.InstallerVm.FileIdentity]::Read($archive)
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $path) -and -not $archived.PSIsContainer -and $archiveIdentity.Links -eq 1 -and $archived.Length -eq $item.Length -and (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ceq $hash) 'Preserved BCD file bytes, ownership or type changed.'
        $preserved += [ordered]@{ original_name = $name; archive_name = [IO.Path]::GetFileName($archive); size_bytes = $archived.Length; sha256 = $hash.ToLowerInvariant(); original_file_id = $identity.Id; archive_file_id = $archiveIdentity.Id }
    }
    $loader = [guid]::NewGuid()
    $plan = Get-VmGatePrivateBcdPlan $pending $EfiPartition.letter $OsPartition.letter $loader
    $index = 0
    foreach ($arguments in $plan) {
        [void](Assert-VmGatePartition $EfiPartition)
        [void](Assert-VmGatePartition $OsPartition)
        Assert-VmGatePrivateBcdArguments $arguments $pending
        Invoke-VmGateNative (Join-Path $env:SystemRoot 'System32/bcdedit.exe') $arguments ('bcd-private-' + $index.ToString('00')) 60
        ++$index
    }
    $disk = Assert-VmGateDisk
    Assert-VmGateCondition ([string]$disk.PartitionStyle -ceq 'GPT' -and [guid]$disk.Guid -ne [guid]::Empty) 'The owned disk has no actual GPT disk GUID.'
    $diskGuid = [guid]$disk.Guid
    $bindings = @(Get-VmGateQualifiedBcdBindings $diskGuid ([guid]$EfiPartition.guid) ([guid]$OsPartition.guid) $loader)
    $pendingQualified = @()
    foreach ($binding in $bindings) {
        [void](Assert-VmGatePartition $EfiPartition)
        [void](Assert-VmGatePartition $OsPartition)
        Assert-VmGateCondition ([guid](Assert-VmGateDisk).Guid -eq $diskGuid) 'Owned GPT disk GUID changed before BCD binding.'
        $object = Open-VmGatePrivateBcdObject $pending ([guid]$binding.object_id)
        $written = Invoke-CimMethod -InputObject $object -MethodName SetQualifiedPartitionDeviceElement -Arguments @{
            Type = [uint32]$binding.element_type; PartitionStyle = [uint32]1
            DiskSignature = [string]$binding.disk_guid; PartitionIdentifier = [string]$binding.partition_guid
        } -OperationTimeoutSec 30 -ErrorAction Stop
        Assert-VmGateCondition ($written.ReturnValue -is [bool] -and $written.ReturnValue) 'Explicit qualified GPT partition binding failed.'
        $pendingQualified += Get-VmGateQualifiedBcdEvidence $pending $binding
    }
    [void](Assert-VmGatePartition $EfiPartition)
    Assert-VmGateCondition (-not (Test-Path -LiteralPath $final)) 'Final BCD filename reappeared before publication.'
    [IO.File]::Move($pending, $final)
    foreach ($suffix in @('.LOG','.LOG1','.LOG2')) {
        $pendingLog = Get-VmGatePath ($pending + $suffix)
        if (Test-Path -LiteralPath $pendingLog) {
            $finalLog = Get-VmGatePath ($final + $suffix)
            Assert-VmGateCondition (-not (Test-Path -LiteralPath $finalLog) -and [NskTsh.InstallerVm.FileIdentity]::Read($pendingLog).Links -eq 1) 'New private BCD log destination is occupied or unsafe.'
            [IO.File]::Move($pendingLog, $finalLog)
        }
    }
    $enumerate = @('/store', $final, '/enum', 'all', '/v')
    Assert-VmGatePrivateBcdArguments $enumerate $final
    $outcome = Invoke-VmGateNative (Join-Path $env:SystemRoot 'System32/bcdedit.exe') $enumerate 'bcd-private-final-enum' 60 -PassThru
    $enumeration = [IO.File]::ReadAllText($outcome.stdout_path)
    Assert-VmGateCondition ($enumeration.IndexOf($loader.ToString('B'), [StringComparison]::OrdinalIgnoreCase) -ge 0 -and $enumeration.IndexOf('\Windows\System32\winload.efi', [StringComparison]::OrdinalIgnoreCase) -ge 0 -and $enumeration -notmatch '(?i)\bvhd=|\blocate=|\.vhdx?\b') 'Private BCD enumeration contains a native VHD/locate reference or omitted its loader.'
    $finalQualified = @()
    foreach ($binding in $bindings) {
        [void](Assert-VmGatePartition $EfiPartition)
        [void](Assert-VmGatePartition $OsPartition)
        $finalQualified += Get-VmGateQualifiedBcdEvidence $final $binding
    }
    return [ordered]@{ method = 'new-explicit-non-system-qualified-gpt-store'; nonce = $recoveryNonce; loader_id = $loader.ToString('D'); gpt_disk_guid = $diskGuid.ToString('D'); preserved = $preserved; boot_files = $bootFiles; configured_commands = $index; pending_qualified_devices = $pendingQualified; final_qualified_devices = $finalQualified; bcd_sha256 = (Get-FileHash -LiteralPath $final -Algorithm SHA256).Hash.ToLowerInvariant() }
}

function Copy-VmGateInput {
    param([string]$Source, [string]$Destination, [string]$Sha256)
    $sourcePath = Get-VmGatePath $Source
    [void](Get-VmGatePath $Destination)
    $identity = [NskTsh.InstallerVm.FileIdentity]::Read($sourcePath)
    Assert-VmGateCondition ($identity.Links -eq 1 -and $Sha256 -match '^[0-9a-fA-F]{64}$') 'Input has an invalid hash or multiple hard links.'
    $reader = [IO.File]::Open($sourcePath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    try {
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Destination))
        $writer = [IO.File]::Open($Destination, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
        try { $reader.CopyTo($writer, 65536); $writer.Flush() } finally { $writer.Dispose() }
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash -ieq $Sha256 -and [NskTsh.InstallerVm.FileIdentity]::Read($sourcePath).Id -ceq $identity.Id) 'Input snapshot hash or identity differs.'
    } finally { $reader.Dispose() }
}

function Get-VmGateStagedFiles {
    param($Contract, [string]$Bundle)
    foreach ($name in @('baseline_msi','candidate_msi','failure_transform','runtime_auditor')) {
        $entry = $Contract.inputs.$name
        if ([string]$entry.path -notmatch '^[A-Za-z]:') {
            $entry.path = 'C:/NskTshInstallerInput/' + (Get-VmGateRelativePath ([string]$entry.path))
        }
    }
    if ([string]$Contract.fixture_tools.directory -ceq 'fixture-tools') { $Contract.fixture_tools.directory = 'C:/NskTshInstallerInput/fixture-tools' }
    Assert-VmGateCondition ($Contract.schema_version -eq 1 -and ([string]$Contract.working_root).Replace('\', '/') -ceq 'C:/NskTshInstallerGate' -and ([string]$Contract.fixture_tools.directory).Replace('\', '/') -ceq 'C:/NskTshInstallerInput/fixture-tools' -and [string]$Contract.fixture_tools.executable -ceq 'TsunamiUiInstallerLifecycleFixture.exe') 'Guest contract layout differs.'
    $files = [Collections.Generic.List[object]]::new(); $names = @{}; [long]$total = 0
    foreach ($name in @('baseline_msi','candidate_msi','failure_transform','runtime_auditor')) {
        $entry = $Contract.inputs.$name
        $files.Add([pscustomobject]@{ relative = Get-VmGateInputRelative ([string]$entry.path); sha256 = [string]$entry.sha256 })
    }
    foreach ($entry in @($Contract.fixture_tools.files)) {
        $relative = Get-VmGateRelativePath ([string]$entry.relative_path)
        $files.Add([pscustomobject]@{ relative = 'fixture-tools/' + $relative; sha256 = [string]$entry.sha256 })
    }
    Assert-VmGateCondition ($files.Count -gt 4 -and $files.Count -le 1004) 'Input manifest file count is invalid.'
    foreach ($file in $files) {
        Assert-VmGateCondition (-not $names.ContainsKey($file.relative) -and $file.relative -notmatch '^(?i:Start-Gate\.ps1|Test-WindowsInstallerLifecycle\.ps1|guest-contract\.json|boot)(/|$)' -and $file.sha256 -match '^[0-9a-fA-F]{64}$') 'Input manifest has a duplicate/reserved path or invalid SHA.'
        $names[$file.relative] = $true
        $source = Get-VmGatePath (Join-Path $Bundle $file.relative)
        Assert-VmGateChild $source $Bundle
        $item = Get-Item -LiteralPath $source -Force -ErrorAction Stop
        Assert-VmGateCondition (-not $item.PSIsContainer -and $item.Length -gt 0 -and $item.Length -le 4GB -and $total -le 16GB - $item.Length) 'Input exceeds the fixture byte budget.'
        $total += $item.Length
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ieq $file.sha256) 'Input manifest SHA differs.'
    }
    Assert-VmGateCondition ($names.ContainsKey('fixture-tools/TsunamiUiInstallerLifecycleFixture.exe') -and $names.ContainsKey('fixture-tools/Qt6Core.dll')) 'Fixture executable and Qt must be bound.'
    return $files.ToArray()
}

function Get-VmGateAnswerFile {
    param([string]$ComputerName)
    Assert-VmGateCondition ($ComputerName -match '^NSKGATE[A-F0-9]{7}$') 'Unexpected guest computer name.'
    return @"
<?xml version="1.0" encoding="utf-8"?>
<unattend xmlns="urn:schemas-microsoft-com:unattend" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State">
  <settings pass="specialize">
    <component name="Microsoft-Windows-Shell-Setup" processorArchitecture="amd64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS"><ComputerName>$ComputerName</ComputerName></component>
  </settings>
  <settings pass="oobeSystem">
    <component name="Microsoft-Windows-Deployment" processorArchitecture="amd64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS"><Reseal><Mode>Audit</Mode><ForceShutdownNow>false</ForceShutdownNow></Reseal></component>
  </settings>
  <settings pass="auditUser">
    <component name="Microsoft-Windows-Deployment" processorArchitecture="amd64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS">
      <RunSynchronous><RunSynchronousCommand wcm:action="add"><Order>1</Order><Description>NskTSH installer gate</Description><Path>C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File C:\NskTshInstallerInput\Start-Gate.ps1</Path><WillReboot>Never</WillReboot></RunSynchronousCommand></RunSynchronous>
      <Reseal><Mode>Audit</Mode><ForceShutdownNow>true</ForceShutdownNow></Reseal>
    </component>
  </settings>
</unattend>
"@
}

function Get-VmGateGuestRepairCommand {
    param($Report, [guid]$DiskGuid, [guid]$EfiGuid, [guid]$OsGuid, [string]$Nonce)
    Assert-VmGateCondition ([guid]$Report.vm.id -ne [guid]::Empty -and [guid]$Report.vm.bios_guid -ne [guid]::Empty -and $Report.contract_sha256 -cmatch '^[a-fA-F0-9]{64}$' -and $DiskGuid -ne [guid]::Empty -and $EfiGuid -ne [guid]::Empty -and $OsGuid -ne [guid]::Empty -and $EfiGuid -ne $OsGuid -and $Nonce -cmatch '^[a-f0-9]{32}$') 'Guest-only repair hook identity is incomplete.'
    $arguments = @('-ExpectedVmId', ([guid]$Report.vm.id).ToString('D'), '-ExpectedBiosUuid', ([guid]$Report.vm.bios_guid).ToString('D'), '-ExpectedNonce', $Nonce,
        '-ExpectedContractSha256', $Report.contract_sha256, '-ExpectedDiskGuid', $DiskGuid.ToString('D'),
        '-ExpectedEfiPartitionGuid', $EfiGuid.ToString('D'), '-ExpectedOsPartitionGuid', $OsGuid.ToString('D'))
    $command = 'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File C:\NskTshInstallerInput\Repair-InstallerGuestBoot.ps1 ' + ($arguments -join ' ')
    return '@echo off' + [Environment]::NewLine + $command + [Environment]::NewLine + 'exit /b 0' + [Environment]::NewLine
}

function Install-VmGateGuestRepairHook {
    param($Report, $OsPartition)
    [void](Assert-VmGatePartition $OsPartition)
    $disk = Assert-VmGateDisk
    Assert-VmGateCondition ([guid]$disk.Guid -ne [guid]::Empty) 'Guest repair hook requires the actual owned GPT disk GUID.'
    $osRoot = $OsPartition.letter + ':\'
    $inputRoot = Get-VmGatePath (Join-Path $osRoot 'NskTshInstallerInput')
    foreach ($relative in @('boot','boot-repair')) {
        Assert-VmGateCondition (-not (Test-Path -LiteralPath (Get-VmGatePath (Join-Path $inputRoot $relative)))) 'Guest bootstrap or repair already ran.'
    }
    Assert-VmGateCondition (-not (Test-Path -LiteralPath (Get-VmGatePath (Join-Path $osRoot 'NskTshInstallerGate')))) 'Guest lifecycle already ran.'
    $source = Get-VmGatePath (Join-Path $PSScriptRoot 'Repair-InstallerGuestBoot.ps1')
    $sourceHash = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
    $repairPath = Get-VmGatePath (Join-Path $inputRoot 'Repair-InstallerGuestBoot.ps1')
    $handlerDirectory = Get-VmGatePath (Join-Path $osRoot 'Windows/Setup/Scripts')
    $handlerPath = Get-VmGatePath (Join-Path $handlerDirectory 'ErrorHandler.cmd')
    Assert-VmGateCondition (-not (Test-Path -LiteralPath $repairPath) -and -not (Test-Path -LiteralPath $handlerPath)) 'Existing guest repair hook files are preserved.'
    $command = Get-VmGateGuestRepairCommand $Report ([guid]$disk.Guid) ([guid]$Report.disk.efi.guid) ([guid]$OsPartition.guid) $script:VmGate.nonce
    [void][IO.Directory]::CreateDirectory($handlerDirectory)
    Copy-VmGateInput $source $repairPath $sourceHash
    Write-VmGateNewText $handlerPath $command
    return [ordered]@{ guest_script = 'C:/NskTshInstallerInput/Repair-InstallerGuestBoot.ps1'; script_sha256 = $sourceHash.ToLowerInvariant(); error_handler = 'C:/Windows/Setup/Scripts/ErrorHandler.cmd'; error_handler_sha256 = (Get-FileHash -LiteralPath $handlerPath -Algorithm SHA256).Hash.ToLowerInvariant(); disk_guid = ([guid]$disk.Guid).ToString('D'); efi_guid = $Report.disk.efi.guid; os_guid = $OsPartition.guid; vm_id = $Report.vm.id; nonce = $script:VmGate.nonce }
}

function Get-VmGateBootstrap {
    param([string]$ContractSha256, [string]$HarnessSha256, [string]$Nonce, [string]$ComputerName, [guid]$VmId)
    Assert-VmGateCondition ($ContractSha256 -match '^[A-Fa-f0-9]{64}$' -and $HarnessSha256 -match '^[A-Fa-f0-9]{64}$' -and $Nonce -match '^[A-Fa-f0-9]{32}$' -and $ComputerName -match '^NSKGATE[A-F0-9]{7}$' -and $VmId -ne [guid]::Empty) 'Bootstrap identity is invalid.'
    $template = @'
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$boot = 'C:\NskTshInstallerInput\boot'
[void][IO.Directory]::CreateDirectory($boot)
$outcome = [ordered]@{ schema_version = 1; nonce = '__NONCE__'; vm_id = '__VMID__'; contract_sha256 = '__CONTRACT__'; harness_sha256 = '__HARNESS__'; started_utc = [DateTime]::UtcNow.ToString('o'); exit_code = 1; error = '' }
$process = $null
try {
    if (Test-Path -LiteralPath (Join-Path $boot 'started.json')) { throw 'Bootstrap was already entered; refusing to repeat MSI operations.' }
    [IO.File]::WriteAllText((Join-Path $boot 'started.json'), ($outcome | ConvertTo-Json), [Text.UTF8Encoding]::new($false))
    $harness = 'C:\NskTshInstallerInput\Test-WindowsInstallerLifecycle.ps1'
    if ((Get-FileHash -LiteralPath $harness -Algorithm SHA256).Hash -ine '__HARNESS__') { throw 'Staged guest harness SHA differs.' }
    $ready = $false
    $timer = [Diagnostics.Stopwatch]::StartNew()
    while ($timer.Elapsed.TotalSeconds -lt 180) {
        try {
            $parameters = Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Virtual Machine\Guest\Parameters'
            if ([guid]$parameters.VirtualMachineId -eq [guid]'__VMID__') { $ready = $true; break }
        } catch { }
        Start-Sleep -Seconds 2
    }
    if (-not $ready) { throw 'Hyper-V integration VM identity did not become available.' }
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = 'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe'
    $info.Arguments = '-NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File C:\NskTshInstallerInput\Test-WindowsInstallerLifecycle.ps1 -ContractPath C:\NskTshInstallerInput\guest-contract.json -ExpectedContractSha256 __CONTRACT__ -ExpectedNonce __NONCE__ -ExpectedComputerName __COMPUTER__ -ExpectedVmId __VMID__'
    $info.WorkingDirectory = 'C:\NskTshInstallerInput'
    $info.UseShellExecute = $false; $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true; $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::new(); $process.StartInfo = $info
    if (-not $process.Start()) { throw 'Cannot start the bound guest harness.' }
    $nativeHandle = $process.Handle
    if ($nativeHandle -eq [IntPtr]::Zero) { throw 'Cannot pin guest harness process identity.' }
    $stdout = $process.StandardOutput.ReadToEndAsync(); $stderr = $process.StandardError.ReadToEndAsync()
    $timer.Restart()
    while (-not $process.WaitForExit(1000)) {
        if ($timer.Elapsed.TotalSeconds -ge 2400) {
            $process.Kill()
            if (-not $process.WaitForExit(10000)) { throw 'Guest harness termination could not be confirmed.' }
            throw 'Guest harness exceeded forty minutes.'
        }
    }
    $outcome.exit_code = [int]$process.ExitCode
    [IO.File]::WriteAllText((Join-Path $boot 'harness-stdout.txt'), $stdout.Result, [Text.UTF8Encoding]::new($false))
    [IO.File]::WriteAllText((Join-Path $boot 'harness-stderr.txt'), $stderr.Result, [Text.UTF8Encoding]::new($false))
} catch { $outcome.error = $_.Exception.Message }
finally {
    if ($null -ne $process) {
        if (-not $process.HasExited) { $process.Kill(); [void]$process.WaitForExit(10000) }
        if ($process.HasExited) { $outcome.exit_code = [int]$process.ExitCode }
        $process.Dispose()
    }
}
$outcome.finished_utc = [DateTime]::UtcNow.ToString('o')
[IO.File]::WriteAllText((Join-Path $boot 'finished.json'), ($outcome | ConvertTo-Json), [Text.UTF8Encoding]::new($false))
# Setup must reach the auditUser Reseal shutdown even when the gate failed.
exit 0
'@
    return $template.Replace('__CONTRACT__', $ContractSha256.ToLowerInvariant()).Replace('__HARNESS__', $HarnessSha256.ToLowerInvariant()).Replace('__NONCE__', $Nonce).Replace('__COMPUTER__', $ComputerName).Replace('__VMID__', $VmId.ToString('D'))
}

function Get-VmGateReadVolumePath {
    param([string]$Relative)
    [void](Get-VmGateRelativePath $Relative)
    $root = ([string]$script:VmGate.read_volume_root).Replace('/', '\')
    Assert-VmGateCondition (-not [string]::IsNullOrEmpty($root) -and $root.EndsWith('\', [StringComparison]::Ordinal)) 'A bound read-only volume root is required.'
    # Extended-length paths disable Win32 slash normalization. Keep every
    # .NET source path backslash-only, including paths made from bundle names.
    return [IO.Path]::Combine($root, $Relative.Replace('/', '\'))
}

function Copy-VmGateEvidenceTree {
    param([string]$SourceRoot, [string]$DestinationRoot)
    Assert-VmGateOwner
    Assert-VmGateChild (Get-VmGatePath $DestinationRoot) $script:VmGate.work
    Assert-VmGateCondition (-not (Test-Path -LiteralPath $DestinationRoot)) 'Evidence destination already exists.'
    $SourceRoot = $SourceRoot.Replace('/', '\')
    $allowed = @((Get-VmGateReadVolumePath 'NskTshInstallerInput/boot'), (Get-VmGateReadVolumePath 'NskTshInstallerInput/boot-repair'), (Get-VmGateReadVolumePath 'NskTshInstallerGate'))
    Assert-VmGateCondition ($allowed -contains $SourceRoot) 'Only the bound guest gate and boot directories may be collected.'
    $readRoot = $script:VmGate.read_volume_root.Replace('/', '\')
    $relativeRoot = $SourceRoot.Substring($readRoot.Length).TrimStart('\')
    $ancestor = $readRoot
    foreach ($component in $relativeRoot.Replace('\', '/').Split('/')) {
        $ancestor = [IO.Path]::Combine($ancestor, $component)
        try { $attributes = [IO.File]::GetAttributes($ancestor) }
        catch [IO.FileNotFoundException] { throw 'installer_vm_gate_failed: Guest bootstrap/evidence directory is absent.' }
        catch [IO.DirectoryNotFoundException] { throw 'installer_vm_gate_failed: Guest bootstrap/evidence directory is absent.' }
        Assert-VmGateCondition ($attributes.HasFlag([IO.FileAttributes]::Directory) -and -not $attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) 'Guest evidence has an unsafe ancestor.'
    }
    $pending = [Collections.Generic.Queue[object]]::new(); $pending.Enqueue([pscustomobject]@{ path = $SourceRoot; relative = '' })
    $files = [Collections.Generic.List[object]]::new(); [long]$total = 0; $count = 0
    while ($pending.Count -gt 0) {
        $directory = $pending.Dequeue()
        foreach ($path in [IO.Directory]::EnumerateFileSystemEntries($directory.path)) {
            Assert-VmGateCondition (++$count -le 20000) 'Guest evidence exceeds its traversal bound.'
            $relative = Get-VmGateRelativePath (($directory.relative + '/' + [IO.Path]::GetFileName($path)).TrimStart('/'))
            $attributes = [IO.File]::GetAttributes($path)
            Assert-VmGateCondition (-not $attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) 'Guest evidence contains a reparse point.'
            if ($attributes.HasFlag([IO.FileAttributes]::Directory)) { $pending.Enqueue([pscustomobject]@{ path = $path; relative = $relative }); continue }
            $length = [IO.FileInfo]::new($path).Length
            Assert-VmGateCondition ($length -le 128MB -and $total -le 2GB - $length) 'Guest evidence exceeds its byte budget.'
            $total += $length
            $files.Add([pscustomobject]@{ source = $path; relative = $relative; size_bytes = $length })
        }
    }
    [void][IO.Directory]::CreateDirectory($DestinationRoot)
    $records = [Collections.Generic.List[object]]::new()
    foreach ($file in $files) {
        $destination = Get-VmGatePath (Join-Path $DestinationRoot $file.relative)
        Assert-VmGateChild $destination $DestinationRoot
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($destination))
        $reader = [IO.File]::OpenRead($file.source)
        try {
            Assert-VmGateCondition ([NskTsh.InstallerVm.FileIdentity]::Read($file.source).Links -eq 1) 'Guest evidence has multiple hard links.'
            $sourceHash = (Get-FileHash -InputStream $reader -Algorithm SHA256).Hash
            $reader.Position = 0
            $writer = [IO.File]::Open($destination, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
            try { $reader.CopyTo($writer, 65536); $writer.Flush() } finally { $writer.Dispose() }
        } finally { $reader.Dispose() }
        $targetHash = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash
        Assert-VmGateCondition ($sourceHash -ceq $targetHash) 'Collected guest evidence SHA differs.'
        $records.Add([ordered]@{ relative_path = $file.relative; size_bytes = $file.size_bytes; sha256 = $targetHash.ToLowerInvariant() })
    }
    return ,$records.ToArray()
}

function Invoke-VmGatePreparedGuest {
    param($Report, $OsPartition, [string]$EvidenceDirectory, [int]$MaximumSeconds, [switch]$UseExistingDisk)
    $vm = Assert-VmGateMachine
    Assert-VmGateCondition ([string]$vm.State -ceq 'Off' -and -not (Assert-VmGateVhd).Attached) 'Guest is not off with its owned VHD detached.'
    $drives = @(Hyper-V\Get-VMHardDiskDrive -VM $vm -ErrorAction Stop)
    if ($UseExistingDisk) {
        Assert-VmGateCondition ($drives.Count -eq 1 -and (Get-VmGatePath ([string]$drives[0].Path)) -ieq $script:VmGate.vhd_path) 'Setup recovery requires exactly the existing owned VHD association.'
    } else {
        Assert-VmGateCondition ($drives.Count -eq 0) 'New guest already has a disk association.'
        $drives = @(Hyper-V\Add-VMHardDiskDrive -VM $vm -ControllerType SCSI -ControllerNumber 0 -ControllerLocation 0 -Path $script:VmGate.vhd_path -Passthru -ErrorAction Stop)
    }
    Assert-VmGateCondition ($drives.Count -eq 1 -and (Get-VmGatePath ([string]$drives[0].Path)) -ieq $script:VmGate.vhd_path) 'VM disk association differs.'
    Hyper-V\Set-VMFirmware -VM (Assert-VmGateMachine) -FirstBootDevice $drives[0] -ErrorAction Stop
    Assert-VmGateCondition (@(Hyper-V\Get-VMNetworkAdapter -VM (Assert-VmGateMachine) -ErrorAction Stop).Count -eq 0) 'Guest acquired a network adapter before start.'
    Write-VmGateEvent 'starting-owned-vm' @{ vm_id = $script:VmGate.vm_id.ToString('D'); timeout_seconds = $MaximumSeconds }
    $script:VmGate.vm_started = $true
    [void](Hyper-V\Start-VM -VM (Assert-VmGateMachine) -ErrorAction Stop)
    $timer = [Diagnostics.Stopwatch]::StartNew(); $lastProgress = -20
    while ([string](Assert-VmGateMachine).State -cne 'Off') {
        Assert-VmGateCondition ($timer.Elapsed.TotalSeconds -lt $MaximumSeconds) 'Guest exceeded its maximum runtime.'
        if ($timer.Elapsed.TotalSeconds - $lastProgress -ge 20) { $lastProgress = [int]$timer.Elapsed.TotalSeconds; Write-VmGateEvent 'waiting-for-guest-shutdown' @{ elapsed_seconds = $lastProgress; vm_id = $script:VmGate.vm_id.ToString('D') } }
        Start-Sleep -Seconds 5
    }
    Write-VmGateEvent 'owned-guest-off' @{ elapsed_seconds = [int]$timer.Elapsed.TotalSeconds }
    Mount-VmGateVhd -ReadOnly; $Report.cleanup.vhd_detached = $false
    $readOs = [ordered]@{ number = $OsPartition.number; guid = $OsPartition.guid; gpt_type = $OsPartition.gpt_type; offset = $OsPartition.offset; size = $OsPartition.size; letter = '' }
    $readPartition = Assert-VmGatePartition $readOs -ReadOnly
    $readVolumes = @($readPartition | Storage\Get-Volume -ErrorAction Stop)
    Assert-VmGateCondition ($readVolumes.Count -eq 1 -and [string]$readVolumes[0].FileSystemType -ceq 'NTFS' -and [string]$readVolumes[0].Path -match '^\\\\\?\\Volume\{[0-9a-fA-F-]{36}\}\\$') 'Read-only guest OS volume is ambiguous.'
    $readRoot = [string]$readVolumes[0].Path
    $script:VmGate.read_volume_root = $readRoot
    $bootDirectory = Join-Path $EvidenceDirectory 'guest-boot'
    $guestDirectory = Join-Path $EvidenceDirectory 'guest-evidence'
    $repairRoot = Get-VmGateReadVolumePath 'NskTshInstallerInput/boot-repair'
    if ([IO.Directory]::Exists($repairRoot)) {
        $Report.collection.boot_repair = Copy-VmGateEvidenceTree $repairRoot (Join-Path $EvidenceDirectory 'guest-boot-repair')
    }
    $Report.collection.boot = Copy-VmGateEvidenceTree (Get-VmGateReadVolumePath 'NskTshInstallerInput/boot') $bootDirectory
    $finished = Read-VmGateJson (Join-Path $bootDirectory 'finished.json')
    Assert-VmGateCondition ($finished.nonce -ceq $script:VmGate.nonce -and [guid]$finished.vm_id -eq $script:VmGate.vm_id -and $finished.contract_sha256 -ieq $Report.contract_sha256 -and $finished.harness_sha256 -ieq $Report.harness_sha256) 'Guest boot outcome is not bound to this invocation.'
    $Report.guest_boot = $finished
    $gateRoot = Get-VmGateReadVolumePath 'NskTshInstallerGate'
    if ([IO.Directory]::Exists($gateRoot)) {
        $Report.collection.gate = Copy-VmGateEvidenceTree $gateRoot $guestDirectory
    }
    Assert-VmGateCondition ([int]$finished.exit_code -eq 0 -and [string]::IsNullOrEmpty([string]$finished.error)) 'Guest harness returned failure.'
    $lifecycle = Read-VmGateJson (Join-Path $guestDirectory 'lifecycle-evidence.json')
    Assert-VmGateCondition ($lifecycle.schema_version -eq 1 -and $lifecycle.passed -eq $true -and $lifecycle.contract_sha256 -ieq $Report.contract_sha256 -and [guid]$lifecycle.guest.vm_id -eq $script:VmGate.vm_id -and [guid]$lifecycle.guest.smbios_uuid -eq [guid]$Report.vm.bios_guid -and $lifecycle.guest.computer_name -ceq $Report.vm.computer_name -and @($lifecycle.steps).Count -eq 6) 'Lifecycle evidence is incomplete or has a different identity.'
    $Report.guest = $lifecycle
}

function Invoke-InstallerTestVm {
    param([string]$Media, [string]$MediaHash, [string]$Workspace, [string]$Bundle, [string]$ContractTemplate, [long]$MediaBytes, [int]$MaximumSeconds)
    $exitCode = 3; $isoHandle = $null
    $script:VmGate = @{ work = ''; owner_path = ''; nonce = [guid]::NewGuid().ToString('N'); vm_name = ''; vm_id = [guid]::Empty; previous_vm_ids = @(); vhd_path = ''; vhd_file_id = ''; vhd_identifier = ''; vhd_mounted = $false; iso_path = ''; iso_mounted = $false; iso_device = ''; journal = $null; disk = $null; previous_disks = @(); previous_disk_numbers = @(); read_volume_root = '' }
    $report = [ordered]@{ schema_version = 1; status = 'NOT_EXECUTED'; started_utc = [DateTime]::UtcNow.ToString('o'); reason = ''; nonce = $script:VmGate.nonce; workspace = ''; vm = $null; media = $null; disk = $null; contract_sha256 = ''; guest = $null; collection = @{}; cleanup = [ordered]@{ iso_detached = $true; vhd_detached = $true; vm_preserved = $false; vhd_preserved = $false; errors = @() } }
    try {
        Assert-VmGateCondition ([Environment]::OSVersion.Platform -eq [PlatformID]::Win32NT -and [Environment]::Is64BitProcess -and $PSVersionTable.PSEdition -ceq 'Desktop') '64-bit Windows PowerShell is required.'
        $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
        Assert-VmGateCondition ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) 'An elevated Windows PowerShell process is required.'
        $repo = Get-VmGatePath (Split-Path -Parent $PSScriptRoot); $out = Get-VmGatePath (Join-Path $repo 'out')
        $script:VmGate.work = Get-VmGatePath $Workspace
        Assert-VmGateChild $script:VmGate.work $out
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $script:VmGate.work) -and (Test-Path -LiteralPath ([IO.Path]::GetDirectoryName($script:VmGate.work)) -PathType Container)) 'WorkDirectory must be new and its parent must exist.'
        $script:VmGate.iso_path = Get-VmGatePath $Media; Assert-VmGateChild $script:VmGate.iso_path $out
        $bundlePath = Get-VmGatePath $Bundle; Assert-VmGateChild $bundlePath $out
        $templatePath = Get-VmGatePath $ContractTemplate; Assert-VmGateChild $templatePath $out
        Assert-VmGateCondition ((Test-Path -LiteralPath $bundlePath -PathType Container) -and (Get-Item -LiteralPath $script:VmGate.iso_path).Length -eq $MediaBytes) 'Input bundle or ISO size differs.'
        $required = @('Hyper-V\New-VHD','Hyper-V\Mount-VHD','Hyper-V\Get-VHD','Hyper-V\Dismount-VHD','Hyper-V\New-VM','Hyper-V\Get-VM','Hyper-V\Set-VM','Hyper-V\Set-VMFirmware','Hyper-V\Get-VMFirmware','Hyper-V\Set-VMKeyProtector','Hyper-V\Enable-VMTPM','Hyper-V\Get-VMSecurity','Hyper-V\Get-VMNetworkAdapter','Hyper-V\Remove-VMNetworkAdapter','Hyper-V\Add-VMHardDiskDrive','Hyper-V\Get-VMHardDiskDrive','Hyper-V\Start-VM','Hyper-V\Stop-VM','Storage\Mount-DiskImage','Storage\Get-DiskImage','Storage\Dismount-DiskImage','Storage\Get-Disk','Storage\Initialize-Disk','Storage\New-Partition','Storage\Get-Partition','Storage\Get-Volume','Storage\Format-Volume','Dism\Get-WindowsImage','Get-CimAssociatedInstance')
        foreach ($command in $required) { Assert-VmGateCondition ($null -ne (Get-Command $command -ErrorAction SilentlyContinue)) ('Missing prerequisite: ' + $command) }
        Assert-VmGateCondition ((Get-Service vmms).Status -eq 'Running') 'Hyper-V service is not running.'
        $hostVolume = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($script:VmGate.work))
        Assert-VmGateCondition ($hostVolume.DriveType -eq [IO.DriveType]::Fixed -and $hostVolume.AvailableFreeSpace -ge 72GB -and (Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory * 1KB -ge 8GB) 'At least 72 GiB free disk and 8 GiB available RAM are required.'
        Initialize-VmGateNative
        $contract = Read-VmGateJson $templatePath
        $files = @(Get-VmGateStagedFiles $contract $bundlePath)
        $script:VmGate.previous_vm_ids = @(Hyper-V\Get-VM -ErrorAction Stop | ForEach-Object { $_.Id })
        $script:VmGate.vm_name = 'NskTshInstaller-' + $script:VmGate.nonce
        $script:VmGate.vhd_path = Join-Path $script:VmGate.work ('system-' + $script:VmGate.nonce + '.vhdx')
        $script:VmGate.owner_path = Join-Path $script:VmGate.work 'workspace-owner.json'
        [void][IO.Directory]::CreateDirectory($script:VmGate.work)
        Write-VmGateNewText $script:VmGate.owner_path (([ordered]@{ format = 'nsktsh-disposable-installer-vm'; nonce = $script:VmGate.nonce; work_directory = $script:VmGate.work; vhd_path = $script:VmGate.vhd_path; vm_name = $script:VmGate.vm_name }) | ConvertTo-Json -Compress)
        $journalStream = [IO.File]::Open((Join-Path $script:VmGate.work 'host-events.jsonl'), [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
        $script:VmGate.journal = [IO.StreamWriter]::new($journalStream, [Text.UTF8Encoding]::new($false))
        $report.workspace = $script:VmGate.work
        $isoIdentity = [NskTsh.InstallerVm.FileIdentity]::Read($script:VmGate.iso_path)
        Assert-VmGateCondition ($isoIdentity.Links -eq 1) 'ISO has multiple hard links.'
        $isoHandle = [IO.File]::Open($script:VmGate.iso_path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
        $isoHash = (Get-FileHash -InputStream $isoHandle -Algorithm SHA256).Hash
        Assert-VmGateCondition ($isoHash -ieq $MediaHash -and $isoHandle.Length -eq $MediaBytes) 'Pinned ISO SHA-256 or byte count differs.'
        $existingIso = @(Storage\Get-DiskImage -ImagePath $script:VmGate.iso_path -ErrorAction Stop)
        Assert-VmGateCondition ($existingIso.Count -eq 1 -and -not $existingIso[0].Attached) 'ISO is already attached or has an ambiguous identity.'
        $iso = @(Storage\Mount-DiskImage -ImagePath $script:VmGate.iso_path -StorageType ISO -Access ReadOnly -NoDriveLetter -PassThru -ErrorAction Stop)
        $script:VmGate.iso_mounted = $true; $report.cleanup.iso_detached = $false
        Assert-VmGateCondition ($iso.Count -eq 1 -and $iso[0].Attached -and (Get-VmGatePath ([string]$iso[0].ImagePath)) -ieq $script:VmGate.iso_path) 'Read-only ISO mount returned an unexpected image.'
        $script:VmGate.iso_device = [string]$iso[0].DevicePath
        $isoVolumes = @($iso[0] | Storage\Get-Volume -ErrorAction Stop)
        Assert-VmGateCondition ($isoVolumes.Count -eq 1 -and [string]$isoVolumes[0].Path -match '^\\\\\?\\Volume\{[0-9a-fA-F-]{36}\}\\$' -and [string]$isoVolumes[0].DriveLetter -notmatch '^[A-Za-z]$') 'ISO did not expose one letterless volume.'
        $isoRoot = [string]$isoVolumes[0].Path
        $reverseIso = @(Storage\Get-DiskImage -Volume $isoVolumes[0] -ErrorAction Stop)
        Assert-VmGateCondition ($reverseIso.Count -eq 1 -and $reverseIso[0].Attached -and (Get-VmGatePath ([string]$reverseIso[0].ImagePath)) -ieq $script:VmGate.iso_path -and [string]$reverseIso[0].DevicePath -ceq $script:VmGate.iso_device) 'Optical volume does not map back to the owned ISO.'
        # MSFT_Volume.FileSystemType has no UDF/CDFS enumeration values and can
        # report Unknown for valid optical media. Query the bound volume root.
        $opticalVolume = [NskTsh.InstallerVm.VolumeInformation]::Read($isoRoot)
        Assert-VmGateOpticalFileSystem $opticalVolume
        $setup = Join-Path $isoRoot 'setup.exe'
        $setupSignature = Get-AuthenticodeSignature -LiteralPath $setup
        Assert-VmGateCondition ($setupSignature.Status -eq 'Valid' -and $setupSignature.SignerCertificate.Subject -match 'O=Microsoft Corporation') 'ISO setup.exe lacks a valid Microsoft signature.'
        $wim = Join-Path $isoRoot 'sources/install.wim'
        Assert-VmGateCondition (Test-Path -LiteralPath $wim -PathType Leaf) 'Official ISO install.wim is missing.'
        $scratch = Join-Path $script:VmGate.work 'scratch'; [void][IO.Directory]::CreateDirectory($scratch)
        $images = @(Dism\Get-WindowsImage -ImagePath $wim -LogPath (Join-Path $script:VmGate.work 'image-list.log') -ScratchDirectory $scratch -ErrorAction Stop | Where-Object { $_.ImageName -match 'Windows 11.*Enterprise.*Eval' })
        Assert-VmGateCondition ($images.Count -eq 1) 'Expected one Windows 11 Enterprise Evaluation image.'
        $image = Dism\Get-WindowsImage -ImagePath $wim -Index $images[0].ImageIndex -LogPath (Join-Path $script:VmGate.work 'image-info.log') -ScratchDirectory $scratch -ErrorAction Stop
        Assert-VmGateCondition ([string]$image.EditionId -ceq 'EnterpriseEval' -and [string]$image.Architecture -in @('9','x64','amd64') -and [int]$image.ImageIndex -gt 0) 'Evaluation image edition, architecture or index differs.'
        $report.media = [ordered]@{ path = $script:VmGate.iso_path; sha256 = $isoHash.ToLowerInvariant(); size_bytes = $MediaBytes; file_id = $isoIdentity.Id; volume_path = $isoRoot; device_path = $script:VmGate.iso_device; storage_filesystem_type = [string]$isoVolumes[0].FileSystemType; filesystem = $opticalVolume.FileSystem; filesystem_flags = $opticalVolume.Flags; volume_serial_number = $opticalVolume.SerialNumber; setup_signer = $setupSignature.SignerCertificate.Subject; image_index = $image.ImageIndex; image_name = $image.ImageName; edition = [string]$image.EditionId; architecture = [string]$image.Architecture; version = [string]$image.Version }
        Write-VmGateEvent 'official-media-admitted' $report.media
        $report.status = 'FAILED'; $exitCode = 1
        Assert-VmGateOwner
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $script:VmGate.vhd_path)) 'VHD backing path already exists.'
        $new = @(Hyper-V\New-VHD -Path $script:VmGate.vhd_path -Dynamic -SizeBytes 64GB -LogicalSectorSizeBytes 512 -PhysicalSectorSizeBytes 4096 -ErrorAction Stop)
        Assert-VmGateCondition ($new.Count -eq 1 -and (Get-VmGatePath ([string]$new[0].Path)) -ieq $script:VmGate.vhd_path -and -not $new[0].Attached -and [guid]$new[0].DiskIdentifier -ne [guid]::Empty) 'New VHD identity is invalid.'
        $script:VmGate.vhd_identifier = [string]$new[0].DiskIdentifier
        $backing = [NskTsh.InstallerVm.FileIdentity]::Read($script:VmGate.vhd_path)
        Assert-VmGateCondition ($backing.Links -eq 1) 'New VHD has multiple hard links.'
        $script:VmGate.vhd_file_id = $backing.Id; $report.cleanup.vhd_preserved = $true
        [void](Assert-VmGateVhd)
        $vmRoot = Join-Path $script:VmGate.work 'machine'
        $created = @(Hyper-V\New-VM -Name $script:VmGate.vm_name -Generation 2 -MemoryStartupBytes 6GB -NoVHD -Path $vmRoot -ErrorAction Stop)
        Assert-VmGateCondition ($created.Count -eq 1 -and $created[0].Id -ne [guid]::Empty -and $script:VmGate.previous_vm_ids -notcontains $created[0].Id -and $created[0].Name -ceq $script:VmGate.vm_name) 'New-VM returned an unexpected machine.'
        $script:VmGate.vm_id = $created[0].Id; $report.cleanup.vm_preserved = $true
        Hyper-V\Set-VM -VM $created[0] -Notes $script:VmGate.nonce -StaticMemory -MemoryStartupBytes 6GB -ProcessorCount 4 -AutomaticStartAction Nothing -AutomaticStopAction ShutDown -AutomaticCheckpointsEnabled $false -CheckpointType Disabled -SnapshotFileLocation $vmRoot -SmartPagingFilePath $vmRoot -ErrorAction Stop
        $vm = Assert-VmGateMachine
        foreach ($adapter in @(Hyper-V\Get-VMNetworkAdapter -VM $vm -ErrorAction Stop)) { Hyper-V\Remove-VMNetworkAdapter -VMNetworkAdapter $adapter -Confirm:$false -ErrorAction Stop }
        Assert-VmGateCondition (@(Hyper-V\Get-VMNetworkAdapter -VM (Assert-VmGateMachine) -ErrorAction Stop).Count -eq 0) 'Guest still has a network adapter.'
        Hyper-V\Set-VMFirmware -VM (Assert-VmGateMachine) -EnableSecureBoot On -SecureBootTemplate MicrosoftWindows -ErrorAction Stop
        Hyper-V\Set-VMKeyProtector -VM (Assert-VmGateMachine) -NewLocalKeyProtector -ErrorAction Stop
        Hyper-V\Enable-VMTPM -VM (Assert-VmGateMachine) -ErrorAction Stop
        Assert-VmGateCondition ((Hyper-V\Get-VMSecurity -VM (Assert-VmGateMachine) -ErrorAction Stop).TpmEnabled) 'Guest TPM was not enabled.'
        $firmware = Hyper-V\Get-VMFirmware -VM (Assert-VmGateMachine) -ErrorAction Stop
        $vm = Assert-VmGateMachine
        Assert-VmGateCondition ([string]$firmware.SecureBoot -ceq 'On' -and [string]$firmware.SecureBootTemplate -ceq 'MicrosoftWindows' -and [uint64]$vm.MemoryStartup -eq 6GB -and [int]$vm.ProcessorCount -eq 4 -and -not $vm.DynamicMemoryEnabled -and -not $vm.AutomaticCheckpointsEnabled) 'Guest hardware or firmware differs from its contract.'
        $computerSystems = @(Get-CimInstance -Namespace root/virtualization/v2 -ClassName Msvm_ComputerSystem -Filter ("Name='" + $script:VmGate.vm_id.ToString('D') + "'") -ErrorAction Stop)
        Assert-VmGateCondition ($computerSystems.Count -eq 1) 'VM computer-system identity is ambiguous.'
        $settings = @(Get-CimAssociatedInstance -InputObject $computerSystems[0] -Association Msvm_SettingsDefineState -ResultClassName Msvm_VirtualSystemSettingData -ErrorAction Stop | Where-Object { $_.VirtualSystemType -ceq 'Microsoft:Hyper-V:System:Realized' })
        Assert-VmGateCondition ($settings.Count -eq 1 -and [guid]$settings[0].BIOSGUID -ne [guid]::Empty -and [guid]$settings[0].VirtualSystemIdentifier -eq $script:VmGate.vm_id) 'Actual VM BIOS identity is unavailable.'
        $computerName = 'NSKGATE' + $script:VmGate.nonce.Substring(0, 7).ToUpperInvariant()
        $report.vm = [ordered]@{ id = $script:VmGate.vm_id.ToString('D'); name = $script:VmGate.vm_name; bios_guid = ([guid]$settings[0].BIOSGUID).ToString('D'); vssd_instance_id = [string]$settings[0].InstanceID; computer_name = $computerName; network_adapter_count = 0; generation = 2; memory_bytes = 6GB; processor_count = 4; secure_boot_template = 'MicrosoftWindows'; tpm = $true }
        Write-VmGateNewText (Join-Path $script:VmGate.work 'machine-identity.json') ($report.vm | ConvertTo-Json -Depth 5)
        Write-VmGateEvent 'new-isolated-vm-identified' $report.vm
        Mount-VmGateVhd
        $report.cleanup.vhd_detached = $false
        [void](Storage\Initialize-Disk -InputObject (Assert-VmGateDisk -Raw) -PartitionStyle GPT -Confirm:$false -PassThru -ErrorAction Stop)
        $disk = Assert-VmGateDisk
        # A filtered CIM read returns an empty set for a genuinely empty disk.
        # Some Get-Partition parameter sets raise ObjectNotFound in that case.
        $initialPartitions = @(Get-CimInstance -Namespace root/Microsoft/Windows/Storage -ClassName MSFT_Partition -Filter ('DiskNumber=' + [uint32]$disk.Number) -ErrorAction Stop)
        $automaticMsr = Get-VmGateInitialMsr -Disk $disk -Partitions $initialPartitions
        $automaticMsrPresent = $null -ne $automaticMsr
        $letters = @(Get-VmGateFreeLetters)
        Assert-VmGateCondition ($letters.Count -ge 2) 'Two unused drive letters F..V are required.'
        $efiType = '{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}'; $msrType = '{e3c9e316-0b5c-4db8-817d-f92df00215ae}'; $osType = '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}'
        $msr = $null
        if ($automaticMsrPresent) {
            $msr = New-VmGatePartitionRecord $automaticMsr $msrType
            [void](Assert-VmGatePartition $msr)
        }
        Write-VmGateEvent 'owned-initial-gpt-layout-admitted' @{ disk_number = $script:VmGate.disk.number; autogenerated_msr = $automaticMsrPresent; msr = $msr }
        Assert-VmGateCondition ((Get-VmGateFreeLetters) -contains $letters[0]) 'EFI drive letter was claimed concurrently.'
        $efiParts = @(Storage\New-Partition -InputObject (Assert-VmGateDisk) -Size 260MB -GptType $efiType -DriveLetter $letters[0] -ErrorAction Stop)
        Assert-VmGateCondition ($efiParts.Count -eq 1) 'EFI partition creation was ambiguous.'
        $efi = New-VmGatePartitionRecord $efiParts[0] $efiType $letters[0]
        [void](Storage\Format-Volume -Partition (Assert-VmGatePartition $efi) -FileSystem FAT32 -NewFileSystemLabel 'NSK_EFI' -Force -Confirm:$false -ErrorAction Stop)
        if (-not $automaticMsrPresent) {
            $msrParts = @(Storage\New-Partition -InputObject (Assert-VmGateDisk) -Size 16MB -GptType $msrType -ErrorAction Stop)
            Assert-VmGateCondition ($msrParts.Count -eq 1) 'MSR creation was ambiguous.'
            $msr = New-VmGatePartitionRecord $msrParts[0] $msrType
        }
        Assert-VmGateCondition ((Get-VmGateFreeLetters) -contains $letters[1]) 'OS drive letter was claimed concurrently.'
        $osParts = @(Storage\New-Partition -InputObject (Assert-VmGateDisk) -UseMaximumSize -GptType $osType -DriveLetter $letters[1] -ErrorAction Stop)
        Assert-VmGateCondition ($osParts.Count -eq 1) 'OS partition creation was ambiguous.'
        $os = New-VmGatePartitionRecord $osParts[0] $osType $letters[1]
        [void](Storage\Format-Volume -Partition (Assert-VmGatePartition $os) -FileSystem NTFS -AllocationUnitSize 4096 -NewFileSystemLabel 'NSK_GATE_OS' -Force -Confirm:$false -ErrorAction Stop)
        [void](Assert-VmGatePartition $msr)
        Assert-VmGateCondition ([uint32](Assert-VmGateDisk).NumberOfPartitions -eq 3) 'Owned disk layout contains unexpected partitions.'
        $report.disk = [ordered]@{ vhd_path = $script:VmGate.vhd_path; vhd_identifier = $script:VmGate.vhd_identifier; backing_file_id = $script:VmGate.vhd_file_id; maximum_bytes = 64GB; autogenerated_msr = $automaticMsrPresent; efi = $efi; msr = $msr; os = $os }
        Write-VmGateEvent 'owned-gpt-partitions-formatted' $report.disk
        $osRoot = $os.letter + ':\'; $efiRoot = $efi.letter + ':\'
        Invoke-VmGateNative (Join-Path $env:SystemRoot 'System32/dism.exe') @('/Apply-Image', ('/ImageFile:' + $wim), ('/Index:' + $image.ImageIndex), ('/ApplyDir:' + $osRoot), '/CheckIntegrity', ('/ScratchDir:' + $scratch), ('/LogPath:' + (Join-Path $script:VmGate.work 'apply-image.log'))) 'apply-image'
        [void](Assert-VmGatePartition $os); [void](Assert-VmGatePartition $efi)
        $inputRoot = Join-Path $osRoot 'NskTshInstallerInput'
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $inputRoot) -and -not (Test-Path -LiteralPath (Join-Path $osRoot 'NskTshInstallerGate'))) 'Official image already contains gate paths.'
        [void][IO.Directory]::CreateDirectory($inputRoot)
        foreach ($file in $files) { Copy-VmGateInput (Join-Path $bundlePath $file.relative) (Join-Path $inputRoot $file.relative) $file.sha256 }
        $harness = Get-VmGatePath (Join-Path $PSScriptRoot 'Test-WindowsInstallerLifecycle.ps1')
        $harnessHash = (Get-FileHash -LiteralPath $harness -Algorithm SHA256).Hash
        Copy-VmGateInput $harness (Join-Path $inputRoot 'Test-WindowsInstallerLifecycle.ps1') $harnessHash
        foreach ($binding in @{ nonce = $script:VmGate.nonce; expected_computer_name = $computerName; expected_vm_id = $report.vm.id; expected_smbios_uuid = $report.vm.bios_guid }.GetEnumerator()) {
            $contract | Add-Member -NotePropertyName $binding.Key -NotePropertyValue $binding.Value -Force
        }
        $sealedContract = Join-Path $script:VmGate.work 'guest-contract.json'
        Write-VmGateNewText $sealedContract ($contract | ConvertTo-Json -Depth 12)
        $contractHash = (Get-FileHash -LiteralPath $sealedContract -Algorithm SHA256).Hash
        Copy-VmGateInput $sealedContract (Join-Path $inputRoot 'guest-contract.json') $contractHash
        Write-VmGateNewText (Join-Path $inputRoot 'Start-Gate.ps1') (Get-VmGateBootstrap $contractHash $harnessHash $script:VmGate.nonce $computerName $script:VmGate.vm_id)
        $panther = Join-Path $osRoot 'Windows/Panther'; [void][IO.Directory]::CreateDirectory($panther)
        Write-VmGateNewText (Join-Path $panther 'unattend.xml') (Get-VmGateAnswerFile $computerName)
        $report.contract_sha256 = $contractHash.ToLowerInvariant()
        $report.harness_sha256 = $harnessHash.ToLowerInvariant()
        $report.setup_repair_hook = Install-VmGateGuestRepairHook $report $os
        $bcdboot = Invoke-VmGateNative (Join-Path $env:SystemRoot 'System32/bcdboot.exe') @((Join-Path $osRoot 'Windows'), '/s', $efiRoot, '/f', 'UEFI', '/c', '/v') 'bcdboot' 120 -AllowedExitCodes @(0,183) -PassThru
        $bcdbootOutput = [IO.File]::ReadAllText($bcdboot.stdout_path) + [IO.File]::ReadAllText($bcdboot.stderr_path)
        if (Test-VmGateBcdCollision $bcdboot.exit_code $bcdbootOutput) {
            $report.boot_recovery = Repair-VmGatePrivateBcd $efi $os
        } else {
            $report.boot_files = Get-VmGateBootFileEvidence $efi $os
        }
        Assert-VmGateCondition ((Test-Path -LiteralPath (Join-Path $efiRoot 'EFI/Microsoft/Boot/BCD') -PathType Leaf) -and (Test-Path -LiteralPath (Join-Path $efiRoot 'EFI/Boot/bootx64.efi') -PathType Leaf)) 'Owned EFI boot files are missing.'
        Dismount-VmGateVhd; $report.cleanup.vhd_detached = $true
        Invoke-VmGatePreparedGuest $report $os $script:VmGate.work $MaximumSeconds
        $report.status = 'PASS'; $exitCode = 0
    } catch {
        $report.reason = $_.Exception.Message
        Write-Host ('INSTALLER_VM status=' + $report.status + ' reason=' + $report.reason)
    } finally {
        if ($script:VmGate.vm_id -ne [guid]::Empty) {
            try {
                $vm = Assert-VmGateMachine
                if ([string]$vm.State -cne 'Off') {
                    $stop = Hyper-V\Stop-VM -VM $vm -TurnOff -Force -Confirm:$false -AsJob -ErrorAction Stop
                    try { [void](Wait-Job -Job $stop -Timeout 30); Assert-VmGateCondition ($stop.State -ceq 'Completed') 'Owned VM did not stop within cleanup bound.'; Receive-Job -Job $stop -ErrorAction Stop | Out-Null }
                    finally { if ($stop.State -in @('Completed','Failed','Stopped')) { Remove-Job -Job $stop -ErrorAction SilentlyContinue } }
                }
                $report.vm_final_state = [string](Assert-VmGateMachine).State
            } catch { $report.cleanup.errors += $_.Exception.Message }
        }
        try { Dismount-VmGateVhd; $report.cleanup.vhd_detached = -not $script:VmGate.vhd_mounted } catch { $report.cleanup.errors += $_.Exception.Message }
        if ($script:VmGate.iso_mounted) {
            try {
                Assert-VmGateOwner
                $currentIso = @(Storage\Get-DiskImage -ImagePath $script:VmGate.iso_path -ErrorAction Stop)
                Assert-VmGateCondition ($currentIso.Count -eq 1 -and [string]$currentIso[0].DevicePath -ceq $script:VmGate.iso_device -and [NskTsh.InstallerVm.FileIdentity]::Read($script:VmGate.iso_path).Id -ceq $isoIdentity.Id) 'ISO identity changed before detach.'
                [void](Storage\Dismount-DiskImage -ImagePath $script:VmGate.iso_path -ErrorAction Stop)
                Assert-VmGateCondition (-not (Storage\Get-DiskImage -ImagePath $script:VmGate.iso_path -ErrorAction Stop).Attached) 'ISO detach was not confirmed.'
                $script:VmGate.iso_mounted = $false; $report.cleanup.iso_detached = $true
            } catch { $report.cleanup.errors += $_.Exception.Message }
        }
        if ($null -ne $isoHandle) { $isoHandle.Dispose() }
        if ($report.cleanup.errors.Count -gt 0 -and $exitCode -eq 0) { $exitCode = 1; $report.status = 'FAILED'; $report.reason = 'Owned resource cleanup could not be confirmed.' }
        $report.finished_utc = [DateTime]::UtcNow.ToString('o')
        if (-not [string]::IsNullOrEmpty($report.workspace)) {
            try {
                Assert-VmGateOwner
                Write-VmGateNewText (Join-Path $script:VmGate.work 'vm-gate-evidence.json') ($report | ConvertTo-Json -Depth 25)
            } catch { Write-Host ('INSTALLER_VM report_write_failed=' + $_.Exception.Message); $exitCode = 1 }
        }
        if ($null -ne $script:VmGate.journal) { $script:VmGate.journal.Dispose() }
    }
    $evidencePath = if ([string]::IsNullOrEmpty($report.workspace)) { '' } else { Join-Path $script:VmGate.work 'vm-gate-evidence.json' }
    Write-Host ('INSTALLER_VM status=' + $report.status + ' evidence=' + $evidencePath)
    return $exitCode
}

if ($MyInvocation.InvocationName -ne '.') {
    foreach ($name in @('IsoPath','ExpectedIsoSha256','WorkDirectory','PreparedInputBundleDirectory','GuestContractConfig')) {
        if (-not $PSBoundParameters.ContainsKey($name)) {
            Write-Host ('INSTALLER_VM status=NOT_EXECUTED reason=Required invocation parameter is missing: ' + $name)
            exit 3
        }
    }
    exit (Invoke-InstallerTestVm $IsoPath $ExpectedIsoSha256 $WorkDirectory $PreparedInputBundleDirectory $GuestContractConfig $ExpectedIsoBytes $TimeoutSeconds)
}
