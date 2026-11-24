#requires -Version 5.1
[CmdletBinding()]
param([string]$ReportPath)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))
$scriptPath = Join-Path $repo 'scripts/Invoke-InstallerTestVm.ps1'
$importTokens = $null; $importErrors = $null
$importAst = [Management.Automation.Language.Parser]::ParseFile($scriptPath, [ref]$importTokens, [ref]$importErrors)
if (@($importErrors).Count) { throw 'Host library cannot be parsed.' }
$mandatoryArguments = @($importAst.ParamBlock.Parameters | ForEach-Object { $_.Attributes } |
    Where-Object { $_ -is [Management.Automation.Language.AttributeAst] } |
    ForEach-Object { $_.NamedArguments } | Where-Object { $_.ArgumentName -ceq 'Mandatory' -and $_.Argument.Extent.Text -ceq '$true' })
if ($mandatoryArguments.Count) { throw 'Host library import would require command-line parameters.' }
$importOutput = @(. $scriptPath)
$importCreatedState = $null -ne (Get-Variable -Name VmGate -Scope Script -ErrorAction SilentlyContinue)
$resumeImportOutput = @(. (Join-Path $repo 'scripts/Resume-InstallerTestVm.ps1'))
$repairPath = Join-Path $repo 'scripts/Repair-InstallerGuestBoot.ps1'
$repairErrors = $null; $repairTokens = $null
[void][Management.Automation.Language.Parser]::ParseFile($repairPath, [ref]$repairTokens, [ref]$repairErrors)
if (@($repairErrors).Count) { throw 'Guest repair library cannot be parsed.' }
$repairImportOutput = @(. $repairPath)

$script:assertions = 0
function Assert-Guard {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw ('Installer VM guard regression: ' + $Message) }
    ++$script:assertions
}
function Assert-GuardThrows {
    param([scriptblock]$Operation, [string]$Message)
    $thrown = $false
    try { & $Operation | Out-Null } catch { $thrown = $true }
    Assert-Guard $thrown $Message
}
function New-GuardContract {
    return ([ordered]@{
        schema_version = 1
        working_root = 'C:/NskTshInstallerGate'
        inputs = [ordered]@{
            baseline_msi = @{ path = 'baseline.msi'; sha256 = $hashes['baseline.msi'] }
            candidate_msi = @{ path = 'candidate.msi'; sha256 = $hashes['candidate.msi'] }
            failure_transform = @{ path = 'failure.mst'; sha256 = $hashes['failure.mst'] }
            runtime_auditor = @{ path = 'auditor.ps1'; sha256 = $hashes['auditor.ps1'] }
        }
        fixture_tools = @{
            directory = 'fixture-tools'; executable = 'TsunamiUiInstallerLifecycleFixture.exe'
            files = @(@{ relative_path = 'TsunamiUiInstallerLifecycleFixture.exe'; sha256 = $hashes['fixture-tools/TsunamiUiInstallerLifecycleFixture.exe'] },
                @{ relative_path = 'Qt6Core.dll'; sha256 = $hashes['fixture-tools/Qt6Core.dll'] })
        }
    } | ConvertTo-Json -Depth 8 | ConvertFrom-Json)
}
function New-GuardGptDisk {
    param([uint32]$PartitionCount = 1)
    return [pscustomobject]@{ Number = [uint32]99; Size = [uint64]64GB; PartitionStyle = 'GPT'; NumberOfPartitions = $PartitionCount; IsBoot = $false; IsSystem = $false; IsOffline = $false; IsReadOnly = $false }
}
function New-GuardMsr {
    param([uint64]$Size = 16MB)
    return [pscustomobject]@{ DiskNumber = [uint32]99; PartitionNumber = [uint32]1; Guid = [guid]::NewGuid().ToString('B'); GptType = '{e3c9e316-0b5c-4db8-817d-f92df00215ae}'; Offset = [uint64]1MB; Size = $Size; DriveLetter = ''; IsBoot = $false; IsSystem = $false; IsOffline = $false; IsReadOnly = $false }
}

$fixture = Join-Path $repo ('out/vm-orchestrator-guards-' + [guid]::NewGuid().ToString('N'))
$fixtureIdentity = [guid]::NewGuid().ToString('N')
$report = [ordered]@{ schema_version = 1; passed = $false; scope = 'pure host admission and generated unattended/bootstrap contracts'; hyper_v_commands_executed = $false; disk_commands_executed = $false; assertions = 0 }
try {
    [void][IO.Directory]::CreateDirectory($fixture)
    [IO.File]::WriteAllText((Join-Path $fixture 'owner.txt'), $fixtureIdentity)
    [void][IO.Directory]::CreateDirectory((Join-Path $fixture 'fixture-tools'))
    $hashes = @{}
    foreach ($name in @('baseline.msi','candidate.msi','failure.mst','auditor.ps1','fixture-tools/TsunamiUiInstallerLifecycleFixture.exe','fixture-tools/Qt6Core.dll')) {
        $path = Join-Path $fixture $name
        [IO.File]::WriteAllText($path, ('guard fixture ' + $name))
        $hashes[$name] = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    Initialize-VmGateNative
    $metadata = [NskTsh.InstallerVm.FileIdentity]::Read((Join-Path $fixture 'baseline.msi'))
    Assert-Guard ($metadata.Links -eq 1 -and $metadata.Id -match '^[a-f0-9]{8}:[a-f0-9]{16}$') 'native regular-file identity differs'
    Assert-Guard ($importOutput.Count -eq 0 -and -not $importCreatedState) 'no-argument library import emitted a result or initialized the VM orchestration state'
    Assert-Guard ($resumeImportOutput.Count -eq 0 -and $null -eq (Get-Variable -Name VmGate -Scope Script -ErrorAction SilentlyContinue)) 'prepared resume library import had execution effects'
    Assert-Guard ($repairImportOutput.Count -eq 0 -and $null -eq (Get-Variable -Name VmGate -Scope Script -ErrorAction SilentlyContinue)) 'guest repair library import had execution effects'
    $childPath = Join-Path $fixture 'reset/child.vhdx'
    $parentPath = Join-Path $fixture 'preserved-parent.vhdx'
    $childIdentifier = [guid]::NewGuid().ToString('D')
    $parentIdentifier = [guid]::NewGuid().ToString('D')
    $parentTime = [DateTime]::SpecifyKind([DateTime]'2026-11-05T12:00:00', [DateTimeKind]::Utc)
    $parentPins = [pscustomobject]@{ path = $parentPath; file_id = '12345678:1234567812345678'; vhd_identifier = $parentIdentifier; length = [long]4096; last_write_utc_ticks = $parentTime.Ticks }
    $parentContext = @{ work = $fixture; vhd_path = $childPath; expected_parent = $parentPins }
    Assert-Guard ($null -eq (Get-VmGateExpectedParent @{ work = $fixture; vhd_path = $childPath })) 'ordinary dynamic VHD acquired a parent binding'
    Assert-Guard ([object]::ReferenceEquals((Get-VmGateExpectedParent $parentContext),$parentPins)) 'direct parent binding was changed or rejected'
    Assert-GuardThrows { Get-VmGateExpectedParent @{ work = $fixture; vhd_path = $childPath; expected_parent = $null } } 'explicit null parent silently selected ordinary mode'
    foreach ($defect in @('outside','sibling','self','noncanonical','missing_fileid','missing_id','empty_length','empty_time')) {
        $badParent = $parentPins | ConvertTo-Json | ConvertFrom-Json
        switch ($defect) {
            'outside' { $badParent.path = 'C:\Windows\host.vhdx' }
            'sibling' { $badParent.path = $fixture + '-sibling\parent.vhdx' }
            'self' { $badParent.path = $childPath }
            'noncanonical' { $badParent.path = $parentPath.Replace('\','/') }
            'missing_fileid' { $badParent.file_id = '' }
            'missing_id' { $badParent.vhd_identifier = [guid]::Empty.ToString('D') }
            'empty_length' { $badParent.length = 0 }
            'empty_time' { $badParent.last_write_utc_ticks = 0 }
        }
        Assert-GuardThrows { Get-VmGateExpectedParent @{ work = $fixture; vhd_path = $childPath; expected_parent = $badParent } } ('unsafe direct parent binding admitted: ' + $defect)
    }
    $dynamicRecord = [pscustomobject]@{ Path = $childPath; DiskIdentifier = $childIdentifier; Size = [uint64]64GB; VhdFormat = 'VHDX'; VhdType = 'Dynamic'; ParentPath = '' }
    Assert-VmGateVhdRecord $dynamicRecord $childPath $childIdentifier
    ++$script:assertions
    $childRecord = $dynamicRecord | ConvertTo-Json | ConvertFrom-Json
    $childRecord.VhdType = 'Differencing'; $childRecord.ParentPath = $parentPath
    Assert-VmGateVhdRecord $childRecord $childPath $childIdentifier $parentPins
    ++$script:assertions
    Assert-GuardThrows { Assert-VmGateVhdRecord $childRecord $childPath $childIdentifier } 'differencing disk admitted without explicit parent authorization'
    Assert-GuardThrows { Assert-VmGateVhdRecord $dynamicRecord $childPath $childIdentifier $parentPins } 'ordinary dynamic disk admitted as a differencing child'
    foreach ($defect in @('path','identifier','size','format','type','no_parent','foreign_parent')) {
        $badChild = $childRecord | ConvertTo-Json | ConvertFrom-Json
        switch ($defect) {
            'path' { $badChild.Path = Join-Path $fixture 'another-child.vhdx' }
            'identifier' { $badChild.DiskIdentifier = [guid]::NewGuid().ToString('D') }
            'size' { $badChild.Size = 63GB }
            'format' { $badChild.VhdFormat = 'VHD' }
            'type' { $badChild.VhdType = 'Fixed' }
            'no_parent' { $badChild.ParentPath = '' }
            'foreign_parent' { $badChild.ParentPath = Join-Path $fixture 'another-parent.vhdx' }
        }
        Assert-GuardThrows { Assert-VmGateVhdRecord $badChild $childPath $childIdentifier $parentPins } ('unsafe child VHD metadata admitted: ' + $defect)
    }
    $parentRecord = [pscustomobject]@{ Path = $parentPath; DiskIdentifier = $parentIdentifier; Size = [uint64]64GB; VhdFormat = 'VHDX'; VhdType = 'Dynamic'; ParentPath = '' }
    $parentIdentity = [pscustomobject]@{ Id = $parentPins.file_id; Links = [uint32]1 }
    $parentFile = [pscustomobject]@{ Length = $parentPins.length; LastWriteTimeUtc = $parentTime }
    Assert-VmGateParentVhdRecord $parentPins $parentRecord $parentIdentity $parentFile
    ++$script:assertions
    foreach ($defect in @('path','identifier','size','format','type','chain','fileid','links','length','time')) {
        $badParent = $parentRecord | ConvertTo-Json | ConvertFrom-Json
        $badIdentity = [pscustomobject]@{ Id = $parentIdentity.Id; Links = $parentIdentity.Links }
        $badFile = [pscustomobject]@{ Length = $parentFile.Length; LastWriteTimeUtc = $parentFile.LastWriteTimeUtc }
        switch ($defect) {
            'path' { $badParent.Path = Join-Path $fixture 'another-parent.vhdx' }
            'identifier' { $badParent.DiskIdentifier = [guid]::NewGuid().ToString('D') }
            'size' { $badParent.Size = 63GB }
            'format' { $badParent.VhdFormat = 'VHD' }
            'type' { $badParent.VhdType = 'Differencing' }
            'chain' { $badParent.ParentPath = Join-Path $fixture 'grandparent.vhdx' }
            'fileid' { $badIdentity.Id = 'ffffffff:ffffffffffffffff' }
            'links' { $badIdentity.Links = 2 }
            'length' { $badFile.Length = [long]$badFile.Length + 1 }
            'time' { $badFile.LastWriteTimeUtc = $parentTime.AddTicks(1) }
        }
        Assert-GuardThrows { Assert-VmGateParentVhdRecord $parentPins $badParent $badIdentity $badFile } ('mutated or chained parent VHD admitted: ' + $defect)
    }
    Assert-Guard (-not (Test-VmGateBcdCollision 0 '')) 'successful BCDBoot selected recovery'
    Assert-Guard (Test-VmGateBcdCollision 183 'Failed load key BCD00000000. Status: c0000035') 'admitted BCDBoot collision was rejected'
    Assert-GuardThrows { Test-VmGateBcdCollision 5 'Failed load key BCD00000000. Status: c0000035' } 'another native error selected recovery'
    Assert-GuardThrows { Test-VmGateBcdCollision 183 'another file already exists' } 'unrelated exit 183 selected recovery'
    $store = 'F:\EFI\Microsoft\Boot\BCD.pending-' + ('a' * 32)
    $bcdLoader = [guid]::NewGuid()
    $plan = Get-VmGatePrivateBcdPlan $store 'F' 'G' $bcdLoader
    Assert-Guard ($plan.Count -eq 10 -and $plan[0].Count -eq 2 -and $plan[0][0] -ceq '/createstore' -and $plan[0][1] -ceq $store) 'private BCD plan did not create the explicitly named non-system file'
    foreach ($arguments in $plan) { Assert-VmGatePrivateBcdArguments $arguments $store }
    Assert-Guard (@($plan | Where-Object { $_[0] -ceq '/store' -and $_[1] -ceq $store }).Count -eq 9) 'a BCD mutation omitted its private store'
    Assert-Guard (@($plan | ForEach-Object { $_ } | Where-Object { $_ -match '^partition=' }).Count -eq 0) 'BCDEdit partition conversion can recreate native VHD devices'
    Assert-GuardThrows { Get-VmGatePrivateBcdPlan ('C:\EFI\Microsoft\Boot\BCD.pending-' + ('a' * 32)) 'C' 'G' $bcdLoader } 'host boot partition letter admitted'
    Assert-GuardThrows { Get-VmGatePrivateBcdPlan $store 'F' 'F' $bcdLoader } 'same EFI and OS partition admitted'
    Assert-GuardThrows { Assert-VmGatePrivateBcdArguments @('/set','{bootmgr}','device','partition=F:') $store } 'default system-store command admitted'
    Assert-GuardThrows { Assert-VmGatePrivateBcdArguments @('/store',$store,'/import','C:\backup') $store } 'system-store import admitted'
    Assert-GuardThrows { Assert-VmGatePrivateBcdArguments @('/store','C:\BCD','/enum','all') $store } 'BCD command escaped its private target'
    Assert-GuardThrows { Assert-VmGatePrivateBcdArguments @('/createstore','C:\BCD') $store } 'CreateStore escaped its private filename'
    Assert-VmGateBcdStoreIdentity $store $store
    Assert-VmGateBcdStoreIdentity ('\??\' + $store) $store
    ++$script:assertions
    Assert-GuardThrows { Assert-VmGateBcdStoreIdentity '' $store } 'default system-store WMI identity admitted'
    Assert-GuardThrows { Assert-VmGateBcdStoreIdentity ('\??\C:\Windows\BCD') $store } 'foreign WMI store identity admitted'
    $gptDisk = [guid]::NewGuid(); $gptEfi = [guid]::NewGuid(); $gptOs = [guid]::NewGuid()
    $qualified = @(Get-VmGateQualifiedBcdBindings $gptDisk $gptEfi $gptOs $bcdLoader)
    Assert-Guard ($qualified.Count -eq 3 -and [guid]$qualified[0].partition_guid -eq $gptEfi -and [guid]$qualified[1].partition_guid -eq $gptOs -and [guid]$qualified[2].partition_guid -eq $gptOs -and $qualified[2].element_type -eq [uint32]0x21000001) 'qualified EFI and OS device bindings differ'
    Assert-GuardThrows { Get-VmGateQualifiedBcdBindings ([guid]::Empty) $gptEfi $gptOs $bcdLoader } 'missing GPT disk GUID admitted'
    Assert-GuardThrows { Get-VmGateQualifiedBcdBindings $gptDisk $gptEfi $gptEfi $bcdLoader } 'same qualified EFI and OS partition admitted'
    foreach ($binding in $qualified) {
        $element = [pscustomobject]@{
            StoreFilePath = '\??\' + $store; ObjectId = $binding.object_id; Type = $binding.element_type
            Device = [pscustomobject]@{ CimClass = [pscustomobject]@{ CimClassName = 'BcdDeviceQualifiedPartitionData' }; DeviceType = [uint32]6; PartitionStyle = [uint32]1; AdditionalOptions = ''; DiskSignature = $binding.disk_guid; PartitionIdentifier = $binding.partition_guid }
        }
        Assert-VmGateQualifiedBcdElement $element $binding $store
        ++$script:assertions
        foreach ($defect in @('class','device_type','partition_style','disk_guid','partition_guid','options','store','object','element_type')) {
            $badElement = $element | ConvertTo-Json -Depth 8 | ConvertFrom-Json
            switch ($defect) {
                'class' { $badElement.Device.CimClass.CimClassName = 'BcdDeviceLocateElementChildData' }
                'device_type' { $badElement.Device.DeviceType = [uint32]8 }
                'partition_style' { $badElement.Device.PartitionStyle = [uint32]0 }
                'disk_guid' { $badElement.Device.DiskSignature = [guid]::NewGuid().ToString('B') }
                'partition_guid' { $badElement.Device.PartitionIdentifier = [guid]::NewGuid().ToString('B') }
                'options' { $badElement.Device.AdditionalOptions = [guid]::NewGuid().ToString('B') }
                'store' { $badElement.StoreFilePath = '' }
                'object' { $badElement.ObjectId = [guid]::NewGuid().ToString('B') }
                'element_type' { $badElement.Type = [uint32]0 }
            }
            Assert-GuardThrows { Assert-VmGateQualifiedBcdElement $badElement $binding $store } ('unqualified or foreign BCD element admitted: ' + $defect)
        }
    }
    $resumeNonce = 'd' * 32; $resumeVm = [guid]::NewGuid(); $resumeBios = [guid]::NewGuid()
    $resumeOwner = [pscustomobject]@{ format = 'nsktsh-disposable-installer-vm'; nonce = $resumeNonce; work_directory = $fixture; vm_name = 'NskTshInstaller-' + $resumeNonce; vhd_path = Join-Path $fixture ('system-' + $resumeNonce + '.vhdx') }
    $resumeMachine = [pscustomobject]@{ id = $resumeVm.ToString('D'); name = $resumeOwner.vm_name; bios_guid = $resumeBios.ToString('D'); computer_name = 'NSKGATEDDDDDDD' }
    $resumePrepared = [pscustomobject]@{
        schema_version = 1; status = 'FAILED'; reason = 'installer_vm_gate_failed: Deployment command failed: bcdboot, exit=183'; vm_final_state = 'Off'
        workspace = $fixture; nonce = $resumeNonce; vm = $resumeMachine; contract_sha256 = 'a' * 64; harness_sha256 = 'b' * 64
        cleanup = @{ vhd_detached = $true; iso_detached = $true; errors = @() }
        disk = @{
            vhd_path = $resumeOwner.vhd_path; vhd_identifier = [guid]::NewGuid().ToString('D'); backing_file_id = '12345678:1234567812345678'; maximum_bytes = 64GB
            msr = @{ number = 1; guid = [guid]::NewGuid().ToString('B'); gpt_type = '{e3c9e316-0b5c-4db8-817d-f92df00215ae}'; offset = 17408; size = 16759808 }
            efi = @{ number = 2; guid = [guid]::NewGuid().ToString('B'); gpt_type = '{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}'; offset = 16MB; size = 260MB }
            os = @{ number = 3; guid = [guid]::NewGuid().ToString('B'); gpt_type = '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}'; offset = 276MB; size = 64GB - 277MB }
        }
    }
    Assert-VmGateResumeBindings $resumeOwner $resumePrepared $resumeMachine $fixture $resumeVm $resumeNonce
    ++$script:assertions
    foreach ($defect in @('nonce','vm_id','failure','attached','vhd_id','partition_type','partition_number')) {
        $badResume = $resumePrepared | ConvertTo-Json -Depth 10 | ConvertFrom-Json
        switch ($defect) {
            'nonce' { $badResume.nonce = 'e' * 32 }
            'vm_id' { $badResume.vm.id = [guid]::NewGuid().ToString('D') }
            'failure' { $badResume.reason = 'another failure' }
            'attached' { $badResume.cleanup.vhd_detached = $false }
            'vhd_id' { $badResume.disk.backing_file_id = '' }
            'partition_type' { $badResume.disk.efi.gpt_type = $badResume.disk.os.gpt_type }
            'partition_number' { $badResume.disk.efi.number = $badResume.disk.os.number }
        }
        Assert-GuardThrows { Assert-VmGateResumeBindings $resumeOwner $badResume $resumeMachine $fixture $resumeVm $resumeNonce } ('unsafe prepared resume binding admitted: ' + $defect)
    }
    Assert-Guard (-not (Test-VmGateSetupRecoveryMode '' '')) 'empty recovery options selected setup mode'
    Assert-Guard (Test-VmGateSetupRecoveryMode 'diagnostic.json' ('a' * 64)) 'paired diagnostic recovery options rejected'
    Assert-GuardThrows { Test-VmGateSetupRecoveryMode 'diagnostic.json' '' } 'unpinned setup diagnostic admitted'
    Assert-GuardThrows { Test-VmGateSetupRecoveryMode '' ('a' * 64) } 'diagnostic SHA without path admitted'
    Assert-GuardThrows { Test-VmGateSetupRecoveryMode 'diagnostic.json' 'bad-hash' } 'malformed setup diagnostic SHA admitted'
    Assert-VmGateResumeAssociation @() $resumeOwner.vhd_path
    Assert-VmGateResumeAssociation @(@{ Path = $resumeOwner.vhd_path }) $resumeOwner.vhd_path -SetupRecovery
    $script:assertions += 2
    Assert-GuardThrows { Assert-VmGateResumeAssociation @(@{ Path = $resumeOwner.vhd_path }) $resumeOwner.vhd_path } 'preboot mode admitted a disk association'
    Assert-GuardThrows { Assert-VmGateResumeAssociation @() $resumeOwner.vhd_path -SetupRecovery } 'setup recovery admitted absent disk association'
    Assert-GuardThrows { Assert-VmGateResumeAssociation @(@{ Path = 'D:\foreign.vhdx' }) $resumeOwner.vhd_path -SetupRecovery } 'setup recovery admitted foreign disk association'
    Assert-GuardThrows { Assert-VmGateResumeAssociation @(@{ Path = $resumeOwner.vhd_path },@{ Path = $resumeOwner.vhd_path }) $resumeOwner.vhd_path -SetupRecovery } 'setup recovery admitted duplicate disk association'
    $setupFailure = 'SYSPRP BCD: File is not system store. File: \Device\HarddiskVolume2\EFI\Microsoft\Boot\BCD Status: 0. Sysprep_Specialize_Bcd 0xC0000098 Sysprep_Online_Specialize_Bcd'
    Assert-VmGateSetupBcdFailure $setupFailure
    Assert-GuestRepairFailure $setupFailure
    $script:assertions += 2
    foreach ($fragment in @('File is not system store.','\EFI\Microsoft\Boot\BCD','Sysprep_Specialize_Bcd','Sysprep_Online_Specialize_Bcd','0xC0000098')) {
        $badFailure = $setupFailure.Replace($fragment,'removed')
        Assert-GuardThrows { Assert-VmGateSetupBcdFailure $badFailure } ('incomplete setup recovery failure admitted: ' + $fragment)
        Assert-GuardThrows { Assert-GuestRepairFailure $badFailure } ('incomplete guest recovery failure admitted: ' + $fragment)
    }
    $setupDiagnostic = [pscustomobject]@{
        schema_version = 1; status = 'PASS_READ_ONLY_DIAGNOSTIC'; error = ''; vm_id = $resumeVm.ToString('D'); nonce = $resumeNonce
        vhd_path = $resumePrepared.disk.vhd_path; file_id = $resumePrepared.disk.backing_file_id; vhd_identifier = $resumePrepared.disk.vhd_identifier; gpt_disk_guid = $gptDisk.ToString('D')
        mounted_read_only = $true; detached = $true
        disk = @{ size = 64GB; partition_style = 'GPT'; partition_count = 3; bus_type_value = 15; is_read_only = $true; is_boot = $false; is_system = $false }
        metadata = @(@{ relative_path = 'Windows'; exists = $true; directory = $true; attributes = 'Directory' },@{ relative_path = 'Windows/Panther'; exists = $true; directory = $true; attributes = 'Directory' },@{ relative_path = 'NskTshInstallerInput'; exists = $true; directory = $true; attributes = 'Directory' },@{ relative_path = 'NskTshInstallerInput/boot'; exists = $false },@{ relative_path = 'NskTshInstallerGate'; exists = $false })
        files = @(@{ relative_path = 'Windows/Panther/setuperr.log'; size_bytes = 1280; copied_sha256 = 'a' * 64 },@{ relative_path = 'Windows/Panther/setupact.log'; size_bytes = 125517; copied_sha256 = 'b' * 64 })
    }
    Assert-VmGateSetupDiagnosticBindings $setupDiagnostic $resumePrepared $resumeVm $resumeNonce
    ++$script:assertions
    foreach ($defect in @('status','vm','nonce','path','fileid','vhdid','gptid','readonly','detached','size','style','parts','bus','boot','system','readflag','boot_present','gate_present','reparse','metadata_duplicate','file_duplicate','file_size','file_hash')) {
        $badDiagnostic = $setupDiagnostic | ConvertTo-Json -Depth 10 | ConvertFrom-Json
        switch ($defect) {
            'status' { $badDiagnostic.status = 'FAILED' }
            'vm' { $badDiagnostic.vm_id = [guid]::NewGuid().ToString('D') }
            'nonce' { $badDiagnostic.nonce = 'e' * 32 }
            'path' { $badDiagnostic.vhd_path = 'D:\foreign.vhdx' }
            'fileid' { $badDiagnostic.file_id = 'ffffffff:ffffffffffffffff' }
            'vhdid' { $badDiagnostic.vhd_identifier = [guid]::NewGuid().ToString('D') }
            'gptid' { $badDiagnostic.gpt_disk_guid = [guid]::Empty.ToString('D') }
            'readonly' { $badDiagnostic.mounted_read_only = $false }
            'detached' { $badDiagnostic.detached = $false }
            'size' { $badDiagnostic.disk.size = 63GB }
            'style' { $badDiagnostic.disk.partition_style = 'MBR' }
            'parts' { $badDiagnostic.disk.partition_count = 4 }
            'bus' { $badDiagnostic.disk.bus_type_value = 7 }
            'boot' { $badDiagnostic.disk.is_boot = $true }
            'system' { $badDiagnostic.disk.is_system = $true }
            'readflag' { $badDiagnostic.disk.is_read_only = $false }
            'boot_present' { $badDiagnostic.metadata[3].exists = $true }
            'gate_present' { $badDiagnostic.metadata[4].exists = $true }
            'reparse' { $badDiagnostic.metadata[0].attributes = 'Directory, ReparsePoint' }
            'metadata_duplicate' { $badDiagnostic.metadata[1].relative_path = 'Windows' }
            'file_duplicate' { $badDiagnostic.files[1].relative_path = $badDiagnostic.files[0].relative_path }
            'file_size' { $badDiagnostic.files[0].size_bytes = 5MB }
            'file_hash' { $badDiagnostic.files[0].copied_sha256 = 'bad-hash' }
        }
        Assert-GuardThrows { Assert-VmGateSetupDiagnosticBindings $badDiagnostic $resumePrepared $resumeVm $resumeNonce } ('unsafe setup diagnostic admitted: ' + $defect)
    }
    $guestPins = [pscustomobject]@{ vm_id = $resumeVm; bios_uuid = $resumeBios; nonce = $resumeNonce; contract_sha256 = 'a' * 64; disk_guid = $gptDisk; efi_guid = $gptEfi; os_guid = $gptOs }
    $guestMachine = [pscustomobject]@{ sid = 'S-1-5-18'; is_64_bit = $true; elevated = $true; windows_root = 'C:\Windows'; manufacturer = 'Microsoft Corporation'; model = 'Virtual Machine'; bios_uuid = $resumeBios.ToString('D'); vm_id = $resumeVm.ToString('D') }
    Assert-GuestRepairMachine $guestMachine $guestPins
    ++$script:assertions
    foreach ($defect in @('sid','bitness','elevation','root','manufacturer','model','bios','vm')) {
        $badMachine = $guestMachine | ConvertTo-Json | ConvertFrom-Json
        switch ($defect) {
            'sid' { $badMachine.sid = 'S-1-5-21-1' }
            'bitness' { $badMachine.is_64_bit = $false }
            'elevation' { $badMachine.elevated = $false }
            'root' { $badMachine.windows_root = 'D:\Windows' }
            'manufacturer' { $badMachine.manufacturer = 'Host PC manufacturer' }
            'model' { $badMachine.model = 'Host PC model' }
            'bios' { $badMachine.bios_uuid = [guid]::NewGuid().ToString('D') }
            'vm' { $badMachine.vm_id = [guid]::NewGuid().ToString('D') }
        }
        Assert-GuardThrows { Assert-GuestRepairMachine $badMachine $guestPins } ('host/foreign guest repair context admitted: ' + $defect)
    }
    # The real entry point must refuse this ordinary host process before any
    # guest file, registry, BCD, disk or reboot operation can be reached.
    Assert-GuardThrows { Invoke-InstallerGuestBootRepair $guestPins } 'guest repair entry point ran in the host process'
    $guestContract = [pscustomobject]@{ schema_version = 1; nonce = $resumeNonce; expected_vm_id = $resumeVm.ToString('D'); expected_smbios_uuid = $resumeBios.ToString('D'); working_root = 'C:/NskTshInstallerGate' }
    Assert-GuestRepairContract $guestContract $guestPins
    ++$script:assertions
    foreach ($property in @('schema_version','nonce','expected_vm_id','expected_smbios_uuid','working_root')) {
        $badContract = $guestContract | ConvertTo-Json | ConvertFrom-Json
        $badContract.$property = if ($property -eq 'schema_version') { 2 } elseif ($property -match 'id|uuid') { [guid]::NewGuid().ToString('D') } else { 'foreign' }
        Assert-GuardThrows { Assert-GuestRepairContract $badContract $guestPins } ('foreign repair contract admitted: ' + $property)
    }
    $proof = [pscustomobject]@{ system = [int]1; system_kind = 'DWord'; hive_native_path = '\Device\HarddiskVolume2\EFI\Microsoft\Boot\BCD'; efi_native_device = '\Device\HarddiskVolume2' }
    Assert-GuestRepairSystemStoreProof $proof
    ++$script:assertions
    foreach ($defect in @('system_absent','system_zero','system_string','system_kind','copy_backing','foreign_efi','native_alias')) {
        $badProof = $proof | ConvertTo-Json | ConvertFrom-Json
        $badProof.system = [int]1
        switch ($defect) {
            'system_absent' { $badProof.system = $null }
            'system_zero' { $badProof.system = 0 }
            'system_string' { $badProof.system = '1' }
            'system_kind' { $badProof.system_kind = 'String' }
            'copy_backing' { $badProof.hive_native_path = '\Device\HarddiskVolume3\NskTshInstallerInput\boot-repair\source-copy.bcd' }
            'foreign_efi' { $badProof.hive_native_path = '\Device\HarddiskVolume4\EFI\Microsoft\Boot\BCD' }
            'native_alias' { $badProof.efi_native_device = 'C:' }
        }
        Assert-GuardThrows { Assert-GuestRepairSystemStoreProof $badProof } ('unproven system store admitted: ' + $defect)
    }
    foreach ($binding in $qualified) {
        $guestElement = [pscustomobject]@{ ObjectId = $binding.object_id; Type = [uint32]$binding.element_type; Device = [pscustomobject]@{ CimClass = [pscustomobject]@{ CimClassName = 'BcdDeviceQualifiedPartitionData' }; DeviceType = [uint32]6; PartitionStyle = [uint32]1; DiskSignature = $binding.disk_guid; PartitionIdentifier = $binding.partition_guid; AdditionalOptions = '' } }
        Assert-GuestRepairDevice $guestElement ([guid]$binding.object_id) ([uint32]$binding.element_type) ([guid]$binding.disk_guid) ([guid]$binding.partition_guid)
        ++$script:assertions
        foreach ($defect in @('native_vhd','class','style','disk','partition','object','type','options')) {
            $badElement = $guestElement | ConvertTo-Json -Depth 8 | ConvertFrom-Json
            switch ($defect) {
                'native_vhd' { $badElement.Device.DeviceType = 8 }
                'class' { $badElement.Device.CimClass.CimClassName = 'BcdDeviceFileData' }
                'style' { $badElement.Device.PartitionStyle = 0 }
                'disk' { $badElement.Device.DiskSignature = [guid]::NewGuid().ToString('D') }
                'partition' { $badElement.Device.PartitionIdentifier = [guid]::NewGuid().ToString('D') }
                'object' { $badElement.ObjectId = [guid]::NewGuid().ToString('D') }
                'type' { $badElement.Type = 0 }
                'options' { $badElement.Device.AdditionalOptions = [guid]::NewGuid().ToString('D') }
            }
            Assert-GuardThrows { Assert-GuestRepairDevice $badElement ([guid]$binding.object_id) ([uint32]$binding.element_type) ([guid]$binding.disk_guid) ([guid]$binding.partition_guid) } ('unsafe guest BCD device admitted: ' + $defect)
        }
    }
    $guestEfiSource = '\\?\Volume{' + [guid]::NewGuid().ToString('D') + '}\EFI\Microsoft\Boot\BCD'
    Assert-GuestRepairStorePath ('\??\' + $guestEfiSource.Substring(4)) $guestEfiSource
    ++$script:assertions
    Assert-GuardThrows { Assert-GuestRepairStorePath '' $guestEfiSource } 'default alias admitted as an explicit EFI store'
    Assert-GuardThrows { Assert-GuestRepairStorePath 'C:\NskTshInstallerInput\boot-repair\source-copy.bcd' $guestEfiSource } 'logical backup admitted as the EFI source'
    $repairCommand = Get-VmGateGuestRepairCommand $resumePrepared $gptDisk $gptEfi $gptOs $resumeNonce
    Assert-Guard ($repairCommand.StartsWith('@echo off') -and $repairCommand.Contains('-ExpectedVmId ' + $resumeVm.ToString('D')) -and $repairCommand.Contains('-ExpectedBiosUuid ' + $resumeBios.ToString('D')) -and $repairCommand.Contains('-ExpectedDiskGuid ' + $gptDisk.ToString('D')) -and $repairCommand.Contains('-ExpectedContractSha256 ' + ('a' * 64)) -and $repairCommand.TrimEnd().EndsWith('exit /b 0')) 'generated error handler omitted external identity pins'
    Assert-GuardThrows { Get-VmGateGuestRepairCommand $resumePrepared $gptDisk $gptEfi $gptOs 'bad nonce&command' } 'error handler admitted command injection in nonce'
    Assert-GuardThrows { Get-VmGateGuestRepairCommand $resumePrepared $gptDisk $gptEfi $gptEfi $resumeNonce } 'error handler admitted identical EFI/OS partition pins'
    foreach ($filesystem in @('UDF','CDFS')) {
        Assert-VmGateOpticalFileSystem @{ FileSystem = $filesystem; Flags = [uint32]0x00080000 }
        ++$script:assertions
    }
    Assert-GuardThrows { Assert-VmGateOpticalFileSystem @{ FileSystem = 'Unknown'; Flags = [uint32]0x00080000 } } 'unknown native filesystem admitted'
    Assert-GuardThrows { Assert-VmGateOpticalFileSystem @{ FileSystem = 'NTFS'; Flags = [uint32]0x00080000 } } 'non-optical native filesystem admitted'
    Assert-GuardThrows { Assert-VmGateOpticalFileSystem @{ FileSystem = 'UDF'; Flags = [uint32]0 } } 'writable optical filesystem admitted'
    Assert-Guard ($null -eq (Get-VmGateInitialMsr -Disk (New-GuardGptDisk 0) -Partitions @())) 'empty freshly initialized GPT was rejected'
    foreach ($size in @(16MB, 128MB)) {
        $msr = New-GuardMsr $size
        $admittedMsr = Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr)
        Assert-Guard ([object]::ReferenceEquals($admittedMsr, $msr)) 'automatically created MSR identity was replaced'
    }
    # Exact vm-01 read-only observation, captured 2026-11-05. This MSR begins
    # after the primary GPT entries and ends at the 16 MiB boundary.
    $msr = New-GuardMsr 16759808
    $msr.Offset = [uint64]17408
    $msr.DriveLetter = [char]0
    Assert-Guard ([object]::ReferenceEquals((Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr)), $msr)) 'observed Windows header-shortened MSR geometry was rejected'
    foreach ($size in @(16759296, 16760320)) {
        $msr = New-GuardMsr $size
        $msr.Offset = [uint64]17408
        Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr) } 'an adjacent unobserved shortened MSR size was admitted'
    }
    $msr = New-GuardMsr 16759808
    $msr.Offset = [uint64]17920
    Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr) } 'a shortened MSR at an unobserved offset was admitted'
    $msr = New-GuardMsr
    $msr.DriveLetter = [char]0
    Assert-Guard ($null -ne (Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr))) 'unassigned char-zero MSR drive letter was rejected'
    $msr = New-GuardMsr
    $msr.GptType = '{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}'
    Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr) } 'unexpected initial EFI partition admitted'
    Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk 2) -Partitions @((New-GuardMsr), (New-GuardMsr)) } 'multiple initial partitions admitted'
    Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @((New-GuardMsr 32MB)) } 'unexpected MSR size admitted'
    foreach ($property in @('IsBoot','IsSystem','IsOffline','IsReadOnly')) {
        $msr = New-GuardMsr
        $msr.$property = $true
        Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr) } ('unsafe initial MSR state admitted: ' + $property)
    }
    $msr = New-GuardMsr
    $msr.DiskNumber = [uint32]98
    Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr) } 'MSR from another disk admitted'
    $msr = New-GuardMsr
    $msr.DriveLetter = 'F'
    Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr) } 'MSR with an assigned drive letter admitted'
    $msr = New-GuardMsr
    $msr.Guid = [guid]::Empty.ToString('B')
    Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr) } 'MSR without a unique identity admitted'
    $msr = New-GuardMsr
    $msr.Offset = [uint64]64GB
    Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk) -Partitions @($msr) } 'MSR outside its disk admitted'
    Assert-GuardThrows { Get-VmGateInitialMsr -Disk (New-GuardGptDisk 0) -Partitions @((New-GuardMsr)) } 'inconsistent initial partition count admitted'
    $disk = New-GuardGptDisk
    $disk.PartitionStyle = 'MBR'
    Assert-GuardThrows { Get-VmGateInitialMsr -Disk $disk -Partitions @((New-GuardMsr)) } 'non-GPT initial disk admitted'
    foreach ($property in @('IsBoot','IsSystem','IsOffline','IsReadOnly')) {
        $disk = New-GuardGptDisk
        $disk.$property = $true
        Assert-GuardThrows { Get-VmGateInitialMsr -Disk $disk -Partitions @((New-GuardMsr)) } ('unsafe initial disk state admitted: ' + $property)
    }
    foreach ($invalid in @('W:\must-never-be-inspected','C:\fixture\.env.production','C:\secrets\input.iso','C:\fixture\server.key','C:\fixture\CON.txt','C:\fixture\item.','C:\fixture\input.iso:stream','\\?\C:\fixture\input.iso','relative/input.iso')) {
        Assert-GuardThrows { Get-VmGatePath $invalid } ('unsafe host path admitted: ' + $invalid)
    }
    foreach ($invalid in @('../candidate.msi','tools/../candidate.msi','/candidate.msi','tools\file.dll','tools//file.dll','tools/.env','tools/secrets/payload','tools/credential.pem','tools/LPT1.bin','tools/file.')) {
        Assert-GuardThrows { Get-VmGateRelativePath $invalid } ('unsafe input relative path admitted: ' + $invalid)
    }
    Assert-Guard ((Get-VmGateRelativePath 'tools/platforms/qwindows.dll') -ceq 'tools/platforms/qwindows.dll') 'valid relative path differs'
    Assert-GuardThrows { Assert-VmGateChild 'D:\out-copy\file' 'D:\out' } 'sibling prefix admitted as child'
    Assert-VmGateChild 'D:\out\file' 'D:\out'
    ++$script:assertions
    $contract = New-GuardContract
    $files = @(Get-VmGateStagedFiles $contract $fixture)
    Assert-Guard ($files.Count -eq 6) 'manifest was nested or lost entries'
    Assert-Guard ($contract.inputs.baseline_msi.path -ceq 'C:/NskTshInstallerInput/baseline.msi' -and $contract.fixture_tools.directory -ceq 'C:/NskTshInstallerInput/fixture-tools') 'relative bundle was not rebound before sealing'
    Assert-Guard (@(Get-VmGateStagedFiles $contract $fixture).Count -eq 6) 'already rebound contract cannot be admitted'
    $bad = New-GuardContract
    $bad.inputs.candidate_msi.path = '../candidate.msi'
    Assert-GuardThrows { Get-VmGateStagedFiles $bad $fixture } 'relative bundle escape admitted'
    $bad = New-GuardContract
    $bad.inputs.candidate_msi.path = 'C:/elsewhere/candidate.msi'
    Assert-GuardThrows { Get-VmGateStagedFiles $bad $fixture } 'external guest path admitted'
    $bad = New-GuardContract
    $bad.inputs.candidate_msi.path = 'BASELINE.MSI'
    Assert-GuardThrows { Get-VmGateStagedFiles $bad $fixture } 'case-alias duplicate admitted'
    $bad = New-GuardContract
    $bad.inputs.candidate_msi.sha256 = 'b' * 64
    Assert-GuardThrows { Get-VmGateStagedFiles $bad $fixture } 'changed input admitted'
    $bad = New-GuardContract
    $bad.inputs.runtime_auditor.path = 'Start-Gate.ps1'
    Assert-GuardThrows { Get-VmGateStagedFiles $bad $fixture } 'reserved bootstrap path admitted'
    foreach ($directory in @('tools','../fixture-tools','C:/elsewhere/fixture-tools')) {
        $bad = New-GuardContract
        $bad.fixture_tools.directory = $directory
        Assert-GuardThrows { Get-VmGateStagedFiles $bad $fixture } ('unexpected fixture tools directory admitted: ' + $directory)
    }

    # Use the actual producer's pure contract constructor, with tiny opaque
    # input files. No preparation, CPack, MSI, Hyper-V or disk command is run.
    $producerTokens = $null; $producerErrors = $null
    $producerAst = [Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'New-InstallerLifecycleInputs.ps1'), [ref]$producerTokens, [ref]$producerErrors)
    Assert-Guard (@($producerErrors).Count -eq 0) 'input producer cannot be parsed'
    $constructors = @($producerAst.FindAll({
        param($node)
        $node -is [Management.Automation.Language.AssignmentStatementAst] -and
            $node.Left -is [Management.Automation.Language.VariableExpressionAst] -and
            $node.Left.VariablePath.UserPath -ceq 'contract'
    }, $true))
    Assert-Guard ($constructors.Count -eq 1) 'input producer needs one unambiguous contract constructor'
    $unsafeConstructorNodes = @($constructors[0].FindAll({
        param($node)
        $node -is [Management.Automation.Language.InvokeMemberExpressionAst] -or
            ($node -is [Management.Automation.Language.CommandAst] -and $node.GetCommandName() -cnotin @('Sort-Object','ForEach-Object'))
    }, $true))
    Assert-Guard ($unsafeConstructorNodes.Count -eq 0) 'producer constructor has effects beyond pure contract assembly'
    $producerInputs = [ordered]@{}
    foreach ($entry in @(@('baseline_msi','baseline/NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.msi'),
        @('candidate_msi','candidate/NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.msi'),
        @('failure_transform','failure-after-execute.mst'), @('runtime_auditor','Verify-AppLocalRuntime.ps1'))) {
        $path = Join-Path $fixture $entry[1]
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))
        [IO.File]::WriteAllText($path, ('producer-shape fixture ' + $entry[0]))
        $producerInputs[$entry[0]] = [ordered]@{ path = $entry[1]; sha256 = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() }
    }
    $toolInventory = @{ 'TsunamiUiInstallerLifecycleFixture.exe' = $hashes['fixture-tools/TsunamiUiInstallerLifecycleFixture.exe']; 'Qt6Core.dll' = $hashes['fixture-tools/Qt6Core.dll'] }
    $factory = [scriptblock]::Create('param($inputs, $toolInventory)' + [Environment]::NewLine + $constructors[0].Extent.Text + [Environment]::NewLine + '$contract')
    $producerContract = & $factory $producerInputs $toolInventory
    $producerTemplate = Join-Path $fixture 'contract-template.json'
    Write-VmGateNewText $producerTemplate ($producerContract | ConvertTo-Json -Depth 12)
    $producerContract = Read-VmGateJson $producerTemplate
    Assert-Guard ($producerContract.fixture_tools.directory -ceq 'fixture-tools' -and $producerContract.expected_vm_id -ceq '' -and $producerContract.expected_smbios_uuid -ceq '') 'producer contract shape or unbound identity differs'
    $producerFiles = @(Get-VmGateStagedFiles $producerContract $fixture)
    Assert-Guard ($producerFiles.Count -eq 6 -and $producerContract.fixture_tools.directory -ceq 'C:/NskTshInstallerInput/fixture-tools') 'actual producer contract cannot be staged'
    Assert-Guard ($producerContract.inputs.baseline_msi.path -ceq 'C:/NskTshInstallerInput/baseline/NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.msi' -and @($producerFiles | Where-Object { $_.relative -ceq 'fixture-tools/Qt6Core.dll' }).Count -eq 1) 'producer input hierarchy was not preserved'

    [xml]$answer = Get-VmGateAnswerFile 'NSKGATE123ABCD'
    $namespaces = [Xml.XmlNamespaceManager]::new($answer.NameTable)
    $namespaces.AddNamespace('u', 'urn:schemas-microsoft-com:unattend')
    Assert-Guard ($answer.SelectSingleNode('//u:settings[@pass="specialize"]//u:ComputerName', $namespaces).InnerText -ceq 'NSKGATE123ABCD') 'specialize name differs'
    Assert-Guard ($answer.SelectSingleNode('//u:settings[@pass="oobeSystem"]//u:Reseal/u:Mode', $namespaces).InnerText -ceq 'Audit') 'OOBE does not enter audit mode'
    Assert-Guard ($answer.SelectSingleNode('//u:settings[@pass="auditUser"]//u:Reseal/u:ForceShutdownNow', $namespaces).InnerText -ceq 'true') 'audit completion will not shut down'
    Assert-Guard ($answer.SelectSingleNode('//u:settings[@pass="auditUser"]//u:RunSynchronousCommand/u:Path', $namespaces).InnerText.Contains('C:\NskTshInstallerInput\Start-Gate.ps1')) 'synchronous audit wrapper path differs'
    Assert-Guard ($answer.SelectNodes('//*[local-name()="Password" or local-name()="AutoLogon" or local-name()="Credentials" or local-name()="ProductKey"]').Count -eq 0) 'answer file contains credential/account/key material'
    Assert-GuardThrows { Get-VmGateAnswerFile 'INVALID&NAME' } 'untrusted computer name admitted'
    $vmId = [guid]::NewGuid()
    $bootstrap = Get-VmGateBootstrap ('a' * 64) ('b' * 64) ('c' * 32) 'NSKGATE123ABCD' $vmId
    $tokens = $null; $errors = $null
    [void][Management.Automation.Language.Parser]::ParseInput($bootstrap, [ref]$tokens, [ref]$errors)
    Assert-Guard (@($errors).Count -eq 0) 'generated bootstrap is invalid PowerShell'
    Assert-Guard ($bootstrap.Contains($vmId.ToString('D')) -and $bootstrap.Contains('-ExpectedContractSha256') -and $bootstrap.Contains('-ExpectedNonce') -and $bootstrap.Contains('-ExpectedComputerName') -and $bootstrap.Contains('-ExpectedVmId')) 'bootstrap omitted an independent binding'
    Assert-Guard ($bootstrap.Contains('$outcome.exit_code = [int]$process.ExitCode') -and $bootstrap.TrimEnd().EndsWith('exit 0')) 'setup return code hid the guest outcome or prevents Reseal'
    Assert-Guard ($bootstrap.Contains('Bootstrap was already entered') -and -not $bootstrap.Contains('__NONCE__')) 'bootstrap rerun protection or substitution differs'
    Assert-GuardThrows { Get-VmGateBootstrap ('a' * 64) ('b' * 64) 'bad nonce' 'NSKGATE123ABCD' $vmId } 'untrusted bootstrap nonce admitted'
    Assert-Guard ((Quote-VmGateNativeArgument 'F:\') -ceq '"F:\\"') 'EFI root trailing slash is not escaped for the native command line'
    Assert-Guard ((Quote-VmGateNativeArgument 'F:\Windows image') -ceq '"F:\Windows image"') 'native path with spaces differs'
    $copyRoot = Join-Path $fixture 'guest-volume'
    $bootRoot = Join-Path $copyRoot 'NskTshInstallerInput/boot'
    [void][IO.Directory]::CreateDirectory((Join-Path $copyRoot 'NskTshInstallerInput'))
    $copyNonce = 'f' * 32
    $copyOwner = Join-Path $fixture 'copy-owner.json'
    $script:VmGate = @{ work = $fixture; owner_path = $copyOwner; nonce = $copyNonce; vhd_path = Join-Path $fixture 'never-created.vhdx'; vm_name = 'copy-fixture'; read_volume_root = $copyRoot + '\' }
    Write-VmGateNewText $copyOwner (([ordered]@{ format = 'nsktsh-disposable-installer-vm'; nonce = $copyNonce; work_directory = $fixture; vhd_path = $script:VmGate.vhd_path; vm_name = 'copy-fixture' }) | ConvertTo-Json -Compress)
    $copyTarget = Join-Path $fixture 'missing-boot-copy'
    $missingMessage = ''
    try { Copy-VmGateEvidenceTree $bootRoot $copyTarget | Out-Null } catch { $missingMessage = $_.Exception.Message }
    Assert-Guard ($missingMessage.Contains('directory is absent') -and -not [IO.Directory]::Exists($copyTarget)) 'missing bootstrap directory was misreported or created a partial output'
    $repairRoot = Join-Path $copyRoot 'NskTshInstallerInput/boot-repair'
    [void][IO.Directory]::CreateDirectory($repairRoot)
    [IO.File]::WriteAllText((Join-Path $repairRoot 'repair-evidence.json'), '{"status":"FAILED"}')
    $repairCollected = Copy-VmGateEvidenceTree $repairRoot (Join-Path $fixture 'repair-evidence-copy')
    Assert-Guard ($repairCollected.Count -eq 1 -and -not [IO.Directory]::Exists($bootRoot)) 'repair evidence could not be collected before bootstrap existed'
    [void][IO.Directory]::CreateDirectory((Join-Path $bootRoot 'nested'))
    [IO.File]::WriteAllText((Join-Path $bootRoot 'finished.json'), '{"exit_code":0}')
    [IO.File]::WriteAllText((Join-Path $bootRoot 'nested/trace.json'), '{"phase":"fixture"}')
    $copyTarget = Join-Path $fixture 'valid-boot-copy'
    $copied = Copy-VmGateEvidenceTree $bootRoot $copyTarget
    Assert-Guard ($copied.Count -eq 2 -and [IO.File]::Exists((Join-Path $copyTarget 'finished.json')) -and [IO.File]::Exists((Join-Path $copyTarget 'nested/trace.json'))) 'bounded .NET directory traversal did not preserve bootstrap files'
    Assert-Guard ((Get-FileHash -LiteralPath (Join-Path $copyTarget 'nested/trace.json') -Algorithm SHA256).Hash -ceq (Get-FileHash -LiteralPath (Join-Path $bootRoot 'nested/trace.json') -Algorithm SHA256).Hash) 'collected bootstrap bytes changed'
    $script:VmGate.read_volume_root = '\\?\' + $copyRoot + '\'
    $extendedMixed = $script:VmGate.read_volume_root + 'NskTshInstallerInput/boot'
    $extendedNormalized = Get-VmGateReadVolumePath 'NskTshInstallerInput/boot'
    Assert-Guard ($extendedNormalized -ceq $extendedMixed.Replace('/', '\') -and [IO.Directory]::Exists($extendedNormalized)) 'extended-length volume source was not normalized for .NET access'
    $extendedCopy = Copy-VmGateEvidenceTree $extendedMixed (Join-Path $fixture 'extended-boot-copy')
    Assert-Guard ($extendedCopy.Count -eq 2 -and [IO.File]::ReadAllText((Join-Path $fixture 'extended-boot-copy/nested/trace.json')) -ceq '{"phase":"fixture"}') 'collector failed on an extended-length source with relative slash separators'
    Assert-GuardThrows { Get-VmGateReadVolumePath '../Windows' } 'read-only source path escaped through a relative component'
    $script:VmGate.read_volume_root = $copyRoot + '\'
    Assert-GuardThrows { Copy-VmGateEvidenceTree (Join-Path $copyRoot 'Windows') (Join-Path $fixture 'forbidden-copy') } 'collector accepted an operating-system directory outside its own gate roots'
    $metadataCopy = Join-Path $fixture 'copied-bcd-metadata-fixture'
    [IO.File]::WriteAllBytes($metadataCopy, [byte[]]::new(4096))
    $metadataCopyId = [NskTsh.InstallerVm.FileIdentity]::Read($metadataCopy).Id
    $metadataCopyHash = (Get-FileHash -LiteralPath $metadataCopy -Algorithm SHA256).Hash
    Assert-GuardThrows { Read-VmGateCopiedBcdDescription $metadataCopy $fixture ('a' * 64) $metadataCopyId } 'application-hive reader admitted changed input bytes'
    Assert-GuardThrows { Read-VmGateCopiedBcdDescription $metadataCopy $fixture $metadataCopyHash 'ffffffff:ffffffffffffffff' } 'application-hive reader admitted a different copied file'
    Assert-GuardThrows { Read-VmGateCopiedBcdDescription $metadataCopy (Join-Path $fixture 'other') $metadataCopyHash $metadataCopyId } 'application-hive reader escaped its owned copy directory'
    Assert-GuardThrows { Read-VmGateCopiedBcdDescription $metadataCopy $fixture 'missing' $metadataCopyId } 'application-hive reader admitted an unbound source'
    Assert-Guard ((Get-FileHash -LiteralPath $metadataCopy -Algorithm SHA256).Hash -ceq $metadataCopyHash) 'rejected application-hive input was changed'
    Remove-Variable -Name VmGate -Scope Script
    $report.passed = $true
} finally {
    $report.assertions = $script:assertions
    if (-not [string]::IsNullOrEmpty($ReportPath)) {
        $safeReport = Get-VmGatePath $ReportPath
        Assert-VmGateChild $safeReport (Join-Path $repo 'out')
        Write-VmGateNewText $safeReport ($report | ConvertTo-Json -Depth 6)
    }
    $resolvedFixture = Get-VmGatePath $fixture
    Assert-VmGateChild $resolvedFixture (Join-Path $repo 'out')
    if (Test-Path -LiteralPath $resolvedFixture) {
        if ([IO.File]::ReadAllText((Join-Path $resolvedFixture 'owner.txt')) -cne $fixtureIdentity) { throw 'Refusing cleanup of an unknown guard fixture.' }
        Remove-Item -LiteralPath $resolvedFixture -Recurse -Force
    }
}
Write-Output ('INSTALLER_VM_GUARDS status=PASS assertions=' + $script:assertions + ' hyper_v_commands_executed=false disk_commands_executed=false')
