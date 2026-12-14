Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ROOT\HIDCLASS*' -or $_.InstanceId -like 'ROOT\BATTERY*' -or $_.InstanceId -like 'ROOT\SYSTEM*' } |
  ForEach-Object { '{0,-26} {1,-6} {2,-9} {3}' -f $_.InstanceId, $_.Status, $_.Class, $_.FriendlyName }
'--- versions ---'
Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ROOT\HIDCLASS*' -or $_.InstanceId -like 'ROOT\BATTERY*' } | ForEach-Object {
  '{0} -> {1}' -f $_.InstanceId, (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName DEVPKEY_Device_DriverVersion -ErrorAction SilentlyContinue).Data
}
