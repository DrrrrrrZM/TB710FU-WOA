$ProgressPreference='SilentlyContinue'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
Write-Output '=== SERVICE STATUS ==='
Get-Service TB710FaceSvc -ErrorAction SilentlyContinue | Select-Object Name,Status,StartType | Format-Table -AutoSize | Out-String
Write-Output '=== SVC LOG ==='
if (Test-Path 'C:\ProgramData\TB710Face\tb710face_svc.log') { Get-Content 'C:\ProgramData\TB710Face\tb710face_svc.log' | Select-Object -Last 25 }
Write-Output '=== PING ==='
& 'C:\ProgramData\TB710Face\tb710face_svc.exe' --ping
Write-Output '=== CP REGISTRY ==='
Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\{E071A7CF-5D7F-4063-9A10-AE39AEC64EE8}' -ErrorAction SilentlyContinue | Format-List | Out-String
Get-ItemProperty -LiteralPath 'Registry::HKEY_CLASSES_ROOT\CLSID\{E071A7CF-5D7F-4063-9A10-AE39AEC64EE8}\InprocServer32' -ErrorAction SilentlyContinue | Format-List | Out-String
Write-Output '=== ENROLL ==='
& 'C:\ProgramData\TB710Face\tb710face_svc.exe' --enroll Administrator "<your-password>"
Write-Output '=== PING AFTER ENROLL ==='
& 'C:\ProgramData\TB710Face\tb710face_svc.exe' --ping
Write-Output '=== PIPE AUTH TEST ==='
try {
    $sid = (Get-LocalUser -Name Administrator).SID.Value
    $pipe = New-Object System.IO.Pipes.NamedPipeClientStream('.', 'TB710Face', [System.IO.Pipes.PipeDirection]::InOut)
    $pipe.Connect(5000)
    $req = [Text.Encoding]::UTF8.GetBytes("AUTH $sid")
    $pipe.Write($req, 0, $req.Length)
    $pipe.Flush()
    $buf = New-Object byte[] 256
    $n = $pipe.Read($buf, 0, $buf.Length)
    $pipe.Close()
    Write-Output ("PIPE_AUTH_RESP: " + [Text.Encoding]::UTF8.GetString($buf, 0, $n))
} catch {
    Write-Output ("PIPE_AUTH_ERR: " + $_.Exception.Message)
}
Write-Output '=== COM CP INSTANTIATION TEST ==='
$code = @'
using System;
using System.Runtime.InteropServices;
public static class CpTest {
    [DllImport("ole32.dll")]
    public static extern int CoCreateInstance(ref Guid rclsid, IntPtr pUnkOuter, uint dwClsContext, ref Guid riid, out IntPtr ppv);
    public static string Test() {
        Guid clsid = new Guid("E071A7CF-5D7F-4063-9A10-AE39AEC64EE8");
        Guid iidProv = new Guid("D27C3481-5A1C-45B2-8AAA-C20EBBE8229E");
        IntPtr pv;
        int hr = CoCreateInstance(ref clsid, IntPtr.Zero, 1, ref iidProv, out pv);
        if (hr == 0 && pv != IntPtr.Zero) { Marshal.Release(pv); return "COM_OK hr=0"; }
        return string.Format("COM_FAIL hr=0x{0:X8}", hr);
    }
}
'@
Add-Type -TypeDefinition $code
Write-Output ([CpTest]::Test())
