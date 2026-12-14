'=== uptime ==='
(Get-CimInstance Win32_OperatingSystem).LastBootUpTime
'=== versions ==='
foreach ($id in @('ROOT\HIDCLASS\0000','ROOT\BATTERY\0000','ROOT\SYSTEM\0001')) {
    $d = Get-PnpDevice -InstanceId $id -ErrorAction SilentlyContinue
    if ($d) { '{0,-20} {1,-4} {2,-8} {3}' -f $id, $d.Status, (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_DriverVersion).Data, $d.FriendlyName }
    else { "$id MISSING" }
}
'=== parameters ==='
Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710sensors\Parameters' -ErrorAction SilentlyContinue | Format-List AxisMap,SignMap,HallGpio,EnableFastRpc
'=== sensors (wait up to 40s) ==='
$null = [Windows.Devices.Sensors.Accelerometer,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$null = [Windows.Devices.Sensors.Gyrometer,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$null = [Windows.Devices.Sensors.SimpleOrientationSensor,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$a = [Windows.Devices.Sensors.Accelerometer]::GetDefault(); $g = [Windows.Devices.Sensors.Gyrometer]::GetDefault()
$s = [Windows.Devices.Sensors.SimpleOrientationSensor]::GetDefault()
for ($i = 1; $i -le 20; $i++) {
    $r = $a.GetCurrentReading(); $q = $g.GetCurrentReading()
    if ($r) {
        'A({0,7:F3},{1,7:F3},{2,7:F3}) G({3,7:F3},{4,7:F3},{5,7:F3}) SDO={6} try={7}' -f
            $r.AccelerationX, $r.AccelerationY, $r.AccelerationZ,
            $(if ($q) { $q.AngularVelocityX } else { 0 }), $(if ($q) { $q.AngularVelocityY } else { 0 }), $(if ($q) { $q.AngularVelocityZ } else { 0 }),
            $s.GetCurrentOrientation(), $i
        break
    }
    Start-Sleep -Seconds 2
}
if (-not $r) { 'accel still null after 40s' }
'=== battery / lid ==='
$b = Get-CimInstance Win32_Battery
'Win32_Battery soc={0}% status={1}' -f $b.EstimatedChargeRemaining, $b.BatteryStatus
Get-Content C:\Windows\tb710lid.log -Tail 3
'=== batt log ==='
Get-Content C:\Windows\tb710batt.log -Tail 6
