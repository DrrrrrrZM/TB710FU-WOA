$ErrorActionPreference = 'SilentlyContinue'
Write-Output "=== MEDIA devnode ==="
Get-PnpDevice -Class MEDIA | Where-Object { $_.InstanceId -like 'ROOT\*' } | Format-List Status,FriendlyName,InstanceId,Problem
Write-Output "=== service ==="
Get-Service tb710audio | Format-List Name,Status
Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710audio' | Select-Object ImagePath,Start | Format-List
Write-Output "=== log file ==="
Get-Item C:\Windows\tb710audio.log | Select-Object Length,LastWriteTime | Format-List
Get-Content C:\Windows\tb710audio.log -Tail 12
Write-Output "=== system log for driver errors (last 5) ==="
Get-WinEvent -FilterHashtable @{LogName='System'; StartTime=(Get-Date).AddMinutes(-10)} -MaxEvents 200 |
  Where-Object { $_.Message -match 'tb710audio|portcls|driver' } |
  Select-Object -First 5 TimeCreated,Id,ProviderName,LevelDisplayName,Message | Format-List
