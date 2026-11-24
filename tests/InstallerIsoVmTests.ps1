#requires -Version 5.1
[CmdletBinding()]
param([string]$EvidenceDirectory,[switch]$VerifyMountedVolumeLabel)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$driver=Join-Path $repo 'scripts/Invoke-InstallerIsoVm.ps1'
$testVmId=[guid]'11111111-1111-4111-8111-111111111111'
$testBios=[guid]'22222222-2222-4222-8222-222222222222'
$testNonce='a'*32;$testComputer='NSKGATEAAAAAAA';$testHash='b'*64
$importOutput=@(. $driver -IsoPath 'C:\not-opened\windows.iso' -ExpectedIsoSha256 $testHash -ExpectedIsoBytes 8225329152 -WorkDirectory 'C:\not-opened\new' -PreparedInputBundleDirectory 'C:\not-opened\bundle' -GuestContractConfig 'C:\not-opened\contract.json' -TimeoutSeconds 401 -StartGuest)
$createdState=$null -ne (Get-Variable -Name VmGate -Scope Script -ErrorAction SilentlyContinue)
$checks=0
function Require([bool]$Condition,[string]$Message){if(-not $Condition){throw ('Installer ISO guard regression: '+$Message)};$script:checks++}
function Reject([scriptblock]$Operation,[string]$Message){$thrown=$false;try{& $Operation|Out-Null}catch{$thrown=$true};Require $thrown $Message}
Require ($importOutput.Count -eq 0 -and -not $createdState -and $isoVmArguments.Count -eq 8 -and $isoVmArguments[0] -ceq 'C:\not-opened\windows.iso' -and $isoVmArguments[6] -eq 401 -and $isoVmArguments[7] -eq $true -and $isoVmBoundNames -contains 'StartGuest') 'Dot source ran work or nested import replaced caller arguments.'
Assert-IsoVmIdentity $testVmId $testBios $testNonce $testComputer;$checks++
Reject {Assert-IsoVmIdentity ([guid]::Empty) $testBios $testNonce $testComputer} 'Empty VM ID admitted.'
Reject {Assert-IsoVmIdentity $testVmId ([guid]::Empty) $testNonce $testComputer} 'Empty BIOS admitted.'
Reject {Assert-IsoVmIdentity $testVmId $testBios ('A'*32) $testComputer} 'Noncanonical nonce admitted.'
Reject {Assert-IsoVmIdentity $testVmId $testBios $testNonce 'NSKGATEBBBBBBB'} 'Foreign computer admitted.'
Assert-IsoVmMediaSize 8225329152 $testHash;$checks++
Reject {Assert-IsoVmMediaSize 512MB $testHash} 'Tiny media admitted.'
Reject {Assert-IsoVmMediaSize 17GB $testHash} 'Oversized media admitted.'
Reject {Assert-IsoVmMediaSize 8225329152 'unknown'} 'Unbound media admitted.'
Assert-IsoVmCapacity 42GB 26GB 8GB;$checks++
Reject {Assert-IsoVmCapacity 35GB 26GB 8GB} 'Image plus reserve not enforced.'
Reject {Assert-IsoVmCapacity 42GB 26GB 7GB} 'Available memory not enforced.'
Reject {Assert-IsoVmCapacity 100GB 0 8GB} 'Zero image admitted.'
Reject {Assert-IsoVmCapacity 100GB 56GB 8GB} 'Image too large for OS disk admitted.'
$files=@(0..4|ForEach-Object{[pscustomobject]@{relative=('fixture-'+$_+'.bin');sha256=$testHash;size_bytes=8}})
Assert-IsoVmPayload $files;$checks++
foreach($defect in @('duplicate','reserved','traversal','sha','zero','oversize','aggregate')){
    $bad=$files|ConvertTo-Json|ConvertFrom-Json
    switch($defect){
        'duplicate'{$bad[1].relative=$bad[0].relative}
        'reserved'{$bad[0].relative='Stage-Input.ps1'}
        'traversal'{$bad[0].relative='../outside.bin'}
        'sha'{$bad[0].sha256='x'*64}
        'zero'{$bad[0].size_bytes=0}
        'oversize'{$bad[0].size_bytes=257MB}
        'aggregate'{foreach($f in $bad){$f.size_bytes=64MB}}
    }
    Reject {Assert-IsoVmPayload $bad} ('Payload admitted '+$defect)
}
$label='NSKCFGAAAAAAAAA';$launcherName='NSKCFGAAAAAAAAAAAAAAAA'
$stage=Get-IsoVmStageScript $testVmId $testBios $testNonce $testComputer $label $files
$stageTokens=$null;$stageErrors=$null
[void][Management.Automation.Language.Parser]::ParseInput($stage,[ref]$stageTokens,[ref]$stageErrors)
Require (@($stageErrors).Count -eq 0) 'Generated guest stage is invalid PowerShell.'
Require ($stage.IndexOf('Pinned Hyper-V VM identity unavailable.') -lt $stage.IndexOf('[void][IO.Directory]::CreateDirectory($destination)') -and $stage.Contains("FileMode]::CreateNew") -and -not $stage.Contains('msiexec')) 'Guest identity gate or create-new staging weakened.'
foreach($defect in @('duplicate','self','size','sha')){
    $bad=$files|ConvertTo-Json|ConvertFrom-Json
    switch($defect){'duplicate'{$bad[1].relative=$bad[0].relative};'self'{$bad[0].relative='Stage-Input.ps1'};'size'{$bad[0].size_bytes=0};'sha'{$bad[0].sha256='x'}}
    Reject {Get-IsoVmStageScript $testVmId $testBios $testNonce $testComputer $label $bad} ('Guest stage admitted '+$defect)
}
Reject {Get-IsoVmStageScript $testVmId $testBios $testNonce $testComputer 'NSKCFGOTHER' $files} 'Foreign media label admitted.'
$audit=Get-IsoVmAuditCommand $launcherName
$launcher=Get-IsoVmAuditLauncher $label $testHash $testVmId $testBios $testNonce $testComputer
$encoded=[regex]::Match($launcher,'-EncodedCommand ([A-Za-z0-9+/]+=*)').Groups[1].Value
$decoded=[Text.Encoding]::Unicode.GetString([Convert]::FromBase64String($encoded))
Require ($decoded.Contains($label) -and $decoded.Contains($testHash) -and $decoded.Contains("DriveType=5")) 'Audit command lost media/hash binding.'
Require ($label.Length -le 15 -and $launcherName.Length -eq 22 -and $audit.Length -le 259 -and $audit.Contains($launcherName+'.cmd') -and $audit.StartsWith('cmd.exe /d /c for ')) 'Optical label and cached launcher filename were not kept separate.'
Require ($launcher.Length -le 8191 -and $launcher.Contains('exit /b %errorlevel%')) 'Launcher exceeds the command limit or hides native failure.'
Require ($decoded.Contains($testVmId.ToString('D')) -and $decoded.Contains($testBios.ToString('D')) -and $decoded.Contains($testNonce) -and $decoded.Contains('cim_computer_name') -and $decoded.Contains('launcher-evidence.json') -and $decoded.Contains('FileMode]::CreateNew') -and $decoded.IndexOf('$ok=$true') -lt $decoded.IndexOf('[void][IO.Directory]::CreateDirectory($dir)') -and $decoded.IndexOf('[void][IO.Directory]::CreateDirectory($dir)') -lt $decoded.IndexOf("throw 'Pinned computer name differs.'")) 'Early diagnostics lost their positive VM admission, create-new policy or hostname failure report.'
$launcherTokens=$null;$launcherErrors=$null
[void][Management.Automation.Language.Parser]::ParseInput($decoded,[ref]$launcherTokens,[ref]$launcherErrors)
Require (@($launcherErrors).Count -eq 0) 'Generated early diagnostic launcher is invalid PowerShell.'
Reject {Get-IsoVmAuditLauncher $launcherName $testHash $testVmId $testBios $testNonce $testComputer} 'Long optical label admitted.'
Reject {Get-IsoVmAuditLauncher $label $testHash ([guid]::Empty) $testBios $testNonce $testComputer} 'Launcher without positive VM identity admitted.'
$answer=Get-IsoVmAnswerFile $testComputer $audit 1
$xml=[xml]$answer;$ns=[Xml.XmlNamespaceManager]::new($xml.NameTable);$ns.AddNamespace('u','urn:schemas-microsoft-com:unattend')
Require ($xml.SelectNodes('//u:DiskConfiguration/u:Disk',$ns).Count -eq 1 -and $xml.SelectSingleNode('//u:DiskConfiguration/u:Disk/u:DiskID',$ns).InnerText -ceq '0') 'Unattend writes more than guest disk zero.'
Require ($xml.SelectSingleNode('//u:DiskConfiguration/u:Disk/u:WillWipeDisk',$ns).InnerText -ceq 'true' -and $xml.SelectSingleNode('//u:ImageInstall/u:OSImage/u:InstallTo/u:PartitionID',$ns).InnerText -ceq '3') 'Guest target or explicit wipe contract changed.'
Require ($xml.SelectNodes('//u:CreatePartition',$ns).Count -eq 3 -and $xml.SelectNodes('//u:UserAccounts|//u:AutoLogon|//u:Password|//u:ProductKey',$ns).Count -eq 0) 'Unexpected partitions or credentials in answer file.'
Require ($xml.SelectSingleNode('//u:settings[@pass="auditUser"]//u:RunSynchronousCommand/u:Path',$ns).InnerText -ceq $audit -and $xml.SelectSingleNode('//u:settings[@pass="auditUser"]//u:ForceShutdownNow',$ns).InnerText -ceq 'true') 'Audit task or final shutdown omitted.'
Require ($xml.SelectSingleNode('//u:EnableNetwork',$ns).InnerText -ceq 'false' -and $xml.SelectSingleNode('//u:DynamicUpdate/u:Enable',$ns).InnerText -ceq 'false') 'Unattended guest tries to use network.'
Reject {Get-IsoVmAnswerFile $testComputer 'cmd /c anything' 1} 'Arbitrary audit command admitted.'
Reject {Get-IsoVmAnswerFile $testComputer $audit 2} 'Another image index admitted.'
Reject {Get-IsoVmAuditCommand 'anything'} 'Arbitrary volume admitted.'
Reject {Get-IsoVmAuditLauncher $label 'unknown' $testVmId $testBios $testNonce $testComputer} 'Launcher omitted its stage SHA.'
$drive=[pscustomobject]@{Path='D:\owned\system.vhdx';ControllerType='SCSI';ControllerNumber=0;ControllerLocation=0}
$dvds=@([pscustomobject]@{Path='D:\owned\windows.iso'},[pscustomobject]@{Path='D:\owned\configuration.iso'})
Assert-IsoVmAttachments @($drive) $dvds $drive.Path $dvds[0].Path $dvds[1].Path;$checks++
Reject {Assert-IsoVmAttachments @($drive,$drive) $dvds $drive.Path $dvds[0].Path $dvds[1].Path} 'Two writable disks admitted.'
Reject {Assert-IsoVmAttachments @($drive) $dvds 'D:\foreign\disk.vhdx' $dvds[0].Path $dvds[1].Path} 'Foreign HDD admitted.'
Reject {Assert-IsoVmAttachments @($drive) @($dvds[0]) $drive.Path $dvds[0].Path $dvds[1].Path} 'Missing config DVD admitted.'
Reject {Assert-IsoVmAttachments @($drive) @($dvds[0],$dvds[0]) $drive.Path $dvds[0].Path $dvds[1].Path} 'Duplicate DVD admitted.'
$contract=[pscustomobject]@{inputs=[pscustomobject]@{baseline_msi=@{sha256=$testHash};candidate_msi=@{sha256=$testHash};failure_transform=@{sha256=$testHash};runtime_auditor=@{sha256=$testHash}}}
$vm=[pscustomobject]@{id=$testVmId;bios_guid=$testBios;computer_name=$testComputer}
$finished=[pscustomobject]@{nonce=$testNonce;vm_id=$testVmId;contract_sha256=$testHash;harness_sha256=$testHash;exit_code=0;error=''}
$lifecycle=[pscustomobject]@{schema_version=1;passed=$true;contract_sha256=$testHash;harness_sha256=$testHash;guest=[pscustomobject]@{vm_id=$testVmId;smbios_uuid=$testBios;computer_name=$testComputer;os=[pscustomobject]@{Caption='Microsoft Windows 11 Enterprise Evaluation';OSArchitecture='64-bit'}};input_sha256=[pscustomobject]@{baseline_msi=$testHash;candidate_msi=$testHash;failure_transform=$testHash;runtime_auditor=$testHash};steps=@()}
$stepNames=@('01-install-baseline','02-failed-replacement','03-same-version-replacement','04-repair','05-uninstall','06-reinstall');$ops=@('install','install','install','repair','uninstall','install');$exitCodes=@(0,1603,0,0,0,0)
for($i=0;$i -lt 6;$i++){$lifecycle.steps += [pscustomobject]@{name=$stepNames[$i];operation=$ops[$i];exit_code=$exitCodes[$i];log_sha256=$testHash}}
Assert-IsoVmLifecycle $lifecycle $finished $vm $testNonce $testHash $testHash $contract;$checks++
foreach($defect in @('passed','passedtype','contract','harness','vm','bios','computer','os','architecture','inputs','steps','order','operation','exit','loghash')){
    $bad=$lifecycle|ConvertTo-Json -Depth 10|ConvertFrom-Json
    switch($defect){'passed'{$bad.passed=$false};'passedtype'{$bad.passed='true'};'contract'{$bad.contract_sha256='c'*64};'harness'{$bad.harness_sha256='c'*64};'vm'{$bad.guest.vm_id=[guid]::NewGuid()};'bios'{$bad.guest.smbios_uuid=[guid]::NewGuid()};'computer'{$bad.guest.computer_name='OTHER'};'os'{$bad.guest.os.Caption='Windows Server 2025'};'architecture'{$bad.guest.os.OSArchitecture='32-bit'};'inputs'{$bad.input_sha256.candidate_msi='c'*64};'steps'{$bad.steps=@($bad.steps[0..4])};'order'{$bad.steps[0].name='06-reinstall'};'operation'{$bad.steps[4].operation='install'};'exit'{$bad.steps[1].exit_code=0};'loghash'{$bad.steps[0].log_sha256='unknown'}}
    Reject {Assert-IsoVmLifecycle $bad $finished $vm $testNonce $testHash $testHash $contract} ('Lifecycle admitted '+$defect)
}
$badFinished=$finished|ConvertTo-Json|ConvertFrom-Json;$badFinished.exit_code=1
Reject {Assert-IsoVmLifecycle $lifecycle $badFinished $vm $testNonce $testHash $testHash $contract} 'Failed bootstrap admitted.'

$astTokens=$null;$astErrors=$null;$ast=[Management.Automation.Language.Parser]::ParseFile($driver,[ref]$astTokens,[ref]$astErrors)
Require (@($astErrors).Count -eq 0) 'Driver parse failed.'
$commandNames=@($ast.FindAll({param($a)$a -is [Management.Automation.Language.CommandAst]},$true)|ForEach-Object{$_.GetCommandName()})
Require (@($commandNames|Where-Object{$_ -match '(?i)(^|\\)(Initialize-Disk|New-Partition|Format-Volume|Resize-VHD|bcdedit|bcdboot|msiexec|reg)(\.exe)?$'}).Count -eq 0) 'Host image/BCD/MSI mutation command introduced.'

$root=if($EvidenceDirectory){Get-VmGatePath $EvidenceDirectory}else{Join-Path $repo ('out/installer-iso-guards/'+[guid]::NewGuid().ToString('N'))}
Assert-VmGateChild $root (Join-Path $repo 'out');Require (-not (Test-Path -LiteralPath $root)) 'Guard evidence path already exists.'
[void][IO.Directory]::CreateDirectory($root);$script:VmGate=@{work=$root}
Initialize-VmGateNative
$tree=Join-Path $root 'configuration-files';$payload=Join-Path $tree 'NskTshInstallerInput';[void][IO.Directory]::CreateDirectory($payload)
Write-VmGateNewText (Join-Path $tree 'Autounattend.xml') $answer
Write-VmGateNewText (Join-Path $tree ($launcherName+'.cmd')) $launcher
Write-VmGateNewText (Join-Path $payload 'Stage-Input.ps1') $stage
Write-VmGateNewText (Join-Path $payload 'guard-fixture.txt') 'No VM, disk mount or installer runs in this test.'
$snapshot=@{};foreach($p in @(Join-Path $tree 'Autounattend.xml'),@(Join-Path $payload 'Stage-Input.ps1'),@(Join-Path $payload 'guard-fixture.txt')){$snapshot[[string]$p]=(Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash}
$image=New-IsoVmConfigurationImage $tree (Join-Path $root 'configuration.iso') $label
Require ($image.size_bytes -gt 32768 -and $image.size_bytes -lt 2MB -and $image.file_id -match '^[a-f0-9]{8}:[a-f0-9]{16}$') 'Real IMAPI configuration ISO was not created.'
$bytes=[IO.File]::ReadAllBytes($image.path)
Require ([Text.Encoding]::ASCII.GetString($bytes,32769,5) -ceq 'CD001' -and [Text.Encoding]::ASCII.GetString($bytes,32808,32).TrimEnd(' ') -ceq $label) 'ISO9660 primary descriptor or label differs.'
Require ([Text.Encoding]::ASCII.GetString($bytes,34817,5) -ceq 'CD001' -and [Text.Encoding]::BigEndianUnicode.GetString($bytes,34856,32).TrimEnd(' ',[char]0) -ceq $label) 'Joliet descriptor truncated or changed the optical label.'
foreach($p in $snapshot.Keys){Require ((Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash -ceq $snapshot[$p]) 'IMAPI changed source files.'}
Reject {New-IsoVmConfigurationImage $tree $image.path $label} 'Existing ISO overwritten.'
Reject {New-IsoVmConfigurationImage $tree (Join-Path ([IO.Path]::GetDirectoryName($root)) 'outside.iso') $label} 'ISO escaped owned evidence directory.'
Reject {New-IsoVmConfigurationImage $tree (Join-Path $root 'long-label.iso') $launcherName} 'A truncated optical label can be generated again.'
$observedLabel='';$mounted=$false
if($VerifyMountedVolumeLabel){
    Require ([Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) 'The optional read-only optical mount check requires elevation.'
    Require (-not (Storage\Get-DiskImage -ImagePath $image.path).Attached) 'The new configuration ISO is already mounted.'
    $isoLock=[IO.File]::Open($image.path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try{
        Require ((Get-FileHash -LiteralPath $image.path -Algorithm SHA256).Hash -ieq $image.sha256 -and [NskTsh.InstallerVm.FileIdentity]::Read($image.path).Id -ceq $image.file_id) 'Configuration ISO changed before the mounted label check.'
        $device=Storage\Mount-DiskImage -ImagePath $image.path -StorageType ISO -Access ReadOnly -NoDriveLetter -PassThru;$mounted=$true
        Require ($device.Attached -and (Get-VmGatePath $device.ImagePath) -ieq $image.path) 'Mounted optical identity differs.'
        $volumes=@($device|Storage\Get-Volume)
        Require ($volumes.Count -eq 1 -and [string]$volumes[0].DriveLetter -notmatch '^[A-Za-z]$') 'Mounted optical volume is ambiguous or has a drive letter.'
        $reverse=@(Storage\Get-DiskImage -Volume $volumes[0]);Require ($reverse.Count -eq 1 -and $reverse[0].DevicePath -ceq $device.DevicePath) 'Mounted optical reverse identity differs.'
        $observedLabel=[string]$volumes[0].FileSystemLabel
        Require ($observedLabel -ceq $label) 'Windows-visible configuration ISO label differs from the guest lookup label.'
    }finally{
        if($mounted){$current=Storage\Get-DiskImage -ImagePath $image.path;Require ($current.DevicePath -ceq $device.DevicePath -and [NskTsh.InstallerVm.FileIdentity]::Read($image.path).Id -ceq $image.file_id) 'Optical identity changed before detach.';Storage\Dismount-DiskImage -ImagePath $image.path;Require (-not (Storage\Get-DiskImage -ImagePath $image.path).Attached) 'Read-only optical detach was not confirmed.'}
        $isoLock.Dispose()
    }
}
$report=[ordered]@{schema_version=1;status='PASS';checks=$checks;engine=$PSVersionTable.PSVersion.ToString();driver_sha256=(Get-FileHash -LiteralPath $driver -Algorithm SHA256).Hash.ToLowerInvariant();configuration_iso=$image;real_imapi_creation=$true;vm_commands_executed=$false;disk_mount_commands_executed=$false;optical_readonly_mount_executed=$VerifyMountedVolumeLabel.IsPresent;windows_volume_label=$observedLabel;host_installer_commands_executed=$false;host_boot_configuration_commands_executed=$false}
Write-VmGateNewText (Join-Path $root 'guard-evidence.json') ($report|ConvertTo-Json -Depth 8)
Write-Output ('INSTALLER_ISO_VM_GUARDS status=PASS checks='+$checks+' actual_imapi_iso=true vm_actions=0 disk_mount_actions=0 host_installer_actions=0 evidence='+$root)
