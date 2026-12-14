Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ROOT\TB710*' -or $_.InstanceId -like 'ROOT\BATTERY*' -or $_.InstanceId -like 'ROOT\MEDIA*' } |
  ForEach-Object { '{0,-28} {1,-8} {2,-10} {3}' -f $_.InstanceId, $_.Status, $_.Class, $_.FriendlyName }
'--- versions ---'
Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ROOT\TB710*' } | ForEach-Object {
  '{0} -> {1}' -f $_.InstanceId, (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName DEVPKEY_Device_DriverVersion -ErrorAction SilentlyContinue).Data
}
