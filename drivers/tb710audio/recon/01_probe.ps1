$ErrorActionPreference='SilentlyContinue'
Write-Output "=== OS ==="
(Get-CimInstance Win32_OperatingSystem).Caption + " build " + (Get-CimInstance Win32_OperatingSystem).BuildNumber + "." + (Get-CimInstance Win32_OperatingSystem).UBR
Write-Output "=== MEDIA class devices ==="
Get-PnpDevice -Class MEDIA | Select-Object Status,Class,FriendlyName,InstanceId | Format-Table -AutoSize | Out-String -Width 200
Write-Output "=== AudioEndpoint ==="
Get-PnpDevice -Class AudioEndpoint | Select-Object Status,FriendlyName,InstanceId | Format-Table -AutoSize | Out-String -Width 200
Write-Output "=== Unknown / problem devices ==="
Get-PnpDevice | Where-Object {$_.Status -ne 'OK'} | Select-Object Status,Class,FriendlyName,InstanceId,Problem | Format-Table -AutoSize | Out-String -Width 220
Write-Output "=== audio services ==="
Get-Service Audiosrv,AudioEndpointBuilder | Select-Object Name,Status,StartType | Format-Table -AutoSize | Out-String
Write-Output "=== audio drivers in driverstore ==="
pnputil /enum-drivers | Select-String -Pattern "audio|Audio|qcom|Qcom|adsp|ADSP|WSA|aw88|aw88xx|tfa" -Context 0,4 | Out-String -Width 200
