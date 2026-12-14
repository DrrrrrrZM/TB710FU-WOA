foreach ($id in @('HID\HIDCLASS&COL01\1&2D595CA7&0&0000','HID\HIDCLASS&COL02\1&2D595CA7&0&0001','HID\HIDCLASS&COL03\1&2D595CA7&0&0002')) {
    if (-not (Get-PnpDevice -InstanceId $id -ErrorAction SilentlyContinue)) { "missing $id"; continue }
    Disable-PnpDevice -InstanceId $id -Confirm:$false -ErrorAction Continue
    Start-Sleep -Milliseconds 800
    Enable-PnpDevice -InstanceId $id -Confirm:$false -ErrorAction Continue
    "cycled $id -> $((Get-PnpDevice -InstanceId $id).Status)"
}
Start-Sleep -Seconds 4
$null = [Windows.Devices.Sensors.Accelerometer,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$null = [Windows.Devices.Sensors.SimpleOrientationSensor,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$a = [Windows.Devices.Sensors.Accelerometer]::GetDefault()
$s = [Windows.Devices.Sensors.SimpleOrientationSensor]::GetDefault()
1..3 | ForEach-Object {
    $r = $a.GetCurrentReading()
    if ($r) { '{0:HH:mm:ss} A x={1,7:F3} y={2,7:F3} z={3,7:F3} SDO={4}' -f (Get-Date), $r.AccelerationX, $r.AccelerationY, $r.AccelerationZ, $s.GetCurrentOrientation() }
    else { '{0:HH:mm:ss} A <null> SDO={1}' -f (Get-Date), $s.GetCurrentOrientation() }
}
