$ErrorActionPreference = 'SilentlyContinue'
$ip = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710audio').ImagePath
Write-Output "ImagePath=$ip"
$full = $ip -replace '^\\SystemRoot', 'C:\Windows' -replace '^\\\?\?\\', ''
Write-Output ("Active sys: exists=" + (Test-Path $full) + " len=" + (Get-Item $full).Length + " mtime=" + (Get-Item $full).LastWriteTime)
Get-ChildItem 'C:\Windows\System32\DriverStore\FileRepository' -Recurse -Filter 'tb710audio.sys' |
  Sort-Object LastWriteTime -Descending |
  Select-Object -First 4 Length, LastWriteTime, FullName | Format-Table -AutoSize
Get-PnpDevice -InstanceId 'ROOT\MEDIA\0000' | Format-List Status,Problem,DriverVersion,DriverDate
