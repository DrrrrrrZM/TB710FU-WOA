$ErrorActionPreference = 'SilentlyContinue'
Remove-Item C:\Windows\tb710audio.log -Force
pnputil /restart-device 'ROOT\TB710AUDIO\0000' | Out-Null
Start-Sleep -Seconds 3
Write-Output "=== endpoints ==="
Get-PnpDevice -Class AudioEndpoint | Format-Table -AutoSize Status,FriendlyName
$p = New-Object System.Media.SoundPlayer 'C:\TB710_DRIVERS\tone1k.wav'
Write-Output "playing..."
$p.PlaySync()
Write-Output "=== log ==="
Get-Content C:\Windows\tb710audio.log | Select-String -Pattern 'HW|GPR|TDM|AW|SMMU|DRV|RT\] SetState' | Select-Object -Last 60
