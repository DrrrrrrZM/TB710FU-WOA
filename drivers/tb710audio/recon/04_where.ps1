$ErrorActionPreference = 'SilentlyContinue'
Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710audio' | Select-Object ImagePath | Format-List
Get-PnpDevice -Class MEDIA | Where-Object { $_.FriendlyName -like '*TB710FU*' } | Select-Object -First 1 | Format-List FriendlyName,InstanceId,DriverVersion,DriverProviderName,DriverDate
Get-ChildItem 'C:\Windows\System32\DriverStore\FileRepository' -Recurse -Filter 'tb710audio.sys' | ForEach-Object {
    "{0}  {1}" -f $_.FullName, (Get-FileHash $_.FullName -Algorithm MD5).Hash
}
