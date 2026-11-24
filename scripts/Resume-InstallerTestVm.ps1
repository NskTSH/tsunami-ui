#requires -Version 5.1
<#
.SYNOPSIS
Continues an owned installer VM at an explicitly admitted deployment failure.
.DESCRIPTION
Requires the caller's VM ID, nonce and SHA256 of the immutable failed report.
Creates a new retry evidence directory and reuses the sealed guest inputs and
disk layout after validating their recorded identities. Pre-boot recovery
repairs the explicit non-system BCD store on the owned EFI partition and keeps
the original files under unique names. Setup recovery stages two new files for
the guarded guest-side repair. The VM and VHD remain preserved after execution,
with owned host mounts detached.
The default mode admits the recorded BCD00000000/c0000035 collision before the
first guest start. Setup recovery additionally requires a SHA-pinned diagnostic
of the exact non-system-store specialize failure. It stages a guarded guest
ErrorHandler hook and preserves the existing host-side BCD bytes.
#>
[CmdletBinding()]
param(
    [string]$ResumePreparedWorkspace,
    [guid]$ExpectedVmId,
    [ValidatePattern('^[a-f0-9]{32}$')][string]$ExpectedNonce,
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedPreparedReportSha256,
    [string]$RetryEvidenceDirectory,
    [ValidateRange(300,2700)][int]$MaximumGuestSeconds = 2700,
    [string]$SetupDiagnosticPath,
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedSetupDiagnosticSha256
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Invoke-InstallerTestVm.ps1')

function Assert-VmGateResumeBindings {
    param($Owner, $Prepared, $Machine, [string]$Workspace, [guid]$VmId, [string]$Nonce)
    Assert-VmGateCondition ($VmId -ne [guid]::Empty -and $Nonce -cmatch '^[a-f0-9]{32}$') 'Resume requires an externally supplied VM ID and nonce.'
    Assert-VmGateCondition ($Owner.format -ceq 'nsktsh-disposable-installer-vm' -and $Owner.nonce -ceq $Nonce -and $Owner.work_directory -ceq $Workspace -and $Prepared.workspace -ceq $Workspace -and $Prepared.nonce -ceq $Nonce) 'Prepared owner/report identity differs.'
    Assert-VmGateCondition ($Prepared.schema_version -eq 1 -and $Prepared.status -ceq 'FAILED' -and $Prepared.reason -ceq 'installer_vm_gate_failed: Deployment command failed: bcdboot, exit=183' -and $Prepared.vm_final_state -ceq 'Off' -and $Prepared.cleanup.vhd_detached -and $Prepared.cleanup.iso_detached -and @($Prepared.cleanup.errors).Count -eq 0) 'Prepared report is not the admitted pre-boot BCDBoot failure.'
    Assert-VmGateCondition ([guid]$Prepared.vm.id -eq $VmId -and [guid]$Machine.id -eq $VmId -and $Prepared.vm.name -ceq $Owner.vm_name -and $Machine.name -ceq $Owner.vm_name -and [guid]$Prepared.vm.bios_guid -ne [guid]::Empty -and [guid]$Machine.bios_guid -eq [guid]$Prepared.vm.bios_guid -and $Machine.computer_name -ceq $Prepared.vm.computer_name) 'Prepared machine bindings differ.'
    Assert-VmGateCondition ($Owner.vhd_path -ceq $Prepared.disk.vhd_path -and $Owner.vhd_path -ceq (Join-Path $Workspace ('system-' + $Nonce + '.vhdx')) -and [uint64]$Prepared.disk.maximum_bytes -eq 64GB -and [guid]$Prepared.disk.vhd_identifier -ne [guid]::Empty -and $Prepared.disk.backing_file_id -cmatch '^[a-f0-9]{8}:[a-f0-9]{16}$') 'Prepared VHD identity is incomplete or differs.'
    Assert-VmGateCondition ($Prepared.contract_sha256 -cmatch '^[a-f0-9]{64}$' -and $Prepared.harness_sha256 -cmatch '^[a-f0-9]{64}$' -and $Prepared.vm.computer_name -cmatch '^NSKGATE[A-F0-9]{7}$') 'Prepared guest content bindings are incomplete.'
    $types = @{ efi = '{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}'; msr = '{e3c9e316-0b5c-4db8-817d-f92df00215ae}'; os = '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}' }
    $ids = @{}; $numbers = @{}
    foreach ($name in @('efi','msr','os')) {
        $part = $Prepared.disk.$name
        Assert-VmGateCondition ([guid]$part.guid -ne [guid]::Empty -and [string]$part.gpt_type -ieq $types[$name] -and [uint32]$part.number -gt 0 -and [uint64]$part.size -gt 0 -and [uint64]$part.size -le 64GB -and [uint64]$part.offset -ge 17408 -and [uint64]$part.offset -le 64GB - [uint64]$part.size -and -not $ids.ContainsKey([string]$part.guid) -and -not $numbers.ContainsKey([string]$part.number)) 'Prepared partition binding is invalid or duplicated.'
        $ids[[string]$part.guid] = $true; $numbers[[string]$part.number] = $true
    }
    Assert-VmGateCondition ([uint64]$Prepared.disk.efi.size -eq 260MB) 'Prepared EFI size differs.'
}

function Test-VmGateSetupRecoveryMode {
    param([string]$Path, [string]$Sha256)
    $hasPath = -not [string]::IsNullOrEmpty($Path)
    $hasHash = -not [string]::IsNullOrEmpty($Sha256)
    Assert-VmGateCondition ($hasPath -eq $hasHash) 'Setup recovery requires both the diagnostic path and its externally supplied SHA256.'
    if ($hasPath) { Assert-VmGateCondition ($Sha256 -cmatch '^[a-fA-F0-9]{64}$') 'Setup diagnostic SHA256 is invalid.' }
    return $hasPath
}

function Assert-VmGateResumeAssociation {
    param($Drives, [string]$OwnedVhdPath, [switch]$SetupRecovery)
    $records = @($Drives)
    if (-not $SetupRecovery) { Assert-VmGateCondition ($records.Count -eq 0) 'Pre-boot resume requires an unassociated disk.'; return }
    Assert-VmGateCondition ($records.Count -eq 1 -and [string]$records[0].Path -ieq $OwnedVhdPath) 'Setup recovery requires exactly one associated owned VHD.'
}

function Assert-VmGateSetupBcdFailure {
    param([string]$Text)
    foreach ($fragment in @('File is not system store.', '\EFI\Microsoft\Boot\BCD', 'Sysprep_Specialize_Bcd', 'Sysprep_Online_Specialize_Bcd', '0xC0000098')) {
        Assert-VmGateCondition ($Text.IndexOf($fragment, [StringComparison]::OrdinalIgnoreCase) -ge 0) 'Setup diagnostic is outside the admitted non-system-store specialize failure.'
    }
}

function Assert-VmGateSetupDiagnosticBindings {
    param($Diagnostic, $Prepared, [guid]$VmId, [string]$Nonce)
    Assert-VmGateCondition ($Diagnostic.schema_version -eq 1 -and $Diagnostic.status -ceq 'PASS_READ_ONLY_DIAGNOSTIC' -and [string]::IsNullOrEmpty([string]$Diagnostic.error)) 'Setup diagnostic did not pass read-only collection.'
    Assert-VmGateCondition ([guid]$Diagnostic.vm_id -eq $VmId -and $Diagnostic.nonce -ceq $Nonce -and $Diagnostic.vhd_path -ceq $Prepared.disk.vhd_path -and $Diagnostic.file_id -ceq $Prepared.disk.backing_file_id -and [guid]$Diagnostic.vhd_identifier -eq [guid]$Prepared.disk.vhd_identifier -and [guid]$Diagnostic.gpt_disk_guid -ne [guid]::Empty) 'Setup diagnostic belongs to a different VM or disk.'
    Assert-VmGateCondition ($Diagnostic.mounted_read_only -is [bool] -and $Diagnostic.mounted_read_only -and $Diagnostic.detached -is [bool] -and $Diagnostic.detached) 'Setup diagnostic mount or detach proof differs.'
    $disk = $Diagnostic.disk
    Assert-VmGateCondition ([uint64]$disk.size -eq 64GB -and $disk.partition_style -ceq 'GPT' -and [uint32]$disk.partition_count -eq 3 -and [uint16]$disk.bus_type_value -eq 15 -and $disk.is_read_only -is [bool] -and $disk.is_read_only -and $disk.is_boot -is [bool] -and -not $disk.is_boot -and $disk.is_system -is [bool] -and -not $disk.is_system) 'Setup diagnostic is not the read-only non-system file-backed GPT disk.'
    $expected = @{ 'Windows' = $true; 'Windows/Panther' = $true; 'NskTshInstallerInput' = $true; 'NskTshInstallerInput/boot' = $false; 'NskTshInstallerGate' = $false }
    Assert-VmGateCondition (@($Diagnostic.metadata).Count -eq $expected.Count) 'Setup diagnostic metadata count differs.'
    foreach ($entry in @($Diagnostic.metadata)) {
        $relative = ([string]$entry.relative_path).Replace('\','/')
        Assert-VmGateCondition ($expected.ContainsKey($relative) -and $entry.exists -is [bool] -and $entry.exists -eq $expected[$relative]) 'Setup diagnostic does not prove the absent bootstrap and gate.'
        if ($entry.exists) { Assert-VmGateCondition ($entry.directory -is [bool] -and $entry.directory -and [string]$entry.attributes -notmatch 'ReparsePoint') 'Setup diagnostic directory metadata differs.' }
        $expected.Remove($relative)
    }
    $names = @{}
    Assert-VmGateCondition (@($Diagnostic.files).Count -eq 2) 'Setup diagnostic requires exactly the two Panther logs.'
    foreach ($entry in @($Diagnostic.files)) {
        $relative = [string]$entry.relative_path
        Assert-VmGateCondition ($relative -cin @('Windows/Panther/setuperr.log','Windows/Panther/setupact.log') -and -not $names.ContainsKey($relative) -and [long]$entry.size_bytes -gt 0 -and [long]$entry.size_bytes -le 4MB -and [string]$entry.copied_sha256 -cmatch '^[a-f0-9]{64}$') 'Setup diagnostic log descriptor is invalid or duplicated.'
        $names[$relative] = $true
    }
}

function Read-VmGateResumeText {
    param([string]$Path, [string]$Sha256, [long]$MaximumBytes, [long]$ExpectedBytes = -1)
    $source = [IO.File]::Open((Get-VmGatePath $Path), [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    $reader = $null; $hash = [Security.Cryptography.SHA256]::Create()
    try {
        Assert-VmGateCondition ($source.Length -gt 0 -and $source.Length -le $MaximumBytes -and ($ExpectedBytes -lt 0 -or $source.Length -eq $ExpectedBytes)) 'Pinned resume text size differs or exceeds its bound.'
        $actual = [BitConverter]::ToString($hash.ComputeHash($source)).Replace('-','').ToLowerInvariant()
        Assert-VmGateCondition ($Sha256 -match '^[a-fA-F0-9]{64}$' -and $actual -ieq $Sha256) 'Pinned resume text SHA256 differs.'
        $source.Position = 0
        $reader = [IO.StreamReader]::new($source, [Text.Encoding]::UTF8, $true, 4096, $true)
        return $reader.ReadToEnd()
    } finally { if ($null -ne $reader) { $reader.Dispose() }; $hash.Dispose(); $source.Dispose() }
}

function Get-VmGateTextHash {
    param([string]$Text)
    $hash = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($hash.ComputeHash([Text.UTF8Encoding]::new($false).GetBytes($Text))).Replace('-', '').ToLowerInvariant() }
    finally { $hash.Dispose() }
}

function Get-VmGateResumePartition {
    param($Expected, [string]$FileSystem)
    $record = [ordered]@{ number = $Expected.number; guid = $Expected.guid; gpt_type = $Expected.gpt_type; offset = $Expected.offset; size = $Expected.size; letter = '' }
    $part = Assert-VmGatePartition $record
    $letter = [string]$part.DriveLetter
    if ([string]::IsNullOrEmpty($letter) -or $letter -ceq [string][char]0) {
        $free = @(Get-VmGateFreeLetters)
        Assert-VmGateCondition ($free.Count -gt 0) 'No unused owned-volume drive letter is available.'
        $letter = $free[0]
        [void](Storage\Add-PartitionAccessPath -InputObject (Assert-VmGatePartition $record) -AccessPath ($letter + ':\') -ErrorAction Stop)
    }
    Assert-VmGateCondition ($letter -cmatch '^[F-V]$') 'Owned partition has a forbidden drive letter.'
    $record.letter = $letter
    $volumes = @((Assert-VmGatePartition $record) | Storage\Get-Volume -ErrorAction Stop)
    Assert-VmGateCondition ($volumes.Count -eq 1 -and [string]$volumes[0].FileSystemType -ceq $FileSystem) 'Prepared partition filesystem differs.'
    return $record
}

function Invoke-PreparedInstallerVmResume {
    param([string]$Workspace, [guid]$VmId, [string]$Nonce, [string]$PreparedHash, [string]$RetryDirectory, [int]$MaximumSeconds, [string]$DiagnosticPath = '', [string]$DiagnosticHash = '')
    $exitCode = 3; $createdRetry = $false; $preparedPath = ''
    $setupRecovery = $false; $setupDiagnostic = $null; $admittedDiagnosticPath = ''
    $report = [ordered]@{ schema_version = 1; status = 'NOT_EXECUTED'; reason = ''; started_utc = [DateTime]::UtcNow.ToString('o'); nonce = $Nonce; workspace = $Workspace; prepared_report_sha256 = $PreparedHash; retry_directory = ''; vm = $null; disk = $null; contract_sha256 = ''; harness_sha256 = ''; collection = @{}; cleanup = [ordered]@{ vhd_detached = $true; vm_preserved = $true; vhd_preserved = $true; errors = @() } }
    $script:VmGate = @{ work = ''; owner_path = ''; nonce = $Nonce; vm_name = ''; vm_id = [guid]::Empty; previous_vm_ids = @(); vhd_path = ''; vhd_file_id = ''; vhd_identifier = ''; vhd_mounted = $false; journal = $null; disk = $null; previous_disks = @(); previous_disk_numbers = @(); read_volume_root = ''; vm_started = $false }
    try {
        $setupRecovery = Test-VmGateSetupRecoveryMode $DiagnosticPath $DiagnosticHash
        Assert-VmGateCondition ([Environment]::OSVersion.Platform -eq [PlatformID]::Win32NT -and [Environment]::Is64BitProcess -and $PSVersionTable.PSEdition -ceq 'Desktop') '64-bit Windows PowerShell is required.'
        $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
        Assert-VmGateCondition ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) 'An elevated process is required.'
        $repo = Get-VmGatePath (Split-Path -Parent $PSScriptRoot)
        $work = Get-VmGatePath $Workspace
        Assert-VmGateChild $work (Join-Path $repo 'out')
        $retry = Get-VmGatePath $RetryDirectory
        Assert-VmGateChild $retry $work
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $retry) -and (Test-Path -LiteralPath ([IO.Path]::GetDirectoryName($retry)) -PathType Container)) 'Retry evidence directory must be new and have an existing parent.'
        $ownerPath = Join-Path $work 'workspace-owner.json'
        $preparedPath = Join-Path $work 'vm-gate-evidence.json'
        Assert-VmGateCondition ((Get-FileHash -LiteralPath (Get-VmGatePath $preparedPath) -Algorithm SHA256).Hash -ieq $PreparedHash) 'Failed prepared report SHA differs.'
        $owner = Read-VmGateJson $ownerPath
        $prepared = Read-VmGateJson $preparedPath
        $machine = Read-VmGateJson (Join-Path $work 'machine-identity.json')
        Assert-VmGateResumeBindings $owner $prepared $machine $work $VmId $Nonce
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $preparedPath -Algorithm SHA256).Hash -ieq $PreparedHash) 'Failed report changed during admission.'
        if ($setupRecovery) {
            $admittedDiagnosticPath = Get-VmGatePath $DiagnosticPath
            Assert-VmGateChild $admittedDiagnosticPath $work
            $setupDiagnostic = Read-VmGateResumeText $admittedDiagnosticPath $DiagnosticHash 1MB | ConvertFrom-Json
            Assert-VmGateSetupDiagnosticBindings $setupDiagnostic $prepared $VmId $Nonce
            foreach ($entry in @($setupDiagnostic.files)) {
                $copy = Get-VmGatePath (Join-Path ([IO.Path]::GetDirectoryName($admittedDiagnosticPath)) ([IO.Path]::GetFileName([string]$entry.relative_path)))
                $text = Read-VmGateResumeText $copy $entry.copied_sha256 4MB $entry.size_bytes
                if ($entry.relative_path -ceq 'Windows/Panther/setuperr.log') { Assert-VmGateSetupBcdFailure $text }
            }
        }
        $journalPath = Get-VmGatePath (Join-Path $work 'host-events.jsonl')
        Assert-VmGateCondition ((Get-Item -LiteralPath $journalPath).Length -le 16MB) 'Original host journal exceeds its byte bound.'
        $events = @([IO.File]::ReadAllLines($journalPath) | ForEach-Object { $_ | ConvertFrom-Json })
        Assert-VmGateCondition (@($events | Where-Object { $_.event -ceq 'starting-owned-vm' }).Count -eq 0 -and @($events | Where-Object { $_.event -ceq 'command-apply-image' -and $_.details.exit_code -eq 0 }).Count -eq 1 -and @($events | Where-Object { $_.event -ceq 'command-bcdboot' -and $_.details.exit_code -eq 183 }).Count -eq 1) 'Original journal does not prove the admitted preparation point.'
        $diagnostic = ''
        foreach ($name in @('bcdboot-stdout.txt','bcdboot-stderr.txt')) {
            $path = Get-VmGatePath (Join-Path $work $name)
            Assert-VmGateCondition ((Get-Item -LiteralPath $path).Length -le 4MB) 'BCDBoot diagnostic exceeds its bound.'
            $diagnostic += [IO.File]::ReadAllText($path)
        }
        Assert-VmGateCondition (Test-VmGateBcdCollision 183 $diagnostic) 'Original BCDBoot failure is outside the recovery scope.'
        Initialize-VmGateNative
        $script:VmGate.work = $work; $script:VmGate.owner_path = $ownerPath
        $script:VmGate.vm_name = [string]$owner.vm_name; $script:VmGate.vm_id = $VmId
        $script:VmGate.vhd_path = Get-VmGatePath ([string]$prepared.disk.vhd_path)
        $script:VmGate.vhd_file_id = [string]$prepared.disk.backing_file_id
        $script:VmGate.vhd_identifier = [string]$prepared.disk.vhd_identifier
        $vm = Assert-VmGateMachine
        Assert-VmGateCondition ([string]$vm.State -ceq 'Off' -and @(Hyper-V\Get-VMNetworkAdapter -VM $vm -ErrorAction Stop).Count -eq 0 -and -not (Assert-VmGateVhd).Attached) 'Prepared VM must be off, offline, and have a detached owned disk.'
        Assert-VmGateResumeAssociation @(Hyper-V\Get-VMHardDiskDrive -VM $vm -ErrorAction Stop) $script:VmGate.vhd_path -SetupRecovery:$setupRecovery
        $systems = @(Get-CimInstance -Namespace root/virtualization/v2 -ClassName Msvm_ComputerSystem -Filter ("Name='" + $VmId.ToString('D') + "'") -ErrorAction Stop)
        Assert-VmGateCondition ($systems.Count -eq 1) 'Actual prepared VM system identity is ambiguous.'
        $settings = @(Get-CimAssociatedInstance -InputObject $systems[0] -Association Msvm_SettingsDefineState -ResultClassName Msvm_VirtualSystemSettingData -ErrorAction Stop | Where-Object { $_.VirtualSystemType -ceq 'Microsoft:Hyper-V:System:Realized' })
        Assert-VmGateCondition ($settings.Count -eq 1 -and [guid]$settings[0].BIOSGUID -eq [guid]$prepared.vm.bios_guid -and [guid]$settings[0].VirtualSystemIdentifier -eq $VmId) 'Actual prepared BIOS identity differs.'
        $firmware = Hyper-V\Get-VMFirmware -VM $vm -ErrorAction Stop
        Assert-VmGateCondition ([string]$firmware.SecureBoot -ceq 'On' -and [string]$firmware.SecureBootTemplate -ceq 'MicrosoftWindows' -and (Hyper-V\Get-VMSecurity -VM $vm -ErrorAction Stop).TpmEnabled -and [uint64]$vm.MemoryStartup -eq 6GB -and [int]$vm.ProcessorCount -eq 4 -and -not $vm.DynamicMemoryEnabled -and -not $vm.AutomaticCheckpointsEnabled) 'Prepared firmware security or hardware differs.'
        Assert-VmGateCondition ([IO.DriveInfo]::new([IO.Path]::GetPathRoot($work)).AvailableFreeSpace -ge 8GB -and (Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory * 1KB -ge 8GB) 'Resume requires 8 GiB free disk and available RAM.'
        [void](New-Item -ItemType Directory -Path $retry -ErrorAction Stop); $createdRetry = $true
        Write-VmGateNewText (Join-Path $retry 'retry-owner.json') (([ordered]@{ format = 'nsktsh-prepared-installer-vm-retry'; workspace = $work; retry_directory = $retry; nonce = $Nonce; vm_id = $VmId.ToString('D'); prepared_report_sha256 = $PreparedHash.ToLowerInvariant(); setup_diagnostic_sha256 = $DiagnosticHash.ToLowerInvariant() }) | ConvertTo-Json -Compress)
        $script:VmGate.evidence_directory = $retry
        $journalStream = [IO.File]::Open((Join-Path $retry 'host-events.jsonl'), [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
        $script:VmGate.journal = [IO.StreamWriter]::new($journalStream, [Text.UTF8Encoding]::new($false))
        $report.retry_directory = $retry; $report.vm = $prepared.vm; $report.disk = $prepared.disk
        $report.contract_sha256 = $prepared.contract_sha256; $report.harness_sha256 = $prepared.harness_sha256
        $report.status = 'FAILED'; $exitCode = 1
        Write-VmGateEvent 'admitted-prepared-resume' @{ report_sha256 = $PreparedHash; vm_id = $VmId.ToString('D'); original_nonce = $Nonce }
        Mount-VmGateVhd; $report.cleanup.vhd_detached = $false
        Assert-VmGateCondition ([string](Assert-VmGateDisk).PartitionStyle -ceq 'GPT' -and [uint32](Assert-VmGateDisk).NumberOfPartitions -eq 3) 'Prepared disk has a different layout count.'
        if ($setupRecovery) {
            Assert-VmGateCondition ([guid](Assert-VmGateDisk).Guid -eq [guid]$setupDiagnostic.gpt_disk_guid) 'Mounted GPT disk GUID differs from the pinned setup diagnostic.'
        }
        $efi = Get-VmGateResumePartition $prepared.disk.efi 'FAT32'
        $os = Get-VmGateResumePartition $prepared.disk.os 'NTFS'
        $msr = [ordered]@{ number = $prepared.disk.msr.number; guid = $prepared.disk.msr.guid; gpt_type = $prepared.disk.msr.gpt_type; offset = $prepared.disk.msr.offset; size = $prepared.disk.msr.size; letter = '' }
        [void](Assert-VmGatePartition $msr)
        $osRoot = $os.letter + ':\'
        $inputRoot = Get-VmGatePath (Join-Path $osRoot 'NskTshInstallerInput')
        Assert-VmGateCondition (-not (Test-Path -LiteralPath (Get-VmGatePath (Join-Path $inputRoot 'boot'))) -and -not (Test-Path -LiteralPath (Get-VmGatePath (Join-Path $osRoot 'NskTshInstallerGate')))) 'Prepared guest already entered the bootstrap or lifecycle gate.'
        $sealed = Get-VmGatePath (Join-Path $work 'guest-contract.json')
        $guestContract = Get-VmGatePath (Join-Path $inputRoot 'guest-contract.json')
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $sealed -Algorithm SHA256).Hash -ieq $prepared.contract_sha256 -and (Get-FileHash -LiteralPath $guestContract -Algorithm SHA256).Hash -ieq $prepared.contract_sha256) 'Sealed host or guest contract SHA differs.'
        $contract = Read-VmGateJson $guestContract
        Assert-VmGateCondition ($contract.nonce -ceq $Nonce -and [guid]$contract.expected_vm_id -eq $VmId -and [guid]$contract.expected_smbios_uuid -eq [guid]$prepared.vm.bios_guid -and $contract.expected_computer_name -ceq $prepared.vm.computer_name) 'Guest contract identity differs.'
        $inputs = @(Get-VmGateStagedFiles $contract $inputRoot)
        $harness = Get-VmGatePath (Join-Path $inputRoot 'Test-WindowsInstallerLifecycle.ps1')
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $harness -Algorithm SHA256).Hash -ieq $prepared.harness_sha256) 'Sealed guest harness SHA differs.'
        $bootstrap = Get-VmGatePath (Join-Path $inputRoot 'Start-Gate.ps1')
        $expectedBootstrap = Get-VmGateTextHash (Get-VmGateBootstrap $prepared.contract_sha256 $prepared.harness_sha256 $Nonce $prepared.vm.computer_name $VmId)
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $bootstrap -Algorithm SHA256).Hash -ieq $expectedBootstrap) 'Guest bootstrap differs from its sealed contract.'
        $unattend = Get-VmGatePath (Join-Path $osRoot 'Windows/Panther/unattend.xml')
        if (-not $setupRecovery) {
            Assert-VmGateCondition ((Get-FileHash -LiteralPath $unattend -Algorithm SHA256).Hash -ieq (Get-VmGateTextHash (Get-VmGateAnswerFile $prepared.vm.computer_name))) 'Prepared unattended deployment differs.'
        }
        Write-VmGateEvent 'sealed-guest-inputs-verified' @{ files = $inputs.Count; contract_sha256 = $prepared.contract_sha256; bootstrap_sha256 = $expectedBootstrap }
        if ($setupRecovery) {
            Assert-VmGateCondition (-not (Test-Path -LiteralPath (Get-VmGatePath (Join-Path $inputRoot 'boot-repair')))) 'Guest setup repair was already attempted.'
            foreach ($entry in @($setupDiagnostic.files)) {
                $current = Get-VmGatePath (Join-Path $osRoot $entry.relative_path)
                $text = Read-VmGateResumeText $current $entry.copied_sha256 4MB $entry.size_bytes
                if ($entry.relative_path -ceq 'Windows/Panther/setuperr.log') { Assert-VmGateSetupBcdFailure $text }
            }
            $cachedAnswer = Get-Item -LiteralPath $unattend -Force -ErrorAction Stop
            Assert-VmGateCondition ($cachedAnswer -is [IO.FileInfo] -and $cachedAnswer.Length -gt 0 -and $cachedAnswer.Length -le 4MB) 'Cached setup answer file is unavailable or exceeds its bound.'
            $store = Get-VmGatePath (Join-Path ($efi.letter + ':\') 'EFI/Microsoft/Boot/BCD')
            $loader = Get-VmGatePrivateBcdDefaultLoader $store
            $qualified = @(Get-VmGateQualifiedBcdBindings ([guid]$setupDiagnostic.gpt_disk_guid) ([guid]$efi.guid) ([guid]$os.guid) $loader)
            $readback = @($qualified | ForEach-Object { Get-VmGateQualifiedBcdEvidence $store $_ })
            $report.disk = $prepared.disk | ConvertTo-Json -Depth 10 | ConvertFrom-Json
            Add-Member -InputObject $report.disk -NotePropertyName gpt_disk_guid -NotePropertyValue ([guid]$setupDiagnostic.gpt_disk_guid).ToString('B')
            $report.disk.efi = $efi; $report.disk.os = $os
            $report.setup_recovery = [ordered]@{
                diagnostic_path = $admittedDiagnosticPath; diagnostic_sha256 = $DiagnosticHash.ToLowerInvariant()
                cached_unattend = @{ size_bytes = $cachedAnswer.Length; sha256 = (Get-FileHash -LiteralPath $unattend -Algorithm SHA256).Hash.ToLowerInvariant() }
                qualified_devices = $readback; boot_files = @(Get-VmGateBootFileEvidence $efi $os); hook = $null
            }
            $report.setup_recovery.hook = Install-VmGateGuestRepairHook $report $os
            Write-VmGateEvent 'guest-setup-repair-staged' $report.setup_recovery
        } else { $report.boot_recovery = Repair-VmGatePrivateBcd $efi $os }
        Dismount-VmGateVhd; $report.cleanup.vhd_detached = $true
        Invoke-VmGatePreparedGuest $report $os $retry $MaximumSeconds -UseExistingDisk:$setupRecovery
        $report.status = 'PASS'; $exitCode = 0
    } catch {
        $report.reason = $_.Exception.Message
        Write-Host ('INSTALLER_VM_RESUME status=' + $report.status + ' reason=' + $report.reason)
    } finally {
        if ($script:VmGate.vm_started) {
            try {
                $vm = Assert-VmGateMachine
                if ([string]$vm.State -cne 'Off') {
                    $stop = Hyper-V\Stop-VM -VM $vm -TurnOff -Force -Confirm:$false -AsJob -ErrorAction Stop
                    try { [void](Wait-Job -Job $stop -Timeout 30); Assert-VmGateCondition ($stop.State -ceq 'Completed') 'Owned VM did not stop within the cleanup bound.'; Receive-Job -Job $stop -ErrorAction Stop | Out-Null }
                    finally { if ($stop.State -in @('Completed','Failed','Stopped')) { Remove-Job -Job $stop -ErrorAction SilentlyContinue } }
                }
            } catch { $report.cleanup.errors += $_.Exception.Message }
        }
        try { Dismount-VmGateVhd; $report.cleanup.vhd_detached = -not $script:VmGate.vhd_mounted } catch { $report.cleanup.errors += $_.Exception.Message }
        if ($createdRetry) {
            try {
                Assert-VmGateOwner
                Assert-VmGateCondition ((Get-FileHash -LiteralPath $preparedPath -Algorithm SHA256).Hash -ieq $PreparedHash) 'Original failed report changed during resume.'
                if ($setupRecovery) { Assert-VmGateCondition ((Get-FileHash -LiteralPath $admittedDiagnosticPath -Algorithm SHA256).Hash -ieq $DiagnosticHash) 'Pinned setup diagnostic changed during resume.' }
                if ($report.cleanup.errors.Count -gt 0 -and $exitCode -eq 0) { $report.status = 'FAILED'; $report.reason = 'Owned cleanup could not be confirmed.'; $exitCode = 1 }
                $report.finished_utc = [DateTime]::UtcNow.ToString('o')
                $report.vm_final_state = [string](Assert-VmGateMachine).State
                Write-VmGateNewText (Join-Path $script:VmGate.evidence_directory 'resume-evidence.json') ($report | ConvertTo-Json -Depth 25)
            } catch { Write-Host ('INSTALLER_VM_RESUME evidence_failed=' + $_.Exception.Message); $exitCode = 1 }
        }
        if ($null -ne $script:VmGate.journal) { $script:VmGate.journal.Dispose() }
    }
    Write-Host ('INSTALLER_VM_RESUME status=' + $report.status + ' evidence_directory=' + $report.retry_directory)
    return $exitCode
}

if ($MyInvocation.InvocationName -ne '.') {
    foreach ($name in @('ResumePreparedWorkspace','ExpectedVmId','ExpectedNonce','ExpectedPreparedReportSha256','RetryEvidenceDirectory')) {
        if (-not $PSBoundParameters.ContainsKey($name)) { Write-Host ('INSTALLER_VM_RESUME status=NOT_EXECUTED reason=Required parameter is missing: ' + $name); exit 3 }
    }
    exit (Invoke-PreparedInstallerVmResume $ResumePreparedWorkspace $ExpectedVmId $ExpectedNonce $ExpectedPreparedReportSha256 $RetryEvidenceDirectory $MaximumGuestSeconds $SetupDiagnosticPath $ExpectedSetupDiagnosticSha256)
}
