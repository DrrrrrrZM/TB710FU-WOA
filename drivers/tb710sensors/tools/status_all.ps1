'--- PnP ---'
foreach ($n in @('ROOT\TB710BATT\0000','ROOT\TB710SENSORS\0000','ROOT\TB710LID\0000','ROOT\MEDIA\0000','ROOT\BATTERY\0000')) {
    $d = Get-PnpDevice -InstanceId $n -ErrorAction SilentlyContinue
    if ($d) { '{0,-22} {1,-8} {2}' -f $n, $d.Status, $d.DriverVersion } else { "$n MISSING" }
}
Get-PnpDevice -Class HIDClass -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'HID\HIDCLASS&COL*' } | ForEach-Object { '{0,-45} {1}' -f $_.InstanceId, $_.Status }
'--- sensor read ---'
$null = [Windows.Devices.Sensors.Accelerometer,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$null = [Windows.Devices.Sensors.SimpleOrientationSensor,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$a = [Windows.Devices.Sensors.Accelerometer]::GetDefault()
$r = $a.GetCurrentReading()
'A x={0:F3} y={1:F3} z={2:F3} SDO={3}' -f $r.AccelerationX, $r.AccelerationY, $r.AccelerationZ, ([Windows.Devices.Sensors.SimpleOrientationSensor]::GetDefault()).GetCurrentOrientation()
'--- battery ---'
$b = Get-CimInstance Win32_Battery
'Win32_Battery: soc={0}% status={1}' -f $b.EstimatedChargeRemaining, $b.BatteryStatus
'--- lid log ---'
Get-Content C:\Windows\tb710lid.log -Tail 4
