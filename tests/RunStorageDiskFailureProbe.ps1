#requires -Version 5.1
<#
.SYNOPSIS
Runs the console storage-reserve probe on one newly created disposable VHDX.
.DESCRIPTION
The caller must supply a NEW workspace below this checkout's out directory.
No existing disk is selected by size, free space, friendly name or drive letter.
Every destructive Storage command is bound to the disk returned by Mount-VHD,
independently checked through Get-VHD by path/disk number and Get-Disk. Cleanup
dismounts that literal owned VHD path and deletes only its verified backing file.
There is no Clear-Disk, existing-volume cleanup, feature enablement or install.

This measures project-storage reserve failures on a real small NTFS volume.
It does not claim OS ENOSPC, power-loss, hardware or Windows-installer testing.
Exit 0 = PASS; 1 = FAILED; 3 = NOT_EXECUTED (prerequisite/unsafe invocation).
Run from a fresh elevated powershell.exe -NoProfile after inspecting this script.

Microsoft API references, checked 2026-10-29:
https://learn.microsoft.com/en-us/powershell/module/hyper-v/new-vhd
  Dynamic creates a new backing file; .vhdx selects its format. No SourceDisk.
https://learn.microsoft.com/en-us/powershell/module/hyper-v/mount-vhd
  -NoDriveLetter prevents automatic assignments; -PassThru | Get-Disk binds it.
https://learn.microsoft.com/en-us/powershell/module/hyper-v/get-vhd
  Independent lookup supports both -Path and -DiskNumber.
https://learn.microsoft.com/en-us/powershell/module/storage/get-disk
  -Number selects the exact previously verified disk, not an inventory match.
https://learn.microsoft.com/en-us/powershell/module/storage/initialize-disk
  Initialize-Disk is for RAW disks; the script checks RAW and zero partitions
  and binds the verified MSFT_Disk instance as -InputObject.
 https://learn.microsoft.com/en-us/powershell/module/storage/new-partition
  New-Partition also takes the verified MSFT_Disk instance as -InputObject.
 https://learn.microsoft.com/en-us/windows-hardware/drivers/storage/msft-disk
  BusType 15 is File-Backed Virtual; use the UInt16 CIM property directly.
 https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilew
  Zero desired access allows metadata inspection while the backing file is mounted.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$ProbeExecutable,
    [Parameter(Mandatory = $true)][string]$Workspace,
    [ValidateRange(128, 256)][int]$VirtualDiskMiB = 256,
    [ValidateRange(10, 600)][int]$TimeoutSeconds = 180
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Get-SafeAbsolutePath {
    param([string]$Path)
    if ([string]::IsNullOrWhiteSpace($Path) -or $Path -notmatch '^[A-Za-z]:[\\/]' -or
        $Path -match '[\x00-\x1f<>"|?*\[\]]') { throw 'Expected a plain absolute local path.' }
    $full = [IO.Path]::GetFullPath($Path).TrimEnd('\', '/')
    if ($full -match '^W:' -or $full.Substring(2).Contains(':')) {
        throw 'Read-only drives and alternate streams are forbidden.'
    }
    foreach ($part in $full.Replace('\', '/').Split('/')) {
        if ($part -ieq 'secrets' -or $part.StartsWith('.env', [StringComparison]::OrdinalIgnoreCase) -or
            $part -match '\.(pfx|p12|key|pem)$') { throw 'Secret-like paths are forbidden.' }
        if ($part.EndsWith('.') -or $part.EndsWith(' ') -or
            $part -match '^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$)') {
            throw 'Device names and ambiguous path components are forbidden.'
        }
    }
    $current = $full
    while (-not [string]::IsNullOrEmpty($current)) {
        if (Test-Path -LiteralPath $current) {
            $item = Get-Item -LiteralPath $current -Force
            if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
                throw 'Reparse points, symlinks and junctions are forbidden.'
            }
        }
        $parent = [IO.Path]::GetDirectoryName($current)
        if ($parent -eq $current) { break }
        $current = $parent
    }
    return $full
}

function Assert-ChildPath {
    param([string]$Path, [string]$Parent)
    if (-not $Path.StartsWith($Parent.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Output is outside the explicitly owned directory.'
    }
}

function Write-NewUtf8File {
    param([string]$Path, [string]$Text)
    [void](Get-SafeAbsolutePath $Path)
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes($Text)
    $stream = [IO.File]::Open($Path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
    try { $stream.Write($bytes, 0, $bytes.Length); $stream.Flush() } finally { $stream.Dispose() }
}

function Get-DiskRecord {
    param($Disk)
    return [ordered]@{ number = [uint32]$Disk.Number; unique_id = [string]$Disk.UniqueId
        path = [string]$Disk.Path; serial_number = [string]$Disk.SerialNumber
        object_id = [string]$Disk.ObjectId; size = [uint64]$Disk.Size; bus_type = [string]$Disk.BusType
        bus_type_value = [uint16]$Disk.CimInstanceProperties['BusType'].Value
        partition_style = [string]$Disk.PartitionStyle; partition_count = [uint32]$Disk.NumberOfPartitions
        is_boot = [bool]$Disk.IsBoot; is_system = [bool]$Disk.IsSystem }
}

function Get-VolumeRecords {
    return @(Storage\Get-Volume -ErrorAction Stop | ForEach-Object {
        [ordered]@{ unique_id = [string]$_.UniqueId; path = [string]$_.Path
            drive_letter = [string]$_.DriveLetter; file_system = [string]$_.FileSystemType
            label = [string]$_.FileSystemLabel; size = [uint64]$_.Size; free_bytes = [uint64]$_.SizeRemaining }
    })
}

function Get-UsedDriveLetters {
    $letters = @()
    $letters += @(Storage\Get-Volume -ErrorAction Stop | ForEach-Object { [string]$_.DriveLetter })
    $letters += @(Get-PSDrive -PSProvider FileSystem | ForEach-Object { $_.Name })
    $letters += @(Get-CimInstance Win32_LogicalDisk -ErrorAction Stop | ForEach-Object { $_.DeviceID.TrimEnd(':') })
    return @($letters | Where-Object { $_ -match '^[A-Za-z]$' } | ForEach-Object { $_.ToUpperInvariant() } | Sort-Object -Unique)
}

function Assert-WorkspaceOwner {
    [void](Get-SafeAbsolutePath $script:ownedWorkspace)
    $marker = Get-Item -LiteralPath $script:ownerPath -Force
    if ($marker.Length -gt 4096 -or ($marker.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw 'Workspace owner marker changed.'
    }
    $owner = [IO.File]::ReadAllText($script:ownerPath) | ConvertFrom-Json
    if ($owner.format -cne 'nsktsh-r4-disk-probe-workspace' -or $owner.identity -cne $script:nonce -or
        $owner.workspace -cne $script:ownedWorkspace) { throw 'Workspace ownership is not established.' }
}

function Write-Event {
    param([string]$Name, $Details)
    if ($null -eq $script:journal) { return }
    $script:journal.WriteLine((([ordered]@{ utc = [DateTime]::UtcNow.ToString('o')
        event = $Name; details = $Details }) | ConvertTo-Json -Depth 12 -Compress))
    $script:journal.Flush()
}

function Assert-OwnedVhd {
    Assert-WorkspaceOwner
    $path = Get-SafeAbsolutePath $script:vhdPath
    Assert-ChildPath $path $script:ownedWorkspace
    $identity = [NskTsh.R4DiskProbe.FileIdentity]::Read($path)
    if ($identity.Links -ne 1 -or $identity.Id -cne $script:vhdFileId) { throw 'Owned VHDX file identity changed.' }
    $vhds = @(Hyper-V\Get-VHD -Path $path -ErrorAction Stop)
    if ($vhds.Count -ne 1) { throw 'Owned VHDX lookup is ambiguous.' }
    $vhd = $vhds[0]
    if ((Get-SafeAbsolutePath ([string]$vhd.Path)) -ine $path -or
        [string]$vhd.DiskIdentifier -cne $script:vhdIdentifier -or [uint64]$vhd.Size -ne $script:diskBytes -or
        [string]$vhd.VhdFormat -cne 'VHDX' -or [string]$vhd.VhdType -cne 'Dynamic' -or
        -not [string]::IsNullOrEmpty([string]$vhd.ParentPath)) { throw 'Owned VHDX metadata changed.' }
    return $vhd
}

function Assert-OwnedDisk {
    param([switch]$RequireRaw)
    $vhd = Assert-OwnedVhd
    if (-not $vhd.Attached -or [uint32]$vhd.DiskNumber -ne $script:ownedDiskNumber) {
        throw 'Owned VHDX is not attached to its recorded disk number.'
    }
    $reverse = @(Hyper-V\Get-VHD -DiskNumber $script:ownedDiskNumber -ErrorAction Stop)
    $byVhd = @($vhd | Storage\Get-Disk -ErrorAction Stop)
    $byNumber = @(Storage\Get-Disk -Number $script:ownedDiskNumber -ErrorAction Stop)
    if ($reverse.Count -ne 1 -or $byVhd.Count -ne 1 -or $byNumber.Count -ne 1 -or
        (Get-SafeAbsolutePath ([string]$reverse[0].Path)) -ine $script:vhdPath -or
        [string]$reverse[0].DiskIdentifier -cne $script:vhdIdentifier -or
        [uint32]$byVhd[0].Number -ne $script:ownedDiskNumber) { throw 'Independent VHDX/disk correlation failed.' }
    $disk = $byNumber[0]
    if ([uint32]$disk.Number -ne $script:ownedDiskNumber -or $script:previousDiskNumbers -contains [uint32]$disk.Number -or
        @($evidence.previous_disks | Where-Object { $_.unique_id -ceq [string]$disk.UniqueId -or $_.path -ceq [string]$disk.Path -or $_.object_id -ceq [string]$disk.ObjectId }).Count -ne 0 -or
        [string]::IsNullOrEmpty([string]$disk.UniqueId) -or [string]::IsNullOrEmpty([string]$disk.Path) -or
        [string]::IsNullOrEmpty([string]$disk.ObjectId) -or
        [string]$disk.UniqueId -cne $script:ownedDiskUniqueId -or [string]$disk.Path -cne $script:ownedDiskPath -or
        [string]$disk.ObjectId -cne $script:ownedDiskObjectId -or [string]$byVhd[0].ObjectId -cne $script:ownedDiskObjectId -or
        [string]$byVhd[0].UniqueId -cne $script:ownedDiskUniqueId -or
        [uint64]$disk.Size -ne $script:diskBytes -or [uint16]$disk.CimInstanceProperties['BusType'].Value -ne 15 -or
        $disk.IsBoot -or $disk.IsSystem -or $disk.IsOffline -or $disk.IsReadOnly) {
        throw 'Attached disk is not the new writable file-backed virtual disk.'
    }
    if ($RequireRaw -and ([string]$disk.PartitionStyle -cne 'RAW' -or [uint32]$disk.NumberOfPartitions -ne 0)) {
        throw 'Refusing to initialize a nonempty or non-RAW disk.'
    }
    return $disk
}

function Assert-OwnedPartition {
    [void](Assert-OwnedDisk)
    $parts = @(Storage\Get-Partition -DiskNumber $script:ownedDiskNumber -PartitionNumber $script:partitionNumber -ErrorAction Stop)
    $letterParts = @(Storage\Get-Partition -DriveLetter $script:driveLetter -ErrorAction Stop)
    if ($parts.Count -ne 1 -or $letterParts.Count -ne 1 -or
        [uint32]$parts[0].DiskNumber -ne $script:ownedDiskNumber -or
        [uint32]$letterParts[0].DiskNumber -ne $script:ownedDiskNumber -or
        [uint32]$letterParts[0].PartitionNumber -ne $script:partitionNumber -or
        [string]$parts[0].Guid -cne $script:partitionGuid -or [string]$letterParts[0].Guid -cne $script:partitionGuid -or
        [string]::IsNullOrEmpty([string]$parts[0].ObjectId) -or [string]$letterParts[0].ObjectId -cne [string]$parts[0].ObjectId -or
        [string]$parts[0].DriveLetter -cne $script:driveLetter -or $parts[0].IsBoot -or $parts[0].IsSystem -or
        $parts[0].IsOffline -or $parts[0].IsReadOnly) {
        throw 'Drive letter is not bound to the newly created owned partition.'
    }
    return $parts[0]
}

function Quote-NativeArgument {
    param([string]$Argument)
    if ($Argument -match '[\x00\r\n]') { throw 'Invalid native command argument.' }
    $escaped = [regex]::Replace($Argument, '(\\*)"', '$1$1\"')
    $escaped = [regex]::Replace($escaped, '(\\+)$', '$1$1')
    return '"' + $escaped + '"'
}

function Assert-ConsoleExecutable {
    param([string]$Path)
    if ([IO.Path]::GetFileName($Path) -notmatch '^(TsunamiUi)?ProjectStorageDiskFailureProbe\.exe$') {
        throw 'Only the dedicated console ProjectStorageDiskFailureProbe executable is permitted.'
    }
    $stream = [IO.File]::OpenRead($Path)
    try {
        $reader = [IO.BinaryReader]::new($stream)
        if ($stream.Length -lt 128 -or $reader.ReadUInt16() -ne 0x5a4d) { throw 'Probe is not a PE executable.' }
        $stream.Position = 0x3c; $offset = $reader.ReadUInt32()
        if ($offset -lt 64 -or $offset -gt $stream.Length - 94) { throw 'Probe PE header is invalid.' }
        $stream.Position = $offset
        if ($reader.ReadUInt32() -ne 0x4550) { throw 'Probe PE signature is invalid.' }
        $stream.Position = $offset + 24; $magic = $reader.ReadUInt16()
        if ($magic -notin @(0x10b, 0x20b)) { throw 'Probe PE optional header is invalid.' }
        $stream.Position = $offset + 24 + 68
        if ($reader.ReadUInt16() -ne 3) { throw 'Probe must use the console PE subsystem, not the GUI subsystem.' }
    } finally { $stream.Dispose() }
}

$script:nonce = [Guid]::NewGuid().ToString('N')
$script:ownedWorkspace = ''; $script:ownerPath = ''; $script:journal = $null
$script:vhdPath = ''; $script:vhdFileId = ''; $script:vhdIdentifier = ''
$script:diskBytes = [uint64]$VirtualDiskMiB * 1024 * 1024
$script:previousDiskNumbers = @(); $script:ownedDiskNumber = [uint32]::MaxValue
$script:ownedDiskUniqueId = ''; $script:ownedDiskPath = ''; $script:ownedDiskObjectId = ''; $script:driveLetter = ''
$script:partitionNumber = [uint32]::MaxValue; $script:partitionGuid = ''
$workspaceCreated = $false; $vhdCreated = $false; $probeProcess = $null; $probeStopped = $true
$exitCode = 3
$evidence = [ordered]@{
    schema_version = 1; status = 'NOT_EXECUTED'; identity = $script:nonce
    scope = 'isolated-ntfs-storage-reserve-failure'; started_utc = [DateTime]::UtcNow.ToString('o')
    reason = ''; workspace = ''; vhd_path = ''; maximum_virtual_bytes = $script:diskBytes
    previous_disks = @(); previous_volumes = @(); checks = [ordered]@{}
    probe = $null; cleanup = [ordered]@{ dismounted = $false; backing_file_removed = $false; error = '' }
    references = @('https://learn.microsoft.com/en-us/powershell/module/hyper-v/new-vhd',
        'https://learn.microsoft.com/en-us/powershell/module/hyper-v/mount-vhd',
        'https://learn.microsoft.com/en-us/powershell/module/hyper-v/get-vhd',
        'https://learn.microsoft.com/en-us/powershell/module/storage/get-disk',
        'https://learn.microsoft.com/en-us/powershell/module/storage/initialize-disk',
        'https://learn.microsoft.com/en-us/powershell/module/storage/new-partition',
        'https://learn.microsoft.com/en-us/windows-hardware/drivers/storage/msft-disk',
        'https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilew')
}

try {
    if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) { throw 'Windows is required.' }
    $repo = Get-SafeAbsolutePath (Split-Path -Parent $PSScriptRoot)
    $allowedRoot = Get-SafeAbsolutePath (Join-Path $repo 'out')
    $script:ownedWorkspace = Get-SafeAbsolutePath $Workspace
    Assert-ChildPath $script:ownedWorkspace $allowedRoot
    if (Test-Path -LiteralPath $script:ownedWorkspace) { throw 'Workspace must not already exist.' }
    $parent = Split-Path -Parent $script:ownedWorkspace
    if (-not (Test-Path -LiteralPath $parent -PathType Container)) { throw 'Workspace parent must already exist.' }
    [void](New-Item -ItemType Directory -Path $script:ownedWorkspace -ErrorAction Stop)
    $workspaceCreated = $true
    $script:ownerPath = Join-Path $script:ownedWorkspace 'workspace-owner.json'
    Write-NewUtf8File $script:ownerPath (([ordered]@{ format = 'nsktsh-r4-disk-probe-workspace'
        identity = $script:nonce; workspace = $script:ownedWorkspace }) | ConvertTo-Json -Compress)
    $journalStream = [IO.File]::Open((Join-Path $script:ownedWorkspace 'lifecycle.jsonl'),
        [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
    $script:journal = [IO.StreamWriter]::new($journalStream, [Text.UTF8Encoding]::new($false))
    $evidence.workspace = $script:ownedWorkspace
    $required = @('Hyper-V\New-VHD','Hyper-V\Mount-VHD','Hyper-V\Get-VHD','Hyper-V\Dismount-VHD',
        'Storage\Get-Disk','Storage\Get-Partition','Storage\Get-Volume','Storage\Initialize-Disk',
        'Storage\New-Partition','Storage\Format-Volume','Get-CimInstance')
    $missing = @($required | Where-Object { -not (Get-Command $_ -ErrorAction SilentlyContinue) })
    $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    $admin = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if ($missing.Count -or -not $admin) { throw ('Prerequisites unavailable: administrator=' + $admin + '; missing=' + ($missing -join ',')) }
    $vmms = Get-Service -Name vmms -ErrorAction Stop
    if ($vmms.Status -ne 'Running') { throw 'Prerequisite unavailable: Hyper-V vmms service is not running.' }
    $probePath = Get-SafeAbsolutePath $ProbeExecutable
    Assert-ChildPath $probePath $allowedRoot
    if (-not (Test-Path -LiteralPath $probePath -PathType Leaf)) { throw 'Dedicated probe executable does not exist.' }
    Assert-ConsoleExecutable $probePath
    $probeSha = (Get-FileHash -LiteralPath $probePath -Algorithm SHA256).Hash
    $hostDrive = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($script:ownedWorkspace))
    if ($hostDrive.DriveType -ne [IO.DriveType]::Fixed -or $hostDrive.AvailableFreeSpace -lt 1GB) {
        throw 'Workspace needs a fixed local host volume with at least 1 GiB free.'
    }
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
namespace NskTsh.R4DiskProbe {
    public sealed class FileIdentity {
        public string Id; public uint Links;
        [StructLayout(LayoutKind.Sequential)] struct Info {
            public uint Attributes; public System.Runtime.InteropServices.ComTypes.FILETIME Creation, Access, Write;
            public uint Volume, SizeHigh, SizeLow, Links, IndexHigh, IndexLow;
        }
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, ExactSpelling=true, SetLastError=true)]
        static extern SafeFileHandle CreateFileW(string path, uint access, uint share,
            IntPtr securityAttributes, uint disposition, uint flags, IntPtr template);
        [DllImport("kernel32.dll", SetLastError=true)]
        static extern bool GetFileInformationByHandle(SafeFileHandle handle, out Info info);
        [DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint mode);
        public static FileIdentity Read(string path) {
            const uint openExisting = 3;
            const uint openReparsePoint = 0x00200000;
            const uint directoryOrReparsePoint = 0x410;
            using (var file = CreateFileW(path, 0, (uint)(FileShare.ReadWrite | FileShare.Delete),
                IntPtr.Zero, openExisting, openReparsePoint, IntPtr.Zero)) {
                if (file.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
                Info info; if (!GetFileInformationByHandle(file, out info))
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                if ((info.Attributes & directoryOrReparsePoint) != 0)
                    throw new IOException("File identity requires a regular file.");
                return new FileIdentity { Links=info.Links, Id=info.Volume.ToString("x8")+":"+
                    info.IndexHigh.ToString("x8")+info.IndexLow.ToString("x8") };
            }
        }
    }
}
'@
    if ([NskTsh.R4DiskProbe.FileIdentity]::Read($probePath).Links -ne 1) { throw 'Linked probe executables are forbidden.' }
    $previousDisks = @(Storage\Get-Disk -ErrorAction Stop)
    $script:previousDiskNumbers = @($previousDisks | ForEach-Object { [uint32]$_.Number })
    $evidence.previous_disks = @($previousDisks | ForEach-Object { Get-DiskRecord $_ })
    $evidence.previous_volumes = @(Get-VolumeRecords)
    $used = @(Get-UsedDriveLetters)
    foreach ($candidate in [char[]]'FGHIJKLMNOPQRSTUV') {
        if ($used -notcontains [string]$candidate) { $script:driveLetter = [string]$candidate; break }
    }
    if ([string]::IsNullOrEmpty($script:driveLetter)) { throw 'No unused drive letter F..V is available.' }
    $evidence.checks.previously_unused_drive_letter = $script:driveLetter
    $evidence.checks.elevated = $admin
    $evidence.status = 'FAILED'; $exitCode = 1
    $script:vhdPath = Get-SafeAbsolutePath (Join-Path $script:ownedWorkspace ('probe-' + $script:nonce + '.vhdx'))
    $evidence.vhd_path = $script:vhdPath
    if (Test-Path -LiteralPath $script:vhdPath) { throw 'Refusing an existing backing file.' }
    Write-Event 'creating-new-vhdx' @{ path = $script:vhdPath; size = $script:diskBytes }
    $newVhds = @(Hyper-V\New-VHD -Path $script:vhdPath -SizeBytes $script:diskBytes -Dynamic -BlockSizeBytes 1MB -ErrorAction Stop)
    if ($newVhds.Count -ne 1) { throw 'New-VHD did not return exactly one owned disk.' }
    $newVhd = $newVhds[0]
    if ((Get-SafeAbsolutePath ([string]$newVhd.Path)) -ine $script:vhdPath -or $newVhd.Attached -or
        [uint64]$newVhd.Size -ne $script:diskBytes -or [string]$newVhd.VhdType -cne 'Dynamic' -or
        [string]$newVhd.VhdFormat -cne 'VHDX' -or [Guid]$newVhd.DiskIdentifier -eq [Guid]::Empty) {
        throw 'New-VHD identity, type or maximum size is unexpected; file retained.'
    }
    $script:vhdIdentifier = [string]$newVhd.DiskIdentifier
    $fileIdentity = [NskTsh.R4DiskProbe.FileIdentity]::Read($script:vhdPath)
    if ($fileIdentity.Links -ne 1) { throw 'New backing file is linked; file retained.' }
    $script:vhdFileId = $fileIdentity.Id; $vhdCreated = $true
    $evidence.checks.vhd_identifier = $script:vhdIdentifier; $evidence.checks.backing_file_id = $script:vhdFileId
    Write-Event 'new-vhdx-verified' $evidence.checks
    [void](Assert-OwnedVhd)
    $mounts = @(Hyper-V\Mount-VHD -Path $script:vhdPath -NoDriveLetter -PassThru -ErrorAction Stop)
    if ($mounts.Count -ne 1 -or (Get-SafeAbsolutePath ([string]$mounts[0].Path)) -ine $script:vhdPath -or
        [string]$mounts[0].DiskIdentifier -cne $script:vhdIdentifier) { throw 'Mount-VHD returned unexpected ownership.' }
    $mountDisks = @($mounts[0] | Storage\Get-Disk -ErrorAction Stop)
    if ($mountDisks.Count -ne 1 -or [uint32]$mounts[0].DiskNumber -ne [uint32]$mountDisks[0].Number) {
        throw 'Mount-VHD did not bind exactly its returned visible disk number.'
    }
    $script:ownedDiskNumber = [uint32]$mountDisks[0].Number
    $script:ownedDiskUniqueId = [string]$mountDisks[0].UniqueId; $script:ownedDiskPath = [string]$mountDisks[0].Path
    $script:ownedDiskObjectId = [string]$mountDisks[0].ObjectId
    $disk = Assert-OwnedDisk -RequireRaw
    $evidence.checks.mount_returned_disk_number = [uint32]$mounts[0].DiskNumber
    $evidence.checks.disk_before_initialize = Get-DiskRecord $disk
    Write-Event 'before-initialize-verified-new-raw-disk' $evidence.checks.disk_before_initialize
    [void](Storage\Initialize-Disk -InputObject (Assert-OwnedDisk -RequireRaw) -PartitionStyle GPT -PassThru -Confirm:$false -ErrorAction Stop)
    if ((Get-UsedDriveLetters) -contains $script:driveLetter) { throw 'Chosen free drive letter was claimed concurrently.' }
    $disk = Assert-OwnedDisk
    if ([string]$disk.PartitionStyle -cne 'GPT') { throw 'The owned disk was not initialized as GPT.' }
    Write-Event 'before-new-partition' (Get-DiskRecord $disk)
    $parts = @(Storage\New-Partition -InputObject $disk -UseMaximumSize -DriveLetter $script:driveLetter -ErrorAction Stop)
    if ($parts.Count -ne 1 -or [uint32]$parts[0].DiskNumber -ne $script:ownedDiskNumber -or
        [string]::IsNullOrEmpty([string]$parts[0].Guid)) { throw 'New partition ownership is ambiguous.' }
    $script:partitionNumber = [uint32]$parts[0].PartitionNumber; $script:partitionGuid = [string]$parts[0].Guid
    $partition = Assert-OwnedPartition
    $unformatted = @($partition | Storage\Get-Volume -ErrorAction Stop)
    if ($unformatted.Count -gt 1 -or ($unformatted.Count -eq 1 -and
        @($evidence.previous_volumes | Where-Object { $_.unique_id -ceq [string]$unformatted[0].UniqueId -or $_.path -ceq [string]$unformatted[0].Path }).Count -ne 0)) {
        throw 'The new partition aliases an existing volume.'
    }
    Write-Event 'before-format-owned-partition' @{ disk_number = $script:ownedDiskNumber; partition_number = $script:partitionNumber; guid = $script:partitionGuid }
    $label = 'NSK_R4_' + $script:nonce.Substring(0, 12)
    [void](Storage\Format-Volume -Partition (Assert-OwnedPartition) -FileSystem NTFS -AllocationUnitSize 4096 -NewFileSystemLabel $label -Force -Confirm:$false -ErrorAction Stop)
    $partition = Assert-OwnedPartition
    $volumes = @($partition | Storage\Get-Volume -ErrorAction Stop)
    if ($volumes.Count -ne 1 -or [string]$volumes[0].FileSystemType -cne 'NTFS' -or
        [string]$volumes[0].DriveLetter -cne $script:driveLetter -or [string]$volumes[0].FileSystemLabel -cne $label -or
        [uint64]$volumes[0].Size -gt $script:diskBytes -or [uint64]$volumes[0].Size -lt 96MB) {
        throw 'Formatted volume does not match the owned disk, size and label.'
    }
    $evidence.checks.formatted_volume = [ordered]@{ unique_id = [string]$volumes[0].UniqueId; file_system = [string]$volumes[0].FileSystemType
        size = [uint64]$volumes[0].Size; free_bytes = [uint64]$volumes[0].SizeRemaining; label = $label }
    $volumeRoot = Get-SafeAbsolutePath ($script:driveLetter + ':\nsktsh-r4-' + $script:nonce)
    if (Test-Path -LiteralPath $volumeRoot) { throw 'Dedicated volume root already exists.' }
    [void](New-Item -ItemType Directory -Path $volumeRoot)
    Write-NewUtf8File (Join-Path $volumeRoot 'nsktsh-r4-volume-identity.json') ((@{ identity = $script:nonce }) | ConvertTo-Json -Compress)
    $caseWorkspace = Join-Path $script:ownedWorkspace 'case'
    $reportPath = Join-Path $caseWorkspace 'report.json'
    $stdout = Join-Path $script:ownedWorkspace 'probe.stdout.log'; $stderr = Join-Path $script:ownedWorkspace 'probe.stderr.log'
    Assert-WorkspaceOwner; [void](Assert-OwnedPartition)
    if ((Get-FileHash -LiteralPath $probePath -Algorithm SHA256).Hash -cne $probeSha) { throw 'Probe executable changed before launch.' }
    $arguments = @('--volume-root', $volumeRoot, '--identity', $script:nonce, '--workspace', $caseWorkspace, '--output', $reportPath)
    $evidence.probe = [ordered]@{ executable = $probePath; sha256 = $probeSha; arguments = $arguments
        timeout_seconds = $TimeoutSeconds; stdout = $stdout; stderr = $stderr; report = $reportPath; started = $false }
    Write-Event 'starting-console-probe' $evidence.probe
    $previousErrorMode = [NskTsh.R4DiskProbe.FileIdentity]::SetErrorMode(0x8003)
    try {
        $probeProcess = Start-Process -FilePath $probePath -ArgumentList (($arguments | ForEach-Object { Quote-NativeArgument $_ }) -join ' ') `
            -WorkingDirectory $script:ownedWorkspace -WindowStyle Hidden -RedirectStandardOutput $stdout -RedirectStandardError $stderr -PassThru
        # Keep the native process handle open before a fast probe can exit.
        # A Start-Process object without a retained handle can lose ExitCode
        # after termination on Windows PowerShell.
        $probeHandle = $probeProcess.Handle
        if ($probeHandle -eq [IntPtr]::Zero) { throw 'Cannot retain the dedicated probe process handle.' }
        $probeStopped = $false
        $evidence.probe.started = $true; $evidence.probe.pid = $probeProcess.Id
        if (-not $probeProcess.WaitForExit($TimeoutSeconds * 1000)) {
            $probeProcess.Kill()
            if (-not $probeProcess.WaitForExit(10000)) { throw 'Timed-out probe termination could not be confirmed; VHDX will be retained.' }
            $probeStopped = $true
            throw 'Dedicated console probe timed out and was terminated.'
        }
        $probeStopped = $true
        $evidence.probe.exit_code = $probeProcess.ExitCode
        if ($null -eq $evidence.probe.exit_code) { throw 'Dedicated probe process exit code is unavailable.' }
    } finally { [void][NskTsh.R4DiskProbe.FileIdentity]::SetErrorMode($previousErrorMode) }
    foreach ($log in @($stdout, $stderr)) {
        [void](Get-SafeAbsolutePath $log)
        if ((Get-Item -LiteralPath $log).Length -gt 8MB) { throw 'Probe transcript exceeds its evidence limit.' }
    }
    [void](Get-SafeAbsolutePath $reportPath)
    $reportFile = Get-Item -LiteralPath $reportPath -Force
    if ($reportFile.Length -gt 4MB -or [NskTsh.R4DiskProbe.FileIdentity]::Read($reportPath).Links -ne 1) { throw 'Probe report is oversized or linked.' }
    $report = [IO.File]::ReadAllText($reportPath) | ConvertFrom-Json
    $evidence.probe.result = $report
    $expectedCases = @('zip64-save','hdf5-save','zip64-extract','hdf5-extract','zip64-guarded-publish','hdf5-guarded-publish')
    $actualCases = @($report.cases | ForEach-Object { [string]$_.name })
    if ($evidence.probe.exit_code -ne 0 -or $report.passed -isnot [bool] -or -not $report.passed -or
        $actualCases.Count -ne 6 -or @($actualCases | Sort-Object -Unique).Count -ne 6 -or
        @(Compare-Object $expectedCases $actualCases -CaseSensitive).Count -ne 0 -or
        @($report.cases | Where-Object { $_.passed -isnot [bool] -or -not $_.passed }).Count -ne 0) {
        throw 'Probe did not report all six successful storage-reserve failure cases.'
    }
    [void](Assert-OwnedPartition)
    $evidence.checks.free_bytes_after_probe = [uint64]((Storage\Get-Volume -DriveLetter $script:driveLetter).SizeRemaining)
    Write-Event 'console-probe-passed' @{ cases = $actualCases; exit_code = $evidence.probe.exit_code }
    $evidence.status = 'PASS'; $exitCode = 0
} catch {
    $evidence.reason = $_.Exception.Message
    Write-Event 'stopped' @{ status = $evidence.status; reason = $evidence.reason }
} finally {
    if ($null -ne $probeProcess) {
        try {
            if (-not $probeProcess.HasExited) {
                $probeProcess.Kill()
                if (-not $probeProcess.WaitForExit(10000)) { throw 'Probe remains active.' }
            }
            $probeStopped = $true
        } catch {
            $probeStopped = $false
            $evidence.cleanup.error = 'Cannot confirm probe process termination: ' + $_.Exception.Message
            $evidence.status = 'FAILED'; $exitCode = 1
        }
        $probeProcess.Dispose()
    }
    if ($vhdCreated) {
        try {
            if (-not $probeStopped) { throw 'Probe termination is unconfirmed; VHDX attachment and file retained.' }
            $ownedVhd = Assert-OwnedVhd
            if ($ownedVhd.Attached) {
                if ($script:previousDiskNumbers -contains [uint32]$ownedVhd.DiskNumber) { throw 'Refusing to detach a pre-existing disk number.' }
                $reverse = @(Hyper-V\Get-VHD -DiskNumber ([uint32]$ownedVhd.DiskNumber) -ErrorAction Stop)
                if ($reverse.Count -ne 1 -or (Get-SafeAbsolutePath ([string]$reverse[0].Path)) -ine $script:vhdPath -or
                    [string]$reverse[0].DiskIdentifier -cne $script:vhdIdentifier) { throw 'Cleanup VHDX reverse binding failed.' }
                Write-Event 'dismounting-owned-vhdx' @{ path = $script:vhdPath; disk_number = [uint32]$ownedVhd.DiskNumber }
                Hyper-V\Dismount-VHD -Path $script:vhdPath -Confirm:$false -ErrorAction Stop
            }
            $detached = Assert-OwnedVhd
            if ($detached.Attached) { throw 'VHDX is still attached; backing file retained.' }
            $evidence.cleanup.dismounted = $true
            if (@(Storage\Get-Disk -ErrorAction Stop | Where-Object { [string]$_.UniqueId -ceq $script:ownedDiskUniqueId -and $script:ownedDiskUniqueId }).Count) {
                throw 'Owned disk identity remains visible; backing file retained.'
            }
            # Delete one fully resolved regular file only. Never delete volume
            # contents, a directory tree, partitions, or any enumerated disk.
            [void](Get-SafeAbsolutePath $script:vhdPath); Assert-ChildPath $script:vhdPath $script:ownedWorkspace
            $finalIdentity = [NskTsh.R4DiskProbe.FileIdentity]::Read($script:vhdPath)
            if ($finalIdentity.Id -cne $script:vhdFileId -or $finalIdentity.Links -ne 1) { throw 'Cleanup backing file identity changed.' }
            Remove-Item -LiteralPath $script:vhdPath -ErrorAction Stop
            if (Test-Path -LiteralPath $script:vhdPath) { throw 'Owned backing file was not removed.' }
            $evidence.cleanup.backing_file_removed = $true
            $afterVolumes = @(Get-VolumeRecords); $evidence.cleanup.volumes_after = $afterVolumes
            foreach ($before in $evidence.previous_volumes) {
                $same = @($afterVolumes | Where-Object { $_.unique_id -ceq $before.unique_id -and $_.path -ceq $before.path })
                if ($same.Count -ne 1 -or $same[0].drive_letter -cne $before.drive_letter -or
                    $same[0].file_system -cne $before.file_system -or $same[0].size -ne $before.size) {
                    throw 'A pre-existing host volume identity/registration changed; no repair attempted.'
                }
            }
            $evidence.cleanup.previous_volume_identities_preserved = $true
            Write-Event 'owned-vhdx-removed-host-volumes-preserved' $evidence.cleanup
        } catch {
            $evidence.cleanup.error += $_.Exception.Message
            $evidence.status = 'FAILED'; $exitCode = 1
            Write-Event 'cleanup-failed-file-retained-when-unsafe' @{ error = $evidence.cleanup.error; vhd_path = $script:vhdPath }
        }
    }
    $evidence.finished_utc = [DateTime]::UtcNow.ToString('o')
    if ($null -ne $script:journal) { $script:journal.Dispose(); $script:journal = $null }
    if ($workspaceCreated) {
        try {
            Assert-WorkspaceOwner
            Write-NewUtf8File (Join-Path $script:ownedWorkspace 'evidence.json') ($evidence | ConvertTo-Json -Depth 24)
        } catch {
            $evidence.status = 'FAILED'; $exitCode = 1
            $evidence.reason += '; cannot retain wrapper evidence: ' + $_.Exception.Message
        }
    }
}

Write-Output ($evidence | ConvertTo-Json -Depth 24 -Compress)
Write-Output ('STORAGE_DISK_FAILURE_PROBE_SUMMARY status=' + $evidence.status + ' identity=' + $script:nonce)
exit $exitCode
