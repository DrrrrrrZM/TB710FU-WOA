# Wait for fresh accelerometer data (driver restart has to re-attach sensors_pd first).
$null = [Windows.Devices.Sensors.Accelerometer,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$null = [Windows.Devices.Sensors.SimpleOrientationSensor,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$a = [Windows.Devices.Sensors.Accelerometer]::GetDefault()
$s = [Windows.Devices.Sensors.SimpleOrientationSensor]::GetDefault()
for ($i = 1; $i -le 40; $i++) {
    $r = $a.GetCurrentReading()
    if ($r) {
        '{0:HH:mm:ss} A x={1,7:F3} y={2,7:F3} z={3,7:F3} | SDO={4} | try={5}' -f (Get-Date), $r.AccelerationX, $r.AccelerationY, $r.AccelerationZ, $s.GetCurrentOrientation(), $i
        exit 0
    }
    Start-Sleep -Seconds 3
}
'still null after 40 tries'
