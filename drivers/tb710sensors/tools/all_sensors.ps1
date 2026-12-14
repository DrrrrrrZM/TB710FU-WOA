$null = [Windows.Devices.Sensors.Gyrometer,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$null = [Windows.Devices.Sensors.Custom.CustomSensor,Windows.Devices.Sensors,ContentType=WindowsRuntime]
$g = [Windows.Devices.Sensors.Gyrometer]::GetDefault()
$c = [Windows.Devices.Sensors.Custom.CustomSensor]::GetDefault()
if ($g) { $r = $g.GetCurrentReading(); if ($r) { 'GYRO x={0:F3} y={1:F3} z={2:F3}' -f $r.AngularVelocityX,$r.AngularVelocityY,$r.AngularVelocityZ } else { 'GYRO <null>' } } else { 'GYRO absent' }
if ($c) { $r = $c.GetCurrentReading(); if ($r) { $v = $r.Reading; 'CUSTOM id={0} props={1}' -f $r.SensorId, ($r.Properties | Out-String) } else { 'CUSTOM <null>' } } else { 'CUSTOM absent' }
