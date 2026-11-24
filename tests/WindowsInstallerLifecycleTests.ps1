[CmdletBinding()]
param([string]$Harness, [string]$ReadOnlyMsiPath, [string]$FixtureToolPath)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($Harness)) { $Harness = Join-Path $PSScriptRoot '../scripts/Test-WindowsInstallerLifecycle.ps1' }
$tokens = $null; $parseErrors = $null
[void][Management.Automation.Language.Parser]::ParseFile([IO.Path]::GetFullPath($Harness), [ref]$tokens, [ref]$parseErrors)
if ($parseErrors.Count -ne 0) { throw ($parseErrors | Out-String) }
# No arguments or credentials are needed in library mode. A main-entry call
# here would fail the test before any guest operation could be admitted.
$gateExistedBefore = Test-Path -LiteralPath 'C:/NskTshInstallerGate'
$nativeTypeBefore = ([Management.Automation.PSTypeName]'NskTshLifecycleNative').Type
. $Harness
if ((Test-Path -LiteralPath 'C:/NskTshInstallerGate') -ne $gateExistedBefore -or
    ([Management.Automation.PSTypeName]'NskTshLifecycleNative').Type -ne $nativeTypeBefore) {
    throw 'Library import performed guest initialization.'
}

$checks = 1
function Assert-GuardFailure {
    param([scriptblock]$Action, [string]$ExpectedMessage)
    $observed = $null
    try { & $Action } catch { $observed = $_.Exception.Message }
    if ($null -eq $observed -or -not $observed.Contains($ExpectedMessage)) {
        throw "Guard did not fail as expected ($ExpectedMessage). Observed: $observed"
    }
    $script:checks += 1
}

function Assert-FixtureTrace {
    param([string]$Path, [string]$Mode)
    $info=Get-Item -LiteralPath $Path
    Assert-LifecycleCondition ($info.Length -gt 0 -and $info.Length -le 65536) 'Fixture trace exceeded its total bound.'
    $lines=@(Get-Content -LiteralPath $Path)
    Assert-LifecycleCondition ($lines.Count -gt 0 -and $lines.Count -le 128) 'Fixture trace event count differs.'
    $lastElapsed=-1L;$sequence=0;$teardownPassed=$false
    foreach($line in $lines){
        Assert-LifecycleCondition ([Text.Encoding]::UTF8.GetByteCount($line)+1 -le 4096) 'Fixture trace event exceeds its byte bound.'
        $entry=$line|ConvertFrom-Json
        Assert-LifecycleCondition ($entry.format -ceq 'nsktsh-installer-fixture-diagnostics' -and $entry.schema_version -eq 1 -and $entry.mode -ceq $Mode -and $entry.sequence -eq $sequence -and [long]$entry.elapsed_ms -ge $lastElapsed) 'Fixture trace monotonic sequence/mode differs.'
        $pending=[Collections.Generic.Queue[object]]::new();$pending.Enqueue($entry)
        while($pending.Count -gt 0){foreach($property in $pending.Dequeue().PSObject.Properties){
            if($property.Value -is [pscustomobject]){$pending.Enqueue($property.Value)}
            elseif($property.Value -is [string]){Assert-LifecycleCondition ($property.Value -cmatch '^[A-Za-z0-9_.-]{0,128}$') 'Fixture trace leaked a path or arbitrary diagnostic text.'}
        }}
        if($entry.phase -ceq 'application_teardown' -and $entry.event -ceq 'pass'){$teardownPassed=$true}
        $lastElapsed=[long]$entry.elapsed_ms;$sequence++
    }
    $last=$lines[-1]|ConvertFrom-Json
    Assert-LifecycleCondition ($teardownPassed -and $last.phase -ceq 'process_body' -and $last.event -ceq 'pass') 'Fixture PASS trace precedes actual application teardown.'
}

foreach ($path in @('W:/forbidden-output','w:\forbidden-output','\\server\share\file','relative/file')) {
    Assert-GuardFailure { Assert-LifecyclePath $path } 'explicit local paths'
}
foreach ($path in @('C:/never-created/secrets/file','C:/never-created/.env/file',
        'C:/never-created/identity.pem','C:/never-created/key.pfx','C:/never-created/archive.key',
        'C:/never-created/file:alternate','C:/never-created/name.')) {
    Assert-GuardFailure { Assert-LifecyclePath $path } 'Secret, device or ambiguous'
}
foreach ($relative in @('../escape','a/../../escape','C:/escape','/escape','a\escape','')) {
    Assert-GuardFailure { Resolve-LifecycleRelativePath $relative 'C:/never-created' } $(if ($relative.Length -eq 0) { 'empty relative' } else { 'escaped its root' })
}

$baseline = [pscustomobject]@{
    version = '0.1.0'; name = 'NskTSH-TsunamiSimUI'; allusers = '1'; template = 'x64;1033'; language = '1033'
    product_code = '11111111-1111-4111-8111-111111111111'; package_code = '22222222-2222-4222-8222-222222222222'
    upgrade_code = 'DDF9FBB6-7C39-4FCF-B6D4-FD13CF2184C6'
}
$candidate = [pscustomobject]@{
    version = '0.1.0'; name = 'NskTSH-TsunamiSimUI'; allusers = '1'; template = 'x64;1033'; language = '1033'
    product_code = '33333333-3333-4333-8333-333333333333'; package_code = '44444444-4444-4444-8444-444444444444'
    upgrade_code = 'DDF9FBB6-7C39-4FCF-B6D4-FD13CF2184C6'
}
Assert-LifecycleIdentityPair $baseline $candidate
$checks += 1
foreach ($property in @('product_code','package_code')) {
    $copy = $candidate.PSObject.Copy()
    $copy.$property = $baseline.$property
    Assert-GuardFailure { Assert-LifecycleIdentityPair $baseline $copy } 'distinct ProductCode/PackageCode'
}
foreach ($mutation in @(@('version','0.1.1'), @('template','Intel;1033'), @('allusers','2'),
        @('upgrade_code','55555555-5555-4555-8555-555555555555'), @('language','1049'))) {
    $copy = $candidate.PSObject.Copy(); $copy.($mutation[0]) = $mutation[1]
    Assert-GuardFailure { Assert-LifecycleIdentityPair $baseline $copy } 'installer_lifecycle_failed'
}

$unexpectedName = 'NO-' + [guid]::NewGuid().ToString('N').Substring(0, 11)
Assert-GuardFailure {
    Assert-LifecycleGuest ([pscustomobject]@{ expected_computer_name = $unexpectedName }) $unexpectedName `
        ([guid]'11111111-1111-4111-8111-111111111111') ('n' * 32)
} 'Computer name differs'

$tree = @{ 'bin/program.exe' = 'a'; 'notes.txt' = 'b' }
Assert-LifecycleTree $tree @{ 'bin/program.exe' = 'a'; 'notes.txt' = 'b' }
$checks += 1
Assert-GuardFailure { Assert-LifecycleTree $tree @{ 'bin/program.exe' = 'a' } } 'file count changed'
Assert-GuardFailure { Assert-LifecycleTree $tree @{ 'bin/program.exe' = 'changed'; 'notes.txt' = 'b' } } 'payload differs'

$fakeInstallRoot = 'C:\never-created\TsunamiSimUI'
$applicationTarget = Join-Path $fakeInstallRoot 'bin/TsunamiSimUI.exe'
$uninstallTarget = Join-Path $env:SystemRoot 'System32/msiexec.exe'
$uninstallArguments = '/x {' + $candidate.product_code + '}'
Assert-LifecycleCondition ((Get-LifecycleShortcutKind $applicationTarget '' $fakeInstallRoot $candidate.product_code) -eq 'application') 'Application shortcut classification differs.'
Assert-LifecycleCondition ((Get-LifecycleShortcutKind $uninstallTarget $uninstallArguments $fakeInstallRoot $candidate.product_code) -eq 'uninstall') 'Uninstall shortcut classification differs.'
$checks += 2
Assert-GuardFailure { Get-LifecycleShortcutKind $uninstallTarget $uninstallArguments $fakeInstallRoot $baseline.product_code } 'another product'
Assert-GuardFailure { Get-LifecycleShortcutKind $applicationTarget '--unexpected' $fakeInstallRoot $candidate.product_code } 'Unexpected application shortcut arguments'
Assert-GuardFailure { Get-LifecycleShortcutKind $uninstallTarget '/i C:\untrusted.msi' $fakeInstallRoot $candidate.product_code } 'Unexpected Start Menu'

if (-not [string]::IsNullOrWhiteSpace($ReadOnlyMsiPath)) {
    $installer = New-Object -ComObject WindowsInstaller.Installer
    $database = $null
    try {
        $database = Open-LifecycleMsi $installer (Assert-LifecyclePath ([IO.Path]::GetFullPath($ReadOnlyMsiPath)) -Existing) 0
        $identity = Get-LifecycleIdentityFromDatabase $database
        Assert-LifecycleMsiPolicy $database
        Assert-LifecycleCondition ($identity.version -eq '0.1.0' -and $identity.upgrade_code -eq $script:LifecycleUpgradeCode) 'Read-only MSI metadata differs.'
        $checks += 1
    } finally {
        if ($null -ne $database) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($database) }
        [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($installer)
    }
}

$testWorkspace = Join-Path (Get-Location).Path ('installer-process-guards-' + [guid]::NewGuid().ToString('N'))
Assert-LifecyclePath $testWorkspace | Out-Null
[void][IO.Directory]::CreateDirectory($testWorkspace)
$fixtureDataRoot=Join-Path $testWorkspace 'fixture-data';$fixtureTraceNames=@('fixture-trace-create','fixture-trace-verify','fixture-trace-occupied','fixture-trace-inside','fixture-trace-relative','fixture-trace-linked')
$fixtureRuntimeChecks='NOT_EXECUTED_TOOL_NOT_SUPPLIED'
$deadlineOwned=[Collections.Generic.List[object]]::new()
try {
    $powershell = Join-Path $env:SystemRoot 'System32/WindowsPowerShell/v1.0/powershell.exe'
    foreach ($expected in @(0,7)) {
        $result = Invoke-LifecycleProcess $powershell "-NoProfile -Command exit $expected" ('exit-' + $expected) $testWorkspace 15000
        Assert-LifecycleCondition ($result.exit_code -eq $expected) 'Pinned process handle lost the actual exit code.'
        $start = Read-LifecycleJson (Join-Path $testWorkspace ('exit-' + $expected + '-process.json'))
        $end = Read-LifecycleJson (Join-Path $testWorkspace ('exit-' + $expected + '-process-end.json'))
        Assert-LifecycleCondition ($start.schema_version -eq 2 -and $start.native_handle_pinned -and $start.creation_filetime -cmatch '^[0-9]{16,20}$' -and
            $start.image_path -ieq $powershell -and $start.image_sha256 -ceq (Get-LifecycleHash $powershell)) 'Native start identity/image receipt differs.'
        Assert-LifecycleCondition ($end.state -ceq 'EXITED' -and $end.wait_completed -and $end.native_exited_at_observation -and
            $end.deadline_met -and $end.deadline_origin -ceq 'MONOTONIC_BEFORE_START' -and $end.native_lifetime_within_budget -and
            [long]$end.native_lifetime_100ns -ge 0 -and [long]$end.native_lifetime_100ns -le 150000000 -and
            $end.setup_elapsed_ms -ge 0 -and $end.wait_budget_ms -le 15000 -and $end.total_elapsed_ms -le 15000 -and
            $end.id -eq $start.id -and $end.creation_filetime -ceq $start.creation_filetime -and $end.exit_code -eq $expected -and
            [long]$end.exit_filetime -ge [long]$start.creation_filetime -and $end.output.stdout.pipe_complete -and $end.output.stderr.pipe_complete) 'Native completion receipt did not prove actual signaled exit.'
        $checks += 3
    }
    $previousModules = $env:PSModulePath
    try {
        $env:PSModulePath = Join-Path $testWorkspace 'absent-parent-modules'
        $moduleResult = Invoke-LifecycleProcess $powershell '-NoProfile -Command "(Get-Command Get-FileHash -ErrorAction Stop).Name"' 'windows-powershell-modules' $testWorkspace 15000
        Assert-LifecycleCondition ($moduleResult.exit_code -eq 0 -and $moduleResult.stdout.Trim() -ceq 'Get-FileHash') 'Windows PowerShell inherited an incompatible parent module path.'
        $checks += 1
    } finally { $env:PSModulePath = $previousModules }

    # Delay only the test override of start-receipt publication. Real children
    # still consume one fixed native/monotonic budget; no production test hook.
    $nativeReceiptWriter=(Get-Item -LiteralPath Function:\Write-LifecycleProcessJson).ScriptBlock
    try {
        function Write-LifecycleProcessJson {
            param([string]$Path,$Value)
            if($Path.EndsWith('setup-stall-live-process.json',[StringComparison]::OrdinalIgnoreCase)){[Threading.Thread]::Sleep(1250)}
            if($Path.EndsWith('setup-stall-late-process.json',[StringComparison]::OrdinalIgnoreCase)){[Threading.Thread]::Sleep(2500)}
            & $nativeReceiptWriter $Path $Value
        }
        $stallBody="[Console]::Out.WriteLine('deadline-started');[Console]::Out.Flush();[Threading.Thread]::Sleep(3000);[Console]::Out.WriteLine('deadline-done');exit 0"
        $stallEncoded=[Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($stallBody))
        Assert-GuardFailure {Invoke-LifecycleProcess $powershell ('-NoProfile -EncodedCommand '+$stallEncoded) 'setup-stall-live' $testWorkspace 750} 'exceeded its timeout'
        $stallStart=Read-LifecycleJson (Join-Path $testWorkspace 'setup-stall-live-process.json')
        $stallReceipt=Read-LifecycleJson (Join-Path $testWorkspace 'setup-stall-live-process-timeout.json')
        $retained=@($script:LifecycleRetainedProcessCaptures|Where-Object{$_.name -ceq 'setup-stall-live'})
        Assert-LifecycleCondition ($retained.Count -eq 1) 'Delayed publication lost its owned process handle.'
        $deadlineOwned.Add($retained[0])
        Assert-LifecycleCondition ($stallReceipt.state -ceq 'TIMED_OUT' -and -not $stallReceipt.deadline_met -and
            $stallReceipt.setup_elapsed_ms -ge 1250 -and $stallReceipt.wait_budget_ms -eq 0 -and $stallReceipt.total_elapsed_ms -ge 1250 -and
            $stallReceipt.timeout_ms -eq 750 -and -not $stallReceipt.wait_completed -and -not $stallReceipt.native_exited_at_observation -and
            -not (Test-Path -LiteralPath (Join-Path $testWorkspace 'setup-stall-live-process-end.json'))) 'Start receipt I/O gave the live child a fresh deadline.'
        $checks += 1
        $stallIdentity=[NskTshLifecycleProcessCapture]::Snapshot($retained[0].process.Handle)
        Assert-LifecycleCondition (-not $stallIdentity.Exited -and $stallIdentity.CreationFileTime.ToString() -ceq $stallStart.creation_filetime -and $stallIdentity.ImagePath -ieq $powershell) 'Deadline failure killed the owned live child or lost its native birth identity.'
        $checks += 1
        Assert-LifecycleCondition ($retained[0].process.WaitForExit(15000)) 'Owned delayed-publication fixture did not exit naturally; preserve it.'
        $stallEnd=[NskTshLifecycleProcessCapture]::Snapshot($retained[0].process.Handle)
        Assert-LifecycleCondition ($stallEnd.Exited -and $stallEnd.ExitCode -eq 0 -and $stallEnd.CreationFileTime.ToString() -ceq $stallStart.creation_filetime) 'Delayed-publication fixture did not prove the same native natural exit.'
        $checks += 1

        $lateBody="[Console]::Out.WriteLine('deadline-started');[Console]::Out.Flush();[Threading.Thread]::Sleep(1200);[Console]::Out.WriteLine('deadline-done');exit 0"
        $lateEncoded=[Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($lateBody))
        Assert-GuardFailure {Invoke-LifecycleProcess $powershell ('-NoProfile -EncodedCommand '+$lateEncoded) 'setup-stall-late' $testWorkspace 750} 'exceeded its timeout'
        $lateStart=Read-LifecycleJson (Join-Path $testWorkspace 'setup-stall-late-process.json')
        $lateReceipt=Read-LifecycleJson (Join-Path $testWorkspace 'setup-stall-late-process-timeout.json')
        Assert-LifecycleCondition ($lateReceipt.state -ceq 'TIMED_OUT' -and -not $lateReceipt.deadline_met -and $lateReceipt.wait_completed -and
            $lateReceipt.native_exited_at_observation -and $lateReceipt.exit_code -eq 0 -and -not $lateReceipt.native_lifetime_within_budget -and
            [long]$lateReceipt.native_lifetime_100ns -gt 7500000 -and $lateReceipt.setup_elapsed_ms -ge 2500 -and $lateReceipt.wait_budget_ms -eq 0 -and
            $lateReceipt.id -eq $lateStart.id -and $lateReceipt.creation_filetime -ceq $lateStart.creation_filetime -and
            -not (Test-Path -LiteralPath (Join-Path $testWorkspace 'setup-stall-late-process-end.json'))) 'Late native exit0 was relabelled as a within-budget completion.'
        $checks += 1
        Assert-LifecycleCondition (([IO.File]::ReadAllText((Join-Path $testWorkspace 'setup-stall-late-stdout.txt'))).Contains('deadline-done') -and
            $lateReceipt.output.stdout.pipe_complete -and $lateReceipt.output.stderr.pipe_complete) 'Late natural exit lost bounded output evidence.'
        $checks += 1
    } finally {Set-Item -LiteralPath Function:\Write-LifecycleProcessJson -Value $nativeReceiptWriter}

    $timeoutBody = "[Console]::Out.WriteLine('partial-out');[Console]::Out.Flush();[Console]::Error.WriteLine('partial-err');[Console]::Error.Flush();Start-Sleep -Milliseconds 6000;exit 0"
    $encodedTimeout = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($timeoutBody))
    Assert-GuardFailure { Invoke-LifecycleProcess $powershell ('-NoProfile -EncodedCommand ' + $encodedTimeout) 'partial-timeout' $testWorkspace 1500 } 'exceeded its timeout'
    $timeoutStart = Read-LifecycleJson (Join-Path $testWorkspace 'partial-timeout-process.json')
    $timeoutRecord = Read-LifecycleJson (Join-Path $testWorkspace 'partial-timeout-process-timeout.json')
    Assert-LifecycleCondition ($timeoutRecord.state -ceq 'TIMED_OUT' -and -not $timeoutRecord.wait_completed -and -not $timeoutRecord.native_exited_at_observation -and
        $null -eq $timeoutRecord.exit_code -and $timeoutRecord.id -eq $timeoutStart.id -and $timeoutRecord.creation_filetime -ceq $timeoutStart.creation_filetime -and
        -not (Test-Path -LiteralPath (Join-Path $testWorkspace 'partial-timeout-process-end.json'))) 'Timeout was relabelled as completed or lost its native identity.'
    Assert-LifecycleCondition (([IO.File]::ReadAllText((Join-Path $testWorkspace 'partial-timeout-stdout.txt'))).Contains('partial-out') -and
        ([IO.File]::ReadAllText((Join-Path $testWorkspace 'partial-timeout-stderr.txt'))).Contains('partial-err') -and
        $timeoutRecord.output.stdout.sha256 -ceq (Get-LifecycleHash (Join-Path $testWorkspace 'partial-timeout-stdout.txt')) -and
        $timeoutRecord.output.stderr.sha256 -ceq (Get-LifecycleHash (Join-Path $testWorkspace 'partial-timeout-stderr.txt'))) 'Bounded partial output was lost when the process timed out.'
    $timedOutProcess = [Diagnostics.Process]::GetProcessById([int]$timeoutStart.id)
    try {
        $identity = [NskTshLifecycleProcessCapture]::Snapshot($timedOutProcess.Handle)
        Assert-LifecycleCondition (-not $identity.Exited -and $identity.CreationFileTime.ToString() -ceq $timeoutStart.creation_filetime -and $identity.ImagePath -ieq $powershell) 'Timeout cleanup terminated the owned child or inspected a reused PID.'
        # Let this exact owned fixture end naturally. Never terminate it.
        Assert-LifecycleCondition ($timedOutProcess.WaitForExit(15000)) 'Owned timeout fixture did not finish naturally; preserve it.'
    } finally { $timedOutProcess.Dispose() }
    $checks += 4

    $largeBody = "[Console]::Out.Write(('x' * 20000));[Console]::Error.Write(('y' * 12000));exit 0"
    $largeEncoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($largeBody))
    Assert-GuardFailure { Invoke-LifecycleProcess $powershell ('-NoProfile -EncodedCommand ' + $largeEncoded) 'bounded-output' $testWorkspace 15000 -MaximumOutputBytes 4096 } 'output exceeded its bound'
    $bounded = Read-LifecycleJson (Join-Path $testWorkspace 'bounded-output-process-end.json')
    Assert-LifecycleCondition ($bounded.state -ceq 'EXITED' -and $bounded.exit_code -eq 0 -and $bounded.output.stdout.truncated -and $bounded.output.stderr.truncated -and
        (Get-Item -LiteralPath (Join-Path $testWorkspace 'bounded-output-stdout.txt')).Length -eq 4096 -and
        (Get-Item -LiteralPath (Join-Path $testWorkspace 'bounded-output-stderr.txt')).Length -eq 4096) 'Output byte limit did not preserve bounded evidence and actual native exit.'
    $checks += 1
    Assert-GuardFailure { Invoke-LifecycleProcess $powershell '-NoProfile -Command exit 0' '../escaped' $testWorkspace } 'Unsafe process receipt name'
    $occupied = Join-Path $testWorkspace 'occupied-process.json'; [IO.File]::WriteAllText($occupied, 'retain prior evidence')
    Assert-GuardFailure { Invoke-LifecycleProcess $powershell '-NoProfile -Command exit 0' 'occupied' $testWorkspace } 'Existing process evidence'
    Assert-LifecycleCondition (([IO.File]::ReadAllText($occupied)) -ceq 'retain prior evidence') 'Occupied process evidence was overwritten.'
    $checks += 1

    # Capture the actual MSI wrapper's command line; no installer is started.
    # A line-flushed verbose log made slow media dominate the transaction timer.
    $nativeProcessFunction = (Get-Item -LiteralPath Function:\Invoke-LifecycleProcess).ScriptBlock
    try {
        function Invoke-LifecycleProcess {
            param([string]$Executable, [string]$Arguments, [string]$Name, [string]$Root)
            $script:capturedMsiFlags = $Arguments
            $script:capturedMsiExecutable = $Executable
            [IO.File]::WriteAllText((Join-Path $Root ($Name + '.msi.log')), 'Complete synthetic MSI log; no installer process was launched.')
            return [pscustomobject]@{exit_code=0}
        }
        $wrapperDirectory = Join-Path $testWorkspace 'native wrapper inputs'
        [void][IO.Directory]::CreateDirectory($wrapperDirectory)
        $wrapperMsi = Join-Path $wrapperDirectory 'never-executed.msi'
        $wrapperTransform = Join-Path $wrapperDirectory 'never-executed.mst'
        [IO.File]::WriteAllText($wrapperMsi, 'Synthetic path fixture; not an MSI package.')
        [IO.File]::WriteAllText($wrapperTransform, 'Synthetic path fixture; not an MSI transform.')
        foreach ($operation in @('install','repair','uninstall')) {
            $record = Invoke-LifecycleMsi $wrapperMsi.Replace('\','/') ('msi-buffered-log-control-' + $operation) $testWorkspace.Replace('\','/') -Operation $operation -Transform $wrapperTransform.Replace('\','/')
            Assert-LifecycleCondition ($script:capturedMsiExecutable -ieq (Join-Path $env:SystemRoot 'System32/msiexec.exe') -and
                $script:capturedMsiFlags -cmatch '(?:^|\s)/L\*V\s' -and
                $script:capturedMsiFlags -cnotmatch '(?:^|\s)/L\*V!' -and
                $script:capturedMsiFlags.Contains('/qn /norestart REBOOT=ReallySuppress')) 'MSI command lost complete buffered verbose logging, quiet mode, or reboot suppression.'
            Assert-LifecycleCondition ($record.exit_code -eq 0 -and $record.log_sha256 -ceq (Get-LifecycleHash $record.log)) 'Completed MSI log was not closed/flushed and bound by checksum.'
            $nativeFlag = @{install='/i';repair='/fvamus';uninstall='/x'}[$operation]
            Assert-LifecycleCondition ($script:capturedMsiFlags.StartsWith($nativeFlag + ' "' + $wrapperMsi + '" ') -and
                $script:capturedMsiFlags.Contains(' TRANSFORMS="' + $wrapperTransform + '"') -and
                $script:capturedMsiFlags.Contains('/L*V "' + $record.log + '"') -and
                -not $record.log.Contains('/')) 'MSI wrapper did not normalize admitted package, transform and log paths for the native command.'
            $checks += 3
        }
    } finally {
        Set-Item -LiteralPath Function:\Invoke-LifecycleProcess -Value $nativeProcessFunction
        foreach ($operation in @('install','repair','uninstall')) {
            $logControl = Assert-LifecyclePath (Join-Path $testWorkspace ('msi-buffered-log-control-' + $operation + '.msi.log'))
            if (Test-Path -LiteralPath $logControl) { Remove-Item -LiteralPath $logControl }
        }
    }

    $baselineAuditor = Join-Path $testWorkspace 'bin/tools/Verify-AppLocalRuntime.ps1'
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $baselineAuditor))
    [IO.File]::WriteAllText($baselineAuditor, '# Verified old package policy fixture; never executed.',
        [Text.UTF8Encoding]::new($false))
    $baselineAuditorRelative = 'bin/tools/Verify-AppLocalRuntime.ps1'
    $verifiedBaseline = @{ $baselineAuditorRelative = Get-LifecycleHash $baselineAuditor }
    Assert-LifecycleCondition ((Get-LifecycleBaselineAuditor $testWorkspace $verifiedBaseline) -ceq $baselineAuditor) 'The bound baseline auditor was not selected.'
    $checks += 1
    Assert-GuardFailure { Get-LifecycleBaselineAuditor $testWorkspace @{} } 'not bound by the verified installed payload'
    Assert-GuardFailure { Get-LifecycleBaselineAuditor $testWorkspace @{ $baselineAuditorRelative = 'unknown' } } 'not bound by the verified installed payload'
    [IO.File]::WriteAllText($baselineAuditor, '# Changed after payload admission.',
        [Text.UTF8Encoding]::new($false))
    Assert-GuardFailure { Get-LifecycleBaselineAuditor $testWorkspace $verifiedBaseline } 'SHA-256 differs from the verified installed payload'
    [IO.File]::Delete($baselineAuditor)
    Assert-GuardFailure { Get-LifecycleBaselineAuditor $testWorkspace $verifiedBaseline } 'missing from the installed payload'

    if(-not [string]::IsNullOrWhiteSpace($FixtureToolPath)){
        $tool=Assert-LifecyclePath $FixtureToolPath -Existing
        $createTrace=Join-Path $testWorkspace 'create-diagnostics.json';$verifyTrace=Join-Path $testWorkspace 'verify-diagnostics.json'
        $created=Invoke-LifecycleProcess $tool ("--create `"$fixtureDataRoot`" --diagnostics `"$createTrace`"") 'fixture-trace-create' $testWorkspace 60000
        Assert-LifecycleCondition ($created.exit_code -eq 0 -and $created.stdout.Contains('INSTALLER_LIFECYCLE_FIXTURE status=PASS mode=create')) 'Rebuilt fixture create/trace did not pass.'
        Assert-FixtureTrace $createTrace 'create'
        $manifest=Read-LifecycleJson (Join-Path $fixtureDataRoot 'fixture-manifest.json')
        $before=Get-LifecycleTree $fixtureDataRoot
        Assert-LifecycleCondition (@($manifest.files).Count -eq 11 -and $before.Count -eq 12 -and -not $before.ContainsKey('create-diagnostics.json')) 'Fixture diagnostics changed its twelve-file userdata contract.'
        $verified=Invoke-LifecycleProcess $tool ("--verify `"$fixtureDataRoot`" --diagnostics `"$verifyTrace`"") 'fixture-trace-verify' $testWorkspace 60000
        Assert-LifecycleCondition ($verified.exit_code -eq 0 -and $verified.stdout.Contains('INSTALLER_LIFECYCLE_FIXTURE status=PASS mode=verify')) 'Rebuilt fixture verify/trace did not pass.'
        Assert-FixtureTrace $verifyTrace 'verify';Assert-LifecycleTree $before (Get-LifecycleTree $fixtureDataRoot)
        $oldTraceHash=Get-LifecycleHash $createTrace
        $occupiedResult=Invoke-LifecycleProcess $tool ("--verify `"$fixtureDataRoot`" --diagnostics `"$createTrace`"") 'fixture-trace-occupied' $testWorkspace 60000
        Assert-LifecycleCondition ($occupiedResult.exit_code -eq 2 -and (Get-LifecycleHash $createTrace) -ceq $oldTraceHash) 'Fixture diagnostics overwrote an occupied output.'
        $insidePath=Join-Path $fixtureDataRoot 'inside-diagnostics.json'
        $inside=Invoke-LifecycleProcess $tool ("--verify `"$fixtureDataRoot`" --diagnostics `"$insidePath`"") 'fixture-trace-inside' $testWorkspace 60000
        Assert-LifecycleCondition ($inside.exit_code -eq 2 -and -not (Test-Path -LiteralPath $insidePath)) 'Fixture diagnostics entered userdata.'
        $relative=Invoke-LifecycleProcess $tool ("--verify `"$fixtureDataRoot`" --diagnostics relative-diagnostics.json") 'fixture-trace-relative' $testWorkspace 60000
        Assert-LifecycleCondition ($relative.exit_code -eq 64 -and -not (Test-Path -LiteralPath (Join-Path $testWorkspace 'relative-diagnostics.json'))) 'Fixture diagnostics accepted a relative output.'
        $sink=Join-Path $testWorkspace 'trace-sink';[void][IO.Directory]::CreateDirectory($sink)
        $link=Join-Path $testWorkspace 'trace-link';[void](New-Item -ItemType Junction -Path $link -Value $sink)
        try{
            $linked=Invoke-LifecycleProcess $tool ("--verify `"$fixtureDataRoot`" --diagnostics `"$(Join-Path $link 'linked.json')`"") 'fixture-trace-linked' $testWorkspace 60000
            Assert-LifecycleCondition ($linked.exit_code -eq 2 -and -not (Test-Path -LiteralPath (Join-Path $sink 'linked.json'))) 'Fixture diagnostics followed a linked ancestor.'
        }finally{[IO.Directory]::Delete($link,$false);[IO.Directory]::Delete($sink,$false)}
        Assert-LifecycleTree $before (Get-LifecycleTree $fixtureDataRoot)
        $fixtureRuntimeChecks='PASS_REBUILT_NATIVE_TOOL';$checks += 9
    }
} finally {
    foreach($owned in $deadlineOwned){
        # These are retained native handles created by this exact test. Never
        # inspect a PID by name, kill it, or remove its evidence while alive.
        Assert-LifecycleCondition ($owned.process.WaitForExit(15000)) 'Owned deadline control remains alive; preserve its files.'
    }
    # Delete only known files/directories from this newly created test directory.
    foreach ($name in @(@('exit-0', 'exit-7', 'windows-powershell-modules', 'setup-stall-live', 'setup-stall-late', 'partial-timeout', 'bounded-output', 'occupied')+$fixtureTraceNames)) {
        foreach ($suffix in @('-process.json','-process-end.json','-process-timeout.json','-process-observation.json','-stdout.txt','-stderr.txt')) {
            $path = Assert-LifecyclePath (Join-Path $testWorkspace ($name + $suffix))
            if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path }
        }
    }
    foreach($name in @('create-diagnostics.json','verify-diagnostics.json')){$path=Assert-LifecyclePath (Join-Path $testWorkspace $name);if(Test-Path -LiteralPath $path){Remove-Item -LiteralPath $path}}
    if(Test-Path -LiteralPath $fixtureDataRoot){
        # Exact tiny fixture-owned files only; unexpected contents stay preserved.
        foreach($relative in @('fixture-manifest.json','documents/external.tsunamiproj','documents/portable.tsunamiproj','documents/input/grid.asc','documents/results/run_manifest.json','documents/results/results/index.v1','documents/results/results/eta.txt','solver-jobs/installer-lifecycle-history/inputs.tsunamiproj','solver-jobs/installer-lifecycle-history/state.json','solver-jobs/installer-lifecycle-history/request.json','solver-jobs/installer-lifecycle-history/outcome.json','solver-jobs/installer-lifecycle-history/run.log')){$path=Assert-LifecyclePath (Join-Path $fixtureDataRoot $relative);if(Test-Path -LiteralPath $path){Remove-Item -LiteralPath $path}}
        foreach($relative in @('documents/results/results','solver-jobs/installer-lifecycle-history','documents/results','documents/input','solver-jobs','documents')){$path=Assert-LifecyclePath (Join-Path $fixtureDataRoot $relative);if(Test-Path -LiteralPath $path){[IO.Directory]::Delete($path,$false)}}
        [IO.Directory]::Delete($fixtureDataRoot,$false)
    }
    $baselineAuditorPath = Assert-LifecyclePath (Join-Path $testWorkspace 'bin/tools/Verify-AppLocalRuntime.ps1')
    if (Test-Path -LiteralPath $baselineAuditorPath) { Remove-Item -LiteralPath $baselineAuditorPath }
    foreach ($leaf in @('never-executed.msi','never-executed.mst')) {
        $path = Assert-LifecyclePath (Join-Path $testWorkspace ('native wrapper inputs/' + $leaf))
        if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path }
    }
    foreach ($relative in @('native wrapper inputs', 'bin/tools', 'bin')) {
        $directory = Assert-LifecyclePath (Join-Path $testWorkspace $relative)
        if (Test-Path -LiteralPath $directory -PathType Container) {
            [IO.Directory]::Delete($directory, $false)
        }
    }
    Assert-LifecycleCondition (@(Get-ChildItem -LiteralPath $testWorkspace -Force).Count -eq 0) 'Unexpected files in the owned process fixture were preserved.'
    [IO.Directory]::Delete($testWorkspace, $false)
}

Write-Output "WINDOWS_INSTALLER_LIFECYCLE_GUARDS status=PASS checks=$checks host_installer_processes_started=0 fixture_trace_runtime=$fixtureRuntimeChecks"
