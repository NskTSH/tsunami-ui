#requires -Version 5.1
<#
.SYNOPSIS
Runs Windows Setup from official optical media in one new offline installer VM.
.DESCRIPTION
The host creates a blank, identity-bound VHDX and a read-only configuration ISO.
Windows PE inside that VM performs OS installation and creates its own boot store.
The host does not initialize/format a disk, apply a WIM, or edit/import any BCD.
Audit mode uses the built-in guest account without creating credentials. A sealed
guest staging script admits the VM and input hashes before invoking the existing
six-transaction installer harness. Collection mounts only the owned disk read-only.
All work is retained. -StartGuest is explicit; without it preparation returns 3.
Dot-sourcing only defines helpers. Use an elevated 64-bit Windows PowerShell host.

Primary references checked 2026-11-06:
https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/windows-setup-automation-overview
https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/audituser
https://learn.microsoft.com/en-us/windows-hardware/customize/desktop/unattend/microsoft-windows-setup-diskconfiguration
https://learn.microsoft.com/en-us/windows/win32/api/imapi2fs/nn-imapi2fs-ifilesystemimage
https://learn.microsoft.com/en-us/windows/win32/hyperv_v2/typekey-msvm-keyboard
#>
[CmdletBinding()]
param(
    [string]$IsoPath,
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedIsoSha256,
    [long]$ExpectedIsoBytes = 8225329152,
    [string]$WorkDirectory,
    [string]$PreparedInputBundleDirectory,
    [string]$GuestContractConfig,
    [ValidateRange(300,2700)][int]$TimeoutSeconds = 2700,
    [switch]$StartGuest
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$isoVmBoundNames = @($PSBoundParameters.Keys)
$isoVmArguments = @($IsoPath,$ExpectedIsoSha256,$ExpectedIsoBytes,$WorkDirectory,
    $PreparedInputBundleDirectory,$GuestContractConfig,$TimeoutSeconds,$StartGuest.IsPresent)
. (Join-Path $PSScriptRoot 'Invoke-InstallerTestVm.ps1')

function Assert-IsoVmIdentity {
    param([guid]$VmId,[guid]$BiosUuid,[string]$Nonce,[string]$ComputerName)
    Assert-VmGateCondition ($VmId -ne [guid]::Empty -and $BiosUuid -ne [guid]::Empty -and
        $Nonce -cmatch '^[a-f0-9]{32}$' -and $ComputerName -ceq ('NSKGATE'+$Nonce.Substring(0,7).ToUpperInvariant())) 'ISO guest identity is incomplete.'
}

function Assert-IsoVmMediaSize {
    param([long]$Bytes,[string]$Sha256)
    Assert-VmGateCondition ($Bytes -ge 1GB -and $Bytes -le 16GB -and $Sha256 -cmatch '^[a-fA-F0-9]{64}$') 'ISO size or SHA256 is invalid.'
}

function Assert-IsoVmCapacity {
    param([uint64]$FreeBytes,[uint64]$ImageBytes,[uint64]$FreeMemoryBytes)
    Assert-VmGateCondition ($ImageBytes -gt 0 -and $ImageBytes -lt 56GB -and
        $FreeBytes -ge $ImageBytes+10GB -and $FreeMemoryBytes -ge 8GB) 'ISO guest needs expanded-image space, a 10 GiB reserve, and 8 GiB available RAM.'
}

function Assert-IsoVmPayload {
    param([object[]]$Files)
    $names=@{}; [uint64]$bytes=0
    Assert-VmGateCondition ($Files.Count -gt 4 -and $Files.Count -le 1004) 'ISO input file count is invalid.'
    foreach($file in $Files){
        $relative=Get-VmGateRelativePath ([string]$file.relative)
        Assert-VmGateCondition (-not $names.ContainsKey($relative) -and $relative -notmatch '^(?i:Stage-Input\.ps1|Start-Gate\.ps1|guest-contract\.json|Test-WindowsInstallerLifecycle\.ps1|stage-evidence\.json|boot)(/|$)' -and $file.sha256 -cmatch '^[a-fA-F0-9]{64}$' -and [long]$file.size_bytes -gt 0 -and [long]$file.size_bytes -le 256MB -and $bytes -le 256MB-[uint64]$file.size_bytes) 'ISO payload is duplicated, reserved, oversized or unbound.'
        $names[$relative]=$true; $bytes += [uint64]$file.size_bytes
    }
}

function Get-IsoVmAuditLauncher {
    param([string]$VolumeLabel,[string]$StageSha256,[guid]$VmId,[guid]$BiosUuid,[string]$Nonce,[string]$ComputerName)
    Assert-IsoVmIdentity $VmId $BiosUuid $Nonce $ComputerName
    Assert-VmGateCondition ($VolumeLabel -ceq ('NSKCFG'+$Nonce.Substring(0,9).ToUpperInvariant()) -and $StageSha256 -cmatch '^[a-fA-F0-9]{64}$') 'Audit media label or stage hash is invalid.'
    $code=@'
$ErrorActionPreference='Stop'
$ok=$false;$made=$false;$exit=1;$dir='C:\NskTshInstallerBootstrap'
$o=[ordered]@{schema_version=1;nonce='__NONCE__';vm_id='__VMID__';bios_uuid='__BIOS__';expected_computer_name='__COMPUTER__';computer_name=$env:COMPUTERNAME;cim_computer_name='';status='FAILED';error='';stage_sha256='__SHA__';expected_volume_label='__LABEL__';media=@();started_utc=[DateTime]::UtcNow.ToString('o')}
try{
 $p=[Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
 if(-not [Environment]::Is64BitProcess -or -not $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator) -or $env:SystemRoot -ine 'C:\Windows'){throw '64-bit audit administrator required.'}
 $m=@(Get-CimInstance Win32_ComputerSystem);$b=@(Get-CimInstance Win32_ComputerSystemProduct)
 if($m.Count -ne 1 -or $b.Count -ne 1 -or $m[0].Manufacturer -cne 'Microsoft Corporation' -or $m[0].Model -cne 'Virtual Machine' -or [guid]$b[0].UUID -ne [guid]'__BIOS__'){throw 'Pinned SMBIOS required.'}
 $o.cim_computer_name=$m[0].Name;$t=[Diagnostics.Stopwatch]::StartNew();$bound=$false
 while($t.Elapsed.TotalSeconds -lt 180){try{$v=Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Virtual Machine\Guest\Parameters';if([guid]$v.VirtualMachineId -eq [guid]'__VMID__'){$bound=$true;break}}catch{};Start-Sleep 2}
 if(-not $bound){throw 'Pinned VM ID required.'};$ok=$true
 if(Test-Path -LiteralPath $dir){throw 'Bootstrap diagnostics exist.'}
 [void][IO.Directory]::CreateDirectory($dir);$made=$true
 if($env:COMPUTERNAME -cne '__COMPUTER__' -or $m[0].Name -cne '__COMPUTER__'){throw 'Pinned computer name differs.'}
 $all=@(Get-CimInstance Win32_LogicalDisk -Filter 'DriveType=5');$o.media=@($all|Select-Object DeviceID,VolumeName)
 $media=@($all|Where-Object{$_.VolumeName -ceq '__LABEL__'})
 if($media.Count -ne 1){throw 'Configuration DVD not unique.'}
 $stage=$media[0].DeviceID+'\NskTshInstallerInput\Stage-Input.ps1'
 if((Get-FileHash -LiteralPath $stage -Algorithm SHA256).Hash -ine '__SHA__'){throw 'Stage SHA differs.'}
 & $stage
 $s=Get-Content -LiteralPath 'C:\NskTshInstallerInput\stage-evidence.json' -Raw|ConvertFrom-Json
 if($s.status -cne 'STAGED_SEALED_INPUTS'){throw 'Stage did not finish.'}
 $o.status='STAGE_RETURNED';$exit=0
}catch{$o.error=$_.Exception.Message}
finally{
 if($ok -and $made){
  $o.finished_utc=[DateTime]::UtcNow.ToString('o');$f=$dir+'\launcher-evidence.json'
  try{$s=[IO.File]::Open($f,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);try{$a=[Text.UTF8Encoding]::new($false).GetBytes(($o|ConvertTo-Json -Depth 5));$s.Write($a,0,$a.Length)}finally{$s.Dispose()}}catch{Write-Error $_}
 }
}
exit $exit
'@
    $code=$code.Replace('__LABEL__',$VolumeLabel).Replace('__SHA__',$StageSha256.ToLowerInvariant()).Replace('__VMID__',$VmId.ToString('D')).Replace('__BIOS__',$BiosUuid.ToString('D')).Replace('__NONCE__',$Nonce).Replace('__COMPUTER__',$ComputerName)
    $code=[regex]::Replace($code,'(?m)^ +','')
    $encoded=[Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($code))
    $command='C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand '+$encoded
    Assert-VmGateCondition ($command.Length -le 8191) 'Audit launcher exceeds the Windows command length limit.'
    return '@echo off'+[Environment]::NewLine+$command+[Environment]::NewLine+'exit /b %errorlevel%'+[Environment]::NewLine
}

function Get-IsoVmAuditCommand {
    param([string]$LauncherName)
    Assert-VmGateCondition ($LauncherName -cmatch '^NSKCFG[A-F0-9]{16}$') 'Audit launcher name is invalid.'
    # RunSynchronous.Path is limited to 259 characters. The longer, SHA-bound
    # PowerShell entry lives on the immutable configuration DVD instead.
    $command='cmd.exe /d /c for %D in (D E F G H I J K L M N O P Q R S T U V X Y Z) do @if exist %D:\'+$LauncherName+'.cmd call %D:\'+$LauncherName+'.cmd'
    Assert-VmGateCondition ($command.Length -le 259) 'Audit command exceeds the unattended Path limit.'
    return $command
}

function Get-IsoVmAnswerFile {
    param([string]$ComputerName,[string]$AuditCommand,[int]$ImageIndex)
    Assert-VmGateCondition ($ComputerName -cmatch '^NSKGATE[A-F0-9]{7}$' -and $ImageIndex -eq 1 -and
        $AuditCommand.Length -le 259 -and $AuditCommand -cmatch '^cmd\.exe /d /c for %D in \(D E F G H I J K L M N O P Q R S T U V X Y Z\) do @if exist %D:\\(?<label>NSKCFG[A-F0-9]{16})\.cmd call %D:\\\k<label>\.cmd$') 'Answer-file inputs are not the fixed audit command.'
    $command=[Security.SecurityElement]::Escape($AuditCommand)
    return @"
<?xml version="1.0" encoding="utf-8"?>
<unattend xmlns="urn:schemas-microsoft-com:unattend" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State">
 <settings pass="windowsPE">
  <component name="Microsoft-Windows-International-Core-WinPE" processorArchitecture="amd64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS">
   <SetupUILanguage><UILanguage>en-US</UILanguage></SetupUILanguage><InputLocale>0409:00000409</InputLocale><SystemLocale>en-US</SystemLocale><UILanguage>en-US</UILanguage><UserLocale>en-US</UserLocale>
  </component>
  <component name="Microsoft-Windows-Setup" processorArchitecture="amd64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS">
   <EnableNetwork>false</EnableNetwork><DynamicUpdate><Enable>false</Enable><WillShowUI>Never</WillShowUI></DynamicUpdate>
   <DiskConfiguration><Disk wcm:action="add"><DiskID>0</DiskID><WillWipeDisk>true</WillWipeDisk>
    <CreatePartitions>
     <CreatePartition wcm:action="add"><Order>1</Order><Type>EFI</Type><Size>260</Size></CreatePartition>
     <CreatePartition wcm:action="add"><Order>2</Order><Type>MSR</Type><Size>16</Size></CreatePartition>
     <CreatePartition wcm:action="add"><Order>3</Order><Type>Primary</Type><Extend>true</Extend></CreatePartition>
    </CreatePartitions><ModifyPartitions>
     <ModifyPartition wcm:action="add"><Order>1</Order><PartitionID>1</PartitionID><Format>FAT32</Format><Label>NSK_GATE_EFI</Label></ModifyPartition>
     <ModifyPartition wcm:action="add"><Order>2</Order><PartitionID>3</PartitionID><Format>NTFS</Format><Label>NSK_GATE_OS</Label><Letter>C</Letter></ModifyPartition>
    </ModifyPartitions></Disk><WillShowUI>OnError</WillShowUI></DiskConfiguration>
   <ImageInstall><OSImage><InstallFrom><MetaData wcm:action="add"><Key>/IMAGE/INDEX</Key><Value>$ImageIndex</Value></MetaData></InstallFrom><InstallTo><DiskID>0</DiskID><PartitionID>3</PartitionID></InstallTo><WillShowUI>OnError</WillShowUI></OSImage></ImageInstall>
   <UserData><AcceptEula>true</AcceptEula><FullName>NskTshInstallerTest</FullName><Organization>NskTSH Test</Organization></UserData>
  </component>
 </settings>
 <settings pass="specialize"><component name="Microsoft-Windows-Shell-Setup" processorArchitecture="amd64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS"><ComputerName>$ComputerName</ComputerName></component></settings>
 <settings pass="oobeSystem"><component name="Microsoft-Windows-Deployment" processorArchitecture="amd64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS"><Reseal><Mode>Audit</Mode><ForceShutdownNow>false</ForceShutdownNow></Reseal></component></settings>
 <settings pass="auditUser"><component name="Microsoft-Windows-Deployment" processorArchitecture="amd64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS">
  <RunSynchronous><RunSynchronousCommand wcm:action="add"><Order>1</Order><Description>NskTSH sealed installer lifecycle</Description><Path>$command</Path><WillReboot>Never</WillReboot></RunSynchronousCommand></RunSynchronous>
  <Reseal><Mode>Audit</Mode><ForceShutdownNow>true</ForceShutdownNow></Reseal>
 </component></settings>
</unattend>
"@
}

function Get-IsoVmStageScript {
    param([guid]$VmId,[guid]$BiosUuid,[string]$Nonce,[string]$ComputerName,[string]$VolumeLabel,[object[]]$Files)
    Assert-IsoVmIdentity $VmId $BiosUuid $Nonce $ComputerName
    Assert-VmGateCondition ($VolumeLabel -ceq ('NSKCFG'+$Nonce.Substring(0,9).ToUpperInvariant()) -and $Files.Count -gt 4 -and $Files.Count -le 1010) 'Stage media binding is invalid.'
    $stageNames=@{};[long]$stageBytes=0
    foreach($file in $Files){
        $relative=Get-VmGateRelativePath ([string]$file.relative)
        Assert-VmGateCondition (-not $stageNames.ContainsKey($relative) -and $relative -notmatch '^(?i:Stage-Input\.ps1|stage-evidence\.json|boot)(/|$)' -and $file.sha256 -cmatch '^[a-fA-F0-9]{64}$' -and [long]$file.size_bytes -gt 0 -and [long]$file.size_bytes -le 256MB -and $stageBytes -le 272MB-[long]$file.size_bytes) 'Stage file binding is duplicated, reserved or invalid.'
        $stageNames[$relative]=$true;$stageBytes += [long]$file.size_bytes
    }
    $manifest=[Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes(($Files|ConvertTo-Json -Depth 6 -Compress)))
    $text=@'
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$identity=[Security.Principal.WindowsIdentity]::GetCurrent()
$principal=[Security.Principal.WindowsPrincipal]::new($identity)
if(-not [Environment]::Is64BitProcess -or -not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator) -or $env:SystemRoot -ine 'C:\Windows' -or $env:COMPUTERNAME -cne '__COMPUTER__'){throw 'Pinned audit administrator and computer name required.'}
$machine=@(Get-CimInstance Win32_ComputerSystem); $product=@(Get-CimInstance Win32_ComputerSystemProduct)
if($machine.Count -ne 1 -or $product.Count -ne 1 -or $machine[0].Manufacturer -cne 'Microsoft Corporation' -or $machine[0].Model -cne 'Virtual Machine' -or [guid]$product[0].UUID -ne [guid]'__BIOS__'){throw 'Pinned Hyper-V SMBIOS identity required.'}
$ready=$false; $timer=[Diagnostics.Stopwatch]::StartNew()
while($timer.Elapsed.TotalSeconds -lt 180){try{$kvp=Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Virtual Machine\Guest\Parameters'; if([guid]$kvp.VirtualMachineId -eq [guid]'__VMID__'){$ready=$true;break}}catch{}; Start-Sleep -Seconds 2}
if(-not $ready){throw 'Pinned Hyper-V VM identity unavailable.'}
$source=([IO.Path]::GetFullPath($PSScriptRoot)).TrimEnd('\')
$optical=@(Get-CimInstance Win32_LogicalDisk -Filter 'DriveType=5' | Where-Object {$_.VolumeName -ceq '__LABEL__'})
if($optical.Count -ne 1 -or $source -cne ($optical[0].DeviceID+'\NskTshInstallerInput')){throw 'Pinned read-only input DVD required.'}
$files=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('__FILES__'))|ConvertFrom-Json
$destination='C:\NskTshInstallerInput'
if(Test-Path -LiteralPath $destination){throw 'Guest input root already exists; previous operations are preserved.'}
if(Test-Path -LiteralPath 'C:\NskTshInstallerGate'){throw 'Guest installer workflow already exists.'}
[void][IO.Directory]::CreateDirectory($destination)
$outcome=[ordered]@{schema_version=1;status='FAILED';nonce='__NONCE__';vm_id='__VMID__';bios_uuid='__BIOS__';copied_files=0;error='';started_utc=[DateTime]::UtcNow.ToString('o')}
function Safe-StagePath([string]$root,[string]$relative){
 if([string]::IsNullOrEmpty($relative) -or $relative -match '(^|[/\\])\.\.?([/\\]|$)|[\x00-\x1f:*?"<>|]|(^|[/\\])(?i:secrets?|\.env[^/\\]*)([/\\]|$)|(?i)\.(pfx|pem|key|p12)$'){throw 'Unsafe stage relative path.'}
 $full=[IO.Path]::GetFullPath([IO.Path]::Combine($root,$relative.Replace('/','\')))
 if(-not $full.StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase)){throw 'Stage path escaped its root.'}
 $current=$root
 foreach($part in $relative.Replace('/','\').Split('\')){$current=[IO.Path]::Combine($current,$part);if(Test-Path -LiteralPath $current){if([IO.File]::GetAttributes($current).HasFlag([IO.FileAttributes]::ReparsePoint)){throw 'Stage ancestor is a reparse point.'}}}
 return $full
}
try{
 $names=@{};[long]$total=0
 foreach($file in $files){
  $relative=[string]$file.relative
  if($names.ContainsKey($relative) -or $file.sha256 -cnotmatch '^[a-fA-F0-9]{64}$' -or [long]$file.size_bytes -le 0 -or [long]$file.size_bytes -gt 256MB -or $total -gt 272MB-[long]$file.size_bytes){throw 'Duplicate, invalid or oversized stage entry.'}
  $names[$relative]=$true; $total += [long]$file.size_bytes
  $from=Safe-StagePath $source $relative; $to=Safe-StagePath $destination $relative
  $input=[IO.File]::Open($from,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
  try{
   if($input.Length -ne [long]$file.size_bytes -or (Get-FileHash -InputStream $input -Algorithm SHA256).Hash -ine $file.sha256){throw 'Sealed stage input differs.'}
   $input.Position=0; [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($to))
   $output=[IO.File]::Open($to,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read)
   try{$input.CopyTo($output,65536);$output.Flush()}finally{$output.Dispose()}
  }finally{$input.Dispose()}
  if((Get-FileHash -LiteralPath $to -Algorithm SHA256).Hash -ine $file.sha256){throw 'Staged destination SHA differs.'}
  ++$outcome.copied_files
 }
 $outcome.status='STAGED_SEALED_INPUTS'
}catch{$outcome.error=$_.Exception.Message;$outcome.stack=$_.ScriptStackTrace}
$outcome.finished_utc=[DateTime]::UtcNow.ToString('o')
[IO.File]::WriteAllText($destination+'\stage-evidence.json',($outcome|ConvertTo-Json -Depth 5),[Text.UTF8Encoding]::new($false))
if($outcome.status -ceq 'STAGED_SEALED_INPUTS'){& ($destination+'\Start-Gate.ps1')}
# Always let Setup reach its auditUser Reseal shutdown; host checks the outcome.
exit 0
'@
    return $text.Replace('__VMID__',$VmId.ToString('D')).Replace('__BIOS__',$BiosUuid.ToString('D')).Replace('__NONCE__',$Nonce).Replace('__COMPUTER__',$ComputerName).Replace('__LABEL__',$VolumeLabel).Replace('__FILES__',$manifest)
}

function New-IsoVmConfigurationImage {
    param([string]$Directory,[string]$Destination,[string]$VolumeLabel)
    $source=Get-VmGatePath $Directory; $target=Get-VmGatePath $Destination
    Assert-VmGateChild $source $script:VmGate.work; Assert-VmGateChild $target $script:VmGate.work
    Assert-VmGateCondition ((Test-Path -LiteralPath $source -PathType Container) -and -not (Test-Path -LiteralPath $target) -and $VolumeLabel -cmatch '^NSKCFG[A-F0-9]{9}$') 'Configuration ISO must use a new owned path and bound label.'
    # The caller creates this tree solely through admitted create-new copies.
    $entries=[Collections.Generic.List[object]]::new();$directories=[Collections.Generic.Queue[string]]::new();$directories.Enqueue($source)
    while($directories.Count){
        foreach($entry in @(Get-ChildItem -LiteralPath $directories.Dequeue() -Force)){
            [void](Get-VmGatePath $entry.FullName)
            Assert-VmGateCondition ($entries.Count -lt 2048 -and -not $entry.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) 'Configuration tree exceeds its bound or contains a reparse point.'
            $entries.Add($entry);if($entry.PSIsContainer){$directories.Enqueue($entry.FullName)}
        }
    }
    Assert-VmGateCondition ($entries.Count -gt 2) 'Configuration source tree is empty.'
    [long]$total=0
    foreach($entry in $entries){[void](Get-VmGatePath $entry.FullName);Assert-VmGateCondition (-not $entry.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) 'Configuration tree contains a reparse point.';if(-not $entry.PSIsContainer){$total += $entry.Length;Assert-VmGateCondition ($entry.Length -gt 0 -and $entry.Length -le 256MB -and $total -le 272MB -and [NskTsh.InstallerVm.FileIdentity]::Read($entry.FullName).Links -eq 1) 'Configuration source exceeds size/link policy.'}}
    if(-not ('NskTsh.InstallerIso.StreamWriter' -as [type])){
        Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
namespace NskTsh.InstallerIso {
 public static class StreamWriter {
  public static long Write(object value, string path) {
   var source=(IStream)value; System.Runtime.InteropServices.ComTypes.STATSTG stat; source.Stat(out stat,1);
   if(stat.cbSize<=0 || stat.cbSize>512L*1024*1024) throw new IOException("Configuration ISO exceeds 512 MiB.");
   var count=Marshal.AllocHGlobal(4);
   try { using(var output=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.Read)) {
    var buffer=new byte[65536]; long remaining=stat.cbSize;
    while(remaining>0){int wanted=(int)Math.Min(remaining,buffer.Length);source.Read(buffer,wanted,count);int read=Marshal.ReadInt32(count);if(read<=0 || read>wanted)throw new IOException("Truncated ISO stream.");output.Write(buffer,0,read);remaining-=read;}
    output.Flush(); return output.Length;
   }} finally {Marshal.FreeHGlobal(count);}
  }
 }
}
'@
    }
    $image=$null;$result=$null;$stream=$null
    try{
        $image=New-Object -ComObject IMAPI2FS.MsftFileSystemImage
        $image.FileSystemsToCreate=3; $image.VolumeName=$VolumeLabel
        $image.Root.AddTree($source,$false)
        $result=$image.CreateResultImage(); $stream=$result.ImageStream
        $bytes=[NskTsh.InstallerIso.StreamWriter]::Write($stream,$target)
        $identity=[NskTsh.InstallerVm.FileIdentity]::Read($target)
        Assert-VmGateCondition ($identity.Links -eq 1) 'Configuration ISO is not a single-link file.'
        return [ordered]@{path=$target;sha256=(Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant();size_bytes=$bytes;file_id=$identity.Id;volume_label=$VolumeLabel}
    }finally{foreach($com in @($stream,$result,$image)){if($null -ne $com -and [Runtime.InteropServices.Marshal]::IsComObject($com)){[void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($com)}}}
}

function Assert-IsoVmAttachments {
    param([object[]]$Drives,[object[]]$Dvds,[string]$DiskPath,[string]$OfficialIso,[string]$ConfigIso)
    Assert-VmGateCondition ($Drives.Count -eq 1 -and (Get-VmGatePath ([string]$Drives[0].Path)) -ieq $DiskPath -and [string]$Drives[0].ControllerType -ceq 'SCSI' -and [int]$Drives[0].ControllerNumber -eq 0 -and [int]$Drives[0].ControllerLocation -eq 0) 'ISO guest must have only its exact new SCSI system disk.'
    Assert-VmGateCondition ($Dvds.Count -eq 2 -and @($Dvds|Where-Object{(Get-VmGatePath ([string]$_.Path)) -ieq $OfficialIso}).Count -eq 1 -and @($Dvds|Where-Object{(Get-VmGatePath ([string]$_.Path)) -ieq $ConfigIso}).Count -eq 1) 'ISO guest must have exactly the admitted Windows and configuration DVDs.'
}

function Assert-IsoVmLifecycle {
    param($Lifecycle,$Finished,$Vm,[string]$Nonce,[string]$ContractSha,[string]$HarnessSha,$Contract)
    Assert-VmGateCondition ($Finished.nonce -ceq $Nonce -and [guid]$Finished.vm_id -eq [guid]$Vm.id -and $Finished.contract_sha256 -ieq $ContractSha -and $Finished.harness_sha256 -ieq $HarnessSha -and [int]$Finished.exit_code -eq 0 -and [string]::IsNullOrEmpty([string]$Finished.error)) 'Guest bootstrap did not finish successfully with these bindings.'
    Assert-VmGateCondition ($Lifecycle.schema_version -eq 1 -and $Lifecycle.passed -is [bool] -and $Lifecycle.passed -and $Lifecycle.contract_sha256 -ieq $ContractSha -and $Lifecycle.harness_sha256 -ieq $HarnessSha -and [guid]$Lifecycle.guest.vm_id -eq [guid]$Vm.id -and [guid]$Lifecycle.guest.smbios_uuid -eq [guid]$Vm.bios_guid -and $Lifecycle.guest.computer_name -ceq $Vm.computer_name -and $Lifecycle.guest.os.Caption -match 'Windows 11' -and $Lifecycle.guest.os.OSArchitecture -match '64') 'Guest lifecycle or actual Windows identity differs.'
    foreach($name in @('baseline_msi','candidate_msi','failure_transform','runtime_auditor')){Assert-VmGateCondition ($Lifecycle.input_sha256.$name -ieq $Contract.inputs.$name.sha256) 'Guest lifecycle input SHA differs.'}
    $names=@('01-install-baseline','02-failed-replacement','03-same-version-replacement','04-repair','05-uninstall','06-reinstall')
    $operations=@('install','install','install','repair','uninstall','install'); $exits=@(0,1603,0,0,0,0)
    Assert-VmGateCondition (@($Lifecycle.steps).Count -eq 6) 'Guest lifecycle requires exactly six transactions.'
    for($i=0;$i -lt 6;++$i){$step=$Lifecycle.steps[$i];Assert-VmGateCondition ($step.name -ceq $names[$i] -and $step.operation -ceq $operations[$i] -and [int]$step.exit_code -eq $exits[$i] -and $step.log_sha256 -cmatch '^[a-f0-9]{64}$') 'Guest MSI transaction order, outcome or log binding differs.'}
}

function Copy-IsoVmDiagnosticFile {
    param([string]$Relative,[string]$Destination,[long]$MaximumBytes=4MB)
    $path=Get-VmGateReadVolumePath $Relative
    $root=$script:VmGate.read_volume_root.Replace('/','\');$current=$root
    foreach($part in $Relative.Replace('/','\').Split('\')){$current=[IO.Path]::Combine($current,$part);if(-not [IO.File]::Exists($current) -and -not [IO.Directory]::Exists($current)){return $null};Assert-VmGateCondition (-not [IO.File]::GetAttributes($current).HasFlag([IO.FileAttributes]::ReparsePoint)) 'Diagnostic source contains a reparse point.'}
    $target=Get-VmGatePath $Destination;Assert-VmGateChild $target $script:VmGate.work
    $input=[IO.File]::Open($path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try{
        Assert-VmGateCondition ($input.Length -le $MaximumBytes -and [NskTsh.InstallerVm.FileIdentity]::Read($path).Links -eq 1) 'Diagnostic source exceeds size/link policy.'
        $hash=(Get-FileHash -InputStream $input -Algorithm SHA256).Hash; $input.Position=0
        $output=[IO.File]::Open($target,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read)
        try{$input.CopyTo($output,65536);$output.Flush()}finally{$output.Dispose()}
        Assert-VmGateCondition ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ceq $hash) 'Collected diagnostic hash differs.'
        return [ordered]@{relative_path=$Relative;size_bytes=$input.Length;sha256=$hash.ToLowerInvariant()}
    }finally{$input.Dispose()}
}

function Collect-IsoVmGuest {
    param($Report,$Contract)
    Assert-VmGateCondition ([string](Assert-VmGateMachine).State -ceq 'Off') 'Only a stopped owned guest may be collected.'
    Mount-VmGateVhd -ReadOnly; $Report.cleanup.vhd_detached=$false
    $disk=Assert-VmGateDisk -ReadOnly
    Assert-VmGateCondition ([string]$disk.PartitionStyle -ceq 'GPT' -and [uint32]$disk.NumberOfPartitions -ge 3 -and [uint32]$disk.NumberOfPartitions -le 6) 'Installed owned disk has an unexpected GPT layout.'
    $parts=@(Storage\Get-Partition -DiskNumber $disk.Number -ErrorAction Stop)
    $candidates=@();$records=@()
    foreach($part in $parts){
        Assert-VmGateCondition ([uint32]$part.DiskNumber -eq [uint32]$disk.Number -and [guid]$part.Guid -ne [guid]::Empty -and -not $part.IsBoot -and -not $part.IsSystem -and [uint64]$part.Size -gt 0 -and [uint64]$part.Offset -le 64GB-[uint64]$part.Size) 'Installed partition is not bound to the owned disk.'
        $record=New-VmGatePartitionRecord $part ([string]$part.GptType); $records += $record
        if([guid]$part.GptType -ne [guid]'{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}'){continue}
        $volumes=@($part|Storage\Get-Volume -ErrorAction Stop)
        if($volumes.Count -eq 1 -and [string]$volumes[0].FileSystemType -ceq 'NTFS' -and [string]$volumes[0].Path -match '^\\\\\?\\Volume\{[0-9a-fA-F-]{36}\}\\$'){
            $root=([string]$volumes[0].Path).Replace('/','\')
            if([IO.File]::Exists($root+'Windows\System32\kernel32.dll')){$candidates += @{record=$record;root=$root}}
        }
    }
    Assert-VmGateCondition ($candidates.Count -eq 1) 'Exactly one installed Windows volume is required.'
    [void](Assert-VmGatePartition $candidates[0].record -ReadOnly)
    $script:VmGate.read_volume_root=$candidates[0].root
    $Report.installed_disk=@{gpt_guid=[string]$disk.Guid;partitions=$records;os=$candidates[0].record}
    $diagnostics=Join-Path $script:VmGate.work 'guest-setup';[void][IO.Directory]::CreateDirectory($diagnostics)
    $Report.collection.setup=@()
    foreach($relative in @('Windows/Panther/setuperr.log','Windows/Panther/setupact.log','Windows/Panther/UnattendGC/setupact.log','NskTshInstallerBootstrap/launcher-evidence.json','NskTshInstallerInput/stage-evidence.json')){
        $name=$relative.Replace('/','_');$item=Copy-IsoVmDiagnosticFile $relative (Join-Path $diagnostics $name) 16MB
        if($null -ne $item){$Report.collection.setup += $item}
    }
    foreach($entry in @(@{relative='NskTshInstallerInput/boot';target='guest-boot';key='boot'},@{relative='NskTshInstallerGate';target='guest-evidence';key='gate'})){
        $source=Get-VmGateReadVolumePath $entry.relative
        if([IO.Directory]::Exists($source)){$Report.collection[$entry.key]=Copy-VmGateEvidenceTree $source (Join-Path $script:VmGate.work $entry.target)}
    }
    $finished=Read-VmGateJson (Join-Path $script:VmGate.work 'guest-boot/finished.json')
    $lifecycle=Read-VmGateJson (Join-Path $script:VmGate.work 'guest-evidence/lifecycle-evidence.json')
    Assert-IsoVmLifecycle $lifecycle $finished $Report.vm $script:VmGate.nonce $Report.contract_sha256 $Report.harness_sha256 $Contract
    foreach($step in $lifecycle.steps){$log=Join-Path $script:VmGate.work ('guest-evidence/'+$step.name+'.msi.log');Assert-VmGateCondition ((Get-FileHash -LiteralPath $log -Algorithm SHA256).Hash -ieq $step.log_sha256) 'Collected MSI log differs from the guest transaction binding.'}
    $Report.guest_boot=$finished;$Report.guest=$lifecycle
}

function Invoke-InstallerIsoVm {
    param([string]$Media,[string]$MediaHash,[long]$MediaBytes,[string]$Workspace,[string]$Bundle,[string]$Template,[int]$MaximumSeconds,[bool]$RunGuest)
    $code=3;$created=$false;$isoHandle=$null;$configHandle=$null;$isoIdentity=$null
    $script:VmGate=@{work='';owner_path='';nonce=[guid]::NewGuid().ToString('N');vm_name='';vm_id=[guid]::Empty;previous_vm_ids=@();vhd_path='';vhd_file_id='';vhd_identifier='';vhd_mounted=$false;iso_path='';iso_device='';iso_mounted=$false;disk=$null;previous_disks=@();previous_disk_numbers=@();read_volume_root='';vm_started=$false;journal=$null}
    $report=[ordered]@{schema_version=1;scope='WINDOWS11_ISO_BOOT_INSTALLER_LIFECYCLE';status='NOT_EXECUTED';reason='';started_utc=[DateTime]::UtcNow.ToString('o');workspace='';nonce=$script:VmGate.nonce;vm=$null;media=$null;disk=$null;configuration_iso=$null;contract_sha256='';harness_sha256='';guest=$null;collection=@{};cleanup=@{iso_detached=$true;vhd_detached=$true;vm_preserved=$false;vhd_preserved=$false;errors=@()}}
    try{
        Assert-VmGateCondition ([Environment]::OSVersion.Platform -eq [PlatformID]::Win32NT -and [Environment]::Is64BitProcess -and $PSVersionTable.PSEdition -ceq 'Desktop') 'ISO VM driver requires 64-bit Windows PowerShell.'
        Assert-VmGateCondition (([Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) 'ISO VM driver requires elevation.'
        Assert-IsoVmMediaSize $MediaBytes $MediaHash
        $repo=Get-VmGatePath (Split-Path -Parent $PSScriptRoot);$out=Join-Path $repo 'out'
        $work=Get-VmGatePath $Workspace;Assert-VmGateChild $work $out
        Assert-VmGateCondition (-not (Test-Path -LiteralPath $work) -and (Test-Path -LiteralPath ([IO.Path]::GetDirectoryName($work)) -PathType Container)) 'WorkDirectory must be new with an existing parent.'
        $mediaPath=Get-VmGatePath $Media;Assert-VmGateChild $mediaPath $out
        $bundlePath=Get-VmGatePath $Bundle;Assert-VmGateChild $bundlePath $out
        $templatePath=Get-VmGatePath $Template;Assert-VmGateChild $templatePath $out
        foreach($command in @('Hyper-V\New-VHD','Hyper-V\Get-VHD','Hyper-V\Mount-VHD','Hyper-V\Dismount-VHD','Hyper-V\New-VM','Hyper-V\Get-VM','Hyper-V\Set-VM','Hyper-V\Set-VMFirmware','Hyper-V\Get-VMFirmware','Hyper-V\Set-VMKeyProtector','Hyper-V\Enable-VMTPM','Hyper-V\Get-VMSecurity','Hyper-V\Add-VMHardDiskDrive','Hyper-V\Get-VMHardDiskDrive','Hyper-V\Add-VMDvdDrive','Hyper-V\Get-VMDvdDrive','Hyper-V\Get-VMNetworkAdapter','Hyper-V\Remove-VMNetworkAdapter','Hyper-V\Start-VM','Hyper-V\Stop-VM','Storage\Mount-DiskImage','Storage\Get-DiskImage','Storage\Dismount-DiskImage','Dism\Get-WindowsImage')){Assert-VmGateCondition ($null -ne (Get-Command $command -ErrorAction SilentlyContinue)) ('Missing prerequisite: '+$command)}
        Assert-VmGateCondition ((Get-Service vmms).Status -eq 'Running') 'Hyper-V service is not running.'
        Initialize-VmGateNative
        $contract=Read-VmGateJson $templatePath;$files=@(Get-VmGateStagedFiles $contract $bundlePath)
        foreach($file in $files){$file|Add-Member -NotePropertyName size_bytes -NotePropertyValue ([IO.FileInfo]::new((Join-Path $bundlePath $file.relative)).Length)}
        Assert-IsoVmPayload $files
        $isoIdentity=[NskTsh.InstallerVm.FileIdentity]::Read($mediaPath)
        Assert-VmGateCondition ($isoIdentity.Links -eq 1) 'Official ISO has multiple hard links.'
        $isoHandle=[IO.File]::Open($mediaPath,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
        Assert-VmGateCondition ($isoHandle.Length -eq $MediaBytes -and (Get-FileHash -InputStream $isoHandle -Algorithm SHA256).Hash -ieq $MediaHash) 'Official ISO size or SHA differs.'
        Assert-VmGateCondition (-not (Storage\Get-DiskImage -ImagePath $mediaPath -ErrorAction Stop).Attached) 'Official ISO is already host-mounted.'
        [void][IO.Directory]::CreateDirectory($work);$created=$true;$script:VmGate.work=$work;$report.workspace=$work
        $script:VmGate.iso_path=$mediaPath;$script:VmGate.vm_name='NskTshIsoInstaller-'+$script:VmGate.nonce
        $script:VmGate.vhd_path=Join-Path $work ('system-'+$script:VmGate.nonce+'.vhdx');$script:VmGate.owner_path=Join-Path $work 'workspace-owner.json'
        Write-VmGateNewText $script:VmGate.owner_path (@{format='nsktsh-disposable-installer-vm';driver='windows11-iso-setup';nonce=$script:VmGate.nonce;work_directory=$work;vm_name=$script:VmGate.vm_name;vhd_path=$script:VmGate.vhd_path}|ConvertTo-Json)
        $journal=[IO.File]::Open((Join-Path $work 'host-events.jsonl'),[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$script:VmGate.journal=[IO.StreamWriter]::new($journal,[Text.UTF8Encoding]::new($false))
        $mounted=@(Storage\Mount-DiskImage -ImagePath $mediaPath -StorageType ISO -Access ReadOnly -NoDriveLetter -PassThru -ErrorAction Stop)
        $script:VmGate.iso_mounted=$true;$report.cleanup.iso_detached=$false
        Assert-VmGateCondition ($mounted.Count -eq 1 -and $mounted[0].Attached -and (Get-VmGatePath ([string]$mounted[0].ImagePath)) -ieq $mediaPath) 'Official ISO mount identity differs.'
        $script:VmGate.iso_device=[string]$mounted[0].DevicePath;$volumes=@($mounted[0]|Storage\Get-Volume -ErrorAction Stop)
        Assert-VmGateCondition ($volumes.Count -eq 1 -and [string]$volumes[0].Path -match '^\\\\\?\\Volume\{[0-9a-fA-F-]{36}\}\\$' -and [string]$volumes[0].DriveLetter -notmatch '^[A-Za-z]$') 'Official ISO volume is ambiguous.'
        $isoRoot=[string]$volumes[0].Path;$reverse=@(Storage\Get-DiskImage -Volume $volumes[0] -ErrorAction Stop)
        Assert-VmGateCondition ($reverse.Count -eq 1 -and $reverse[0].DevicePath -ceq $script:VmGate.iso_device -and (Get-VmGatePath ([string]$reverse[0].ImagePath)) -ieq $mediaPath) 'Official ISO reverse binding differs.'
        Assert-VmGateOpticalFileSystem ([NskTsh.InstallerVm.VolumeInformation]::Read($isoRoot))
        $signature=Get-AuthenticodeSignature -LiteralPath (Join-Path $isoRoot 'setup.exe')
        Assert-VmGateCondition ($signature.Status -eq 'Valid' -and $signature.SignerCertificate.Subject -match 'O=Microsoft Corporation') 'Official setup.exe is not Microsoft-signed.'
        $scratch=Join-Path $work 'scratch';[void][IO.Directory]::CreateDirectory($scratch)
        $image=Dism\Get-WindowsImage -ImagePath (Join-Path $isoRoot 'sources/install.wim') -Index 1 -LogPath (Join-Path $work 'image-info.log') -ScratchDirectory $scratch -ErrorAction Stop
        Assert-VmGateCondition ($image.EditionId -ceq 'EnterpriseEval' -and [string]$image.Architecture -cin @('9','x64','amd64') -and $image.ImageName -match 'Windows 11.*Enterprise.*Eval') 'Expected Windows 11 Enterprise Evaluation image index 1.'
        Assert-IsoVmCapacity ([IO.DriveInfo]::new([IO.Path]::GetPathRoot($work)).AvailableFreeSpace) ([uint64]$image.ImageSize) ((Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory*1KB)
        $report.media=@{path=$mediaPath;sha256=$MediaHash.ToLowerInvariant();size_bytes=$MediaBytes;file_id=$isoIdentity.Id;image_index=1;image_name=$image.ImageName;image_version=[string]$image.Version;expanded_image_bytes=[uint64]$image.ImageSize;setup_signer=$signature.SignerCertificate.Subject}
        Storage\Dismount-DiskImage -ImagePath $mediaPath -ErrorAction Stop | Out-Null
        Assert-VmGateCondition (-not (Storage\Get-DiskImage -ImagePath $mediaPath).Attached) 'Official ISO host detach was not confirmed.'
        $script:VmGate.iso_mounted=$false;$report.cleanup.iso_detached=$true
        $report.status='FAILED';$code=1
        $script:VmGate.previous_vm_ids=@(Hyper-V\Get-VM -ErrorAction Stop|ForEach-Object{$_.Id})
        $new=@(Hyper-V\New-VHD -Path $script:VmGate.vhd_path -Dynamic -SizeBytes 64GB -LogicalSectorSizeBytes 512 -PhysicalSectorSizeBytes 4096 -ErrorAction Stop)
        Assert-VmGateCondition ($new.Count -eq 1 -and (Get-VmGatePath ([string]$new[0].Path)) -ieq $script:VmGate.vhd_path -and -not $new[0].Attached -and [guid]$new[0].DiskIdentifier -ne [guid]::Empty) 'Blank VHD creation identity differs.'
        $script:VmGate.vhd_identifier=[string]$new[0].DiskIdentifier;$script:VmGate.vhd_file_id=[NskTsh.InstallerVm.FileIdentity]::Read($script:VmGate.vhd_path).Id
        [void](Assert-VmGateVhd);$report.cleanup.vhd_preserved=$true
        $report.disk=@{vhd_path=$script:VmGate.vhd_path;vhd_identifier=$script:VmGate.vhd_identifier;backing_file_id=$script:VmGate.vhd_file_id;maximum_bytes=64GB;host_disk_initialization_performed=$false;host_format_performed=$false;host_bcd_operations_performed=$false}
        $vmRoot=Join-Path $work 'machine';$newVm=@(Hyper-V\New-VM -Name $script:VmGate.vm_name -Generation 2 -MemoryStartupBytes 6GB -NoVHD -Path $vmRoot -ErrorAction Stop)
        Assert-VmGateCondition ($newVm.Count -eq 1 -and $newVm[0].Id -ne [guid]::Empty -and $script:VmGate.previous_vm_ids -notcontains $newVm[0].Id -and $newVm[0].Name -ceq $script:VmGate.vm_name) 'New VM identity differs.'
        $script:VmGate.vm_id=$newVm[0].Id;$report.cleanup.vm_preserved=$true
        Hyper-V\Set-VM -VM $newVm[0] -Notes $script:VmGate.nonce -StaticMemory -MemoryStartupBytes 6GB -ProcessorCount 4 -AutomaticStartAction Nothing -AutomaticStopAction ShutDown -AutomaticCheckpointsEnabled $false -CheckpointType Disabled -SnapshotFileLocation $vmRoot -SmartPagingFilePath $vmRoot -ErrorAction Stop
        $vm=Assert-VmGateMachine
        foreach($nic in @(Hyper-V\Get-VMNetworkAdapter -VM $vm)){Hyper-V\Remove-VMNetworkAdapter -VMNetworkAdapter $nic -Confirm:$false -ErrorAction Stop}
        Hyper-V\Set-VMFirmware -VM (Assert-VmGateMachine) -EnableSecureBoot On -SecureBootTemplate MicrosoftWindows -ErrorAction Stop
        Hyper-V\Set-VMKeyProtector -VM (Assert-VmGateMachine) -NewLocalKeyProtector -ErrorAction Stop
        Hyper-V\Enable-VMTPM -VM (Assert-VmGateMachine) -ErrorAction Stop
        $system=@(Get-CimInstance -Namespace root/virtualization/v2 -ClassName Msvm_ComputerSystem -Filter ("Name='"+$script:VmGate.vm_id.ToString('D')+"'") -ErrorAction Stop)
        Assert-VmGateCondition ($system.Count -eq 1) 'New VM CIM identity is ambiguous.'
        $settings=@(Get-CimAssociatedInstance -InputObject $system[0] -Association Msvm_SettingsDefineState -ResultClassName Msvm_VirtualSystemSettingData -ErrorAction Stop|Where-Object{$_.VirtualSystemType -ceq 'Microsoft:Hyper-V:System:Realized'})
        Assert-VmGateCondition ($settings.Count -eq 1 -and [guid]$settings[0].BIOSGUID -ne [guid]::Empty -and [guid]$settings[0].VirtualSystemIdentifier -eq $script:VmGate.vm_id) 'New VM BIOS identity unavailable.'
        $computer='NSKGATE'+$script:VmGate.nonce.Substring(0,7).ToUpperInvariant();$bios=[guid]$settings[0].BIOSGUID
        $report.vm=@{id=$script:VmGate.vm_id.ToString('D');name=$script:VmGate.vm_name;bios_guid=$bios.ToString('D');computer_name=$computer;generation=2;network_adapter_count=0;memory_bytes=6GB;processor_count=4;secure_boot_template='MicrosoftWindows';tpm=$true}
        Write-VmGateNewText (Join-Path $work 'machine-identity.json') ($report.vm|ConvertTo-Json -Depth 5)
        foreach($pair in @{nonce=$script:VmGate.nonce;expected_computer_name=$computer;expected_vm_id=$report.vm.id;expected_smbios_uuid=$report.vm.bios_guid}.GetEnumerator()){$contract.($pair.Key)=$pair.Value}
        $sealed=Join-Path $work 'guest-contract.json';Write-VmGateNewText $sealed ($contract|ConvertTo-Json -Depth 12)
        $contractHash=(Get-FileHash -LiteralPath $sealed -Algorithm SHA256).Hash;$harness=Get-VmGatePath (Join-Path $PSScriptRoot 'Test-WindowsInstallerLifecycle.ps1');$harnessHash=(Get-FileHash -LiteralPath $harness -Algorithm SHA256).Hash
        $report.contract_sha256=$contractHash.ToLowerInvariant();$report.harness_sha256=$harnessHash.ToLowerInvariant()
        $configRoot=Join-Path $work 'configuration-files';$payload=Join-Path $configRoot 'NskTshInstallerInput';[void][IO.Directory]::CreateDirectory($payload)
        foreach($file in $files){Copy-VmGateInput (Join-Path $bundlePath $file.relative) (Join-Path $payload $file.relative) $file.sha256}
        Copy-VmGateInput $sealed (Join-Path $payload 'guest-contract.json') $contractHash
        Copy-VmGateInput $harness (Join-Path $payload 'Test-WindowsInstallerLifecycle.ps1') $harnessHash
        Write-VmGateNewText (Join-Path $payload 'Start-Gate.ps1') (Get-VmGateBootstrap $contractHash $harnessHash $script:VmGate.nonce $computer $script:VmGate.vm_id)
        $stageFiles=@($files)
        foreach($relative in @('guest-contract.json','Test-WindowsInstallerLifecycle.ps1','Start-Gate.ps1')){$p=Join-Path $payload $relative;$stageFiles += [pscustomobject]@{relative=$relative;sha256=(Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant();size_bytes=[IO.FileInfo]::new($p).Length}}
        $label='NSKCFG'+$script:VmGate.nonce.Substring(0,9).ToUpperInvariant()
        $launcherName='NSKCFG'+$script:VmGate.nonce.Substring(0,16).ToUpperInvariant()
        Write-VmGateNewText (Join-Path $payload 'Stage-Input.ps1') (Get-IsoVmStageScript $script:VmGate.vm_id $bios $script:VmGate.nonce $computer $label $stageFiles)
        $stageHash=(Get-FileHash -LiteralPath (Join-Path $payload 'Stage-Input.ps1') -Algorithm SHA256).Hash
        $launcherPath=Join-Path $configRoot ($launcherName+'.cmd')
        Write-VmGateNewText $launcherPath (Get-IsoVmAuditLauncher $label $stageHash $script:VmGate.vm_id $bios $script:VmGate.nonce $computer)
        $answerPath=Join-Path $configRoot 'Autounattend.xml'
        Write-VmGateNewText $answerPath (Get-IsoVmAnswerFile $computer (Get-IsoVmAuditCommand $launcherName) 1)
        $report.setup_scripts=@{stage_sha256=$stageHash.ToLowerInvariant();volume_label=$label;launcher_file=($launcherName+'.cmd');launcher_sha256=(Get-FileHash -LiteralPath $launcherPath -Algorithm SHA256).Hash.ToLowerInvariant();answer_file_sha256=(Get-FileHash -LiteralPath $answerPath -Algorithm SHA256).Hash.ToLowerInvariant()}
        $config=New-IsoVmConfigurationImage $configRoot (Join-Path $work 'configuration.iso') $label;$report.configuration_iso=$config
        $configHandle=[IO.File]::Open($config.path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
        $drives=@(Hyper-V\Add-VMHardDiskDrive -VM (Assert-VmGateMachine) -ControllerType SCSI -ControllerNumber 0 -ControllerLocation 0 -Path $script:VmGate.vhd_path -Passthru -ErrorAction Stop)
        $dvd=Hyper-V\Add-VMDvdDrive -VM (Assert-VmGateMachine) -ControllerNumber 0 -ControllerLocation 1 -Path $mediaPath -Passthru -ErrorAction Stop
        [void](Hyper-V\Add-VMDvdDrive -VM (Assert-VmGateMachine) -ControllerNumber 0 -ControllerLocation 2 -Path $config.path -Passthru -ErrorAction Stop)
        Assert-IsoVmAttachments @(Hyper-V\Get-VMHardDiskDrive -VM (Assert-VmGateMachine)) @(Hyper-V\Get-VMDvdDrive -VM (Assert-VmGateMachine)) $script:VmGate.vhd_path $mediaPath $config.path
        Hyper-V\Set-VMFirmware -VM (Assert-VmGateMachine) -FirstBootDevice $dvd -ErrorAction Stop
        $vm=Assert-VmGateMachine;$firmware=Hyper-V\Get-VMFirmware -VM $vm
        Assert-VmGateCondition ([string]$vm.State -ceq 'Off' -and @(Hyper-V\Get-VMNetworkAdapter -VM $vm).Count -eq 0 -and [string]$firmware.SecureBoot -ceq 'On' -and [string]$firmware.SecureBootTemplate -ceq 'MicrosoftWindows' -and (Hyper-V\Get-VMSecurity -VM $vm).TpmEnabled -and [uint64]$vm.MemoryStartup -eq 6GB -and [int]$vm.ProcessorCount -eq 4 -and -not $vm.DynamicMemoryEnabled -and -not $vm.AutomaticCheckpointsEnabled -and -not (Assert-VmGateVhd).Attached) 'Prepared ISO guest hardware, state or isolation differs.'
        Write-VmGateEvent 'iso-guest-prepared' @{vm_id=$report.vm.id;contract_sha256=$report.contract_sha256;configuration_iso_sha256=$config.sha256;stage_script_sha256=$stageHash.ToLowerInvariant();host_bcd_operations=$false;guest_start_requested=$RunGuest}
        if(-not $RunGuest){$report.status='PREPARED_NOT_EXECUTED';$code=3}
        else{
            $script:VmGate.vm_started=$true;[void](Hyper-V\Start-VM -VM (Assert-VmGateMachine) -ErrorAction Stop)
            $timer=[Diagnostics.Stopwatch]::StartNew();$keyCount=0;$nextProgress=0
            while([string](Assert-VmGateMachine).State -cne 'Off'){
                Assert-VmGateCondition ($timer.Elapsed.TotalSeconds -lt $MaximumSeconds) 'ISO guest exceeded its maximum runtime.'
                Assert-VmGateCondition ([IO.DriveInfo]::new([IO.Path]::GetPathRoot($work)).AvailableFreeSpace -ge 8GB) 'Stopping owned guest to preserve the host free-space reserve.'
                # Only three Enter keys during this NEW VM's initial DVD boot.
                # No command text, user data or credential is sent to a keyboard.
                if($keyCount -lt 3 -and $timer.Elapsed.TotalSeconds -ge (1+3*$keyCount)){
                    $keyboards=@(Get-CimAssociatedInstance -InputObject $system[0] -Association Msvm_SystemDevice -ResultClassName Msvm_Keyboard -ErrorAction Stop)
                    Assert-VmGateCondition ($keyboards.Count -eq 1 -and [guid]$keyboards[0].SystemName -eq $script:VmGate.vm_id) 'DVD boot keyboard is not this new VM.'
                    $typed=Invoke-CimMethod -InputObject $keyboards[0] -MethodName TypeKey -Arguments @{keyCode=[uint32]13} -ErrorAction Stop
                    Assert-VmGateCondition ($typed.ReturnValue -eq 0) 'New VM DVD boot Enter failed.'
                    ++$keyCount;Write-VmGateEvent 'initial-dvd-boot-enter' @{number=$keyCount;key_code=13;vm_id=$report.vm.id}
                }
                if($timer.Elapsed.TotalSeconds -ge $nextProgress){Write-VmGateEvent 'waiting-for-iso-guest-shutdown' @{elapsed_seconds=[int]$timer.Elapsed.TotalSeconds};$nextProgress += 20}
                Start-Sleep -Seconds 1
            }
            Write-VmGateEvent 'owned-iso-guest-off' @{elapsed_seconds=[int]$timer.Elapsed.TotalSeconds}
            Collect-IsoVmGuest $report $contract
            $report.status='PASS';$code=0
        }
    }catch{$report.reason=$_.Exception.Message;$report.stack=$_.ScriptStackTrace;Write-Host ('INSTALLER_ISO_VM status='+$report.status+' reason='+$report.reason)}
    finally{
        if($script:VmGate.vm_started){try{$vm=Assert-VmGateMachine;if([string]$vm.State -cne 'Off'){$job=Hyper-V\Stop-VM -VM $vm -TurnOff -Force -Confirm:$false -AsJob -ErrorAction Stop;try{[void](Wait-Job -Job $job -Timeout 30);Assert-VmGateCondition ($job.State -ceq 'Completed') 'Owned ISO guest did not stop within cleanup bound.';Receive-Job -Job $job -ErrorAction Stop|Out-Null}finally{if($job.State -in @('Completed','Failed','Stopped')){Remove-Job -Job $job}}}}catch{$report.cleanup.errors += $_.Exception.Message}}
        try{Dismount-VmGateVhd;$report.cleanup.vhd_detached=-not $script:VmGate.vhd_mounted}catch{$report.cleanup.errors += $_.Exception.Message}
        if($script:VmGate.iso_mounted){try{$current=Storage\Get-DiskImage -ImagePath $script:VmGate.iso_path -ErrorAction Stop;Assert-VmGateCondition ($current.DevicePath -ceq $script:VmGate.iso_device -and [NskTsh.InstallerVm.FileIdentity]::Read($script:VmGate.iso_path).Id -ceq $isoIdentity.Id) 'Owned ISO identity differs before detach.';Storage\Dismount-DiskImage -ImagePath $script:VmGate.iso_path -ErrorAction Stop|Out-Null;$script:VmGate.iso_mounted=$false;$report.cleanup.iso_detached=-not (Storage\Get-DiskImage -ImagePath $script:VmGate.iso_path).Attached}catch{$report.cleanup.errors += $_.Exception.Message}}
        if($null -ne $configHandle){$configHandle.Dispose()};if($null -ne $isoHandle){$isoHandle.Dispose()}
        if($created){try{if($report.cleanup.errors.Count){$report.status='FAILED';$report.reason='Owned cleanup failed.';$code=1};$report.finished_utc=[DateTime]::UtcNow.ToString('o');if($script:VmGate.vm_id -ne [guid]::Empty){$report.vm_final_state=[string](Assert-VmGateMachine).State};Write-VmGateNewText (Join-Path $script:VmGate.work 'iso-vm-evidence.json') ($report|ConvertTo-Json -Depth 25)}catch{Write-Host ('INSTALLER_ISO_VM evidence_failed='+$_.Exception.Message);$code=1}}
        if($null -ne $script:VmGate.journal){$script:VmGate.journal.Dispose()}
    }
    Write-Host ('INSTALLER_ISO_VM status='+$report.status+' workspace='+$report.workspace)
    return $code
}

if($MyInvocation.InvocationName -ne '.'){
    foreach($name in @('IsoPath','ExpectedIsoSha256','WorkDirectory','PreparedInputBundleDirectory','GuestContractConfig')){if($isoVmBoundNames -notcontains $name){Write-Host ('INSTALLER_ISO_VM status=NOT_EXECUTED reason=Missing parameter '+$name);exit 3}}
    exit (Invoke-InstallerIsoVm @isoVmArguments)
}
