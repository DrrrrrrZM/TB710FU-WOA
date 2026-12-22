#Requires -Version 5.1
# Build a portable package directory and zip from the ARM64 build output.
[CmdletBinding()]
param(
    [string]$PackageName = 'tb710pogo-pkg'
)

$ErrorActionPreference = 'Stop'
$Here = $PSScriptRoot
$OutRoot = Join-Path $Here 'out'
$BuiltSys = Join-Path $OutRoot 'tb710pogo.sys'
if (-not (Test-Path -LiteralPath $BuiltSys -PathType Leaf)) {
    throw "Build first: missing $BuiltSys"
}
$Pkg = Join-Path $OutRoot $PackageName
$Zip = Join-Path $OutRoot "$PackageName.zip"
if (Test-Path -LiteralPath $Pkg) { Remove-Item -LiteralPath $Pkg -Recurse -Force }
New-Item -ItemType Directory -Path $Pkg -Force | Out-Null

$files = @('tb710pogo.sys', 'tb710pogo.inf', 'install_pogo.ps1', 'INSTALL_POGO.bat', 'README.md')
foreach ($name in $files) {
    $src = if ($name -eq 'tb710pogo.sys') { $BuiltSys } else { Join-Path $Here $name }
    if (-not (Test-Path -LiteralPath $src -PathType Leaf)) { throw "Missing pack input: $src" }
    Copy-Item -LiteralPath $src -Destination (Join-Path $Pkg $name) -Force
}

$sums = foreach ($name in $files) {
    $h = (Get-FileHash -LiteralPath (Join-Path $Pkg $name) -Algorithm SHA256).Hash.ToLowerInvariant()
    "$h  $name"
}
Set-Content -LiteralPath (Join-Path $Pkg 'SHA256SUMS.txt') -Value $sums -Encoding ASCII
# Normalize archive-entry timestamps so rebuilding the same sources gives the same zip hash.
$stamp = [datetime]::SpecifyKind([datetime]'2026-12-18T00:00:00', [DateTimeKind]::Utc)
Get-ChildItem -LiteralPath $Pkg -File | ForEach-Object { $_.LastWriteTimeUtc = $stamp }
if (Test-Path -LiteralPath $Zip) { Remove-Item -LiteralPath $Zip -Force }
Compress-Archive -Path (Join-Path $Pkg '*') -DestinationPath $Zip -Force

Write-Host "package: $Pkg"
Write-Host "zip:     $Zip ($((Get-Item -LiteralPath $Zip).Length) bytes)"
Write-Host ("zip sha256: {0}" -f (Get-FileHash -LiteralPath $Zip -Algorithm SHA256).Hash.ToLowerInvariant())
$sums | ForEach-Object { Write-Host $_ }
