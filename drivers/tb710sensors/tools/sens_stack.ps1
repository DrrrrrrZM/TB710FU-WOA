Get-PnpDevice -Class Sensor -ErrorAction SilentlyContinue | Format-Table -AutoSize Status,Problem,FriendlyName,InstanceId
"--- HID children of tb710sensors ---"
Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'HID\*' -and $_.FriendlyName -like '*TB710FU*' } |
  Format-Table -AutoSize Status,Problem,FriendlyName,InstanceId
"--- services ---"
Get-Service SensrSvc,SensorService -ErrorAction SilentlyContinue | Format-Table -AutoSize Status,Name,StartType
"--- root devnode ---"
Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ROOT\TB710SENSORS*' } |
  Select-Object Status,Problem,FriendlyName | Format-Table -AutoSize
