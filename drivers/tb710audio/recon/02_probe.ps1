$ErrorActionPreference='SilentlyContinue'
Write-Output "=== C:\ dirs ==="
Get-ChildItem C:\ -Directory | Select-Object Name | Out-String
Write-Output "=== C:\Windows\tb710* / logs ==="
Get-ChildItem C:\Windows -Filter "tb710*" | Out-String
Write-Output "=== adsp firmware anywhere ==="
Get-ChildItem -Path C:\Windows\System32\drivers,C:\Windows\System32\DriverStore\FileRepository -Filter "adsp*" -Recurse -Depth 2 | Select-Object FullName,Length | Out-String -Width 180
Write-Output "=== subsystems / remoteproc devices ==="
Get-PnpDevice | Where-Object {$_.FriendlyName -match "subsys|adsp|ADSP|DSP|AudioReach|audio"} | Select-Object Status,Class,FriendlyName,InstanceId | Format-Table -AutoSize | Out-String -Width 200
Write-Output "=== ACPI devices list ==="
Get-PnpDevice -Class System | Select-Object Status,FriendlyName,InstanceId | Where-Object {$_.InstanceId -match "ACPI"} | Format-Table -AutoSize | Out-String -Width 200
