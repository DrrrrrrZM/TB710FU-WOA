Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class HidProbe {
    [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
    public static extern IntPtr CreateFileW(string n, uint acc, uint share, IntPtr sec, uint disp, uint flags, IntPtr tmpl);
    [DllImport("hid.dll", SetLastError=true)]
    public static extern bool HidD_GetInputReport(IntPtr h, byte[] buf, uint len);
    [DllImport("hid.dll", SetLastError=true)]
    public static extern bool HidD_GetPreparsedData(IntPtr h, out IntPtr pp);
    [DllImport("hid.dll")]
    public static extern int HidP_GetCaps(IntPtr pp, byte[] caps);
    [DllImport("hid.dll")]
    public static extern bool HidD_FreePreparsedData(IntPtr pp);
    [DllImport("kernel32.dll")]
    public static extern bool CloseHandle(IntPtr h);
}
'@
$base = '\\?\hid#hidclass&col0{0}#1&2d595ca7&0&000{0}#{{4d1e55b2-f16f-11cf-88cb-001111000030}}'
foreach ($col in 1..3) {
    $path = $base -f $col
    $h = [HidProbe]::CreateFileW($path, 0x80000000, 3, [IntPtr]::Zero, 3, 0x40000000, [IntPtr]::Zero)
    if ($h -eq [IntPtr](-1)) { "col$col open failed err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())"; continue }
    $caps = New-Object byte[] 48
    $pp = [IntPtr]::Zero
    if ([HidProbe]::HidD_GetPreparsedData($h, [ref]$pp)) {
        [void][HidProbe]::HidP_GetCaps($pp, $caps)
        [void][HidProbe]::HidD_FreePreparsedData($pp)
        "col$col caps: usagePage=0x{0:X4} usage=0x{1:X4} inLen={2} featLen={3}" -f [BitConverter]::ToUInt16($caps,0), [BitConverter]::ToUInt16($caps,2), [BitConverter]::ToUInt16($caps,4), [BitConverter]::ToUInt16($caps,10)
    }
    $buf = New-Object byte[] 64
    1..3 | ForEach-Object {
        $ok = [HidProbe]::HidD_GetInputReport($h, $buf, 64)
        if ($ok) { "  col$col input: " + (($buf[0..12] | ForEach-Object { '{0:X2}' -f $_ }) -join ' ') }
        else { "  col$col HidD_GetInputReport err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
    }
    [void][HidProbe]::CloseHandle($h)
}
