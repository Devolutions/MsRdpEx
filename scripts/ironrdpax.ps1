#!/usr/bin/env pwsh
<#
.SYNOPSIS
Downloads the prebuilt ironrdpax.dll (IronRDP ActiveX) and stages it as dependencies/MsRdpEx/<arch>/ironrdpax.dll.

.DESCRIPTION
ironrdpax.dll is the ironrdp-activex crate of Devolutions/IronRDP. It implements the MsRdpEx extensions
(extended settings, IMsRdpExInstance, session recording) natively, so MsRdpEx loads it without API hooks.
The staged DLLs are packed into the Devolutions.MsRdpEx NuGet package beside MsRdpEx.dll
(runtimes/win-<arch>/native/ironrdpax.dll).

By default, the archives of the ironrdp-activex-v<Version> release of Devolutions/IronRDP are downloaded and
verified against the release's checksums file. IronRDP publishes x64 and arm64 builds only. Use
-IronRdpAxDirectory to stage local builds instead, from the runtimes/win-<arch>/native/ironrdpax.dll layout
produced by crates/ironrdp-activex/build-runtimes.ps1.

.EXAMPLE
.\scripts\ironrdpax.ps1

.EXAMPLE
.\scripts\ironrdpax.ps1 -Version 0.1.0 -Arch x64

.EXAMPLE
.\scripts\ironrdpax.ps1 -IronRdpAxDirectory ..\IronRDP\target\ironrdp-activex
#>
[CmdletBinding(DefaultParameterSetName = 'Release')]
param(
    [ValidateSet('x64', 'arm64')]
    [string[]] $Arch = @('x64', 'arm64'),
    [Parameter(ParameterSetName = 'Release')]
    [ValidatePattern('^\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?$')]
    [string] $Version = '0.1.0',
    [Parameter(ParameterSetName = 'Prebuilt', Mandatory = $true)]
    [string] $IronRdpAxDirectory
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$RepoRoot = Split-Path -Parent $PSScriptRoot
$PeMachines = @{ 'x64' = 0x8664; 'arm64' = 0xAA64 }

function Resolve-FullPath([string] $Path) {
    return $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path)
}

function Get-ReleaseFile([string] $Url, [string] $Path) {
    & curl.exe -fsSL --retry 3 -o $Path $Url
    if ($LASTEXITCODE -ne 0) {
        throw "Downloading $Url failed with curl exit code $LASTEXITCODE"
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

$Sources = @{}

if ($PSCmdlet.ParameterSetName -eq 'Release') {
    $Tag = "ironrdp-activex-v$Version"
    $BaseUrl = "https://github.com/Devolutions/IronRDP/releases/download/$Tag"
    $DownloadDir = Join-Path $RepoRoot "dependencies\sources\ironrdpax\$Version"
    Remove-Item -LiteralPath $DownloadDir -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Path $DownloadDir -Force | Out-Null

    $ChecksumsPath = Join-Path $DownloadDir 'checksums'
    Get-ReleaseFile "$BaseUrl/checksums" $ChecksumsPath
    $Checksums = @{}
    foreach ($Line in Get-Content -LiteralPath $ChecksumsPath) {
        if ($Line -match '^([0-9A-Fa-f]{64}) [ *](\S+)$') {
            $Checksums[$Matches[2]] = $Matches[1]
        }
    }

    foreach ($TargetArch in $Arch) {
        $Asset = "ironrdp-activex-$Version-$TargetArch.zip"
        if (-not $Checksums.ContainsKey($Asset)) {
            throw "IronRDP release $Tag has no $Asset."
        }

        $ZipPath = Join-Path $DownloadDir $Asset
        Get-ReleaseFile "$BaseUrl/$Asset" $ZipPath
        $Hash = (Get-FileHash -LiteralPath $ZipPath -Algorithm SHA256).Hash
        if ($Hash -ne $Checksums[$Asset]) {
            throw "$Asset has SHA-256 $Hash; the $Tag checksums file lists $($Checksums[$Asset])."
        }

        $ExtractDir = Join-Path $DownloadDir $TargetArch
        Expand-Archive -LiteralPath $ZipPath -DestinationPath $ExtractDir -Force
        $Sources[$TargetArch] = Join-Path $ExtractDir 'ironrdpax.dll'
        Write-Host "IronRDP ActiveX: $Tag $Asset sha256=$($Hash.ToLowerInvariant())"
    }
} else {
    $RuntimesRoot = Resolve-FullPath $IronRdpAxDirectory
    foreach ($TargetArch in $Arch) {
        $Sources[$TargetArch] = Join-Path $RuntimesRoot "runtimes\win-$TargetArch\native\ironrdpax.dll"
    }
}

foreach ($TargetArch in $Arch) {
    $Source = $Sources[$TargetArch]
    if (-not (Test-Path -LiteralPath $Source)) {
        throw "Missing win-$TargetArch ironrdpax.dll: $Source"
    }

    Assert-PeMachine $Source $TargetArch

    $Destination = Join-Path $RepoRoot "dependencies\MsRdpEx\$TargetArch"
    New-Item -ItemType Directory -Path $Destination -Force | Out-Null
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
    Write-Host "Staged $Destination\ironrdpax.dll" -ForegroundColor Green
}
