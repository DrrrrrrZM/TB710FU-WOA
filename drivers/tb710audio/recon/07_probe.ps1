$ErrorActionPreference = 'Continue'
$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710audio\Parameters'
if (-not (Test-Path $k)) { New-Item -Path $k -Force | Out-Null }
Set-ItemProperty -Path $k -Name ProbeGraphs -Value 1 -Type DWord
Get-ItemProperty -Path $k | Format-List
pnputil /disable-device 'ROOT\MEDIA\0000'
Start-Sleep -Seconds 2
pnputil /enable-device 'ROOT\MEDIA\0000'
Start-Sleep -Seconds 8
Get-Content C:\Windows\tb710audio.log | Select-String -Pattern 'PROBE|GRAPH_OPEN|params' | Select-Object -First 20
