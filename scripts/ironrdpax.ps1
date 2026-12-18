#!/usr/bin/env pwsh
<#
.SYNOPSIS
Builds ironrdpax.dll (IronRDP ActiveX) and stages it as dependencies/MsRdpEx/<arch>/ironrdpax.dll.

.DESCRIPTION
ironrdpax.dll is built from source from the ironrdp-activex crate of Devolutions/IronRDP. It implements the
MsRdpEx extensions (extended settings, IMsRdpExInstance, session recording) natively, so MsRdpEx loads it
without API hooks. The staged DLLs are packed into the Devolutions.MsRdpEx NuGet package beside MsRdpEx.dll
(runtimes/win-<arch>/native/ironrdpax.dll).

By default, IronRDP is cloned into dependencies/sources/IronRDP and checked out at -GitRef, which pins the
IronRDP commit that implements the MsRdpEx extensions. Use -IronRdpPath
to build an existing checkout as-is, or -IronRdpAxDirectory to stage prebuilt DLLs from a
runtimes/win-<arch>/native/ironrdpax.dll layout. Building requires Rust (rustup), CMake, MSVC and, for
x86/x64, NASM. Cargo builds into <IronRDP>\target; pass a short -CargoTargetDir when that path is too long
for MSVC (MAX_PATH).

.EXAMPLE
.\scripts\ironrdpax.ps1 -Arch x64

.EXAMPLE
.\scripts\ironrdpax.ps1 -IronRdpPath ..\IronRDP

.EXAMPLE
.\scripts\ironrdpax.ps1 -IronRdpAxDirectory ..\IronRDP\target\ironrdp-activex
#>
[CmdletBinding(DefaultParameterSetName = 'Clone')]
param(
    [ValidateSet('x86', 'x64', 'arm64')]
    [string[]] $Arch = @('x86', 'x64', 'arm64'),
    [Parameter(ParameterSetName = 'Clone')]
    [string] $GitRepo = 'https://github.com/Devolutions/IronRDP',
    [Parameter(ParameterSetName = 'Clone')]
    [string] $GitRef = 'c65d0d8d624ce5c22d95cd0a8899acff0eef92d2', # Devolutions/IronRDP#2872
    [Parameter(ParameterSetName = 'Checkout', Mandatory = $true)]
    [string] $IronRdpPath,
    [Parameter(ParameterSetName = 'Clone')]
    [Parameter(ParameterSetName = 'Checkout')]
    [string] $CargoTargetDir,
    [Parameter(ParameterSetName = 'Prebuilt', Mandatory = $true)]
    [string] $IronRdpAxDirectory
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$RepoRoot = Split-Path -Parent $PSScriptRoot
$Rids = @{ 'x86' = 'win-x86'; 'x64' = 'win-x64'; 'arm64' = 'win-arm64' }
$RustTargets = @{ 'x86' = 'i686-pc-windows-msvc'; 'x64' = 'x86_64-pc-windows-msvc'; 'arm64' = 'aarch64-pc-windows-msvc' }
$PeMachines = @{ 'x86' = 0x014c; 'x64' = 0x8664; 'arm64' = 0xAA64 }

function Resolve-FullPath([string] $Path) {
    return $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path)
}

function Invoke-Native([string] $Description, [scriptblock] $Command) {
    & $Command
    if ($LASTEXITCODE -ne 0) {
        throw "$Description failed with exit code $LASTEXITCODE"
    }
}

function Assert-PeMachine([string] $Path, [string] $TargetArch) {
    $Bytes = [System.IO.File]::ReadAllBytes($Path)
    if ($Bytes.Length -lt 0x40 -or $Bytes[0] -ne 0x4d -or $Bytes[1] -ne 0x5a) {
        throw "'$Path' is not a PE file."
    }

    $PeOffset = [System.BitConverter]::ToInt32($Bytes, 0x3c)
    if ($PeOffset -lt 0 -or $Bytes.Length -lt ($PeOffset + 6) -or $Bytes[$PeOffset] -ne 0x50 -or $Bytes[$PeOffset + 1] -ne 0x45) {
        throw "'$Path' has an invalid PE header."
    }

    $Machine = [System.BitConverter]::ToUInt16($Bytes, $PeOffset + 4)
    if ($Machine -ne $PeMachines[$TargetArch]) {
        throw "'$Path' has PE machine 0x$('{0:X4}' -f $Machine); expected 0x$('{0:X4}' -f $PeMachines[$TargetArch]) for $TargetArch."
    }
}

function Build-IronRdpAx([string] $SourceDir, [string[]] $TargetArchs, [string] $OutputDir, [string] $TargetDir) {
    # MSVC cannot open the Opus CMake probe's deepest file (~151 characters below the target directory)
    # past MAX_PATH, so fail early with a clear message instead of deep inside the build.
    if (($TargetDir.Length + 151) -ge 260) {
        throw "Cargo target directory '$TargetDir' is too long for MSVC (MAX_PATH). Pass a shorter -CargoTargetDir."
    }

    $OriginalPath = $Env:PATH
    $OriginalTracking = $Env:TrackFileAccess

    Push-Location $SourceDir
    try {
        # NASM (x86/x64 crypto and codecs) is not added to PATH by its installer.
        $Env:PATH += ";$Env:ProgramFiles\NASM;$Env:LOCALAPPDATA\bin\NASM"
        # MSBuild's file tracker fails on CMake probe paths longer than MAX_PATH.
        $Env:TrackFileAccess = 'false'

        # Same build as crates/ironrdp-activex/build-runtimes.ps1, with a configurable target directory.
        foreach ($TargetArch in $TargetArchs) {
            $Target = $RustTargets[$TargetArch]
            Invoke-Native "rustup target add $Target" { & rustup target add $Target }
            Invoke-Native "cargo build ($Target)" {
                & cargo build --locked --release -p ironrdp-activex --lib --target $Target --target-dir $TargetDir
            }

            $NativeDir = Join-Path $OutputDir "runtimes\$($Rids[$TargetArch])\native"
            New-Item -ItemType Directory -Path $NativeDir -Force | Out-Null
            Copy-Item -LiteralPath (Join-Path $TargetDir "$Target\release\ironrdpax.dll") -Destination $NativeDir -Force
        }
    } finally {
        $Env:TrackFileAccess = $OriginalTracking
        $Env:PATH = $OriginalPath
        Pop-Location
    }
}

switch ($PSCmdlet.ParameterSetName) {
    'Prebuilt' {
        $RuntimesRoot = Resolve-FullPath $IronRdpAxDirectory
    }
    default {
        if ($PSCmdlet.ParameterSetName -eq 'Clone') {
            $SourceDir = Join-Path $RepoRoot 'dependencies\sources\IronRDP'

            if (-not (Test-Path -LiteralPath $SourceDir)) {
                Invoke-Native 'git clone' { & git clone $GitRepo $SourceDir }
            }

            Invoke-Native 'git fetch' { & git -C $SourceDir fetch origin $GitRef }
            Invoke-Native 'git checkout' { & git -C $SourceDir checkout --detach FETCH_HEAD }
            Write-Host "IronRDP: requested=$GitRef resolved=$((& git -C $SourceDir rev-parse HEAD).Trim())"
        } else {
            $SourceDir = Resolve-FullPath $IronRdpPath
        }

        if (-not (Test-Path -LiteralPath (Join-Path $SourceDir 'crates\ironrdp-activex\Cargo.toml'))) {
            throw "'$SourceDir' is not an IronRDP checkout with the ironrdp-activex crate."
        }

        $RuntimesRoot = Join-Path $RepoRoot 'dependencies\sources\ironrdpax'
        $TargetDir = if ($CargoTargetDir) { Resolve-FullPath $CargoTargetDir } else { Join-Path $SourceDir 'target' }
        Build-IronRdpAx -SourceDir $SourceDir -TargetArchs $Arch -OutputDir $RuntimesRoot -TargetDir $TargetDir
    }
}

foreach ($TargetArch in $Arch) {
    $Source = Join-Path $RuntimesRoot "runtimes\$($Rids[$TargetArch])\native\ironrdpax.dll"
    if (-not (Test-Path -LiteralPath $Source)) {
        throw "Missing $($Rids[$TargetArch]) ironrdpax.dll: $Source"
    }

    Assert-PeMachine $Source $TargetArch

    $Destination = Join-Path $RepoRoot "dependencies\MsRdpEx\$TargetArch"
    New-Item -ItemType Directory -Path $Destination -Force | Out-Null
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
    Write-Host "Staged $Destination\ironrdpax.dll" -ForegroundColor Green
}
