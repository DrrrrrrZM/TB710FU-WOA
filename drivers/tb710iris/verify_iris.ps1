[Console]::OutputEncoding = [Text.Encoding]::UTF8
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class IrisApi {
    [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
    public static extern IntPtr CreateFileW(string name, uint acc, uint share, IntPtr sec, uint disp, uint flags, IntPtr tpl);
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern bool DeviceIoControl(IntPtr h, uint code, byte[] inb, int inl, byte[] outb, int outl, out uint ret, IntPtr ovl);
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern bool CloseHandle(IntPtr h);
}
"@
$h = [IrisApi]::CreateFileW("\\.\QcomIris", [uint32]3221225472, 3, [IntPtr]::Zero, 3, 0x80, [IntPtr]::Zero)
Write-Host ("CreateFile=" + $h + " err=" + [Runtime.InteropServices.Marshal]::GetLastWin32Error())
if ($h -ne [IntPtr](-1)) {
    $info = New-Object byte[] 192
    [uint32]$ret = 0
    $ok = [IrisApi]::DeviceIoControl($h, 0x00222000, $null, 0, $info, $info.Length, [ref]$ret, [IntPtr]::Zero)
    $state  = [BitConverter]::ToUInt32($info, 4)
    $bank   = [BitConverter]::ToUInt32($info, 12)
    $asid   = [BitConverter]::ToUInt32($info, 16)
    $bits   = [BitConverter]::ToUInt32($info, 20)
    $irqs   = [BitConverter]::ToUInt32($info, 24)
    $passes = [BitConverter]::ToUInt32($info, 28)
    $lerr   = [BitConverter]::ToUInt32($info, 32)
    $fwrc   = [BitConverter]::ToInt32($info, 36)
    $vcc    = [BitConverter]::ToUInt32($info, 40)
    $scmx0  = [BitConverter]::ToInt32($info, 44)
    $scmx1  = [BitConverter]::ToUInt32($info, 48)
    $rpmh   = [BitConverter]::ToUInt32($info, 52)
    $initrc = [BitConverter]::ToInt32($info, 56)
    $ver    = [Text.Encoding]::ASCII.GetString($info, 64, 128).TrimEnd([char]0)
    Write-Host ("GET_INFO ok=$ok state=$state init_rc=$initrc fw_rc=$fwrc vcc=0x{0:X8} scm=({1},0x{2:X}) rpmh=$rpmh bank=$bank asid=$asid bits=$bits irqs=$irqs passes=$passes ver=[$ver]" -f $vcc, $scmx0, $scmx1)

    if ($ok -and $state -eq 2) {
        $oreq = New-Object byte[] 16
        [Array]::Copy([BitConverter]::GetBytes([uint32]0), 0, $oreq, 0, 4)
        [Array]::Copy([BitConverter]::GetBytes([uint32]128), 0, $oreq, 4, 4)
        [Array]::Copy([BitConverter]::GetBytes([uint32]128), 0, $oreq, 8, 4)
        $oresp = New-Object byte[] 24
        $ok2 = [IrisApi]::DeviceIoControl($h, 0x00222004, $oreq, 16, $oresp, 24, [ref]$ret, [IntPtr]::Zero)
        $orc = [BitConverter]::ToInt32($oresp, 0)
        $sh  = [BitConverter]::ToUInt32($oresp, 4)
        Write-Host ("OPEN_SESSION ok=$ok2 rc=$orc handle=$sh")
        if ($ok2 -and $orc -eq 0 -and $sh -gt 0) {
            $bs = [Convert]::FromBase64String("AAAAAWdCwB7aCBGwEQAAAwABAAADADIPFi6gAAAAAWjODyyAAAABBgX//2zcRem95tlIt5Ys2CDZI+7veDI2NCAtIGNvcmUgMTY1IHIzMjIyIGIzNTYwNWEgLSBILjI2NC9NUEVHLTQgQVZDIGNvZGVjIC0gQ29weWxlZnQgMjAwMy0yMDI1IC0gaHR0cDovL3d3dy52aWRlb2xhbi5vcmcveDI2NC5odG1sIC0gb3B0aW9uczogY2FiYWM9MCByZWY9MSBkZWJsb2NrPTE6MDowIGFuYWx5c2U9MHgxOjB4MTExIG1lPWhleCBzdWJtZT03IHBzeT0xIHBzeV9yZD0xLjAwOjAuMDAgbWl4ZWRfcmVmPTAgbWVfcmFuZ2U9MTYgY2hyb21hX21lPTEgdHJlbGxpcz0xIDh4OGRjdD0wIGNxbT0wIGRlYWR6b25lPTIxLDExIGZhc3RfcHNraXA9MSBjaHJvbWFfcXBfb2Zmc2V0PS0yIHRocmVhZHM9NCBsb29rYWhlYWRfdGhyZWFkcz0xIHNsaWNlZF90aHJlYWRzPTAgbnI9MCBkZWNpbWF0ZT0xIGludGVybGFjZWQ9MCBibHVyYXlfY29tcGF0PTAgY29uc3RyYWluZWRfaW50cmE9MCBiZnJhbWVzPTAgd2VpZ2h0cD0wIGtleWludD0yNTAga2V5aW50X21pbj0yNSBzY2VuZWN1dD0wIGludHJhX3JlZnJlc2g9MCByY19sb29rYWhlYWQ9NDAgcmM9Y3JmIG1idHJlZT0xIGNyZj0yMy4wIHFjb21wPTAuNjAgcXBtaW49MCBxcG1heD02OSBxcHN0ZXA9NCBpcF9yYXRpbz0xLjQwIGFxPTE6MS4wMACAAAABZYiECvEYoAAg1xwABDqjgACGPJycnJycnJ111111111111111111111111111111111111111111111111111111114=")
            $inb = New-Object byte[] (24 + $bs.Length)
            [Array]::Copy([BitConverter]::GetBytes([uint32]$sh), 0, $inb, 0, 4)
            [Array]::Copy([BitConverter]::GetBytes([uint32]1), 0, $inb, 4, 4)
            [Array]::Copy([BitConverter]::GetBytes([uint64]33333), 0, $inb, 8, 8)
            [Array]::Copy([BitConverter]::GetBytes([uint32]$bs.Length), 0, $inb, 16, 4)
            [Array]::Copy($bs, 0, $inb, 24, $bs.Length)
            $outb = New-Object byte[] 131072
            $ok3 = [IrisApi]::DeviceIoControl($h, 0x00222008, $inb, $inb.Length, $outb, $outb.Length, [ref]$ret, [IntPtr]::Zero)
            $dst = [BitConverter]::ToInt32($outb, 0)
            $ow  = [BitConverter]::ToUInt32($outb, 4)
            $oh  = [BitConverter]::ToUInt32($outb, 8)
            $cw  = [BitConverter]::ToUInt32($outb, 12)
            $ch  = [BitConverter]::ToUInt32($outb, 16)
            $bd  = [BitConverter]::ToUInt32($outb, 20)
            $ob  = [BitConverter]::ToUInt32($outb, 28)
            $fd  = [BitConverter]::ToUInt32($outb, 40)
            $iq  = [BitConverter]::ToUInt32($outb, 44)
            $nz = 0; $ysum = [uint64]0
            for ($i = 0; $i -lt $ob; $i++) {
                $b = $outb[48 + $i]
                if ($b -ne 0) { $nz++ }
                if ($i -lt ($ow * $oh)) { $ysum += $b }
            }
            $yavg = if (($ow * $oh) -gt 0) { [uint32]($ysum / ($ow * $oh)) } else { 0 }
            Write-Host ("DECODE_H264 ok=$ok3 st=$dst out=${ow}x${oh} crop=${cw}x${ch} depth=$bd bytes=$ob nonzero=$nz y_avg=$yavg frames=$fd irqs=$iq")
            $creq = New-Object byte[] 8
            [Array]::Copy([BitConverter]::GetBytes([uint32]$sh), 0, $creq, 0, 4)
            [void][IrisApi]::DeviceIoControl($h, 0x00222010, $creq, 8, $null, 0, [ref]$ret, [IntPtr]::Zero)
        }
    }
    [void][IrisApi]::CloseHandle($h)
}
Write-Host "=== tb710_iris.log ==="
Get-Content C:\Users\Public\tb710_iris.log
