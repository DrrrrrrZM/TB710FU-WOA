$null = [Windows.Devices.Sensors.Accelerometer,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$null = [Windows.Devices.Sensors.Gyrometer,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$null = [Windows.Devices.Sensors.SimpleOrientationSensor,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$a = [Windows.Devices.Sensors.Accelerometer]::GetDefault()
$g = [Windows.Devices.Sensors.Gyrometer]::GetDefault()
$s = [Windows.Devices.Sensors.SimpleOrientationSensor]::GetDefault()
1..3 | ForEach-Object {
    $r = $a.GetCurrentReading(); $q = $g.GetCurrentReading()
    '{0:HH:mm:ss} A({1,7:F3},{2,7:F3},{3,7:F3}) G({4,7:F3},{5,7:F3},{6,7:F3}) SDO={7}' -f (Get-Date),
        $r.AccelerationX, $r.AccelerationY, $r.AccelerationZ,
        $q.AngularVelocityX, $q.AngularVelocityY, $q.AngularVelocityZ, $s.GetCurrentOrientation()
    Start-Sleep -Seconds 1
}
