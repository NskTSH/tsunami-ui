#requires -Version 5.1
<#
.SYNOPSIS
Starts one fully deployed owned child whose reset stopped at the EFI byte guard.
.DESCRIPTION
Requires externally pinned original/reset reports and current main-BCD SHA256.
Admits only the completed apply-image failure before the first child boot.
Verifies fresh guest inputs and reads qualified BCD data from a new private
copy. The current main BCD and preserved parent stay bound to their witnesses.
Creates a new retry evidence directory and uses the existing bounded guest gate.
Dot-sourcing exposes admission helpers without starting work.
#>
[CmdletBinding()]
param(
    [string]$PreparedWorkspace,
    [guid]$ExpectedVmId,
    [ValidatePattern('^[a-f0-9]{32}$')][string]$ExpectedNonce,
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedPreparedReportSha256,
    [string]$ResetEvidencePath,
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedResetEvidenceSha256,
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedCurrentBcdSha256,
    [string]$RetryEvidenceDirectory,
    [ValidateRange(300,2700)][int]$MaximumGuestSeconds = 2700
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$readyChildBoundNames = @($PSBoundParameters.Keys)
$readyChildArguments = @($PreparedWorkspace,$ExpectedVmId,$ExpectedNonce,$ExpectedPreparedReportSha256,
    $ResetEvidencePath,$ExpectedResetEvidenceSha256,$ExpectedCurrentBcdSha256,$RetryEvidenceDirectory,$MaximumGuestSeconds)
. (Join-Path $PSScriptRoot 'Reset-InstallerTestVmImage.ps1')

function Assert-VmGateReadyChildBindings {
    param($Reset, $Prepared, $ChildOwner, [string]$Workspace, [string]$ResetDirectory, [guid]$VmId, [string]$Nonce, [string]$PreparedHash)
    Assert-VmGateCondition ($Reset.schema_version -eq 1 -and $Reset.status -ceq 'FAILED' -and $Reset.reason -ceq 'installer_vm_gate_failed: EFI BCD changed during child OS deployment.' -and $Reset.vm_final_state -ceq 'Off' -and $Reset.workspace -ceq $Workspace -and $Reset.reset_directory -ceq $ResetDirectory -and $Reset.nonce -ceq $Nonce -and $Reset.prepared_report_sha256 -ieq $PreparedHash) 'Ready-child report is outside the admitted completed-deployment failure.'
    Assert-VmGateCondition ($Reset.cleanup.vhd_detached -is [bool] -and $Reset.cleanup.vhd_detached -and $Reset.cleanup.iso_detached -is [bool] -and $Reset.cleanup.iso_detached -and $Reset.cleanup.parent_preserved -is [bool] -and $Reset.cleanup.parent_preserved -and @($Reset.cleanup.errors).Count -eq 0) 'Ready-child cleanup or parent preservation was not confirmed.'
    Assert-VmGateCondition ([guid]$Reset.vm.id -eq $VmId -and $Reset.vm.name -ceq $Prepared.vm.name -and [guid]$Reset.vm.bios_guid -eq [guid]$Prepared.vm.bios_guid -and $Reset.vm.computer_name -ceq $Prepared.vm.computer_name -and $Reset.contract_sha256 -ceq $Prepared.contract_sha256 -and $Reset.harness_sha256 -ceq $Prepared.harness_sha256) 'Ready-child VM or sealed input bindings differ.'
    Assert-VmGateCondition ($ChildOwner.format -ceq 'nsktsh-disposable-installer-vm' -and $ChildOwner.nonce -ceq $Nonce -and $ChildOwner.work_directory -ceq $Workspace -and $ChildOwner.vm_name -ceq $Reset.vm.name -and $ChildOwner.prepared_report_sha256 -ieq $PreparedHash -and $ChildOwner.vhd_path -ceq $Reset.disk.vhd_path -and $Reset.disk.vhd_path -ceq (Join-Path $ResetDirectory ('system-reset-' + $Nonce + '.vhdx')) -and $Reset.disk.backing_file_id -cmatch '^[a-f0-9]{8}:[a-f0-9]{16}$' -and $Reset.disk.backing_file_id -cne $Prepared.disk.backing_file_id -and [guid]$Reset.disk.vhd_identifier -ne [guid]::Empty -and [guid]$Reset.disk.gpt_disk_guid -ne [guid]::Empty) 'Ready child has a different owner, path or backing identity.'
    Assert-VmGateResetParentStamp $Reset.parent $Reset.disk.parent
    Assert-VmGateResetParentStamp $Reset.parent $ChildOwner.expected_parent
    Assert-VmGateCondition ($Reset.parent.path -ceq $Prepared.disk.vhd_path -and $Reset.parent.file_id -ceq $Prepared.disk.backing_file_id -and [guid]$Reset.parent.vhd_identifier -eq [guid]$Prepared.disk.vhd_identifier -and [long]$Reset.parent.length -gt 0 -and [long]$Reset.parent.last_write_utc_ticks -gt 0) 'Ready-child parent differs from the original disk.'
    foreach ($name in @('efi','msr','os')) {
        foreach ($field in @('number','guid','gpt_type','offset','size')) {
            Assert-VmGateCondition ([string]$Reset.disk.$name.$field -ieq [string]$Prepared.disk.$name.$field) 'Ready-child partition identity or extent differs.'
        }
    }
    $hook = $Reset.setup_repair_hook
    Assert-VmGateCondition ($hook.guest_script -ceq 'C:/NskTshInstallerInput/Repair-InstallerGuestBoot.ps1' -and $hook.error_handler -ceq 'C:/Windows/Setup/Scripts/ErrorHandler.cmd' -and $hook.script_sha256 -cmatch '^[a-f0-9]{64}$' -and $hook.error_handler_sha256 -cmatch '^[a-f0-9]{64}$' -and [guid]$hook.disk_guid -eq [guid]$Reset.disk.gpt_disk_guid -and [guid]$hook.efi_guid -eq [guid]$Prepared.disk.efi.guid -and [guid]$hook.os_guid -eq [guid]$Prepared.disk.os.guid -and [guid]$hook.vm_id -eq $VmId -and $hook.nonce -ceq $Nonce) 'Ready-child repair hook bindings differ.'
    $expectedBootFiles = @('EFI/Microsoft/Boot/bootmgfw.efi','EFI/Boot/bootx64.efi','Windows/System32/winload.efi')
    Assert-VmGateCondition (@($Reset.boot_files).Count -eq 3) 'Ready-child signed boot witnesses are incomplete.'
    foreach ($entry in @($Reset.boot_files)) {
        Assert-VmGateCondition ($entry.relative_path -cin $expectedBootFiles -and $entry.sha256 -cmatch '^[a-f0-9]{64}$') 'Ready-child boot witness is unknown or duplicated.'
        $expectedBootFiles = @($expectedBootFiles | Where-Object { $_ -cne $entry.relative_path })
    }
}

function Invoke-InstallerReadyChildResume {
    param([string]$Workspace,[guid]$VmId,[string]$Nonce,[string]$PreparedHash,[string]$ResetPath,[string]$ResetHash,[string]$BcdHash,[string]$RetryDirectory,[int]$MaximumSeconds)
    $exitCode = 3; $created = $false; $parentHandle = $null; $parentStamp = $null; $preparedPath = ''; $resetPathSafe = ''
    $report = [ordered]@{ schema_version = 1; status = 'NOT_EXECUTED'; reason = ''; started_utc = [DateTime]::UtcNow.ToString('o'); workspace = ''; retry_directory = ''; nonce = $Nonce; vm = $null; disk = $null; contract_sha256 = ''; harness_sha256 = ''; collection = @{}; cleanup = [ordered]@{ vhd_detached = $true; parent_preserved = $false; vm_preserved = $true; child_preserved = $true; errors = @() } }
    $script:VmGate = @{ work = ''; owner_path = ''; nonce = $Nonce; vm_name = ''; vm_id = [guid]::Empty; previous_vm_ids = @(); vhd_path = ''; vhd_file_id = ''; vhd_identifier = ''; vhd_mounted = $false; journal = $null; disk = $null; previous_disks = @(); previous_disk_numbers = @(); read_volume_root = ''; vm_started = $false }
    try {
        Assert-VmGateCondition ([Environment]::OSVersion.Platform -eq [PlatformID]::Win32NT -and [Environment]::Is64BitProcess -and $PSVersionTable.PSEdition -ceq 'Desktop') 'Ready-child resume requires 64-bit Windows PowerShell.'
        $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
        Assert-VmGateCondition ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) 'Ready-child resume requires elevation.'
        Assert-VmGateCondition ($BcdHash -cmatch '^[a-fA-F0-9]{64}$') 'An externally reviewed current BCD SHA256 is required.'
        $repo = Get-VmGatePath (Split-Path -Parent $PSScriptRoot); $work = Get-VmGatePath $Workspace
        Assert-VmGateChild $work (Join-Path $repo 'out')
        $preparedPath = Get-VmGatePath (Join-Path $work 'vm-gate-evidence.json')
        $prepared = Read-VmGateResumeText $preparedPath $PreparedHash 1MB | ConvertFrom-Json
        $originalOwner = Read-VmGateJson (Join-Path $work 'workspace-owner.json')
        Assert-VmGateResumeBindings $originalOwner $prepared (Read-VmGateJson (Join-Path $work 'machine-identity.json')) $work $VmId $Nonce
        $resetPathSafe = Get-VmGatePath $ResetPath; Assert-VmGateChild $resetPathSafe $work
        $resetRoot = [IO.Path]::GetDirectoryName($resetPathSafe)
        $reset = Read-VmGateResumeText $resetPathSafe $ResetHash 1MB | ConvertFrom-Json
        $ownerPath = Get-VmGatePath (Join-Path $resetRoot 'workspace-owner.json'); $owner = Read-VmGateJson $ownerPath
        Assert-VmGateReadyChildBindings $reset $prepared $owner $work $resetRoot $VmId $Nonce $PreparedHash
        $retry = Get-VmGatePath $RetryDirectory; Assert-VmGateChild $retry $resetRoot
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $retry) -and (Test-Path -LiteralPath ([IO.Path]::GetDirectoryName($retry)) -PathType Container)) 'Ready-child retry directory must be new with an existing parent.'
        $journalPath = Get-VmGatePath (Join-Path $resetRoot 'host-events.jsonl')
        Assert-VmGateCondition ((Get-Item -LiteralPath $journalPath).Length -le 16MB) 'Reset journal exceeds its bound.'
        $events = @([IO.File]::ReadAllLines($journalPath) | ForEach-Object { $_ | ConvertFrom-Json })
        Assert-VmGateCondition (@($events | Where-Object { $_.event -ceq 'command-apply-image' -and $_.details.exit_code -eq 0 }).Count -eq 1 -and @($events | Where-Object { $_.event -ceq 'starting-owned-vm' }).Count -eq 0) 'Reset journal does not prove completed deployment before first boot.'
        Initialize-VmGateNative
        $script:VmGate.work = $work; $script:VmGate.owner_path = $ownerPath; $script:VmGate.vm_name = $owner.vm_name; $script:VmGate.vm_id = $VmId
        $script:VmGate.vhd_path = Get-VmGatePath $reset.disk.vhd_path; $script:VmGate.vhd_file_id = $reset.disk.backing_file_id; $script:VmGate.vhd_identifier = $reset.disk.vhd_identifier; $script:VmGate.expected_parent = $reset.parent
        $vm = Assert-VmGateMachine
        Assert-VmGateCondition ([string]$vm.State -ceq 'Off' -and @(Hyper-V\Get-VMNetworkAdapter -VM $vm -ErrorAction Stop).Count -eq 0 -and -not (Assert-VmGateVhd).Attached) 'Owned VM must be off, offline and detached from the child.'
        Assert-VmGateResumeAssociation @(Hyper-V\Get-VMHardDiskDrive -VM $vm -ErrorAction Stop) $reset.parent.path -SetupRecovery
        $systems = @(Get-CimInstance -Namespace root/virtualization/v2 -ClassName Msvm_ComputerSystem -Filter ("Name='" + $VmId.ToString('D') + "'") -ErrorAction Stop)
        Assert-VmGateCondition ($systems.Count -eq 1) 'Owned VM CIM identity is ambiguous.'
        $settings = @(Get-CimAssociatedInstance -InputObject $systems[0] -Association Msvm_SettingsDefineState -ResultClassName Msvm_VirtualSystemSettingData -ErrorAction Stop | Where-Object { $_.VirtualSystemType -ceq 'Microsoft:Hyper-V:System:Realized' })
        Assert-VmGateCondition ($settings.Count -eq 1 -and [guid]$settings[0].BIOSGUID -eq [guid]$prepared.vm.bios_guid -and [guid]$settings[0].VirtualSystemIdentifier -eq $VmId) 'Owned VM BIOS identity differs.'
        $firmware = Hyper-V\Get-VMFirmware -VM $vm -ErrorAction Stop
        Assert-VmGateCondition ([string]$firmware.SecureBoot -ceq 'On' -and $firmware.SecureBootTemplate -ceq 'MicrosoftWindows' -and (Hyper-V\Get-VMSecurity -VM $vm -ErrorAction Stop).TpmEnabled -and [uint64]$vm.MemoryStartup -eq 6GB -and [int]$vm.ProcessorCount -eq 4 -and -not $vm.DynamicMemoryEnabled -and -not $vm.AutomaticCheckpointsEnabled) 'Owned VM hardware or security differs.'
        Assert-VmGateCondition ([IO.DriveInfo]::new([IO.Path]::GetPathRoot($work)).AvailableFreeSpace -ge 8GB -and (Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory * 1KB -ge 8GB) 'Ready-child resume requires 8 GiB free disk and available RAM.'
        $parentStamp = $reset.parent
        $parentHandle = [IO.File]::Open($parentStamp.path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
        Assert-VmGateResetParentStamp $parentStamp (Get-VmGateResetParentStamp $parentStamp.path)
        [void](New-Item -ItemType Directory -Path $retry -ErrorAction Stop); $created = $true
        Write-VmGateNewText (Join-Path $retry 'retry-owner.json') ([ordered]@{ format = 'nsktsh-ready-child-retry'; workspace = $work; nonce = $Nonce; vm_id = $VmId.ToString('D'); reset_report_sha256 = $ResetHash; current_bcd_sha256 = $BcdHash } | ConvertTo-Json)
        $script:VmGate.evidence_directory = $retry
        $stream = [IO.File]::Open((Join-Path $retry 'host-events.jsonl'),[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read)
        $script:VmGate.journal = [IO.StreamWriter]::new($stream,[Text.UTF8Encoding]::new($false))
        $report.workspace = $work; $report.retry_directory = $retry; $report.vm = $reset.vm; $report.disk = $reset.disk
        $report.prepared_report_sha256 = $PreparedHash; $report.reset_report_sha256 = $ResetHash; $report.current_bcd_sha256 = $BcdHash
        $report.contract_sha256 = $reset.contract_sha256; $report.harness_sha256 = $reset.harness_sha256
        $report.status = 'FAILED'; $exitCode = 1
        Mount-VmGateVhd; $report.cleanup.vhd_detached = $false
        $disk = Assert-VmGateDisk
        Assert-VmGateCondition ([guid]$disk.Guid -eq [guid]$reset.disk.gpt_disk_guid -and [string]$disk.PartitionStyle -ceq 'GPT' -and [uint32]$disk.NumberOfPartitions -eq 3) 'Ready-child GPT layout differs.'
        $efi = Get-VmGateResumePartition $reset.disk.efi 'FAT32'; $os = Get-VmGateResumePartition $reset.disk.os 'NTFS'
        [void](Assert-VmGatePartition $reset.disk.msr)
        $osRoot = $os.letter + ':\'; $inputRoot = Get-VmGatePath (Join-Path $osRoot 'NskTshInstallerInput')
        foreach ($relative in @('NskTshInstallerInput/boot','NskTshInstallerInput/boot-repair','NskTshInstallerGate')) {
            Assert-VmGateCondition (-not (Test-Path -LiteralPath (Get-VmGatePath (Join-Path $osRoot $relative)))) 'Ready child already entered a guest workflow.'
        }
        $sealed = Get-VmGatePath (Join-Path $work 'guest-contract.json')
        $guestContract = Get-VmGatePath (Join-Path $inputRoot 'guest-contract.json')
        [void](Read-VmGateResumeText $sealed $reset.contract_sha256 1MB)
        $contract = Read-VmGateResumeText $guestContract $reset.contract_sha256 1MB | ConvertFrom-Json
        Assert-VmGateCondition ($contract.nonce -ceq $Nonce -and [guid]$contract.expected_vm_id -eq $VmId -and [guid]$contract.expected_smbios_uuid -eq [guid]$reset.vm.bios_guid -and $contract.expected_computer_name -ceq $reset.vm.computer_name) 'Ready-child guest contract identity differs.'
        $files = @(Get-VmGateStagedFiles $contract $inputRoot)
        $harness = Get-VmGatePath (Join-Path $inputRoot 'Test-WindowsInstallerLifecycle.ps1')
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $harness -Algorithm SHA256).Hash -ieq $reset.harness_sha256) 'Ready-child sealed harness differs.'
        $bootstrap = Get-VmGateTextHash (Get-VmGateBootstrap $reset.contract_sha256 $reset.harness_sha256 $Nonce $reset.vm.computer_name $VmId)
        Assert-VmGateCondition ((Get-FileHash -LiteralPath (Join-Path $inputRoot 'Start-Gate.ps1') -Algorithm SHA256).Hash -ieq $bootstrap -and (Get-FileHash -LiteralPath (Join-Path $osRoot 'Windows/Panther/unattend.xml') -Algorithm SHA256).Hash -ieq (Get-VmGateTextHash (Get-VmGateAnswerFile $reset.vm.computer_name))) 'Ready-child bootstrap or fresh unattend differs.'
        $repairSource = Get-VmGatePath (Join-Path $PSScriptRoot 'Repair-InstallerGuestBoot.ps1')
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $repairSource -Algorithm SHA256).Hash -ieq $reset.setup_repair_hook.script_sha256 -and (Get-FileHash -LiteralPath (Join-Path $inputRoot 'Repair-InstallerGuestBoot.ps1') -Algorithm SHA256).Hash -ieq $reset.setup_repair_hook.script_sha256) 'Ready-child repair script differs from its reviewed source.'
        $handler = Get-VmGatePath (Join-Path $osRoot 'Windows/Setup/Scripts/ErrorHandler.cmd')
        $handlerHash = (Get-FileHash -LiteralPath $handler -Algorithm SHA256).Hash
        Assert-VmGateCondition ($handlerHash -ieq $reset.setup_repair_hook.error_handler_sha256 -and $handlerHash -ieq (Get-VmGateTextHash (Get-VmGateGuestRepairCommand $reset ([guid]$disk.Guid) ([guid]$efi.guid) ([guid]$os.guid) $Nonce))) 'Ready-child ErrorHandler differs.'
        $bootFiles = Get-VmGateBootFileEvidence $efi $os
        Assert-VmGateCondition ($bootFiles.Count -eq 3) 'Ready-child signed boot evidence is incomplete.'
        foreach ($entry in $bootFiles) {
            $expected = @($reset.boot_files | Where-Object { $_.relative_path -ceq $entry.relative_path })
            Assert-VmGateCondition ($expected.Count -eq 1 -and $expected[0].sha256 -ieq $entry.sha256) 'Ready-child signed boot file changed.'
        }
        $store = Get-VmGatePath (Join-Path ($efi.letter + ':\') 'EFI/Microsoft/Boot/BCD')
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $store -Algorithm SHA256).Hash -ieq $BcdHash) 'Current main BCD differs from the externally reviewed witness.'
        $pending = $store + '.pending-' + [guid]::NewGuid().ToString('N')
        Copy-VmGateInput $store $pending $BcdHash
        $bindings = @(Get-VmGateQualifiedBcdBindings ([guid]$disk.Guid) ([guid]$efi.guid) ([guid]$os.guid) (Get-VmGatePrivateBcdDefaultLoader $pending))
        $report.qualified_devices = @($bindings | ForEach-Object { Get-VmGateQualifiedBcdEvidence $pending $_ })
        $report.bcd_read_copy = @{ path = $pending; source_sha256 = $BcdHash.ToLowerInvariant(); read_copy_sha256 = (Get-FileHash -LiteralPath $pending -Algorithm SHA256).Hash.ToLowerInvariant() }
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $store -Algorithm SHA256).Hash -ieq $BcdHash) 'Main BCD changed during isolated qualified readback.'
        Write-VmGateEvent 'ready-child-seals-verified' @{ files = $files.Count; contract_sha256 = $reset.contract_sha256; current_bcd_sha256 = $BcdHash }
        Dismount-VmGateVhd; $report.cleanup.vhd_detached = $true
        Assert-VmGateResetParentStamp $parentStamp (Get-VmGateResetParentStamp $parentStamp.path)
        $vm = Assert-VmGateMachine; $drives = @(Hyper-V\Get-VMHardDiskDrive -VM $vm -ErrorAction Stop)
        Assert-VmGateCondition ([string]$vm.State -ceq 'Off') 'Owned VM started before ready-child admission.'
        Assert-VmGateResumeAssociation $drives $parentStamp.path -SetupRecovery
        [void](Hyper-V\Remove-VMHardDiskDrive -VMHardDiskDrive $drives[0] -ErrorAction Stop)
        Invoke-VmGatePreparedGuest $report $os $retry $MaximumSeconds
        $report.status = 'PASS'; $exitCode = 0
    } catch { $report.reason = $_.Exception.Message; $report.stack = $_.ScriptStackTrace; Write-Host ('INSTALLER_READY_CHILD status=' + $report.status + ' reason=' + $report.reason) }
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
        if ($null -ne $parentStamp) {
            try { Assert-VmGateResetParentStamp $parentStamp (Get-VmGateResetParentStamp $parentStamp.path); $report.cleanup.parent_preserved = $true } catch { $report.cleanup.errors += $_.Exception.Message }
        }
        if ($null -ne $parentHandle) { $parentHandle.Dispose() }
        if ($created) {
            try {
                Assert-VmGateCondition ((Get-FileHash -LiteralPath $preparedPath -Algorithm SHA256).Hash -ieq $PreparedHash -and (Get-FileHash -LiteralPath $resetPathSafe -Algorithm SHA256).Hash -ieq $ResetHash) 'Immutable original or reset report changed.'
                if ($report.cleanup.errors.Count -gt 0) { $report.status = 'FAILED'; $report.reason = 'Owned cleanup or preserved parent verification failed.'; $exitCode = 1 }
                $report.finished_utc = [DateTime]::UtcNow.ToString('o'); $report.vm_final_state = [string](Assert-VmGateMachine).State
                Write-VmGateNewText (Join-Path $retry 'ready-child-evidence.json') ($report | ConvertTo-Json -Depth 25)
            } catch { Write-Host ('INSTALLER_READY_CHILD evidence_failed=' + $_.Exception.Message); $exitCode = 1 }
        }
        if ($null -ne $script:VmGate.journal) { $script:VmGate.journal.Dispose() }
    }
    Write-Host ('INSTALLER_READY_CHILD status=' + $report.status + ' evidence_directory=' + $report.retry_directory)
    return $exitCode
}

if ($MyInvocation.InvocationName -ne '.') {
    foreach ($name in @('PreparedWorkspace','ExpectedVmId','ExpectedNonce','ExpectedPreparedReportSha256','ResetEvidencePath','ExpectedResetEvidenceSha256','ExpectedCurrentBcdSha256','RetryEvidenceDirectory')) {
        if ($readyChildBoundNames -notcontains $name) { Write-Host ('INSTALLER_READY_CHILD status=NOT_EXECUTED reason=Required parameter is missing: ' + $name); exit 3 }
    }
    exit (Invoke-InstallerReadyChildResume @readyChildArguments)
}
