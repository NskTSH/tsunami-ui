[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$RootDirectory,

    [ValidateSet('Generic', 'UiBuildTree', 'PortableBin')]
    [string]$Profile = 'Generic',

    [string]$EvidencePath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Fail-Audit {
    param([Parameter(Mandatory = $true)][string]$Message)
    throw "app_local_runtime_audit_failed: $Message"
}

function Read-AsciiZ {
    param(
        [Parameter(Mandatory = $true)][IO.BinaryReader]$Reader,
        [Parameter(Mandatory = $true)][Int64]$Offset,
        [int]$MaximumBytes = 512
    )
    if ($Offset -lt 0 -or $Offset -ge $Reader.BaseStream.Length) {
        Fail-Audit "PE string offset $Offset is outside the file"
    }
    $Reader.BaseStream.Position = $Offset
    $bytes = [Collections.Generic.List[byte]]::new()
    for ($index = 0; $index -lt $MaximumBytes; $index++) {
        if ($Reader.BaseStream.Position -ge $Reader.BaseStream.Length) {
            Fail-Audit 'unterminated PE import name'
        }
        $value = $Reader.ReadByte()
        if ($value -eq 0) {
            return [Text.Encoding]::ASCII.GetString($bytes.ToArray())
        }
        if ($value -lt 0x20 -or $value -gt 0x7e) {
            Fail-Audit 'PE import name contains non-printable bytes'
        }
        $bytes.Add($value)
    }
    Fail-Audit "PE import name exceeds $MaximumBytes bytes"
}

function Open-PeStream {
    param([Parameter(Mandatory = $true)][string]$Path)

    # In a parallel build another target may still be linking this file: wait
    # for the linker to release it (bounded), never read it half-written.
    for ($attempt = 1; ; ++$attempt) {
        try {
            return [IO.File]::Open(
                $Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
        } catch {
            $inUse = $_.Exception -is [IO.IOException] -or
                $_.Exception.InnerException -is [IO.IOException]
            $missing = $_.Exception -is [IO.FileNotFoundException] -or
                $_.Exception.InnerException -is [IO.FileNotFoundException]
            if (-not $inUse -or $missing -or $attempt -ge 60) { throw }
            Start-Sleep -Milliseconds 500
        }
    }
}

function Get-PeMetadata {
    param([Parameter(Mandatory = $true)][string]$Path)

    $stream = Open-PeStream -Path $Path
    $reader = [IO.BinaryReader]::new($stream)
    try {
        if ($stream.Length -lt 0x100 -or $reader.ReadUInt16() -ne 0x5a4d) {
            Fail-Audit "'$Path' is not a valid PE file"
        }
        $stream.Position = 0x3c
        $peOffset = [Int64]$reader.ReadUInt32()
        if ($peOffset -lt 0x40 -or $peOffset + 24 -gt $stream.Length) {
            Fail-Audit "'$Path' has an invalid PE header offset"
        }
        $stream.Position = $peOffset
        if ($reader.ReadUInt32() -ne 0x00004550) {
            Fail-Audit "'$Path' has an invalid PE signature"
        }
        $machine = $reader.ReadUInt16()
        $sectionCount = [int]$reader.ReadUInt16()
        $stream.Position += 12
        $optionalSize = [int]$reader.ReadUInt16()
        [void]$reader.ReadUInt16()
        $optionalOffset = $stream.Position
        if ($sectionCount -le 0 -or $sectionCount -gt 96 -or
            $optionalSize -lt 112 -or
            $optionalOffset + $optionalSize -gt $stream.Length) {
            Fail-Audit "'$Path' has invalid PE section/optional-header bounds"
        }
        $magic = $reader.ReadUInt16()
        if ($magic -eq 0x20b) {
            $dataDirectoryOffset = $optionalOffset + 112
        }
        elseif ($magic -eq 0x10b) {
            $dataDirectoryOffset = $optionalOffset + 96
        }
        else {
            Fail-Audit "'$Path' uses an unsupported PE optional-header magic"
        }
        if ($dataDirectoryOffset + 16 -gt $optionalOffset + $optionalSize) {
            Fail-Audit "'$Path' has no bounded import directory"
        }
        $stream.Position = $dataDirectoryOffset + 8
        $importRva = [UInt32]$reader.ReadUInt32()
        $importSize = [UInt32]$reader.ReadUInt32()

        $sections = [Collections.Generic.List[object]]::new()
        $stream.Position = $optionalOffset + $optionalSize
        for ($index = 0; $index -lt $sectionCount; $index++) {
            if ($stream.Position + 40 -gt $stream.Length) {
                Fail-Audit "'$Path' has a truncated section table"
            }
            $nameBytes = $reader.ReadBytes(8)
            $virtualSize = [UInt32]$reader.ReadUInt32()
            $virtualAddress = [UInt32]$reader.ReadUInt32()
            $rawSize = [UInt32]$reader.ReadUInt32()
            $rawPointer = [UInt32]$reader.ReadUInt32()
            $stream.Position += 16
            $sections.Add([pscustomobject]@{
                name = [Text.Encoding]::ASCII.GetString($nameBytes).Trim([char]0)
                virtual_size = $virtualSize
                virtual_address = $virtualAddress
                raw_size = $rawSize
                raw_pointer = $rawPointer
            })
        }

        function Convert-RvaToOffset {
            param([UInt32]$Rva)
            foreach ($section in $sections) {
                $span = [Math]::Max(
                    [UInt64]$section.virtual_size,
                    [UInt64]$section.raw_size)
                $start = [UInt64]$section.virtual_address
                $candidate = [UInt64]$Rva
                if ($candidate -ge $start -and $candidate -lt $start + $span) {
                    $offset = [UInt64]$section.raw_pointer + ($candidate - $start)
                    if ($offset -ge [UInt64]$stream.Length) {
                        Fail-Audit "'$Path' maps an RVA outside the file"
                    }
                    return [Int64]$offset
                }
            }
            if ([UInt64]$Rva -lt [UInt64]$optionalOffset) {
                return [Int64]$Rva
            }
            Fail-Audit "'$Path' contains an unmapped import RVA 0x$($Rva.ToString('X8'))"
        }

        $imports = [Collections.Generic.HashSet[string]]::new(
            [StringComparer]::OrdinalIgnoreCase)
        if ($importRva -ne 0 -or $importSize -ne 0) {
            if ($importRva -eq 0 -or $importSize -lt 20 -or $importSize -gt 1048576) {
                Fail-Audit "'$Path' has invalid import-directory bounds"
            }
            $descriptorOffset = Convert-RvaToOffset -Rva $importRva
            $maximumDescriptors = [Math]::Min(
                [int]($importSize / 20), 4096)
            $terminated = $false
            for ($index = 0; $index -lt $maximumDescriptors; $index++) {
                $offset = $descriptorOffset + ($index * 20)
                if ($offset + 20 -gt $stream.Length) {
                    Fail-Audit "'$Path' has a truncated import descriptor"
                }
                $stream.Position = $offset
                $originalThunk = $reader.ReadUInt32()
                $timestamp = $reader.ReadUInt32()
                $forwarder = $reader.ReadUInt32()
                $nameRva = $reader.ReadUInt32()
                $firstThunk = $reader.ReadUInt32()
                if (($originalThunk -bor $timestamp -bor $forwarder -bor
                     $nameRva -bor $firstThunk) -eq 0) {
                    $terminated = $true
                    break
                }
                if ($nameRva -eq 0) {
                    Fail-Audit "'$Path' has an import descriptor without a name"
                }
                $name = Read-AsciiZ -Reader $reader `
                    -Offset (Convert-RvaToOffset -Rva $nameRva)
                if ($name -notmatch '^[A-Za-z0-9_.+-]+\.dll$') {
                    Fail-Audit "'$Path' has an unsafe import name '$name'"
                }
                [void]$imports.Add($name)
            }
            if (-not $terminated) {
                Fail-Audit "'$Path' has no terminated import descriptor table"
            }
        }
        return [pscustomobject]@{
            machine = $machine
            imports = @($imports | Sort-Object)
        }
    }
    finally {
        $reader.Dispose()
        $stream.Dispose()
    }
}

function Test-SystemImport {
    param([Parameter(Mandatory = $true)][string]$Name)
    if ($Name -match '^(api-ms-win-|ext-ms-win-)') {
        return $true
    }
    $systemRoot = [Environment]::GetFolderPath(
        [Environment+SpecialFolder]::Windows)
    if ([string]::IsNullOrWhiteSpace($systemRoot)) {
        return $false
    }
    return Test-Path -LiteralPath (Join-Path $systemRoot "System32\$Name") `
        -PathType Leaf
}

$root = [IO.Path]::GetFullPath((Resolve-Path -LiteralPath $RootDirectory).Path)
if (-not (Test-Path -LiteralPath $root -PathType Container)) {
    Fail-Audit "runtime root is not a directory: '$root'"
}
$rootWithSeparator = $root.TrimEnd(
    [IO.Path]::DirectorySeparatorChar,
    [IO.Path]::AltDirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar
$scanRoot = $root
$pluginRoot = $root
if ($Profile -eq 'PortableBin') {
    $scanRoot = [IO.Path]::GetFullPath((Split-Path -Parent $root))
    $pluginRoot = Join-Path $scanRoot 'plugins'
}
$scanRootWithSeparator = $scanRoot.TrimEnd(
    [IO.Path]::DirectorySeparatorChar,
    [IO.Path]::AltDirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar

$required = [Collections.Generic.List[string]]::new()
if ($Profile -in @('UiBuildTree', 'PortableBin')) {
    foreach ($relative in @(
        'TsunamiSimUI.exe',
        'NskTshSolverHost.exe',
        'Qt6Core.dll',
        'Qt6Gui.dll',
        'Qt6Network.dll',
        'Qt6Widgets.dll',
        'D3Dcompiler_47.dll',
        'opengl32sw.dll',
        'dxcompiler.dll',
        'dxil.dll',
        'concrt140.dll',
        'msvcp140.dll',
        'msvcp140_1.dll',
        'msvcp140_2.dll',
        'msvcp140_atomic_wait.dll',
        'msvcp140_codecvt_ids.dll',
        'vccorlib140.dll',
        'vcruntime140.dll',
        'vcruntime140_1.dll',
        'vcruntime140_threads.dll',
        'vcomp140.dll')) {
        $required.Add($relative)
    }
}
if ($Profile -eq 'PortableBin') {
    $legacyTools = @('tools/tsunami-config.exe', 'tools/tsunami-run.exe',
        'simulator/MacCormackProduction.exe')
    $required.Add('tsunami-ui-package-inspect.exe')
    if (Test-Path -LiteralPath (Join-Path $root 'simulator/tsunami-cpu.exe') -PathType Leaf) {
        foreach ($relative in $legacyTools) {
            if (Test-Path -LiteralPath (Join-Path $root $relative)) {
                Fail-Audit 'mixed consolidated and legacy toolchain layout'
            }
        }
        $toolFiles = @('simulator/tsunami-cpu.exe')
    } elseif (@($legacyTools | Where-Object {
        Test-Path -LiteralPath (Join-Path $root $_)
    }).Count -gt 0) {
        $toolFiles = $legacyTools
    } else {
        $toolFiles = @()
    }
    foreach ($relative in $toolFiles) {
        $required.Add($relative)
    }
}
foreach ($relative in $required) {
    $candidate = Join-Path $root $relative.Replace(
        '/', [IO.Path]::DirectorySeparatorChar)
    if (-not (Test-Path -LiteralPath $candidate -PathType Leaf)) {
        Fail-Audit "required app-local runtime file is missing: '$relative'"
    }
}
$platformPlugin = Join-Path $pluginRoot 'platforms\qwindows.dll'
if ($Profile -in @('UiBuildTree', 'PortableBin') -and
    -not (Test-Path -LiteralPath $platformPlugin -PathType Leaf)) {
    Fail-Audit "required Qt platform plugin is missing: '$platformPlugin'"
}

$peSearchRoots = [Collections.Generic.List[string]]::new()
$peSearchRoots.Add($root)
if ($Profile -eq 'PortableBin') {
    if (-not (Test-Path -LiteralPath $pluginRoot -PathType Container)) {
        Fail-Audit "portable Qt plugin root is missing: '$pluginRoot'"
    }
    $peSearchRoots.Add($pluginRoot)
}
$peFiles = @($peSearchRoots | ForEach-Object {
    Get-ChildItem -LiteralPath $_ -Recurse -File
} | Where-Object {
    $_.Extension -in @('.exe', '.dll')
} | Sort-Object FullName -Unique)
if ($peFiles.Count -eq 0 -or $peFiles.Count -gt 4096) {
    Fail-Audit 'PE file count is outside [1, 4096]'
}
if ($Profile -eq 'PortableBin') {
    $allowedExecutables = [Collections.Generic.HashSet[string]]::new(
        [StringComparer]::OrdinalIgnoreCase)
    foreach ($relative in @('TsunamiSimUI.exe', 'NskTshSolverHost.exe',
            'tsunami-ui-package-inspect.exe') + $toolFiles) {
        [void]$allowedExecutables.Add([IO.Path]::GetFullPath((Join-Path $root $relative)))
    }
    foreach ($file in $peFiles | Where-Object { $_.Extension -ieq '.exe' }) {
        if (-not $allowedExecutables.Contains($file.FullName)) {
            Fail-Audit "unexpected portable executable: '$($file.FullName)'"
        }
    }
}

$records = [Collections.Generic.List[object]]::new()
$unresolved = [Collections.Generic.List[string]]::new()
$importCount = 0
$appLocalCount = 0
$systemCount = 0
foreach ($file in $peFiles) {
    $metadata = Get-PeMetadata -Path $file.FullName
    if ([int]$metadata.machine -ne 0x8664) {
        Fail-Audit "'$($file.FullName)' is not an AMD64 PE file"
    }
    $fullPath = [IO.Path]::GetFullPath($file.FullName)
    if (-not $fullPath.StartsWith(
        $scanRootWithSeparator, [StringComparison]::OrdinalIgnoreCase)) {
        Fail-Audit "PE path escapes audit root: '$fullPath'"
    }
    $relative = $fullPath.Substring($scanRootWithSeparator.Length).Replace('\', '/')
    $toolsPrefix = (Join-Path $root 'tools').TrimEnd(
        [IO.Path]::DirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar
    $simulatorPrefix = (Join-Path $root 'simulator').TrimEnd(
        [IO.Path]::DirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar
    $applicationDirectory = if (
        $fullPath.StartsWith($toolsPrefix, [StringComparison]::OrdinalIgnoreCase) -or
        $fullPath.StartsWith($simulatorPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        $file.DirectoryName
    }
    else {
        $root
    }
    $imports = [Collections.Generic.List[object]]::new()
    foreach ($import in @($metadata.imports)) {
        $importCount++
        $localCandidates = @(
            (Join-Path $file.DirectoryName $import),
            (Join-Path $applicationDirectory $import)
        ) | Select-Object -Unique
        $resolvedLocal = @($localCandidates | Where-Object {
            Test-Path -LiteralPath $_ -PathType Leaf
        })
        if ($resolvedLocal.Count -gt 0) {
            $appLocalCount++
            $resolution = 'app-local'
        }
        elseif (Test-SystemImport -Name $import) {
            $systemCount++
            $resolution = 'system'
        }
        else {
            $resolution = 'unresolved'
            $unresolved.Add("$relative -> $import")
        }
        $imports.Add([ordered]@{ name = $import; resolution = $resolution })
    }
    $records.Add([ordered]@{
        path = $relative
        machine = 'amd64'
        imports = @($imports)
    })
}

if ($unresolved.Count -ne 0) {
    Fail-Audit ("unresolved PE imports: " + ($unresolved -join '; '))
}

$evidence = [ordered]@{
    schema_version = 1
    profile = $Profile
    root = $root
    scan_root = $scanRoot
    pe_files = $peFiles.Count
    imports = $importCount
    app_local_imports = $appLocalCount
    system_imports = $systemCount
    unresolved_imports = 0
    binaries = @($records)
    verified_utc = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
}
if (-not [string]::IsNullOrWhiteSpace($EvidencePath)) {
    $resolvedEvidence = [IO.Path]::GetFullPath($EvidencePath)
    $parent = [IO.Path]::GetDirectoryName($resolvedEvidence)
    if ([string]::IsNullOrWhiteSpace($parent)) {
        Fail-Audit 'evidence path must have a parent directory'
    }
    [void](New-Item -ItemType Directory -Force -Path $parent)
    [IO.File]::WriteAllText(
        $resolvedEvidence,
        ($evidence | ConvertTo-Json -Depth 12) + "`n",
        [Text.UTF8Encoding]::new($false))
}

Write-Output (
    "APP_LOCAL_RUNTIME_AUDIT_SUMMARY status=PASS profile=$Profile " +
    "pe_files=$($peFiles.Count) imports=$importCount " +
    "app_local=$appLocalCount system=$systemCount unresolved=0")
