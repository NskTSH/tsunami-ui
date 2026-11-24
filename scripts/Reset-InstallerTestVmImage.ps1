#requires -Version 5.1
<#
.SYNOPSIS
Deploys a fresh first-boot image into a new differencing child of one owned VM disk.
.DESCRIPTION
Pins the original prepared report, later read-only setup diagnostic and official
ISO. The failed parent remains preserved. Only the inherited OS partition in a
new differencing child is quick-formatted and receives the admitted WIM image.
EFI/MSR layout and the VM identity remain bound to the original preparation.
The guarded ErrorHandler hook is staged before the new image's first boot.
Run only after reviewing the script. Dot-sourcing defines admission helpers.

Primary API references
https://learn.microsoft.com/en-us/powershell/module/hyper-v/new-vhd
https://learn.microsoft.com/en-us/powershell/module/storage/format-volume
https://learn.microsoft.com/en-us/powershell/module/dism/get-windowsimage
#>
[CmdletBinding()]
param(
    [string]$PreparedWorkspace,
    [guid]$ExpectedVmId,
    [ValidatePattern('^[a-f0-9]{32}$')][string]$ExpectedNonce,
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedPreparedReportSha256,
    [string]$SetupDiagnosticPath,
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedSetupDiagnosticSha256,
    [string]$ResetEvidenceDirectory,
    [string]$PreparedInputBundleDirectory,
    [string]$SealedHarnessPath,
    [ValidateRange(300,2700)][int]$MaximumGuestSeconds = 2700
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
# The imported library has several matching parameter names. Preserve this
# entry point's bindings before its dot-sourced parameter block runs.
$resetBoundNames = @($PSBoundParameters.Keys)
$resetArguments = @($PreparedWorkspace, $ExpectedVmId, $ExpectedNonce, $ExpectedPreparedReportSha256,
    $SetupDiagnosticPath, $ExpectedSetupDiagnosticSha256, $ResetEvidenceDirectory,
    $PreparedInputBundleDirectory, $SealedHarnessPath, $MaximumGuestSeconds)
. (Join-Path $PSScriptRoot 'Resume-InstallerTestVm.ps1')

function Assert-VmGateResetDiagnosticBindings {
    param($Diagnostic, $Prepared, [guid]$VmId, [string]$Nonce)
    Assert-VmGateCondition ($Diagnostic.schema_version -eq 1 -and $Diagnostic.status -ceq 'PASS_READ_ONLY_DIAGNOSTIC' -and $Diagnostic.vm_final_state -ceq 'Off' -and [string]::IsNullOrEmpty([string]$Diagnostic.error)) 'Reset diagnostic is not a completed read-only collection.'
    Assert-VmGateCondition ([guid]$Diagnostic.vm_id -eq $VmId -and $Diagnostic.nonce -ceq $Nonce -and $Diagnostic.vhd_path -ceq $Prepared.disk.vhd_path -and $Diagnostic.file_id -ceq $Prepared.disk.backing_file_id -and [guid]$Diagnostic.vhd_identifier -eq [guid]$Prepared.disk.vhd_identifier -and [guid]$Diagnostic.gpt_disk_guid -ne [guid]::Empty) 'Reset diagnostic belongs to another VM or parent disk.'
    $disk = $Diagnostic.disk
    Assert-VmGateCondition ($Diagnostic.mounted_read_only -is [bool] -and $Diagnostic.mounted_read_only -and $Diagnostic.detached -is [bool] -and $Diagnostic.detached -and [uint64]$disk.size -eq 64GB -and $disk.partition_style -ceq 'GPT' -and [uint32]$disk.partition_count -eq 3 -and [uint16]$disk.bus_type_value -eq 15 -and $disk.is_read_only -is [bool] -and $disk.is_read_only -and $disk.is_boot -is [bool] -and -not $disk.is_boot -and $disk.is_system -is [bool] -and -not $disk.is_system) 'Reset requires a read-only non-system file-backed GPT diagnostic.'
    $names = @{}
    Assert-VmGateCondition (@($Diagnostic.metadata).Count -eq 3) 'Reset diagnostic absence records differ.'
    foreach ($entry in @($Diagnostic.metadata)) {
        $name = [string]$entry.relative_path
        Assert-VmGateCondition ($name -cin @('NskTshInstallerInput/boot','NskTshInstallerInput/boot-repair','NskTshInstallerGate') -and -not $names.ContainsKey($name) -and $entry.exists -is [bool] -and -not $entry.exists -and $entry.forward_path_exists -is [bool] -and -not $entry.forward_path_exists) 'Reset diagnostic does not prove absent guest workflows.'
        $names[$name] = $true
    }
    $limits = @{ 'setuperr.log' = 4MB; 'setupact.log' = 4MB; 'current-efi-BCD' = 16MB }; $names = @{}
    Assert-VmGateCondition (@($Diagnostic.files).Count -eq 3) 'Reset diagnostic requires both Panther logs and the EFI BCD witness.'
    foreach ($entry in @($Diagnostic.files)) {
        $name = [string]$entry.relative_path
        Assert-VmGateCondition ($limits.ContainsKey($name) -and -not $names.ContainsKey($name) -and [long]$entry.size_bytes -gt 0 -and [long]$entry.size_bytes -le $limits[$name] -and $entry.copied_sha256 -cmatch '^[a-f0-9]{64}$') 'Reset diagnostic file binding differs.'
        $names[$name] = $true
    }
}

function Assert-VmGateResetImage {
    param($Image, $Media, [uint64]$AvailableFreeBytes, [uint64]$OsSize)
    Assert-VmGateCondition ([int]$Image.ImageIndex -eq 1 -and [int]$Media.image_index -eq 1 -and $Image.EditionId -ceq 'EnterpriseEval' -and [string]$Image.Architecture -cin @('9','x64','amd64') -and $Image.ImageName -ceq $Media.image_name -and [string]$Image.Version -ceq [string]$Media.version) 'Reset image differs from the pinned Microsoft evaluation image.'
    Assert-VmGateCondition ([uint64]$Image.ImageSize -gt 0 -and [uint64]$Image.ImageSize -lt $OsSize -and $AvailableFreeBytes -ge [uint64]$Image.ImageSize + 16GB) 'Reset requires free space for the expanded image and a 16 GiB reserve.'
}

function Assert-VmGateResetOsTarget {
    param($Partition, $Expected, [uint32]$ChildDiskNumber)
    Assert-VmGateCondition ($Partition.CimClass.CimClassName -ceq 'MSFT_Partition' -and [uint32]$Partition.DiskNumber -eq $ChildDiskNumber -and [uint32]$Partition.PartitionNumber -eq [uint32]$Expected.number -and [guid]$Partition.Guid -eq [guid]$Expected.guid -and [string]$Partition.GptType -ieq '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}' -and [uint64]$Partition.Offset -eq [uint64]$Expected.offset -and [uint64]$Partition.Size -eq [uint64]$Expected.size -and -not $Partition.IsBoot -and -not $Partition.IsSystem) 'Formatting target is not the exact child OS CIM partition.'
}

function Get-VmGateResetParentStamp {
    param([string]$Path)
    $safe = Get-VmGatePath $Path
    $file = Get-Item -LiteralPath $safe -Force -ErrorAction Stop
    $identity = [NskTsh.InstallerVm.FileIdentity]::Read($safe)
    $vhd = @(Hyper-V\Get-VHD -Path $safe -ErrorAction Stop)
    Assert-VmGateCondition ($identity.Links -eq 1 -and $vhd.Count -eq 1 -and [string]$vhd[0].VhdType -ceq 'Dynamic' -and [string]$vhd[0].VhdFormat -ceq 'VHDX' -and [uint64]$vhd[0].Size -eq 64GB -and [string]::IsNullOrEmpty([string]$vhd[0].ParentPath)) 'Reset parent must be one unchained dynamic 64 GiB VHDX.'
    return [ordered]@{ path = $safe; file_id = $identity.Id; vhd_identifier = [string]$vhd[0].DiskIdentifier; length = $file.Length; last_write_utc_ticks = $file.LastWriteTimeUtc.Ticks }
}

function Assert-VmGateResetParentStamp {
    param($Before, $After)
    foreach ($name in @('path','file_id','vhd_identifier','length','last_write_utc_ticks')) {
        Assert-VmGateCondition ([string]$Before.$name -ceq [string]$After.$name) ('Preserved parent changed: ' + $name)
    }
}

function Invoke-InstallerVmImageReset {
    param([string]$Workspace, [guid]$VmId, [string]$Nonce, [string]$PreparedHash, [string]$DiagnosticPath, [string]$DiagnosticHash, [string]$ResetDirectory, [string]$Bundle, [string]$HarnessSource, [int]$MaximumSeconds)
    $exitCode = 3; $created = $false; $parentHandle = $null; $isoHandle = $null; $parentStamp = $null; $preparedPath = ''; $diagPath = ''
    $report = [ordered]@{ schema_version = 1; status = 'NOT_EXECUTED'; reason = ''; started_utc = [DateTime]::UtcNow.ToString('o'); workspace = ''; reset_directory = ''; nonce = $Nonce; vm = $null; disk = $null; contract_sha256 = ''; harness_sha256 = ''; collection = @{}; cleanup = [ordered]@{ vhd_detached = $true; iso_detached = $true; parent_preserved = $false; vm_preserved = $true; child_preserved = $true; errors = @() } }
    $script:VmGate = @{ work = ''; owner_path = ''; nonce = $Nonce; vm_name = ''; vm_id = [guid]::Empty; previous_vm_ids = @(); vhd_path = ''; vhd_file_id = ''; vhd_identifier = ''; vhd_mounted = $false; journal = $null; disk = $null; previous_disks = @(); previous_disk_numbers = @(); read_volume_root = ''; vm_started = $false; iso_path = ''; iso_mounted = $false; iso_device = '' }
    try {
        Assert-VmGateCondition ([Environment]::OSVersion.Platform -eq [PlatformID]::Win32NT -and [Environment]::Is64BitProcess -and $PSVersionTable.PSEdition -ceq 'Desktop') 'Reset requires 64-bit Windows PowerShell.'
        $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
        Assert-VmGateCondition ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) 'Reset requires elevation.'
        $repo = Get-VmGatePath (Split-Path -Parent $PSScriptRoot); $work = Get-VmGatePath $Workspace
        Assert-VmGateChild $work (Join-Path $repo 'out')
        $reset = Get-VmGatePath $ResetDirectory; Assert-VmGateChild $reset $work
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $reset) -and (Test-Path -LiteralPath ([IO.Path]::GetDirectoryName($reset)) -PathType Container)) 'Reset evidence directory must be new with an existing parent.'
        $preparedPath = Get-VmGatePath (Join-Path $work 'vm-gate-evidence.json')
        $prepared = Read-VmGateResumeText $preparedPath $PreparedHash 1MB | ConvertFrom-Json
        $ownerPath = Get-VmGatePath (Join-Path $work 'workspace-owner.json'); $owner = Read-VmGateJson $ownerPath
        Assert-VmGateResumeBindings $owner $prepared (Read-VmGateJson (Join-Path $work 'machine-identity.json')) $work $VmId $Nonce
        $diagPath = Get-VmGatePath $DiagnosticPath; Assert-VmGateChild $diagPath $work
        $diag = Read-VmGateResumeText $diagPath $DiagnosticHash 1MB | ConvertFrom-Json
        Assert-VmGateResetDiagnosticBindings $diag $prepared $VmId $Nonce
        foreach ($entry in $diag.files) {
            $text = Read-VmGateResumeText (Join-Path ([IO.Path]::GetDirectoryName($diagPath)) $entry.relative_path) $entry.copied_sha256 16MB $entry.size_bytes
            if ($entry.relative_path -ceq 'setuperr.log') { Assert-VmGateSetupBcdFailure $text }
        }
        $bundlePath = Get-VmGatePath $Bundle; Assert-VmGateChild $bundlePath (Join-Path $repo 'out')
        $sealed = Get-VmGatePath (Join-Path $work 'guest-contract.json')
        $contract = Read-VmGateResumeText $sealed $prepared.contract_sha256 1MB | ConvertFrom-Json
        Assert-VmGateCondition ($contract.nonce -ceq $Nonce -and [guid]$contract.expected_vm_id -eq $VmId -and [guid]$contract.expected_smbios_uuid -eq [guid]$prepared.vm.bios_guid -and $contract.expected_computer_name -ceq $prepared.vm.computer_name) 'Sealed contract VM binding differs.'
        $files = @(Get-VmGateStagedFiles $contract $bundlePath)
        $harness = Get-VmGatePath $HarnessSource
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $harness -Algorithm SHA256).Hash -ieq $prepared.harness_sha256) 'Original sealed harness source differs.'
        Initialize-VmGateNative
        $script:VmGate.work = $work; $script:VmGate.owner_path = $ownerPath; $script:VmGate.vm_name = $owner.vm_name; $script:VmGate.vm_id = $VmId
        $script:VmGate.vhd_path = Get-VmGatePath $prepared.disk.vhd_path; $script:VmGate.vhd_file_id = $prepared.disk.backing_file_id; $script:VmGate.vhd_identifier = $prepared.disk.vhd_identifier
        $vm = Assert-VmGateMachine
        Assert-VmGateCondition ([string]$vm.State -ceq 'Off' -and @(Hyper-V\Get-VMNetworkAdapter -VM $vm -ErrorAction Stop).Count -eq 0 -and -not (Assert-VmGateVhd).Attached) 'Original VM must be off, offline and host-detached.'
        Assert-VmGateResumeAssociation @(Hyper-V\Get-VMHardDiskDrive -VM $vm -ErrorAction Stop) $script:VmGate.vhd_path -SetupRecovery
        $systems = @(Get-CimInstance -Namespace root/virtualization/v2 -ClassName Msvm_ComputerSystem -Filter ("Name='" + $VmId.ToString('D') + "'") -ErrorAction Stop)
        Assert-VmGateCondition ($systems.Count -eq 1) 'Original VM CIM identity is ambiguous.'
        $settings = @(Get-CimAssociatedInstance -InputObject $systems[0] -Association Msvm_SettingsDefineState -ResultClassName Msvm_VirtualSystemSettingData -ErrorAction Stop | Where-Object { $_.VirtualSystemType -ceq 'Microsoft:Hyper-V:System:Realized' })
        Assert-VmGateCondition ($settings.Count -eq 1 -and [guid]$settings[0].BIOSGUID -eq [guid]$prepared.vm.bios_guid -and [guid]$settings[0].VirtualSystemIdentifier -eq $VmId) 'Original VM BIOS identity differs.'
        $firmware = Hyper-V\Get-VMFirmware -VM $vm -ErrorAction Stop
        Assert-VmGateCondition ([string]$firmware.SecureBoot -ceq 'On' -and [string]$firmware.SecureBootTemplate -ceq 'MicrosoftWindows' -and (Hyper-V\Get-VMSecurity -VM $vm -ErrorAction Stop).TpmEnabled -and [uint64]$vm.MemoryStartup -eq 6GB -and [int]$vm.ProcessorCount -eq 4 -and -not $vm.DynamicMemoryEnabled -and -not $vm.AutomaticCheckpointsEnabled) 'Original VM security or hardware differs.'
        $parentStamp = Get-VmGateResetParentStamp $script:VmGate.vhd_path
        $parentHandle = [IO.File]::Open($parentStamp.path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
        Assert-VmGateResetParentStamp $parentStamp (Get-VmGateResetParentStamp $parentStamp.path)
        [void](New-Item -ItemType Directory -Path $reset -ErrorAction Stop); $created = $true
        $script:VmGate.evidence_directory = $reset
        $journal = [IO.File]::Open((Join-Path $reset 'host-events.jsonl'), [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
        $script:VmGate.journal = [IO.StreamWriter]::new($journal, [Text.UTF8Encoding]::new($false))
        $report.workspace = $work; $report.reset_directory = $reset; $report.vm = $prepared.vm
        $report.prepared_report_sha256 = $PreparedHash; $report.setup_diagnostic_sha256 = $DiagnosticHash; $report.parent = $parentStamp
        $report.contract_sha256 = $prepared.contract_sha256; $report.harness_sha256 = $prepared.harness_sha256
        $script:VmGate.iso_path = Get-VmGatePath $prepared.media.path
        $isoIdentity = [NskTsh.InstallerVm.FileIdentity]::Read($script:VmGate.iso_path)
        Assert-VmGateCondition ($isoIdentity.Links -eq 1 -and $isoIdentity.Id -ceq $prepared.media.file_id) 'Pinned ISO file identity differs.'
        $isoHandle = [IO.File]::Open($script:VmGate.iso_path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
        Assert-VmGateCondition ($isoHandle.Length -eq $prepared.media.size_bytes -and (Get-FileHash -InputStream $isoHandle -Algorithm SHA256).Hash -ieq $prepared.media.sha256) 'Pinned official ISO bytes differ.'
        $existingIso = @(Storage\Get-DiskImage -ImagePath $script:VmGate.iso_path -ErrorAction Stop)
        Assert-VmGateCondition ($existingIso.Count -eq 1 -and -not $existingIso[0].Attached) 'Pinned ISO is mounted or ambiguous.'
        $iso = @(Storage\Mount-DiskImage -ImagePath $script:VmGate.iso_path -StorageType ISO -Access ReadOnly -NoDriveLetter -PassThru -ErrorAction Stop)
        $script:VmGate.iso_mounted = $true; $report.cleanup.iso_detached = $false
        Assert-VmGateCondition ($iso.Count -eq 1 -and $iso[0].Attached -and (Get-VmGatePath $iso[0].ImagePath) -ieq $script:VmGate.iso_path) 'Read-only ISO mount differs.'
        $script:VmGate.iso_device = [string]$iso[0].DevicePath
        $volumes = @($iso[0] | Storage\Get-Volume -ErrorAction Stop)
        Assert-VmGateCondition ($volumes.Count -eq 1 -and [string]$volumes[0].Path -match '^\\\\\?\\Volume\{[0-9a-fA-F-]{36}\}\\$' -and [string]$volumes[0].DriveLetter -notmatch '^[A-Za-z]$') 'ISO volume is not one letterless optical volume.'
        $isoRoot = [string]$volumes[0].Path
        $reverse = @(Storage\Get-DiskImage -Volume $volumes[0] -ErrorAction Stop)
        Assert-VmGateCondition ($reverse.Count -eq 1 -and (Get-VmGatePath $reverse[0].ImagePath) -ieq $script:VmGate.iso_path -and $reverse[0].DevicePath -ceq $script:VmGate.iso_device) 'ISO reverse volume binding differs.'
        Assert-VmGateOpticalFileSystem ([NskTsh.InstallerVm.VolumeInformation]::Read($isoRoot))
        $signature = Get-AuthenticodeSignature -LiteralPath (Join-Path $isoRoot 'setup.exe')
        Assert-VmGateCondition ($signature.Status -eq 'Valid' -and $signature.SignerCertificate.Subject -match 'O=Microsoft Corporation') 'ISO setup executable is not Microsoft signed.'
        $scratch = Join-Path $reset 'scratch'; [void][IO.Directory]::CreateDirectory($scratch)
        $wim = Join-Path $isoRoot 'sources/install.wim'
        $image = Dism\Get-WindowsImage -ImagePath $wim -Index 1 -LogPath (Join-Path $reset 'image-info.log') -ScratchDirectory $scratch -ErrorAction Stop
        Assert-VmGateResetImage $image $prepared.media ([IO.DriveInfo]::new([IO.Path]::GetPathRoot($reset)).AvailableFreeSpace) $prepared.disk.os.size
        Assert-VmGateCondition ((Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory * 1KB -ge 8GB) 'Reset requires 8 GiB available RAM.'
        $report.media = $prepared.media; $report.expanded_image_bytes = [uint64]$image.ImageSize
        $child = Get-VmGatePath (Join-Path $reset ('system-reset-' + $Nonce + '.vhdx'))
        $newOwner = Join-Path $reset 'workspace-owner.json'
        Write-VmGateNewText $newOwner (([ordered]@{ format = 'nsktsh-disposable-installer-vm'; nonce = $Nonce; work_directory = $work; vhd_path = $child; vm_name = $owner.vm_name; prepared_report_sha256 = $PreparedHash; expected_parent = $parentStamp }) | ConvertTo-Json -Depth 5)
        $report.status = 'FAILED'; $exitCode = 1
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $child)) 'Differencing child path already exists.'
        $new = @(Hyper-V\New-VHD -Path $child -ParentPath $parentStamp.path -Differencing -ErrorAction Stop)
        Assert-VmGateCondition ($new.Count -eq 1 -and (Get-VmGatePath $new[0].Path) -ieq $child -and (Get-VmGatePath $new[0].ParentPath) -ieq $parentStamp.path -and [string]$new[0].VhdType -ceq 'Differencing' -and [guid]$new[0].DiskIdentifier -ne [guid]::Empty -and [uint64]$new[0].Size -eq 64GB -and -not $new[0].Attached -and (Hyper-V\Test-VHD -Path $child -ErrorAction Stop)) 'New differencing child or its chain is invalid.'
        $childIdentity = [NskTsh.InstallerVm.FileIdentity]::Read($child)
        Assert-VmGateCondition ($childIdentity.Links -eq 1 -and $childIdentity.Id -cne $parentStamp.file_id) 'Child backing file identity differs.'
        $script:VmGate.owner_path = $newOwner; $script:VmGate.vhd_path = $child; $script:VmGate.vhd_file_id = $childIdentity.Id; $script:VmGate.vhd_identifier = [string]$new[0].DiskIdentifier
        $script:VmGate.expected_parent = $parentStamp
        $report.disk = [ordered]@{ vhd_path = $child; vhd_identifier = $script:VmGate.vhd_identifier; backing_file_id = $childIdentity.Id; maximum_bytes = 64GB; parent = $parentStamp; efi = $prepared.disk.efi; os = $prepared.disk.os; msr = $prepared.disk.msr }
        [void](Assert-VmGateVhd)
        Mount-VmGateVhd; $report.cleanup.vhd_detached = $false
        $disk = Assert-VmGateDisk
        Assert-VmGateCondition ([guid]$disk.Guid -eq [guid]$diag.gpt_disk_guid -and [string]$disk.PartitionStyle -ceq 'GPT' -and [uint32]$disk.NumberOfPartitions -eq 3) 'Child inherited GPT layout differs.'
        $efi = Get-VmGateResumePartition $prepared.disk.efi 'FAT32'; $os = Get-VmGateResumePartition $prepared.disk.os 'NTFS'
        [void](Assert-VmGatePartition $prepared.disk.msr)
        $osRoot = $os.letter + ':\'; $efiRoot = $efi.letter + ':\'
        foreach ($entry in $diag.metadata) { Assert-VmGateCondition (-not (Test-Path -LiteralPath (Get-VmGatePath (Join-Path $osRoot $entry.relative_path)))) 'Inherited parent workflow already ran.' }
        foreach ($entry in $diag.files) {
            $path = if ($entry.relative_path -ceq 'current-efi-BCD') { Join-Path $efiRoot 'EFI/Microsoft/Boot/BCD' } else { Join-Path $osRoot ('Windows/Panther/' + $entry.relative_path) }
            [void](Read-VmGateResumeText $path $entry.copied_sha256 16MB $entry.size_bytes)
        }
        $parentInput = Get-VmGatePath (Join-Path $osRoot 'NskTshInstallerInput')
        Assert-VmGateCondition ((Get-FileHash -LiteralPath (Join-Path $parentInput 'guest-contract.json') -Algorithm SHA256).Hash -ieq $prepared.contract_sha256 -and (Get-FileHash -LiteralPath (Join-Path $parentInput 'Test-WindowsInstallerLifecycle.ps1') -Algorithm SHA256).Hash -ieq $prepared.harness_sha256) 'Inherited sealed guest inputs differ.'
        [void](Get-VmGateStagedFiles $contract $parentInput)
        $bootstrap = Get-VmGateBootstrap $prepared.contract_sha256 $prepared.harness_sha256 $Nonce $prepared.vm.computer_name $VmId
        Assert-VmGateCondition ((Get-FileHash -LiteralPath (Join-Path $parentInput 'Start-Gate.ps1') -Algorithm SHA256).Hash -ieq (Get-VmGateTextHash $bootstrap)) 'Inherited bootstrap differs.'
        $store = Get-VmGatePath (Join-Path $efiRoot 'EFI/Microsoft/Boot/BCD')
        # Opening a private hive through BcdStore may update its Description /
        # KeyName and registry timestamps even when only querying elements.
        # Query a new checksum-bound copy; preserve the actual boot BCD bytes.
        $probe = Get-VmGatePath ($store + '.pending-' + [guid]::NewGuid().ToString('N'))
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $probe)) 'Private BCD read-copy path is occupied.'
        [void](Assert-VmGatePartition $efi)
        $originalBcdHash = (Get-FileHash -LiteralPath $store -Algorithm SHA256).Hash
        Copy-VmGateInput $store $probe $originalBcdHash
        $bindings = @(Get-VmGateQualifiedBcdBindings ([guid]$disk.Guid) ([guid]$efi.guid) ([guid]$os.guid) (Get-VmGatePrivateBcdDefaultLoader $probe))
        $report.inherited_qualified_devices = @($bindings | ForEach-Object { Get-VmGateQualifiedBcdEvidence $probe $_ })
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $store -Algorithm SHA256).Hash -ceq $originalBcdHash) 'Original EFI BCD changed during isolated readback.'
        $report.private_bcd_read_copy = [ordered]@{ path = $probe; original_boot_bcd_sha256 = $originalBcdHash.ToLowerInvariant(); copy_sha256_after_provider_reads = (Get-FileHash -LiteralPath $probe -Algorithm SHA256).Hash.ToLowerInvariant(); retained = $true }
        $target = Assert-VmGatePartition $os
        Assert-VmGateResetOsTarget $target $prepared.disk.os $disk.Number
        Assert-VmGateResetImage $image $prepared.media ([IO.DriveInfo]::new([IO.Path]::GetPathRoot($reset)).AvailableFreeSpace) $os.size
        [void](Storage\Format-Volume -Partition $target -FileSystem NTFS -AllocationUnitSize 4096 -NewFileSystemLabel 'NSK_GATE_OS' -Force -Confirm:$false -ErrorAction Stop)
        [void](Assert-VmGatePartition $os); [void](Assert-VmGatePartition $efi); [void](Assert-VmGatePartition $prepared.disk.msr)
        Invoke-VmGateNative (Join-Path $env:SystemRoot 'System32/dism.exe') @('/Apply-Image', ('/ImageFile:' + $wim), '/Index:1', ('/ApplyDir:' + $osRoot), '/CheckIntegrity', ('/ScratchDir:' + $scratch), ('/LogPath:' + (Join-Path $reset 'apply-image.log'))) 'apply-image'
        $inputRoot = Get-VmGatePath (Join-Path $osRoot 'NskTshInstallerInput')
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $inputRoot) -and -not (Test-Path -LiteralPath (Join-Path $osRoot 'NskTshInstallerGate'))) 'Official image already contains installer gate data.'
        [void][IO.Directory]::CreateDirectory($inputRoot)
        foreach ($file in $files) { Copy-VmGateInput (Join-Path $bundlePath $file.relative) (Join-Path $inputRoot $file.relative) $file.sha256 }
        Copy-VmGateInput $sealed (Join-Path $inputRoot 'guest-contract.json') $prepared.contract_sha256
        Copy-VmGateInput $harness (Join-Path $inputRoot 'Test-WindowsInstallerLifecycle.ps1') $prepared.harness_sha256
        Write-VmGateNewText (Join-Path $inputRoot 'Start-Gate.ps1') $bootstrap
        $panther = Get-VmGatePath (Join-Path $osRoot 'Windows/Panther'); [void][IO.Directory]::CreateDirectory($panther)
        Write-VmGateNewText (Join-Path $panther 'unattend.xml') (Get-VmGateAnswerFile $prepared.vm.computer_name)
        $report.disk = [ordered]@{ vhd_path = $child; vhd_identifier = $script:VmGate.vhd_identifier; backing_file_id = $script:VmGate.vhd_file_id; maximum_bytes = 64GB; parent = $parentStamp; gpt_disk_guid = ([guid]$disk.Guid).ToString('B'); efi = $efi; os = $os; msr = $prepared.disk.msr }
        $report.setup_repair_hook = Install-VmGateGuestRepairHook $report $os
        $report.boot_files = Get-VmGateBootFileEvidence $efi $os
        foreach ($entry in @($diag.files | Where-Object { $_.relative_path -ceq 'current-efi-BCD' })) { Assert-VmGateCondition ((Get-FileHash -LiteralPath $store -Algorithm SHA256).Hash -ieq $entry.copied_sha256) 'EFI BCD changed during child OS deployment.' }
        Dismount-VmGateVhd; $report.cleanup.vhd_detached = $true
        Assert-VmGateResetParentStamp $parentStamp (Get-VmGateResetParentStamp $parentStamp.path)
        $vm = Assert-VmGateMachine; $drives = @(Hyper-V\Get-VMHardDiskDrive -VM $vm -ErrorAction Stop)
        Assert-VmGateCondition ([string]$vm.State -ceq 'Off') 'Owned VM started before child admission.'
        Assert-VmGateResumeAssociation $drives $parentStamp.path -SetupRecovery
        [void](Hyper-V\Remove-VMHardDiskDrive -VMHardDiskDrive $drives[0] -ErrorAction Stop)
        Invoke-VmGatePreparedGuest $report $os $reset $MaximumSeconds
        $report.status = 'PASS'; $exitCode = 0
    } catch { $report.reason = $_.Exception.Message; $report.stack = $_.ScriptStackTrace; Write-Host ('INSTALLER_VM_RESET status=' + $report.status + ' reason=' + $report.reason) }
    finally {
        if ($script:VmGate.vm_started) {
            try {
                $vm = Assert-VmGateMachine
                if ([string]$vm.State -cne 'Off') {
                    $stop = Hyper-V\Stop-VM -VM $vm -TurnOff -Force -Confirm:$false -AsJob -ErrorAction Stop
                    try { [void](Wait-Job -Job $stop -Timeout 30); Assert-VmGateCondition ($stop.State -ceq 'Completed') 'Owned VM did not stop within cleanup bound.'; Receive-Job -Job $stop -ErrorAction Stop | Out-Null }
                    finally { if ($stop.State -in @('Completed','Failed','Stopped')) { Remove-Job -Job $stop -ErrorAction SilentlyContinue } }
                }
            } catch { $report.cleanup.errors += $_.Exception.Message }
        }
        try { Dismount-VmGateVhd; $report.cleanup.vhd_detached = -not $script:VmGate.vhd_mounted } catch { $report.cleanup.errors += $_.Exception.Message }
        if ($script:VmGate.iso_mounted) {
            try {
                $current = @(Storage\Get-DiskImage -ImagePath $script:VmGate.iso_path -ErrorAction Stop)
                Assert-VmGateCondition ($current.Count -eq 1 -and $current[0].DevicePath -ceq $script:VmGate.iso_device -and [NskTsh.InstallerVm.FileIdentity]::Read($script:VmGate.iso_path).Id -ceq $isoIdentity.Id) 'Owned ISO identity changed before detach.'
                [void](Storage\Dismount-DiskImage -ImagePath $script:VmGate.iso_path -ErrorAction Stop)
                Assert-VmGateCondition (-not (Storage\Get-DiskImage -ImagePath $script:VmGate.iso_path -ErrorAction Stop).Attached) 'Owned ISO detach was not confirmed.'
                $script:VmGate.iso_mounted = $false; $report.cleanup.iso_detached = $true
            } catch { $report.cleanup.errors += $_.Exception.Message }
        }
        if ($null -ne $isoHandle) { $isoHandle.Dispose() }
        if ($null -ne $parentStamp) {
            try { Assert-VmGateResetParentStamp $parentStamp (Get-VmGateResetParentStamp $parentStamp.path); $report.cleanup.parent_preserved = $true } catch { $report.cleanup.errors += $_.Exception.Message }
        }
        if ($null -ne $parentHandle) { $parentHandle.Dispose() }
        if ($created) {
            try {
                Assert-VmGateCondition ((Get-FileHash -LiteralPath $preparedPath -Algorithm SHA256).Hash -ieq $PreparedHash -and (Get-FileHash -LiteralPath $diagPath -Algorithm SHA256).Hash -ieq $DiagnosticHash) 'Original evidence changed during reset.'
                if ($report.cleanup.errors.Count -gt 0) { $report.status = 'FAILED'; $report.reason = 'Owned cleanup or preserved-parent verification failed.'; $exitCode = 1 }
                $report.finished_utc = [DateTime]::UtcNow.ToString('o'); $report.vm_final_state = [string](Assert-VmGateMachine).State
                Write-VmGateNewText (Join-Path $reset 'reset-evidence.json') ($report | ConvertTo-Json -Depth 25)
            } catch { Write-Host ('INSTALLER_VM_RESET evidence_failed=' + $_.Exception.Message); $exitCode = 1 }
        }
        if ($null -ne $script:VmGate.journal) { $script:VmGate.journal.Dispose() }
    }
    Write-Host ('INSTALLER_VM_RESET status=' + $report.status + ' evidence_directory=' + $report.reset_directory)
    return $exitCode
}

if ($MyInvocation.InvocationName -ne '.') {
    foreach ($name in @('PreparedWorkspace','ExpectedVmId','ExpectedNonce','ExpectedPreparedReportSha256','SetupDiagnosticPath','ExpectedSetupDiagnosticSha256','ResetEvidenceDirectory','PreparedInputBundleDirectory','SealedHarnessPath')) {
        if ($resetBoundNames -notcontains $name) { Write-Host ('INSTALLER_VM_RESET status=NOT_EXECUTED reason=Required parameter is missing: ' + $name); exit 3 }
    }
    exit (Invoke-InstallerVmImageReset @resetArguments)
}
