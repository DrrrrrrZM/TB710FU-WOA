$ErrorActionPreference = 'SilentlyContinue'
Write-Output "=== endpoints ==="
Get-PnpDevice -Class AudioEndpoint | Format-Table -AutoSize Status,FriendlyName
Get-CimInstance Win32_SoundDevice | Format-Table -AutoSize Name,Status
Write-Output "playing..."
$p = New-Object System.Media.SoundPlayer 'C:\TB710_DRIVERS\tone1k.wav'
$p.PlaySync()
Write-Output "=== log ==="
if (Test-Path C:\Windows\tb710audio.log) {
    Get-Content C:\Windows\tb710audio.log | Select-String -Pattern 'HW|GPR|TDM|AW|SMMU|DRV|SetState' | Select-Object -Last 45
} else { Write-Output "no tb710audio.log" }
