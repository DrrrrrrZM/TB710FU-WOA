param(
    [string]$Src = $PSScriptRoot,
    [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'
$DstDir = 'C:\ProgramData\TB710Face'
$CpDst  = 'C:\Windows\System32\tb710face_cp.dll'
$SvcName = 'TB710FaceSvc'

if ($Uninstall) {
    Stop-Service $SvcName -ErrorAction SilentlyContinue
    sc.exe delete $SvcName | Out-Null
    if (Test-Path $CpDst) { regsvr32.exe /s /u $CpDst }
    Remove-Item $CpDst -Force -ErrorAction SilentlyContinue
    Write-Host 'Uninstalled TB710Face.'
    return
}

New-Item -ItemType Directory -Force -Path "$DstDir\models" | Out-Null
Copy-Item (Join-Path $Src 'tb710face_svc.exe') "$DstDir\tb710face_svc.exe" -Force
Copy-Item (Join-Path $Src 'face_detection_yunet_2023mar.onnx') "$DstDir\models\face_detection_yunet_2023mar.onnx" -Force
Copy-Item (Join-Path $Src 'face_recognition_sface_2021dec.onnx') "$DstDir\models\face_recognition_sface_2021dec.onnx" -Force

# Register Credential Provider DLL in System32
Copy-Item (Join-Path $Src 'tb710face_cp.dll') $CpDst -Force
regsvr32.exe /s $CpDst
Write-Host 'Registered tb710face_cp.dll'

# Install & start LocalSystem Windows Service
Stop-Service $SvcName -ErrorAction SilentlyContinue
if (Get-Service $SvcName -ErrorAction SilentlyContinue) { sc.exe delete $SvcName | Out-Null; Start-Sleep -Seconds 1 }
New-Service -Name $SvcName -BinaryPathName "`"$DstDir\tb710face_svc.exe`" --service" -DisplayName 'TB710FU Face Unlock Service' -StartupType Automatic | Out-Null
Start-Service $SvcName
Start-Sleep -Seconds 2
Get-Service $SvcName | Select-Object Name,Status,StartType | Format-Table -AutoSize
& "$DstDir\tb710face_svc.exe" --ping
