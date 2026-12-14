#Requires -RunAsAdministrator
param(
    [string]$Src = $PSScriptRoot,
    [switch]$Manual,
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'
$SvcName   = 'tb710cpu'
$DriverDst = 'C:\Windows\System32\drivers\tb710cpu.sys'

if ($Uninstall) {
    Write-Host "Uninstalling $SvcName..."
    cmd /c "sc.exe stop $SvcName >nul 2>&1"
    Start-Sleep -Seconds 1
    cmd /c "sc.exe delete $SvcName >nul 2>&1"
    Remove-Item $DriverDst -Force -ErrorAction SilentlyContinue
    Write-Host "Uninstalled $SvcName."
    return
}

$SysSrc = Join-Path $Src 'tb710cpu.sys'
if (-not (Test-Path $SysSrc)) { throw "Missing $SysSrc" }

$CertName = 'CN=TB710FU-WOA-TestSign'
$cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq $CertName -and $_.HasPrivateKey } | Select-Object -First 1
if (-not $cert) {
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $CertName `
        -CertStoreLocation Cert:\LocalMachine\My -KeyUsage DigitalSignature -KeyExportPolicy Exportable `
        -NotAfter (Get-Date).AddYears(10)
}
$cerPath = Join-Path $env:TEMP 'tb710fu_testsign.cer'
Export-Certificate -Cert $cert -FilePath $cerPath -Force | Out-Null
if (-not (Get-ChildItem Cert:\LocalMachine\Root | Where-Object { $_.Thumbprint -eq $cert.Thumbprint })) {
    Import-Certificate -FilePath $cerPath -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
}
if (-not (Get-ChildItem Cert:\LocalMachine\TrustedPublisher | Where-Object { $_.Thumbprint -eq $cert.Thumbprint })) {
    Import-Certificate -FilePath $cerPath -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null
}

cmd /c "sc.exe stop $SvcName >nul 2>&1"
Start-Sleep -Milliseconds 500

$WorkSys = Join-Path $env:TEMP 'tb710cpu_signed.sys'
Copy-Item -LiteralPath $SysSrc -Destination $WorkSys -Force
$sig = Set-AuthenticodeSignature -FilePath $WorkSys -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed tb710cpu.sys: $($sig.Status)"
if ($sig.Status -ne 'Valid') { throw "Authenticode signing failed: $($sig.Status)" }

if (Test-Path $DriverDst) {
    Get-ChildItem 'C:\Windows\System32\drivers\tb710cpu.sys.old*' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
    try {
        Copy-Item -LiteralPath $WorkSys -Destination $DriverDst -Force
    } catch {
        Move-Item -LiteralPath $DriverDst -Destination ("$DriverDst.old" + [DateTime]::Now.Ticks) -Force
        Copy-Item -LiteralPath $WorkSys -Destination $DriverDst -Force
    }
} else {
    Copy-Item -LiteralPath $WorkSys -Destination $DriverDst -Force
}

$startVal = if ($Manual) { 3 } else { 2 } # 3=demand (testing), 2=auto (production)
$svcReg = "HKLM:\SYSTEM\CurrentControlSet\Services\$SvcName"
if (-not (Test-Path $svcReg)) { New-Item -Path $svcReg -Force | Out-Null }
Set-ItemProperty -Path $svcReg -Name 'Type'         -Type DWord        -Value 1
Set-ItemProperty -Path $svcReg -Name 'Start'        -Type DWord        -Value $startVal
Set-ItemProperty -Path $svcReg -Name 'ErrorControl' -Type DWord        -Value 0
Set-ItemProperty -Path $svcReg -Name 'DisplayName'  -Type String       -Value 'Lenovo TB710FU CPU Frequency Governor (SM8650 EPSS)'
Set-ItemProperty -Path $svcReg -Name 'ImagePath'    -Type ExpandString -Value 'system32\drivers\tb710cpu.sys'

$paramReg = "$svcReg\Parameters"
if (-not (Test-Path $paramReg)) { New-Item -Path $paramReg -Force | Out-Null }
Set-ItemProperty -Path $paramReg -Name 'Disable'    -Type DWord -Value 0
Set-ItemProperty -Path $paramReg -Name 'ScaleL3'    -Type DWord -Value 1
Set-ItemProperty -Path $paramReg -Name 'ThermalCap' -Type DWord -Value 1
Set-ItemProperty -Path $paramReg -Name 'MaxTempC'   -Type DWord -Value 72
Set-ItemProperty -Path $paramReg -Name 'ActiveMs'   -Type DWord -Value 30
Set-ItemProperty -Path $paramReg -Name 'IdleMs'     -Type DWord -Value 100

sc.exe start $SvcName | Out-Host
Start-Sleep -Seconds 2
sc.exe query $SvcName | Out-Host

if (Test-Path 'C:\Windows\tb710cpu.log') {
    Write-Host "=== C:\Windows\tb710cpu.log ==="
    Get-Content 'C:\Windows\tb710cpu.log'
}
