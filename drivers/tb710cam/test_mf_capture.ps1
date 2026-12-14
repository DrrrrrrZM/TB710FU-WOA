$ProgressPreference='SilentlyContinue'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
Add-Type -AssemblyName System.Runtime.WindowsRuntime
[void][Windows.Devices.Enumeration.DeviceInformation,Windows.Devices.Enumeration,ContentType=WindowsRuntime]
[void][Windows.Devices.Enumeration.DeviceClass,Windows.Devices.Enumeration,ContentType=WindowsRuntime]
[void][Windows.Media.Capture.MediaCapture,Windows.Media.Capture,ContentType=WindowsRuntime]
[void][Windows.Media.Capture.MediaCaptureInitializationSettings,Windows.Media.Capture,ContentType=WindowsRuntime]
[void][Windows.Media.Capture.StreamingCaptureMode,Windows.Media.Capture,ContentType=WindowsRuntime]
[void][Windows.Media.MediaProperties.ImageEncodingProperties,Windows.Media.MediaProperties,ContentType=WindowsRuntime]
[void][Windows.Storage.StorageFolder,Windows.Storage,ContentType=WindowsRuntime]
[void][Windows.Storage.CreationCollisionOption,Windows.Storage,ContentType=WindowsRuntime]

$asTaskGen = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
$asTaskAction = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncAction' })[0]
function Await-Op($op, $t) { $m = $asTaskGen.MakeGenericMethod($t); $tsk = $m.Invoke($null, @($op)); $tsk.Wait(); return $tsk.Result }
function Await-Act($act) { $tsk = $asTaskAction.Invoke($null, @($act)); $tsk.Wait() }

$devs = Await-Op ([Windows.Devices.Enumeration.DeviceInformation]::FindAllAsync([Windows.Devices.Enumeration.DeviceClass]::VideoCapture)) ([Windows.Devices.Enumeration.DeviceInformationCollection])
$pubFolder = Await-Op ([Windows.Storage.StorageFolder]::GetFolderFromPathAsync('C:\Users\Public')) ([Windows.Storage.StorageFolder])

[void][Windows.Media.Capture.MediaStreamType,Windows.Media.Capture,ContentType=WindowsRuntime]
foreach ($d in $devs) {
    $tag = if ($d.Name -match 'Front') { 'front' } elseif ($d.Name -match 'Macro') { 'macro' } else { 'rear' }
    Write-Output "=== CAPTURE $tag ($($d.Name)) ==="
    try {
        $mc = New-Object Windows.Media.Capture.MediaCapture
        $cfg = New-Object Windows.Media.Capture.MediaCaptureInitializationSettings
        $cfg.VideoDeviceId = $d.Id
        $cfg.StreamingCaptureMode = [Windows.Media.Capture.StreamingCaptureMode]::Video
        Await-Act ($mc.InitializeAsync($cfg))
        $fmts = $mc.VideoDeviceController.GetAvailableMediaStreamProperties([Windows.Media.Capture.MediaStreamType]::VideoPreview)
        Write-Output ("Formats: " + (($fmts | ForEach-Object { "$($_.Subtype):$($_.Width)x$($_.Height)" }) -join ', '))
        $file = Await-Op ($pubFolder.CreateFileAsync("tb710_mf_$tag.jpg", [Windows.Storage.CreationCollisionOption]::ReplaceExisting)) ([Windows.Storage.StorageFile])
        $props = [Windows.Media.MediaProperties.ImageEncodingProperties]::CreateJpeg()
        Await-Act ($mc.CapturePhotoToStorageFileAsync($props, $file))
        $mc.Dispose()
        $fi = Get-Item "C:\Users\Public\tb710_mf_$tag.jpg"
        Write-Output "OK: $($fi.FullName) size=$($fi.Length)"
    } catch {
        $msg = $_.Exception.ToString()
        Write-Output "ERR $tag : $($msg.Substring(0, [Math]::Min(500, $msg.Length)))"
    }
}
Write-Output '=== STREAM LOG ==='
if (Test-Path 'C:\Users\Public\tb710_cam_stream.log') { Get-Content 'C:\Users\Public\tb710_cam_stream.log' }
Write-Output '=== FRAMESERVER ==='
Get-Service FrameServer,FrameServerMonitor,WbioSrvc -ErrorAction SilentlyContinue | Select-Object Name,Status,StartType | Format-Table -AutoSize | Out-String
