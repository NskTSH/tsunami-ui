#requires -Version 5.1
[CmdletBinding()]
param([string]$ReportPath)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))
$expectedId = [guid]'11111111-1111-4111-8111-111111111111'
$expectedNonceValue = 'a' * 32
$preparedHashValue = 'b' * 64
$diagnosticHashValue = 'c' * 64
$importOutput = @(. (Join-Path $repo 'scripts/Reset-InstallerTestVmImage.ps1') `
    -PreparedWorkspace 'C:/not-opened' -ExpectedVmId $expectedId -ExpectedNonce $expectedNonceValue `
    -ExpectedPreparedReportSha256 $preparedHashValue -SetupDiagnosticPath 'C:/not-opened/diagnostic.json' `
    -ExpectedSetupDiagnosticSha256 $diagnosticHashValue -ResetEvidenceDirectory 'C:/not-opened/new' `
    -PreparedInputBundleDirectory 'C:/not-opened/bundle' -SealedHarnessPath 'C:/not-opened/harness.ps1' `
    -MaximumGuestSeconds 400)
$importCreatedState = $null -ne (Get-Variable -Name VmGate -Scope Script -ErrorAction SilentlyContinue)

$script:assertions = 0
function Assert-ResetGuard {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw ('Installer VM image reset guard regression: ' + $Message) }
    ++$script:assertions
}
function Assert-ResetGuardThrows {
    param([scriptblock]$Operation, [string]$Message)
    $thrown = $false
    try { & $Operation | Out-Null } catch { $thrown = $true }
    Assert-ResetGuard $thrown $Message
}

$report = [ordered]@{
    schema_version = 1; passed = $false; assertions = 0; engine = $PSVersionTable.PSVersion.ToString()
    hyper_v_commands_executed = $false; disk_commands_executed = $false; format_commands_executed = $false
}
try {
    # The nested Resume parameter block has matching names. The dispatch array
    # must retain the caller's values, including its timeout, across that import.
    Assert-ResetGuard ($importOutput.Count -eq 0 -and -not $importCreatedState -and
        $resetArguments.Count -eq 10 -and $resetArguments[1] -eq $expectedId -and
        $resetArguments[2] -ceq $expectedNonceValue -and $resetArguments[3] -ceq $preparedHashValue -and
        $resetArguments[5] -ceq $diagnosticHashValue -and $resetArguments[9] -eq 400 -and
        $resetBoundNames -contains 'PreparedInputBundleDirectory') 'Library import produced work or replaced entry-point bindings.'

    # Every disk/VM record below is in memory. No deployment report, disk,
    # operating-system log, or Hyper-V provider is required by these tests.
    $prepared = [pscustomobject]@{
        disk = [pscustomobject]@{
            vhd_path = 'C:\not-opened\system.vhdx'
            backing_file_id = '12345678:1234567812345678'
            vhd_identifier = '22222222-2222-4222-8222-222222222222'
            efi = [pscustomobject]@{ number = 2; guid = '{33333333-3333-4333-8333-333333333333}'; gpt_type = '{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}'; offset = 16MB; size = 260MB }
            os = [pscustomobject]@{ number = 3; guid = '{44444444-4444-4444-8444-444444444444}'; gpt_type = '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}'; offset = 276MB; size = 64GB - 276MB }
        }
        media = [pscustomobject]@{ image_index = 1; image_name = 'Windows 11 Enterprise Evaluation'; version = '10.0.26300.9457' }
    }
    $diagnostic = [pscustomobject]@{
        schema_version = 1; status = 'PASS_READ_ONLY_DIAGNOSTIC'; vm_final_state = 'Off'; error = ''
        vm_id = $expectedId.ToString('D'); nonce = $expectedNonceValue
        vhd_path = $prepared.disk.vhd_path; file_id = $prepared.disk.backing_file_id
        vhd_identifier = $prepared.disk.vhd_identifier; gpt_disk_guid = '{55555555-5555-4555-8555-555555555555}'
        mounted_read_only = $true; detached = $true
        disk = [pscustomobject]@{ size = 64GB; partition_style = 'GPT'; partition_count = 3; bus_type_value = 15; is_read_only = $true; is_boot = $false; is_system = $false }
        metadata = @(
            [pscustomobject]@{ relative_path = 'NskTshInstallerInput/boot'; exists = $false; forward_path_exists = $false }
            [pscustomobject]@{ relative_path = 'NskTshInstallerInput/boot-repair'; exists = $false; forward_path_exists = $false }
            [pscustomobject]@{ relative_path = 'NskTshInstallerGate'; exists = $false; forward_path_exists = $false }
        )
        files = @(
            [pscustomobject]@{ relative_path = 'setuperr.log'; size_bytes = 1280; copied_sha256 = 'd' * 64 }
            [pscustomobject]@{ relative_path = 'setupact.log'; size_bytes = 125517; copied_sha256 = 'e' * 64 }
            [pscustomobject]@{ relative_path = 'current-efi-BCD'; size_bytes = 8192; copied_sha256 = 'f' * 64 }
        )
    }
    Assert-VmGateResetDiagnosticBindings $diagnostic $prepared $expectedId $expectedNonceValue
    ++$script:assertions
    foreach ($defect in @('schema','status','error','vmstate','vmid','nonce','path','fileid','vhdid','gpt',
            'mounted','detached','readonly','bus','system','boot','size','count','metacount','metaexists',
            'metaforward','metaduplicate','filecount','duplicate','fileunknown','oversize','sha')) {
        $bad = $diagnostic | ConvertTo-Json -Depth 10 | ConvertFrom-Json
        switch ($defect) {
            'schema' { $bad.schema_version = 2 }
            'status' { $bad.status = 'FAILED' }
            'error' { $bad.error = 'Not a clean collection' }
            'vmstate' { $bad.vm_final_state = 'Running' }
            'vmid' { $bad.vm_id = [guid]::NewGuid().ToString('D') }
            'nonce' { $bad.nonce = '0' * 32 }
            'path' { $bad.vhd_path = 'C:\not-opened\foreign.vhdx' }
            'fileid' { $bad.file_id = 'bad' }
            'vhdid' { $bad.vhd_identifier = [guid]::NewGuid().ToString('D') }
            'gpt' { $bad.gpt_disk_guid = [guid]::Empty.ToString('D') }
            'mounted' { $bad.mounted_read_only = $false }
            'detached' { $bad.detached = $false }
            'readonly' { $bad.disk.is_read_only = 'true' }
            'bus' { $bad.disk.bus_type_value = 7 }
            'system' { $bad.disk.is_system = $true }
            'boot' { $bad.disk.is_boot = $true }
            'size' { $bad.disk.size = 32GB }
            'count' { $bad.disk.partition_count = 2 }
            'metacount' { $bad.metadata = @($bad.metadata[0]) }
            'metaexists' { $bad.metadata[0].exists = $true }
            'metaforward' { $bad.metadata[0].forward_path_exists = $true }
            'metaduplicate' { $bad.metadata[1].relative_path = $bad.metadata[0].relative_path }
            'filecount' { $bad.files = @($bad.files[0]) }
            'duplicate' { $bad.files[1].relative_path = $bad.files[0].relative_path }
            'fileunknown' { $bad.files[0].relative_path = 'unapproved.log' }
            'oversize' { $bad.files[0].size_bytes = 16MB + 1 }
            'sha' { $bad.files[0].copied_sha256 = 'bad' }
        }
        Assert-ResetGuardThrows { Assert-VmGateResetDiagnosticBindings $bad $prepared $expectedId $expectedNonceValue } ('Diagnostic admitted ' + $defect)
    }

    $image = [pscustomobject]@{
        ImageIndex = 1; EditionId = 'EnterpriseEval'; Architecture = '9'
        ImageName = $prepared.media.image_name; Version = $prepared.media.version; ImageSize = 20GB
    }
    Assert-VmGateResetImage $image $prepared.media 36GB $prepared.disk.os.size
    ++$script:assertions
    foreach ($defect in @('index','edition','arch','name','version','empty','over-os','free')) {
        $bad = $image | ConvertTo-Json | ConvertFrom-Json
        $available = 36GB
        switch ($defect) {
            'index' { $bad.ImageIndex = 2 }
            'edition' { $bad.EditionId = 'Professional' }
            'arch' { $bad.Architecture = '12' }
            'name' { $bad.ImageName = 'Other image' }
            'version' { $bad.Version = '1.0.0.0' }
            'empty' { $bad.ImageSize = 0 }
            'over-os' { $bad.ImageSize = 64GB }
            'free' { $available = 36GB - 1 }
        }
        Assert-ResetGuardThrows { Assert-VmGateResetImage $bad $prepared.media $available $prepared.disk.os.size } ('Image admission accepted ' + $defect)
    }

    $partition = [pscustomobject]@{
        CimClass = [pscustomobject]@{ CimClassName = 'MSFT_Partition' }; DiskNumber = 9
        PartitionNumber = $prepared.disk.os.number; Guid = $prepared.disk.os.guid; GptType = $prepared.disk.os.gpt_type
        Offset = $prepared.disk.os.offset; Size = $prepared.disk.os.size; IsBoot = $false; IsSystem = $false
    }
    Assert-VmGateResetOsTarget $partition $prepared.disk.os 9
    ++$script:assertions
    foreach ($defect in @('class','disk','number','guid','type','offset','size','system','boot')) {
        $bad = $partition | ConvertTo-Json -Depth 5 | ConvertFrom-Json
        switch ($defect) {
            'class' { $bad.CimClass.CimClassName = 'MSFT_Disk' }
            'disk' { $bad.DiskNumber = 0 }
            'number' { $bad.PartitionNumber = $prepared.disk.efi.number }
            'guid' { $bad.Guid = $prepared.disk.efi.guid }
            'type' { $bad.GptType = $prepared.disk.efi.gpt_type }
            'offset' { $bad.Offset += 4096 }
            'size' { $bad.Size -= 4096 }
            'system' { $bad.IsSystem = $true }
            'boot' { $bad.IsBoot = $true }
        }
        Assert-ResetGuardThrows { Assert-VmGateResetOsTarget $bad $prepared.disk.os 9 } ('Format target admitted ' + $defect)
    }

    $stamp = [pscustomobject]@{
        path = $prepared.disk.vhd_path; file_id = $prepared.disk.backing_file_id
        vhd_identifier = $prepared.disk.vhd_identifier; length = 16546529280; last_write_utc_ticks = 639000000000000000
    }
    Assert-VmGateResetParentStamp $stamp $stamp
    ++$script:assertions
    foreach ($field in @('path','file_id','vhd_identifier','length','last_write_utc_ticks')) {
        $bad = $stamp | ConvertTo-Json | ConvertFrom-Json
        $bad.$field = 'changed'
        Assert-ResetGuardThrows { Assert-VmGateResetParentStamp $stamp $bad } ('Preserved-parent check admitted changed ' + $field)
    }
    $report.passed = $true
} finally {
    $report.assertions = $script:assertions
    if (-not [string]::IsNullOrEmpty($ReportPath)) {
        $safeReport = Get-VmGatePath $ReportPath
        Assert-VmGateChild $safeReport (Join-Path $repo 'out')
        Write-VmGateNewText $safeReport ($report | ConvertTo-Json -Depth 6)
    }
}
Write-Output ('INSTALLER_VM_IMAGE_RESET_GUARDS status=PASS assertions=' + $script:assertions + ' hyper_v_commands_executed=false disk_commands_executed=false format_commands_executed=false')
