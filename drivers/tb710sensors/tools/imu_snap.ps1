Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class ImuSnap {
    [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
    public static extern IntPtr CreateFileW(string n, uint acc, uint share, IntPtr sec, uint disp, uint flags, IntPtr tmpl);
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern bool DeviceIoControl(IntPtr h, uint code, byte[] inb, uint inl, byte[] outb, uint outl, out uint ret, IntPtr ov);
    [DllImport("kernel32.dll")]
    public static extern bool CloseHandle(IntPtr h);
}
'@
$acc = [Convert]::ToUInt32('80000000', 16)
$h = [ImuSnap]::CreateFileW('\\.\TB710ADSP', $acc, 3, [IntPtr]::Zero, 3, 0, [IntPtr]::Zero)
if ($h -eq [IntPtr](-1)) { "open failed err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())"; exit 1 }
1..3 | ForEach-Object {
    $buf = New-Object byte[] 256
    $ret = 0
    $ok = [ImuSnap]::DeviceIoControl($h, 0x226014, $null, 0, $buf, 256, [ref]$ret, [IntPtr]::Zero)
    if (-not $ok) { "ioctl failed err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
    else {
        $u = { param($o) [BitConverter]::ToUInt32($buf, $o) }
        $i = { param($o) [BitConverter]::ToInt32($buf, $o) }
        $line = 'ipcrtr={0} sns={1} port={2} aSUID={3} aReq={4} aValid={5} aSeq={6} A=({7},{8},{9}) gSUID={10} gReq={11} gValid={12} gSeq={13}' -f `
          (& $u 12), (& $u 20), (& $u 28), (& $u 32), (& $u 36), (& $u 40), (& $u 44), (& $i 48), (& $i 52), (& $i 56), (& $u 60), (& $u 64), (& $u 68), (& $u 72)
        if ($ret -ge 136) {
            $line += (' alsSUID={0} alsReq={1} alsValid={2} alsSeq={3} alsLux={4} alsAcc={5}' -f (& $u 112), (& $u 116), (& $u 120), (& $u 124), (& $u 128), (& $u 132))
        }
        $line
    }
    Start-Sleep -Seconds 2
}
[void][ImuSnap]::CloseHandle($h)
