$ErrorActionPreference = 'Stop'

$isAdmin = ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)
if (-not $isAdmin) {
    Write-Host "[ERROR] Please run this script as Administrator." -ForegroundColor Red
    exit 1
}

Write-Host "=== TB710FU Windows 11 ARM64 OpenSSH Server Setup ===" -ForegroundColor Cyan

$zipPath = Join-Path $PSScriptRoot "OpenSSH-ARM64.zip"
$installDir = "C:\Program Files\OpenSSH"

if (Test-Path $zipPath) {
    Write-Host "[1/6] Installing offline Win32-OpenSSH ARM64 from $zipPath ..." -ForegroundColor Yellow

    foreach ($svc in @("sshd", "ssh-agent")) {
        $s = Get-Service -Name $svc -ErrorAction SilentlyContinue
        if ($s -and $s.Status -ne "Stopped") {
            Stop-Service -Name $svc -Force -ErrorAction SilentlyContinue
        }
    }
    Start-Sleep -Seconds 1

    $tmpZip = Join-Path $env:TEMP "OpenSSH-ARM64.zip"
    $tmpExt = Join-Path $env:TEMP "openssh-arm64-extract"
    Copy-Item -Path $zipPath -Destination $tmpZip -Force
    if (Test-Path $tmpExt) {
        Remove-Item -Path $tmpExt -Recurse -Force
    }
    Expand-Archive -Path $tmpZip -DestinationPath $tmpExt -Force

    $srcDir = Join-Path $tmpExt "OpenSSH-ARM64"
    if (-not (Test-Path (Join-Path $srcDir "sshd.exe"))) {
        $srcDir = $tmpExt
    }

    if (-not (Test-Path $installDir)) {
        New-Item -ItemType Directory -Path $installDir -Force | Out-Null
    }
    Copy-Item -Path (Join-Path $srcDir "*") -Destination $installDir -Recurse -Force
    Get-ChildItem -Path $installDir -Recurse -File | Unblock-File -ErrorAction SilentlyContinue

    Write-Host "[2/6] Running Microsoft install-sshd.ps1 ..." -ForegroundColor Yellow
    & (Join-Path $installDir "install-sshd.ps1")

    Remove-Item -Path $tmpExt -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -Path $tmpZip -Force -ErrorAction SilentlyContinue
} else {
    Write-Host "[1/6] Offline zip not found; checking Windows OpenSSH Server capability ..." -ForegroundColor Yellow
    if (-not (Get-Service -Name sshd -ErrorAction SilentlyContinue)) {
        Add-WindowsCapability -Online -Name OpenSSH.Server~~~~0.0.1.0
    }
}

Write-Host "[3/6] Ensuring sshd_config, enabling and starting sshd service ..." -ForegroundColor Yellow
$progDataSsh = Join-Path $env:ProgramData "ssh"
if (-not (Test-Path $progDataSsh)) {
    New-Item -ItemType Directory -Path $progDataSsh -Force | Out-Null
}
$sshdCfg = Join-Path $progDataSsh "sshd_config"
$defaultCfg = Join-Path $installDir "sshd_config_default"
if ((-not (Test-Path $sshdCfg)) -and (Test-Path $defaultCfg)) {
    Copy-Item -Path $defaultCfg -Destination $sshdCfg -Force
}

Set-Service -Name sshd -StartupType Automatic
Start-Service -Name sshd
Start-Sleep -Seconds 2

# Add your own SSH public keys below before running on the tablet.
$pubKeys = @(
    # "ssh-ed25519 AAAA... your-host"
)

function Write-AuthorizedKeys {
    param([string]$FilePath, [string[]]$Keys)
    $parent = Split-Path -Parent $FilePath
    if (-not (Test-Path $parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    $existing = @()
    if (Test-Path $FilePath) {
        $existing = Get-Content -Path $FilePath -ErrorAction SilentlyContinue | Where-Object { $_.Trim() -ne "" }
    }
    $merged = New-Object System.Collections.Generic.List[string]
    foreach ($line in ($existing + $Keys)) {
        $t = $line.Trim()
        if ($t -ne "" -and -not $merged.Contains($t)) {
            $merged.Add($t)
        }
    }
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($FilePath, (($merged -join "`n") + "`n"), $utf8NoBom)
}

Write-Host "[4/6] Writing SSH public keys and locking ACLs ..." -ForegroundColor Yellow
if ($pubKeys.Count -gt 0) {
    $adminKeys = "C:\ProgramData\ssh\administrators_authorized_keys"
    Write-AuthorizedKeys -FilePath $adminKeys -Keys $pubKeys
    & icacls.exe $adminKeys /setowner "*S-1-5-32-544" | Out-Null
    & icacls.exe $adminKeys /inheritance:r /grant "*S-1-5-32-544:F" /grant "*S-1-5-18:F"
    if ($LASTEXITCODE -ne 0) {
        throw "icacls failed with exit code $LASTEXITCODE"
    }

    $userKeys = Join-Path $env:USERPROFILE ".ssh\authorized_keys"
    Write-AuthorizedKeys -FilePath $userKeys -Keys $pubKeys
} else {
    Write-Host "  (No keys configured in `$pubKeys; add your SSH public key to C:\ProgramData\ssh\administrators_authorized_keys)" -ForegroundColor Gray
}

Write-Host "[5/6] Configuring Windows Firewall rule for TCP port 22 ..." -ForegroundColor Yellow
$prevEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& netsh advfirewall firewall delete rule name="OpenSSH-Server-In-TCP" 2>&1 | Out-Null
$ErrorActionPreference = $prevEap
& netsh advfirewall firewall add rule name="OpenSSH-Server-In-TCP" dir=in action=allow protocol=TCP localport=22 profile=any

Write-Host "[6/6] Restarting sshd and verifying ..." -ForegroundColor Yellow
Restart-Service -Name sshd
Start-Sleep -Seconds 1

$svc = Get-Service -Name sshd
Write-Host ""
Write-Host "================ SETUP COMPLETE ================" -ForegroundColor Green
Write-Host ("sshd status : {0} (StartType: {1})" -f $svc.Status, $svc.StartType)
Write-Host ("Username    : {0} (whoami: {1})" -f $env:USERNAME, (whoami))
$ips = Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue |
    Where-Object { $_.IPAddress -notlike "127.*" -and $_.IPAddress -notlike "169.254.*" } |
    Select-Object -ExpandProperty IPAddress
Write-Host ("IPv4        : {0}" -f ($ips -join ", "))
Write-Host "Port 22 listeners:"
& netstat -ano | findstr ":22 "
Write-Host "================================================" -ForegroundColor Green
