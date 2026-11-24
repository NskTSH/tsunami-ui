[CmdletBinding()]
param(
    [string]$ContractPath,
    [ValidatePattern('^[0-9a-fA-F]{64}$')][string]$ExpectedContractSha256,
    [string]$ExpectedNonce,
    [string]$ExpectedComputerName,
    [guid]$ExpectedVmId,
    [switch]$FixtureDiagnostics
)

# Invoke only inside the positively identified disposable guest. Dot-sourcing
# exposes pure admission helpers to the small guard tests and performs no work.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$script:LifecycleUpgradeCode = 'DDF9FBB6-7C39-4FCF-B6D4-FD13CF2184C6'
$script:LifecycleFailureAction = 'NskTshLifecycleFailAfterExecute'
$script:LifecycleHarnessPath = $PSCommandPath

function Assert-LifecycleCondition {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw "installer_lifecycle_failed: $Message" }
}

function Get-LifecycleGuid {
    param([string]$Value)
    return ([guid]$Value).ToString('D').ToUpperInvariant()
}

function Assert-LifecyclePath {
    param([string]$Path, [switch]$Existing, [switch]$Directory)
    Assert-LifecycleCondition ($Path -match '^[A-Za-z]:[\\/]' -and $Path -notmatch '^W:') 'Only explicit local paths outside W: are permitted.'
    $parts = $Path.Substring(3).Split([char[]]@('\', '/'), [StringSplitOptions]::RemoveEmptyEntries)
    # Validate every component before inspecting any ancestor.
    foreach ($part in $parts) {
        Assert-LifecycleCondition ($part -notmatch '^(?i:secrets?|\.env.*)$|^\.{1,2}$|(?i:\.(pfx|pem|key))$|[\x00-\x1f:*?"<>|]|[. ]$') 'Secret, device or ambiguous path is forbidden.'
    }
    $absolute = [IO.Path]::GetFullPath($Path)
    $ancestor = $absolute.Substring(0, 3)
    foreach ($part in $parts) {
        $ancestor = Join-Path $ancestor $part
        try { $item = Get-Item -LiteralPath $ancestor -Force -ErrorAction Stop }
        catch [Management.Automation.ItemNotFoundException] { continue }
        Assert-LifecycleCondition (-not $item.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) "Reparse path is forbidden: $ancestor"
    }
    if ($Existing) {
        $item = Get-Item -LiteralPath $absolute -Force -ErrorAction Stop
        Assert-LifecycleCondition ($Directory.IsPresent -eq [bool]$item.PSIsContainer) "Unexpected input kind: $absolute"
    }
    return $absolute
}

function Get-LifecycleHash {
    param([string]$Path)
    $safe = Assert-LifecyclePath $Path -Existing
    return (Get-FileHash -LiteralPath $safe -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Read-LifecycleJson {
    param([string]$Path)
    $safe = Assert-LifecyclePath $Path -Existing
    Assert-LifecycleCondition ((Get-Item -LiteralPath $safe).Length -le 16777216) 'JSON exceeds 16 MiB.'
    return Get-Content -LiteralPath $safe -Raw | ConvertFrom-Json
}

function Assert-LifecycleInput {
    param($InputRecord)
    Assert-LifecycleCondition ([string]$InputRecord.sha256 -match '^[0-9a-fA-F]{64}$') 'An input SHA-256 is missing.'
    $path = Assert-LifecyclePath ([string]$InputRecord.path) -Existing
    Assert-LifecycleCondition ((Get-LifecycleHash $path) -eq ([string]$InputRecord.sha256).ToLowerInvariant()) "Input SHA-256 differs: $path"
    return $path
}

function Assert-LifecycleGuest {
    param($Contract, [string]$ComputerName, [guid]$VmId, [string]$Nonce)
    Assert-LifecycleCondition ($env:COMPUTERNAME -eq $ComputerName -and $ComputerName -eq [string]$Contract.expected_computer_name) 'Computer name differs from the disposable guest contract.'
    Assert-LifecycleCondition ($Nonce -match '^[A-Za-z0-9-]{24,128}$' -and $Nonce -eq [string]$Contract.nonce) 'Guest nonce differs.'
    Assert-LifecycleCondition ((Get-LifecycleGuid ([string]$Contract.expected_vm_id)) -eq $VmId.ToString('D').ToUpperInvariant()) 'VM ID differs from the external contract.'
    Assert-LifecycleCondition ([Environment]::Is64BitProcess -and [Environment]::Is64BitOperatingSystem) 'Run the harness in 64-bit Windows PowerShell.'
    $system = Get-CimInstance -ClassName Win32_ComputerSystem
    $product = Get-CimInstance -ClassName Win32_ComputerSystemProduct
    Assert-LifecycleCondition ($system.Manufacturer -eq 'Microsoft Corporation' -and $system.Model -eq 'Virtual Machine') 'Microsoft Hyper-V SMBIOS identity is required.'
    Assert-LifecycleCondition ((Get-LifecycleGuid $product.UUID) -eq (Get-LifecycleGuid ([string]$Contract.expected_smbios_uuid))) 'Guest SMBIOS UUID differs.'
    $kvp = Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Virtual Machine\Guest\Parameters'
    Assert-LifecycleCondition ((Get-LifecycleGuid $kvp.VirtualMachineId) -eq $VmId.ToString('D').ToUpperInvariant()) 'Hyper-V integration VM ID differs.'
    $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    Assert-LifecycleCondition ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) 'An elevated guest process is required.'
    return [ordered]@{
        computer_name = $ComputerName
        vm_id = $VmId.ToString('D')
        smbios_uuid = $product.UUID
        manufacturer = $system.Manufacturer
        model = $system.Model
        user_sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
        user_profile = $env:USERPROFILE
        os = (Get-CimInstance Win32_OperatingSystem | Select-Object Caption, Version, BuildNumber, OSArchitecture)
    }
}

function Get-LifecycleMsiRows {
    param($Database, [string]$Sql, [int]$Columns)
    $view = $null
    try {
        $view = $Database.GetType().InvokeMember('OpenView', [Reflection.BindingFlags]::InvokeMethod, $null, $Database, @($Sql))
        [void]$view.GetType().InvokeMember('Execute', [Reflection.BindingFlags]::InvokeMethod, $null, $view, $null)
        while ($true) {
            $record = $view.GetType().InvokeMember('Fetch', [Reflection.BindingFlags]::InvokeMethod, $null, $view, $null)
            if ($null -eq $record) { break }
            try {
                $values = @()
                for ($column = 1; $column -le $Columns; ++$column) {
                    $values += [string]$record.GetType().InvokeMember('StringData', [Reflection.BindingFlags]::GetProperty, $null, $record, @($column))
                }
                ,$values
            } finally { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($record) }
        }
    } finally { if ($null -ne $view) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view) } }
}

function Get-LifecycleIdentityFromDatabase {
    param($Database)
    $properties = @{}
    foreach ($row in @(Get-LifecycleMsiRows $Database 'SELECT `Property`,`Value` FROM `Property`' 2)) { $properties[$row[0]] = $row[1] }
    $summary = $null
    try {
        $summary = $Database.GetType().InvokeMember('SummaryInformation', [Reflection.BindingFlags]::GetProperty, $null, $Database, @(0))
        $package = [string]$summary.GetType().InvokeMember('Property', [Reflection.BindingFlags]::GetProperty, $null, $summary, @(9))
        $template = [string]$summary.GetType().InvokeMember('Property', [Reflection.BindingFlags]::GetProperty, $null, $summary, @(7))
    } finally { if ($null -ne $summary) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($summary) } }
    return [pscustomobject]@{
        product_code = Get-LifecycleGuid $properties.ProductCode
        package_code = Get-LifecycleGuid $package
        upgrade_code = Get-LifecycleGuid $properties.UpgradeCode
        version = $properties.ProductVersion
        name = $properties.ProductName
        allusers = $properties.ALLUSERS
        language = $properties.ProductLanguage
        template = $template
    }
}

function Assert-LifecycleIdentityPair {
    param($Baseline, $Candidate)
    foreach ($identity in @($Baseline, $Candidate)) {
        Assert-LifecycleCondition ($identity.version -eq '0.1.0' -and $identity.name -eq 'NskTSH-TsunamiSimUI' -and $identity.allusers -eq '1' -and $identity.template -match '^x64;') 'MSI product/version/x64/per-machine identity differs.'
        Assert-LifecycleCondition ($identity.upgrade_code -eq $script:LifecycleUpgradeCode -and $identity.product_code -ne $identity.upgrade_code) 'Stable UpgradeCode differs.'
    }
    Assert-LifecycleCondition ($Baseline.product_code -ne $Candidate.product_code -and $Baseline.package_code -ne $Candidate.package_code -and $Baseline.language -eq $Candidate.language) 'Same-version replacement requires distinct ProductCode/PackageCode and matching language.'
}

function Open-LifecycleMsi {
    param($Installer, [string]$Path, [int]$Mode = 0)
    return $Installer.GetType().InvokeMember('OpenDatabase', [Reflection.BindingFlags]::InvokeMethod, $null, $Installer, @($Path, $Mode))
}

function Assert-LifecycleMsiPolicy {
    param($Database)
    $upgrades = @(Get-LifecycleMsiRows $Database 'SELECT `UpgradeCode`,`VersionMin`,`VersionMax`,`Attributes`,`ActionProperty` FROM `Upgrade`' 5)
    Assert-LifecycleCondition ($upgrades.Count -eq 2) 'Expected exactly two upgrade policy rows.'
    $same = @($upgrades | Where-Object { $_[4] -eq 'WIX_UPGRADE_DETECTED' })
    $down = @($upgrades | Where-Object { $_[4] -eq 'WIX_DOWNGRADE_DETECTED' })
    foreach ($row in $upgrades) { Assert-LifecycleCondition ((Get-LifecycleGuid $row[0]) -eq $script:LifecycleUpgradeCode) 'Upgrade table identity differs.' }
    Assert-LifecycleCondition ($same.Count -eq 1 -and $same[0][2] -eq '0.1.0' -and [int]$same[0][3] -eq 513 -and $down.Count -eq 1 -and $down[0][1] -eq '0.1.0' -and [int]$down[0][3] -eq 2) 'Same-version replacement/downgrade policy differs.'
    $remove = @(Get-LifecycleMsiRows $Database 'SELECT `Sequence` FROM `InstallExecuteSequence` WHERE `Action`=''RemoveExistingProducts''' 1)
    Assert-LifecycleCondition ($remove.Count -eq 1 -and [int]$remove[0][0] -eq 1501) 'Old-product removal must be inside the rollback transaction.'
}

function Assert-LifecycleFailureTransform {
    param($Installer, [string]$Candidate, [string]$Transform, [string]$Root, $Identity)
    $copy = Join-Path $Root 'failure-transform-inspection.msi'
    Copy-Item -LiteralPath $Candidate -Destination $copy
    $database = $null
    try {
        $database = Open-LifecycleMsi $Installer $copy 1
        [void]$database.GetType().InvokeMember('ApplyTransform', [Reflection.BindingFlags]::InvokeMethod, $null, $database, @($Transform, 0))
        $transformed = Get-LifecycleIdentityFromDatabase $database
        foreach ($property in @('product_code','package_code','upgrade_code','version','name','allusers','language','template')) {
            Assert-LifecycleCondition ($transformed.$property -eq $Identity.$property) "Failure transform changed identity: $property"
        }
        Assert-LifecycleMsiPolicy $database
        $action = @(Get-LifecycleMsiRows $database 'SELECT `Type`,`Source`,`Target` FROM `CustomAction` WHERE `Action`=''NskTshLifecycleFailAfterExecute''' 3)
        $sequences = @{}
        $condition = ''
        foreach ($row in @(Get-LifecycleMsiRows $database 'SELECT `Action`,`Condition`,`Sequence` FROM `InstallExecuteSequence`' 3)) {
            $sequences[$row[0]] = [int]$row[2]
            if ($row[0] -eq $script:LifecycleFailureAction) { $condition = $row[1] }
        }
        Assert-LifecycleCondition ($action.Count -eq 1 -and [int]$action[0][0] -eq 19 -and -not [string]::IsNullOrWhiteSpace($action[0][2])) 'The approved failure action must be MSI Type 19.'
        Assert-LifecycleCondition ($condition.Trim() -eq 'NOT Installed AND WIX_UPGRADE_DETECTED' -and $sequences.RemoveExistingProducts -lt $sequences.InstallExecute -and $sequences.InstallExecute -lt $sequences[$script:LifecycleFailureAction] -and $sequences[$script:LifecycleFailureAction] -lt $sequences.InstallFinalize) 'Failure must occur after actual InstallExecute and before InstallFinalize.'
    } finally {
        if ($null -ne $database) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($database) }
        # No Commit: only this newly created inspection copy was opened writable.
    }
}

function Initialize-LifecycleNative {
    Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class NskTshLifecycleNative {
    [DllImport("msi.dll", CharSet=CharSet.Unicode)] public static extern uint MsiEnumRelatedProducts(string code, uint reserved, uint index, StringBuilder product);
    [DllImport("msi.dll", CharSet=CharSet.Unicode)] public static extern int MsiQueryProductState(string product);
    [DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint mode);
}
'@
    [void][NskTshLifecycleNative]::SetErrorMode(0x8003)
}

function Get-LifecycleRelatedProducts {
    $products = @()
    for ($index = 0; $index -lt 32; ++$index) {
        $buffer = [Text.StringBuilder]::new(39)
        $code = [NskTshLifecycleNative]::MsiEnumRelatedProducts('{' + $script:LifecycleUpgradeCode + '}', 0, $index, $buffer)
        if ($code -eq 259) { return ,$products }
        Assert-LifecycleCondition ($code -eq 0) "Cannot enumerate installed products: $code"
        $products += Get-LifecycleGuid $buffer.ToString()
    }
    throw 'installer_lifecycle_failed: Related product count exceeds its bound.'
}

function Assert-LifecycleRegistration {
    param([string]$ExpectedProduct)
    $related = Get-LifecycleRelatedProducts
    if ([string]::IsNullOrWhiteSpace($ExpectedProduct)) {
        Assert-LifecycleCondition ($related.Count -eq 0) 'An unexpected related product remains installed.'
    } else {
        Assert-LifecycleCondition ($related.Count -eq 1 -and $related[0] -eq $ExpectedProduct -and [NskTshLifecycleNative]::MsiQueryProductState('{' + $ExpectedProduct + '}') -eq 5) 'Installed product registration differs.'
    }
}

function Write-LifecycleJson {
    param([string]$Path, $Value)
    [IO.File]::WriteAllText($Path, ($Value | ConvertTo-Json -Depth 15), [Text.UTF8Encoding]::new($false))
}

function Write-LifecycleProcessJson {
    param([string]$Path, $Value)
    $safe = Assert-LifecyclePath $Path
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes(($Value | ConvertTo-Json -Depth 12))
    Assert-LifecycleCondition ($bytes.Length -gt 0 -and $bytes.Length -le 65536) 'Process receipt exceeds its byte bound.'
    $stream = [IO.File]::Open($safe, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
    try { $stream.Write($bytes, 0, $bytes.Length); $stream.Flush($true) } finally { $stream.Dispose() }
}

function Initialize-LifecycleProcessCapture {
    if ($null -ne ([Management.Automation.PSTypeName]'NskTshLifecycleProcessCapture').Type) { return }
    Add-Type @'
using System;
using System.IO;
using System.Text;
using System.Threading.Tasks;
using System.Runtime.InteropServices;
public sealed class NskTshLifecyclePipeCapture {
    private readonly object gate = new object();
    private readonly MemoryStream prefix = new MemoryStream();
    private readonly int maximum;
    private long total;
    private string error = "";
    public Task Completion { get; private set; }
    public NskTshLifecyclePipeCapture(Stream stream, int maximumBytes) {
        maximum = maximumBytes;
        Completion = Task.Run(async delegate {
            byte[] buffer = new byte[8192];
            try {
                for (;;) {
                    int read = await stream.ReadAsync(buffer, 0, buffer.Length).ConfigureAwait(false);
                    if (read == 0) break;
                    lock (gate) {
                        total = total > long.MaxValue - read ? long.MaxValue : total + read;
                        int keep = Math.Min(read, maximum - (int)prefix.Length);
                        if (keep > 0) prefix.Write(buffer, 0, keep);
                    }
                }
            } catch (Exception ex) {
                lock (gate) { error = ex.GetType().Name; }
            }
        });
    }
    public byte[] Snapshot() { lock (gate) { return prefix.ToArray(); } }
    public long TotalBytes { get { lock (gate) { return total; } } }
    public bool Truncated { get { lock (gate) { return total > maximum; } } }
    public string Error { get { lock (gate) { return error; } } }
}
public sealed class NskTshLifecycleProcessSnapshot {
    public long CreationFileTime;
    public long ExitFileTime;
    public bool Exited;
    public int ExitCode;
    public string ImagePath;
    public bool ImageQueryAvailable;
    public int ImageQueryError;
}
public static class NskTshLifecycleProcessCapture {
    [DllImport("kernel32.dll", SetLastError=true)]
    [return:MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetProcessTimes(IntPtr process, out long creation, out long exit, out long kernel, out long user);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    [return:MarshalAs(UnmanagedType.Bool)]
    private static extern bool QueryFullProcessImageName(IntPtr process, uint flags, StringBuilder path, ref int size);
    [DllImport("kernel32.dll", SetLastError=true)]
    private static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);
    [DllImport("kernel32.dll", SetLastError=true)]
    [return:MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetExitCodeProcess(IntPtr process, out uint exit);
    public static NskTshLifecycleProcessSnapshot Snapshot(IntPtr handle) {
        long creation, exit, kernel, user;
        uint wait = WaitForSingleObject(handle, 0);
        if (wait != 0 && wait != 258)
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        if (!GetProcessTimes(handle, out creation, out exit, out kernel, out user))
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        int size = 32768;
        StringBuilder image = new StringBuilder(size);
        bool imageAvailable = QueryFullProcessImageName(handle, 0, image, ref size);
        int imageError = imageAvailable ? 0 : Marshal.GetLastWin32Error();
        // An exited process can have released its image section while this
        // native process object/creation token remains pinned and signaled.
        if (!imageAvailable && wait != 0) {
            // The child may have exited between the first wait and image query.
            wait = WaitForSingleObject(handle, 0);
            if (wait != 0) throw new System.ComponentModel.Win32Exception(imageError);
            if (!GetProcessTimes(handle, out creation, out exit, out kernel, out user))
                throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        }
        uint code = 0;
        if (wait == 0 && !GetExitCodeProcess(handle, out code))
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        return new NskTshLifecycleProcessSnapshot { CreationFileTime=creation, ExitFileTime=exit,
            Exited=(wait == 0), ExitCode=unchecked((int)code), ImagePath=imageAvailable ? image.ToString() : "",
            ImageQueryAvailable=imageAvailable, ImageQueryError=imageError };
    }
    public static string Decode(byte[] bytes) {
        using (MemoryStream stream = new MemoryStream(bytes))
        using (StreamReader reader = new StreamReader(stream, Encoding.UTF8, true)) return reader.ReadToEnd();
    }
}
'@
}

function Save-LifecycleProcessOutput {
    param([string]$Root, [string]$Name, $Stdout, $Stderr)
    $saved = [ordered]@{}
    foreach ($entry in @(@('stdout', $Stdout), @('stderr', $Stderr))) {
        $path = Assert-LifecyclePath (Join-Path $Root ($Name + '-' + $entry[0] + '.txt'))
        $capture = $entry[1]
        $bytes = $capture.Snapshot()
        $stream = [IO.File]::Open($path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
        try { $stream.Write($bytes, 0, $bytes.Length); $stream.Flush($true) } finally { $stream.Dispose() }
        $saved[$entry[0]] = [ordered]@{ path=$path; captured_bytes=$bytes.Length; observed_bytes=$capture.TotalBytes;
            truncated=$capture.Truncated; pipe_complete=$capture.Completion.IsCompleted; read_error=$capture.Error;
            sha256=Get-LifecycleHash $path }
    }
    return $saved
}

function Invoke-LifecycleProcess {
    param([string]$Executable, [string]$Arguments, [string]$Name, [string]$Root,
        [ValidateRange(1,3600000)][int]$TimeoutMilliseconds = 300000, [switch]$Runtime,
        [ValidateRange(4096,1048576)][int]$MaximumOutputBytes = 1048576)
    $Executable = Assert-LifecyclePath $Executable -Existing
    $Root = Assert-LifecyclePath $Root -Existing -Directory
    Assert-LifecycleCondition ($Name -cmatch '^[A-Za-z0-9][A-Za-z0-9_.-]{0,127}$') 'Unsafe process receipt name.'
    foreach ($suffix in @('-process.json','-process-end.json','-process-timeout.json','-process-observation.json','-stdout.txt','-stderr.txt')) {
        Assert-LifecycleCondition (-not (Test-Path -LiteralPath (Join-Path $Root ($Name + $suffix)))) 'Existing process evidence must be preserved.'
    }
    Initialize-LifecycleProcessCapture
    $executableHash = Get-LifecycleHash $Executable
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = $Executable
    $info.Arguments = $Arguments
    $info.WorkingDirectory = $Root
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $windowsPowerShell = Join-Path $env:SystemRoot 'System32/WindowsPowerShell/v1.0/powershell.exe'
    if ($Executable -ieq $windowsPowerShell) {
        # A PowerShell 7 parent can otherwise make Windows PowerShell import
        # incompatible modules and lose built-in commands such as Get-FileHash.
        $info.EnvironmentVariables['PSModulePath'] = Join-Path ([IO.Path]::GetDirectoryName($windowsPowerShell)) 'Modules'
    }
    if ($Runtime) {
        $info.WorkingDirectory = [IO.Path]::GetDirectoryName($Executable)
        $info.EnvironmentVariables['PATH'] = ''
        foreach ($key in @($info.EnvironmentVariables.Keys)) {
            if ([string]$key -match '^(QT_|QML_)|^(QTDIR|QML2_IMPORT_PATH|TSUNAMI_SIMULATOR_HOME|TSUNAMI_TOOLCHAIN_HOME)$') { [void]$info.EnvironmentVariables.Remove([string]$key) }
        }
        $profile = Join-Path $Root ($Name + '-isolated-profile')
        foreach ($key in @('APPDATA','LOCALAPPDATA','TEMP','TMP')) {
            $directory = Join-Path $profile $key
            [void][IO.Directory]::CreateDirectory($directory)
            $info.EnvironmentVariables[$key] = $directory
        }
    }
    $process = [Diagnostics.Process]::new(); $process.StartInfo = $info
    $started=$false; $finished=$false; $stdout=$null; $stderr=$null
    $terminal=$null; $terminalPath=$null; $terminalWritten=$false
    # Admission work before Start is outside the child budget. From Start on,
    # native identity and receipt I/O consume the same fixed process deadline.
    $timer=[Diagnostics.Stopwatch]::new()
    try {
        $timer.Start()
        Assert-LifecycleCondition ($process.Start()) "Cannot start $Name"
        $started=$true
        # Keep the native handle alive before waiting, including Windows PS5.1.
        $pinnedHandle = $process.Handle
        Assert-LifecycleCondition ($pinnedHandle -ne [IntPtr]::Zero) 'Native process handle is unavailable.'
        $identity=[NskTshLifecycleProcessCapture]::Snapshot($pinnedHandle)
        Assert-LifecycleCondition ($identity.ImageQueryAvailable -and $identity.ImagePath -ieq $Executable) 'Actual process image differs from admitted executable.'
        $stdout=[NskTshLifecyclePipeCapture]::new($process.StandardOutput.BaseStream,$MaximumOutputBytes)
        $stderr=[NskTshLifecyclePipeCapture]::new($process.StandardError.BaseStream,$MaximumOutputBytes)
        $start=[ordered]@{schema_version=2;id=$process.Id;started_utc=[DateTime]::FromFileTimeUtc($identity.CreationFileTime).ToString('o');
            creation_filetime=$identity.CreationFileTime.ToString([Globalization.CultureInfo]::InvariantCulture);
            native_handle_pinned=$true;image_path=$identity.ImagePath;image_sha256=$executableHash;
            timeout_ms=$TimeoutMilliseconds;maximum_output_bytes_per_stream=$MaximumOutputBytes;name=$Name}
        Write-LifecycleProcessJson (Join-Path $Root ($Name + '-process.json')) $start
        $setupElapsed=$timer.Elapsed
        $waitBudget=[int][Math]::Max(0,$TimeoutMilliseconds-[Math]::Ceiling($setupElapsed.TotalMilliseconds))
        $waitTimer=[Diagnostics.Stopwatch]::StartNew()
        $finished=$process.WaitForExit($waitBudget)
        $waitTimer.Stop()
        $snapshot=[NskTshLifecycleProcessCapture]::Snapshot($pinnedHandle)
        Assert-LifecycleCondition ($snapshot.CreationFileTime -eq $identity.CreationFileTime -and
            (($snapshot.ImageQueryAvailable -and $snapshot.ImagePath -ieq $Executable) -or (-not $snapshot.ImageQueryAvailable -and $snapshot.Exited))) 'Native process identity changed while waiting.'
        $observedElapsed=$timer.Elapsed
        $nativeLifetime=$null;$nativeWithinBudget=$false
        if($snapshot.Exited){
            $nativeLifetime=[long]$snapshot.ExitFileTime-[long]$identity.CreationFileTime
            $nativeWithinBudget=$nativeLifetime -ge 0 -and $nativeLifetime -le ([long]$TimeoutMilliseconds*10000L)
        }
        $deadlineMet=$finished -and $snapshot.Exited -and $nativeWithinBudget -and $observedElapsed.Ticks -le ([long]$TimeoutMilliseconds*10000L)
        $timeoutReason='NONE'
        if(-not $deadlineMet){
            $timeoutReason=$(if(-not $finished){'WAIT_DID_NOT_COMPLETE'}elseif(-not $nativeWithinBudget){'NATIVE_LIFETIME_EXCEEDED_OR_INVALID'}else{'TOTAL_ELAPSED_EXCEEDED'})
        }
        $terminal=[ordered]@{schema_version=2;name=$Name;id=$process.Id;creation_filetime=$start.creation_filetime;
            image_path=$identity.ImagePath;image_sha256=$executableHash;observed_utc=[DateTime]::UtcNow.ToString('o');
            setup_elapsed_ms=$setupElapsed.TotalMilliseconds;wait_budget_ms=$waitBudget;wait_elapsed_ms=$waitTimer.Elapsed.TotalMilliseconds;
            total_elapsed_ms=$observedElapsed.TotalMilliseconds;timeout_ms=$TimeoutMilliseconds;deadline_origin='MONOTONIC_BEFORE_START';
            deadline_met=$deadlineMet;timeout_reason=$timeoutReason;native_lifetime_100ns=$(if($null -ne $nativeLifetime){$nativeLifetime.ToString([Globalization.CultureInfo]::InvariantCulture)}else{$null});
            native_lifetime_within_budget=$nativeWithinBudget;
            wait_completed=$finished;native_exited_at_observation=$snapshot.Exited;state=$(if($deadlineMet){'EXITED'}else{'TIMED_OUT'});
            image_query_available_at_observation=$snapshot.ImageQueryAvailable;image_query_error_at_observation=$snapshot.ImageQueryError;
            exit_code=$null;exit_filetime=$null;capture_error='';output=$null}
        $terminalPath=Join-Path $Root ($Name + $(if($deadlineMet){'-process-end.json'}else{'-process-timeout.json'}))
        if($snapshot.Exited){
            $terminal.exit_code=$snapshot.ExitCode;$terminal.exit_filetime=$snapshot.ExitFileTime.ToString([Globalization.CultureInfo]::InvariantCulture)
        }
        if($finished){
            Assert-LifecycleCondition $snapshot.Exited 'Managed wait completed without a signaled native process.'
            # Descendants can retain inherited pipes after their parent exits.
            # Waiting for output has its own bounded diagnostic budget.
            $pipes=[Threading.Tasks.Task]::WhenAll([Threading.Tasks.Task[]]@($stdout.Completion,$stderr.Completion))
            [void]$pipes.Wait(2000)
        }
        try{$terminal.output=Save-LifecycleProcessOutput $Root $Name $stdout $stderr}
        catch{$terminal.capture_error=$_.Exception.GetType().Name;throw}
        finally{$terminalWritten=$true;Write-LifecycleProcessJson $terminalPath $terminal}
        Assert-LifecycleCondition $deadlineMet "$Name exceeded its timeout. Preserve the guest and inspect its native process lifetime before resuming."
        Assert-LifecycleCondition ($stdout.Completion.IsCompleted -and $stderr.Completion.IsCompleted) "$Name output pipes remain open. Preserve its owned descendants."
        Assert-LifecycleCondition (-not $stdout.Truncated -and -not $stderr.Truncated -and $stdout.Error -eq '' -and $stderr.Error -eq '') "$Name output exceeded its bound or could not be captured."
        return [pscustomobject]@{ name=$Name;exit_code=$snapshot.ExitCode;
            stdout=[NskTshLifecycleProcessCapture]::Decode($stdout.Snapshot());stderr=[NskTshLifecycleProcessCapture]::Decode($stderr.Snapshot());
            process_start=(Join-Path $Root ($Name+'-process.json'));process_end=$terminalPath }
    } catch {
        if($started -and $null -eq $terminal){
            # An admission/snapshot failure after Start is still an owned process,
            # never evidence that no child exists or that shutdown is safe.
            $observation=[ordered]@{schema_version=2;name=$Name;id=$process.Id;state='STARTED_IDENTITY_OR_RECEIPT_UNVERIFIED';
                image_expected=$Executable;image_sha256=$executableHash;observed_utc=[DateTime]::UtcNow.ToString('o');error_type=$_.Exception.GetType().Name;
                shutdown_safe=$false}
            Write-LifecycleProcessJson (Join-Path $Root ($Name+'-process-observation.json')) $observation
        }
        throw
    } finally {
        if($null -ne $terminal -and -not $terminalWritten){$terminalWritten=$true;Write-LifecycleProcessJson $terminalPath $terminal}
        if(-not $started -or ($finished -and $null -ne $stdout -and $stdout.Completion.IsCompleted -and $null -ne $stderr -and $stderr.Completion.IsCompleted)){$process.Dispose()}
        else{
            # Never close a live child's pipes/handle as a timeout cleanup step.
            # The next guest supervisor must inspect every owned PID/creation/image.
            if(-not (Get-Variable -Name LifecycleRetainedProcessCaptures -Scope Script -ErrorAction SilentlyContinue)){$script:LifecycleRetainedProcessCaptures=[Collections.Generic.List[object]]::new()}
            $script:LifecycleRetainedProcessCaptures.Add(@{process=$process;stdout=$stdout;stderr=$stderr;name=$Name})
        }
    }
}

function Invoke-LifecycleMsi {
    param([string]$Msi, [string]$Name, [string]$Root, [ValidateSet('install','repair','uninstall')][string]$Operation = 'install', [string]$Transform, [int]$ExpectedExit = 0)
    # Contract JSON may use forward slashes. Pass admitted native filesystem
    # paths to Windows Installer, including maintenance and transform inputs.
    $Msi = Assert-LifecyclePath $Msi -Existing
    $Root = Assert-LifecyclePath $Root -Existing -Directory
    if (-not [string]::IsNullOrWhiteSpace($Transform)) { $Transform = Assert-LifecyclePath $Transform -Existing }
    $operationFlag = @{ install = '/i'; repair = '/fvamus'; uninstall = '/x' }[$Operation]
    $log = Join-Path $Root ($Name + '.msi.log')
    # Keep complete verbose logging without forcing a disk flush per log line.
    # The completed log is flushed once before its checksum is recorded.
    $arguments = "$operationFlag `"$Msi`" /qn /norestart REBOOT=ReallySuppress /L*V `"$log`""
    if (-not [string]::IsNullOrWhiteSpace($Transform)) { $arguments += " TRANSFORMS=`"$Transform`"" }
    $outcome = Invoke-LifecycleProcess (Join-Path $env:SystemRoot 'System32/msiexec.exe') $arguments $Name $Root
    Assert-LifecycleCondition ($outcome.exit_code -eq $ExpectedExit) "$Name returned $($outcome.exit_code), expected $ExpectedExit. A reboot-required result requires a separately verified guest reboot."
    $completedLog = [IO.File]::Open((Assert-LifecyclePath $log -Existing), [IO.FileMode]::Open,
        [IO.FileAccess]::ReadWrite, [IO.FileShare]::Read)
    try { $completedLog.Flush($true) } finally { $completedLog.Dispose() }
    return [ordered]@{ name = $Name; operation = $Operation; exit_code = $outcome.exit_code; log = $log; log_sha256 = Get-LifecycleHash $log }
}

function Get-LifecycleTree {
    param([string]$Directory)
    $safe = Assert-LifecyclePath $Directory -Existing -Directory
    $stack = [Collections.Generic.Stack[string]]::new(); $stack.Push($safe)
    $files = @{}
    while ($stack.Count -gt 0) {
        foreach ($item in @(Get-ChildItem -LiteralPath $stack.Pop() -Force)) {
            $path = Assert-LifecyclePath $item.FullName
            if ($item.PSIsContainer) { $stack.Push($path) } else {
                Assert-LifecycleCondition ($files.Count -lt 20000) 'Installed tree exceeds its file bound.'
                $relative = $path.Substring($safe.TrimEnd('\').Length + 1).Replace('\','/')
                Assert-LifecycleCondition (-not $files.ContainsKey($relative)) 'Ambiguous installed path.'
                $files[$relative] = Get-LifecycleHash $path
            }
        }
    }
    return $files
}

function Assert-LifecycleTree {
    param($Expected, $Actual)
    Assert-LifecycleCondition ($Expected.Count -eq $Actual.Count) 'Installed payload file count changed.'
    foreach ($name in $Expected.Keys) { Assert-LifecycleCondition ($Actual.ContainsKey($name) -and $Actual[$name] -eq $Expected[$name]) "Installed payload differs: $name" }
}

function Assert-LifecyclePayload {
    param([string]$InstallRoot)
    $tree = Get-LifecycleTree $InstallRoot
    $bound = @{}
    foreach ($line in [IO.File]::ReadAllLines((Join-Path $InstallRoot 'SHA256SUMS'))) {
        Assert-LifecycleCondition ($line -match '^([0-9a-fA-F]{64})  (.+)$') 'Invalid installed checksum manifest.'
        $hash = $Matches[1].ToLowerInvariant(); $name = $Matches[2]
        Assert-LifecycleCondition (-not $bound.ContainsKey($name) -and $tree.ContainsKey($name) -and $tree[$name] -eq $hash) "Installed checksum mismatch or duplicate: $name"
        $bound[$name] = $true
    }
    foreach ($name in $tree.Keys) {
        Assert-LifecycleCondition ($bound.ContainsKey($name) -or $name -in @('SHA256SUMS','build-provenance.json','sbom.spdx.json')) "Unbound installed file: $name"
    }
    $provenance = Read-LifecycleJson (Join-Path $InstallRoot 'build-provenance.json')
    Assert-LifecycleCondition ($provenance.product -eq 'TsunamiSimUI' -and $provenance.version -eq '0.1.0' -and $provenance.toolchain_layout -eq 'viewer') 'Installed package is not the expected standalone candidate.'
    return $tree
}

function Get-LifecycleBaselineAuditor {
    param([string]$InstallRoot, [hashtable]$VerifiedBaselineTree)
    # Older releases must be inspected using their own installed policy. That
    # policy is executable input, so admit only this fixed SHA-bound MSI file.
    $relative = 'bin/tools/Verify-AppLocalRuntime.ps1'
    Assert-LifecycleCondition ($null -ne $VerifiedBaselineTree -and
        $VerifiedBaselineTree.ContainsKey($relative) -and
        [string]$VerifiedBaselineTree[$relative] -match '^[a-fA-F0-9]{64}$') 'Baseline runtime auditor is not bound by the verified installed payload.'
    $root = Assert-LifecyclePath $InstallRoot -Existing -Directory
    $auditor = Assert-LifecyclePath (Join-Path $root $relative)
    Assert-LifecycleCondition (Test-Path -LiteralPath $auditor -PathType Leaf) 'Baseline runtime auditor is missing from the installed payload.'
    Assert-LifecycleCondition ((Get-LifecycleHash $auditor) -ceq
        ([string]$VerifiedBaselineTree[$relative]).ToLowerInvariant()) 'Baseline runtime auditor SHA-256 differs from the verified installed payload.'
    return $auditor
}

function Get-LifecycleShortcutKind {
    param([string]$Target, [string]$Arguments, [string]$InstallRoot, [string]$ExpectedProduct)
    if ($Target -eq (Join-Path $InstallRoot 'bin/TsunamiSimUI.exe')) {
        Assert-LifecycleCondition ([string]::IsNullOrWhiteSpace($Arguments)) 'Unexpected application shortcut arguments.'
        return 'application'
    }
    $installerTargets = @((Join-Path $env:SystemRoot 'System32/msiexec.exe'), (Join-Path $env:SystemRoot 'SysWOW64/msiexec.exe'))
    Assert-LifecycleCondition ($Target -in $installerTargets -and $Arguments -match '^/x\s+\{([0-9A-Fa-f-]{36})\}$') 'Unexpected Start Menu target or uninstall arguments.'
    $product = Get-LifecycleGuid $Matches[1]
    if (-not [string]::IsNullOrWhiteSpace($ExpectedProduct)) {
        Assert-LifecycleCondition ($product -eq $ExpectedProduct) 'Uninstall shortcut refers to another product.'
    }
    return 'uninstall'
}

function Get-LifecycleShortcuts {
    param([string]$InstallRoot, [string]$ExpectedProduct)
    $folder = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) 'NskTSH'
    $shortcuts = @{}
    if (-not (Test-Path -LiteralPath $folder)) { return $shortcuts }
    Assert-LifecyclePath $folder -Existing -Directory | Out-Null
    $shell = New-Object -ComObject WScript.Shell
    try {
        foreach ($item in @(Get-ChildItem -LiteralPath $folder -Filter '*.lnk' -File)) {
            Assert-LifecyclePath $item.FullName -Existing | Out-Null
            $shortcut = $shell.CreateShortcut($item.FullName)
            try {
                $target = [string]$shortcut.TargetPath
                $arguments = [string]$shortcut.Arguments
                $kind = Get-LifecycleShortcutKind $target $arguments $InstallRoot $ExpectedProduct
                Assert-LifecycleCondition (-not $shortcuts.ContainsKey($kind)) 'Duplicate product shortcut.'
                $shortcuts[$kind] = @{ path = $item.FullName; target = $target; arguments = $arguments }
            } finally { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($shortcut) }
        }
    } finally { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($shell) }
    return $shortcuts
}

function Resolve-LifecycleRelativePath {
    param([string]$Relative, [string]$Root)
    $relative = $Relative
    Assert-LifecycleCondition ($relative -notmatch '(^|[\\/])\.\.?([\\/]|$)|[:\\]|^/') 'Fixture destination escaped its root.'
    Assert-LifecycleCondition (-not [string]::IsNullOrWhiteSpace($relative)) 'An empty relative path is forbidden.'
    return Assert-LifecyclePath (Join-Path $Root $relative)
}

function Install-LifecycleFixtureTool {
    param($ToolContract, [string]$Root)
    $source = Assert-LifecyclePath ([string]$ToolContract.directory) -Existing -Directory
    $destination = Join-Path $Root 'tools'
    [void][IO.Directory]::CreateDirectory($destination)
    $names = @{}
    foreach ($file in @($ToolContract.files)) {
        $name = [string]$file.relative_path
        Assert-LifecycleCondition (-not $names.ContainsKey($name) -and $names.Count -lt 1000) 'Tool manifest has duplicate or excessive files.'
        $from = Resolve-LifecycleRelativePath $name $source
        $to = Resolve-LifecycleRelativePath $name $destination
        Assert-LifecycleInput @{ path = $from; sha256 = $file.sha256 } | Out-Null
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($to))
        Copy-Item -LiteralPath $from -Destination $to
        Assert-LifecycleCondition ((Get-LifecycleHash $to) -eq ([string]$file.sha256).ToLowerInvariant()) 'Fixture tool copy differs.'
        $names[$name] = $true
    }
    Assert-LifecycleCondition ($names.ContainsKey([string]$ToolContract.executable) -and $names.ContainsKey('Qt6Core.dll')) 'Fixture tool and Qt6Core must be explicitly bound.'
    return Resolve-LifecycleRelativePath ([string]$ToolContract.executable) $destination
}

function New-LifecycleFixtures {
    param([string]$Tool, [string]$Root, [string]$Nonce, [switch]$Diagnostics)
    $dataRoot = Assert-LifecyclePath (Join-Path $env:APPDATA 'PostGS/TsunamiSimUI')
    Assert-LifecycleCondition (-not (Test-Path -LiteralPath $dataRoot)) 'Guest application data root is not clean.'
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dataRoot))
    $arguments = "--create `"$dataRoot`""
    if($Diagnostics){$diagnosticsPath=Assert-LifecyclePath (Join-Path $Root 'fixture-create-diagnostics.json');Assert-LifecycleCondition (-not (Test-Path -LiteralPath $diagnosticsPath)) 'Fixture diagnostics output is occupied.';$arguments += " --diagnostics `"$diagnosticsPath`""}
    $created = Invoke-LifecycleProcess $Tool $arguments 'fixture-create' $Root 60000 -Runtime
    Assert-LifecycleCondition ($created.exit_code -eq 0 -and $created.stdout.Contains('INSTALLER_LIFECYCLE_FIXTURE status=PASS')) 'Fixture creation did not pass.'
    $manifest = Read-LifecycleJson (Join-Path $dataRoot 'fixture-manifest.json')
    Assert-LifecycleCondition ($manifest.schema_version -eq 1 -and $manifest.format -eq 'nsktsh-installer-lifecycle-fixture' -and @($manifest.files).Count -gt 0 -and @($manifest.files).Count -le 20000) 'Invalid generated fixture manifest.'
    foreach ($file in @($manifest.files)) {
        $path = Resolve-LifecycleRelativePath ([string]$file.path) $dataRoot
        Assert-LifecycleCondition ((Get-LifecycleHash $path) -eq [string]$file.sha256 -and [string](Get-Item -LiteralPath $path).Length -eq [string]$file.size_bytes) 'Generated fixture binding differs.'
    }
    $settingsPath = 'HKCU:\Software\PostGS\TsunamiSimUI'
    Assert-LifecycleCondition (-not (Test-Path -LiteralPath $settingsPath)) 'Guest settings key is not clean.'
    [void](New-Item -Path $settingsPath -Force)
    New-ItemProperty -LiteralPath $settingsPath -Name 'InstallerLifecycleFixture' -Value $Nonce -PropertyType String | Out-Null
    $external = Resolve-LifecycleRelativePath 'documents/external.tsunamiproj' $dataRoot
    $portable = Resolve-LifecycleRelativePath 'documents/portable.tsunamiproj' $dataRoot
    [void](New-Item -Path (Join-Path $settingsPath 'project') -Force)
    New-ItemProperty -LiteralPath (Join-Path $settingsPath 'project') -Name 'lastPath' -Value $external -PropertyType String | Out-Null
    $tree = Get-LifecycleTree $dataRoot
    Assert-LifecycleCondition ($tree.Count -eq @($manifest.files).Count + 1 -and $tree.ContainsKey('documents/external.tsunamiproj') -and $tree.ContainsKey('documents/portable.tsunamiproj')) 'Generated fixture has unbound or missing files.'
    return [pscustomobject]@{
        root = $dataRoot
        tree = $tree
        tool = $Tool
        evidence_root = $Root
        diagnostics_enabled = $Diagnostics.IsPresent
        settings_path = $settingsPath
        nonce = $Nonce
        project = $external
        projects = @($external, $portable)
        result_directory = Resolve-LifecycleRelativePath ([string]$manifest.result_package.directory) $dataRoot
        run_id = [string]$manifest.result_package.run_id
    }
}

function Assert-LifecycleData {
    param($Data, [string]$Name)
    Assert-LifecycleTree $Data.tree (Get-LifecycleTree $Data.root)
    Assert-LifecycleCondition ((Get-ItemPropertyValue -LiteralPath $Data.settings_path -Name 'InstallerLifecycleFixture') -eq $Data.nonce) 'Application settings were removed.'
    Assert-LifecycleCondition ((Get-ItemPropertyValue -LiteralPath (Join-Path $Data.settings_path 'project') -Name 'lastPath') -eq $Data.project) 'The saved project selection changed.'
    $arguments="--verify `"$($Data.root)`""
    if($Data.diagnostics_enabled){$diagnosticsPath=Assert-LifecyclePath (Join-Path $Data.evidence_root ($Name+'-userdata-diagnostics.json'));Assert-LifecycleCondition (-not (Test-Path -LiteralPath $diagnosticsPath)) 'Fixture diagnostics output is occupied.';$arguments += " --diagnostics `"$diagnosticsPath`""}
    $verified = Invoke-LifecycleProcess $Data.tool $arguments ($Name + '-userdata-verify') $Data.evidence_root 60000 -Runtime
    Assert-LifecycleCondition ($verified.exit_code -eq 0 -and $verified.stdout.Contains('INSTALLER_LIFECYCLE_FIXTURE status=PASS')) 'Public project/history fixture verification failed.'
    Assert-LifecycleTree $Data.tree (Get-LifecycleTree $Data.root)
}

function Invoke-LifecycleRuntime {
    param([string]$InstallRoot, [string]$Name, [string]$Root, [string]$Auditor, $Data, [switch]$ProjectReopen)
    $powershell = Join-Path $env:SystemRoot 'System32/WindowsPowerShell/v1.0/powershell.exe'
    $audit = Invoke-LifecycleProcess $powershell "-NoProfile -ExecutionPolicy Bypass -File `"$Auditor`" -RootDirectory `"$(Join-Path $InstallRoot 'bin')`" -Profile PortableBin -EvidencePath `"$(Join-Path $Root ($Name + '-binary-audit.json'))`"" ($Name + '-binary-audit') $Root 60000
    Assert-LifecycleCondition ($audit.exit_code -eq 0) 'Installed static runtime audit failed.'
    foreach ($smoke in @(@('--release-smoke --expected-toolchain-layout=viewer','PORTABLE_UI_RELEASE_SMOKE status=PASS'), @('--workspace-smoke','PORTABLE_UI_WORKSPACE_SMOKE status=PASS'))) {
        $label = if ($smoke[0].StartsWith('--release')) { 'release' } else { 'workspace' }
        $result = Invoke-LifecycleProcess (Join-Path $InstallRoot 'bin/TsunamiSimUI.exe') $smoke[0] ($Name + '-' + $label) $Root 30000 -Runtime
        Assert-LifecycleCondition ($result.exit_code -eq 0 -and $result.stdout.Contains($smoke[1])) "Installed $label smoke failed."
    }
    if ($null -ne $Data) {
        Assert-LifecycleCondition ($Data.run_id -match '^[A-Za-z0-9_.-]{1,128}$') 'Unsafe result fixture run ID.'
        $result = Invoke-LifecycleProcess (Join-Path $InstallRoot 'bin/tsunami-ui-package-inspect.exe') "`"$($Data.result_directory)`" $($Data.run_id)" ($Name + '-result-reopen') $Root 60000 -Runtime
        Assert-LifecycleCondition ($result.exit_code -eq 0 -and $result.stdout.Contains('result_index=v1')) 'Installed result fixture reopen failed.'
        if ($ProjectReopen) {
            $index = 0
            foreach ($project in $Data.projects) {
                $result = Invoke-LifecycleProcess (Join-Path $InstallRoot 'bin/tsunami-ui-package-inspect.exe') "--project `"$project`" $($Data.run_id)" ($Name + '-project-reopen-' + $index) $Root 60000 -Runtime
                Assert-LifecycleCondition ($result.exit_code -eq 0 -and $result.stdout.Contains('project_read=PASS') -and $result.stdout.Contains('result_index=v1')) 'Installed project/result reopen failed.'
                ++$index
            }
        }
    }
}

function Invoke-WindowsInstallerLifecycle {
    param([string]$Path, [string]$Hash, [string]$Nonce, [string]$ComputerName, [guid]$VmId, [bool]$TraceFixtures=$false)
    $contractPath = Assert-LifecycleInput @{ path = $Path; sha256 = $Hash }
    Assert-LifecycleCondition ([IO.Path]::GetFileName($contractPath) -eq 'guest-contract.json') 'Expected guest-contract.json.'
    $contract = Read-LifecycleJson $contractPath
    Assert-LifecycleCondition ($contract.schema_version -eq 1) 'Unsupported guest contract schema.'
    $guest = Assert-LifecycleGuest $contract $ComputerName $VmId $Nonce
    $root = Assert-LifecyclePath ([string]$contract.working_root)
    Assert-LifecycleCondition ($root.TrimEnd('\') -eq 'C:\NskTshInstallerGate' -and -not (Test-Path -LiteralPath $root)) 'The fixed guest working root must be new.'
    $inputs = @{}
    foreach ($name in @('baseline_msi','candidate_msi','failure_transform','runtime_auditor')) { $inputs[$name] = Assert-LifecycleInput $contract.inputs.$name }
    Assert-LifecycleCondition ($inputs.baseline_msi.EndsWith('.msi') -and $inputs.candidate_msi.EndsWith('.msi') -and $inputs.failure_transform.EndsWith('.mst')) 'Unexpected installer input extensions.'
    Initialize-LifecycleNative
    Assert-LifecycleRegistration ''
    $installRoot = Join-Path $env:ProgramW6432 'NskTSH/TsunamiSimUI'
    Assert-LifecyclePath $installRoot | Out-Null
    Assert-LifecycleCondition (-not (Test-Path -LiteralPath $installRoot)) 'Installation root already exists.'
    Assert-LifecycleCondition ((Get-LifecycleShortcuts $installRoot).Count -eq 0) 'A pre-existing shortcut is present.'
    [void][IO.Directory]::CreateDirectory($root)
    $reportPath = Join-Path $root 'lifecycle-evidence.json'
    $report = [ordered]@{
        schema_version = 1
        passed = $false
        contract_sha256 = $Hash.ToLowerInvariant()
        harness_sha256 = Get-LifecycleHash $script:LifecycleHarnessPath
        guest = $guest
        input_sha256 = @{}
        steps = @()
        started_utc = [DateTime]::UtcNow.ToString('o')
        version_scope = '0.1.0 same-version replacement and repair'
        user_data_scope = 'Generated external/HDF5 project, result package, staged history and input bytes; registry settings; actual installed project/result reopening'
        baseline_project_inspection_available = $false
        candidate_project_inspection_available = $true
        higher_version_upgrade = 'NOT_EXECUTED'
        direct_downgrade_execution = 'NOT_EXECUTED'
        fixture_diagnostics_enabled = $TraceFixtures
    }
    $installer = $null
    try {
        foreach ($name in $inputs.Keys) { $report.input_sha256[$name] = Get-LifecycleHash $inputs[$name] }
        $installer = New-Object -ComObject WindowsInstaller.Installer
        $identities = @{}
        foreach ($name in @('baseline_msi','candidate_msi')) {
            $database = Open-LifecycleMsi $installer $inputs[$name]
            try { $identities[$name] = Get-LifecycleIdentityFromDatabase $database; Assert-LifecycleMsiPolicy $database }
            finally { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($database) }
        }
        Assert-LifecycleIdentityPair $identities.baseline_msi $identities.candidate_msi
        $report.identities = $identities
        Assert-LifecycleFailureTransform $installer $inputs.candidate_msi $inputs.failure_transform $root $identities.candidate_msi
        $fixtureTool = Install-LifecycleFixtureTool $contract.fixture_tools $root
        $report.steps += Invoke-LifecycleMsi $inputs.baseline_msi '01-install-baseline' $root
        Assert-LifecycleRegistration $identities.baseline_msi.product_code
        $baselineTree = Assert-LifecyclePayload $installRoot
        Write-LifecycleJson (Join-Path $root 'baseline-installed-sha256.json') $baselineTree
        Assert-LifecycleCondition ((Get-LifecycleShortcuts $installRoot $identities.baseline_msi.product_code).Count -eq 2) 'Baseline application/uninstall shortcuts are missing.'
        $data = New-LifecycleFixtures $fixtureTool $root $Nonce -Diagnostics:$TraceFixtures
        $baselineAuditor = Get-LifecycleBaselineAuditor $installRoot $baselineTree
        Invoke-LifecycleRuntime $installRoot '01-baseline' $root $baselineAuditor $data
        Assert-LifecycleData $data '01-baseline'
        $report.steps += Invoke-LifecycleMsi $inputs.candidate_msi '02-failed-replacement' $root -Transform $inputs.failure_transform -ExpectedExit 1603
        $failureLog = [IO.File]::ReadAllText((Join-Path $root '02-failed-replacement.msi.log'))
        $execute = [Regex]::Match($failureLog, '(?m)^.*Action start.*InstallExecute\..*$')
        $failure = [Regex]::Match($failureLog, '(?m)^.*Action start.*NskTshLifecycleFailAfterExecute\..*$')
        Assert-LifecycleCondition ($execute.Success -and $failure.Success -and $execute.Index -lt $failure.Index) 'Failure did not reach the authored execute boundary.'
        $executed = $failureLog.Substring($execute.Index, $failure.Index - $execute.Index)
        Assert-LifecycleCondition ($executed -match 'Executing op: FileCopy\(' -and $failureLog -match 'RemoveExistingProducts' -and $failureLog.Substring($failure.Index) -match '(?i)rollback') 'No actual mutation and rollback evidence in the failed transaction.'
        Assert-LifecycleRegistration $identities.baseline_msi.product_code
        Assert-LifecycleTree $baselineTree (Get-LifecycleTree $installRoot)
        Assert-LifecycleCondition ((Get-LifecycleShortcuts $installRoot $identities.baseline_msi.product_code).Count -eq 2) 'Rollback did not restore the application/uninstall shortcuts.'
        Assert-LifecycleData $data '02-rollback'
        $baselineAuditor = Get-LifecycleBaselineAuditor $installRoot $baselineTree
        Invoke-LifecycleRuntime $installRoot '02-rollback-baseline' $root $baselineAuditor $data
        $report.steps += Invoke-LifecycleMsi $inputs.candidate_msi '03-same-version-replacement' $root
        Assert-LifecycleRegistration $identities.candidate_msi.product_code
        $candidateTree = Assert-LifecyclePayload $installRoot
        Assert-LifecycleCondition ((Get-LifecycleShortcuts $installRoot $identities.candidate_msi.product_code).Count -eq 2) 'Replacement did not publish candidate shortcuts.'
        Assert-LifecycleCondition ($candidateTree['bin/TsunamiSimUI.exe'] -ne $baselineTree['bin/TsunamiSimUI.exe']) 'The baseline and candidate executable witnesses are identical.'
        Write-LifecycleJson (Join-Path $root 'candidate-installed-sha256.json') $candidateTree
        Assert-LifecycleData $data '03-candidate'
        Invoke-LifecycleRuntime $installRoot '03-candidate' $root $inputs.runtime_auditor $data -ProjectReopen
        # Remove one exact installed SDK file to require a real repair.
        $repairFile = Assert-LifecyclePath (Join-Path $installRoot 'share/TsunamiSimUI/solver-sdk/README.md') -Existing
        Assert-LifecycleCondition ($candidateTree.ContainsKey('share/TsunamiSimUI/solver-sdk/README.md')) 'Repair witness is not an installed payload file.'
        Remove-Item -LiteralPath $repairFile
        $report.steps += Invoke-LifecycleMsi $inputs.candidate_msi '04-repair' $root -Operation repair
        Assert-LifecycleRegistration $identities.candidate_msi.product_code
        Assert-LifecycleTree $candidateTree (Get-LifecycleTree $installRoot)
        Assert-LifecycleCondition ((Get-LifecycleShortcuts $installRoot $identities.candidate_msi.product_code).Count -eq 2) 'Repair did not preserve candidate shortcuts.'
        Assert-LifecycleData $data '04-repair'
        $report.steps += Invoke-LifecycleMsi $inputs.candidate_msi '05-uninstall' $root -Operation uninstall
        Assert-LifecycleRegistration ''
        if (Test-Path -LiteralPath $installRoot) { Assert-LifecycleCondition ((Get-LifecycleTree $installRoot).Count -eq 0) 'Uninstall left payload files.' }
        Assert-LifecycleCondition ((Get-LifecycleShortcuts $installRoot).Count -eq 0) 'Uninstall left an application shortcut.'
        Assert-LifecycleData $data '05-uninstalled'
        $report.steps += Invoke-LifecycleMsi $inputs.candidate_msi '06-reinstall' $root
        Assert-LifecycleRegistration $identities.candidate_msi.product_code
        Assert-LifecycleTree $candidateTree (Get-LifecycleTree $installRoot)
        Assert-LifecycleCondition ((Get-LifecycleShortcuts $installRoot $identities.candidate_msi.product_code).Count -eq 2) 'Reinstall did not restore the application/uninstall shortcuts.'
        Invoke-LifecycleRuntime $installRoot '06-reinstalled' $root $inputs.runtime_auditor $data -ProjectReopen
        Assert-LifecycleData $data '06-reinstalled'
        $report.passed = $true
        $report.preserved_file_count = $data.tree.Count
        $report.preserved_project_sha256 = Get-LifecycleHash $data.project
        $report.project_fixture_reopen = 'PASS_INSTALLED_CANDIDATE_INSPECTOR'
    } catch {
        $report.error = $_.Exception.Message
        $report.stack = $_.ScriptStackTrace
    } finally {
        if ($null -ne $installer) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($installer) }
        $report.finished_utc = [DateTime]::UtcNow.ToString('o')
        $report.guest_preserved = $true
        Write-LifecycleJson $reportPath $report
    }
    Assert-LifecycleCondition ([bool]$report.passed) "Lifecycle did not pass. Preserve $root and inspect lifecycle-evidence.json."
    Write-Output "WINDOWS_INSTALLER_LIFECYCLE status=PASS version=0.1.0 same_version_replacement=true repair=true transaction_rollback=true uninstall=true reinstall=true evidence=$reportPath"
}

if ($MyInvocation.InvocationName -ne '.') {
    foreach ($name in @('ContractPath','ExpectedContractSha256','ExpectedNonce','ExpectedComputerName','ExpectedVmId')) {
        Assert-LifecycleCondition ($PSBoundParameters.ContainsKey($name)) "Required invocation parameter is missing: $name"
    }
    Invoke-WindowsInstallerLifecycle $ContractPath $ExpectedContractSha256 $ExpectedNonce $ExpectedComputerName $ExpectedVmId $FixtureDiagnostics.IsPresent
}
