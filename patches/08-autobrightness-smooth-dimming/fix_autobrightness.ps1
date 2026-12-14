#Requires -Version 5.1
param(
    [switch]$NoPrompt,
    [switch]$Rollback
)
$ErrorActionPreference = 'Stop'

try { & "$env:SystemRoot\System32\chcp.com" 65001 | Out-Null } catch {}
[Console]::InputEncoding  = [System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding           = [System.Text.UTF8Encoding]::new($false)

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host '需要管理员权限，正在请求 UAC 提权...' -ForegroundColor Yellow
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
    if ($NoPrompt) { $argList += '-NoPrompt' }
    if ($Rollback) { $argList += '-Rollback' }
    $p = Start-Process -FilePath 'powershell.exe' -ArgumentList $argList -Verb RunAs -PassThru -Wait
    exit $p.ExitCode
}

$Src             = $PSScriptRoot
$TargetSnsVer    = '2.0.0.11'
$TargetGpuVer    = '1.0.16.3'
$SnsHwId         = 'ROOT\TB710SENSORS'
$HidClassGuid    = [Guid]'745a17a0-74d3-11d0-b6fe-00a0c90f57da'
$BackupRoot      = 'C:\ProgramData\TB710FU_Patches\autobrightness_smooth_20261213\backup'
$StateFile       = Join-Path $BackupRoot 'state_backup.json'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class TbAbPatchApi {
    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVINFO_DATA {
        public uint cbSize;
        public Guid ClassGuid;
        public uint DevInst;
        public IntPtr Reserved;
    }

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid ClassGuid, IntPtr hwndParent);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool SetupDiCreateDeviceInfoW(
        IntPtr DeviceInfoSet, string DeviceName, ref Guid ClassGuid,
        string DeviceDescription, IntPtr hwndParent, uint CreationFlags,
        ref SP_DEVINFO_DATA DeviceInfoData);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool SetupDiSetDeviceRegistryPropertyW(
        IntPtr DeviceInfoSet, ref SP_DEVINFO_DATA DeviceInfoData,
        uint Property, byte[] PropertyBuffer, uint PropertyBufferSize);

    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiCallClassInstaller(
        uint InstallFunction, IntPtr DeviceInfoSet, ref SP_DEVINFO_DATA DeviceInfoData);

    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiDestroyDeviceInfoList(IntPtr DeviceInfoSet);

    [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool UpdateDriverForPlugAndPlayDevicesW(
        IntPtr hwndParent, string HardwareId, string FullInfPath,
        uint InstallFlags, out bool bRebootRequired);
}
'@

function Log([string]$Msg, [string]$Color = 'White') {
    Write-Host ("[{0}] {1}" -f (Get-Date -Format 'HH:mm:ss'), $Msg) -ForegroundColor $Color
}

function Run-Native([string]$Exe, [string[]]$ArgsList) {
    $oldEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = (& $Exe @ArgsList 2>&1 | Out-String)
        return [pscustomobject]@{ Code = $LASTEXITCODE; Out = $out.Trim() }
    } finally {
        $ErrorActionPreference = $oldEap
    }
}

function Get-PnpDriverInfo([string]$MatchMode, [string]$Pattern) {
    $dev = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
        if ($MatchMode -eq 'HwId') {
            ($_.HardwareID -contains $Pattern) -or ($_.FriendlyName -like '*TB710FU Sensors*')
        } else {
            $_.InstanceId -like $Pattern
        }
    } | Select-Object -First 1
    if (-not $dev) { return $null }
    $inf = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName 'DEVPKEY_Device_DriverInfPath' -ErrorAction SilentlyContinue).Data
    $ver = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName 'DEVPKEY_Device_DriverVersion' -ErrorAction SilentlyContinue).Data
    return [pscustomobject]@{
        Name       = $dev.FriendlyName
        Status     = $dev.Status
        InstanceId = $dev.InstanceId
        Inf        = $inf
        Version    = $ver
    }
}

function Ensure-TestSignCert {
    $certName = 'CN=TB710FU-WOA-TestSign'
    $cert = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue |
        Where-Object { $_.Subject -eq $certName -and $_.HasPrivateKey } | Select-Object -First 1
    if (-not $cert) {
        $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $certName `
            -CertStoreLocation Cert:\LocalMachine\My -KeyUsage DigitalSignature -KeyExportPolicy Exportable `
            -NotAfter (Get-Date).AddYears(10)
    }
    if (-not $env:TEMP -or -not (Test-Path $env:TEMP)) { $env:TEMP = 'C:\Windows\Temp' }
    $cerPath = Join-Path $env:TEMP 'tb710fu_testsign.cer'
    [System.IO.File]::WriteAllBytes($cerPath, $cert.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
    foreach ($storeName in @('Root', 'TrustedPublisher')) {
        $exists = Get-ChildItem "Cert:\LocalMachine\$storeName" -ErrorAction SilentlyContinue |
            Where-Object { $_.Thumbprint -eq $cert.Thumbprint }
        if (-not $exists) {
            $r = Run-Native 'certutil.exe' @('-addstore', '-f', $storeName, $cerPath)
            if ($r.Code -ne 0) {
                $st = New-Object System.Security.Cryptography.X509Certificates.X509Store($storeName, 'LocalMachine')
                $st.Open([System.Security.Cryptography.X509Certificates.OpenFlags]::ReadWrite)
                $st.Add($cert)
                $st.Close()
            }
        }
    }
    Remove-Item -LiteralPath $cerPath -Force -ErrorAction SilentlyContinue
    return $cert
}

function Find-ExistingUmd([string]$FileName, [bool]$Is32Bit) {
    $sysDir = if ($Is32Bit) { 'C:\Windows\SysWOW64' } else { 'C:\Windows\System32' }
    $cands = New-Object System.Collections.Generic.List[string]
    $cands.Add((Join-Path $sysDir $FileName))
    Get-ChildItem 'C:\Windows\System32\DriverStore\FileRepository' -Directory -Filter 'adreno750.inf*' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | ForEach-Object {
            $cands.Add((Join-Path $_.FullName $FileName))
        }
    $cands.Add((Join-Path 'C:\TB710_DRIVERS\Adreno750\driver' $FileName))
    foreach ($p in $cands) {
        if (Test-Path -LiteralPath $p) { return $p }
    }
    return $null
}

function Remove-DriverVersion([string]$InfRegex, [string]$Ver, [string]$Label) {
    $enumTxt = (Run-Native 'pnputil.exe' @('/enum-drivers')).Out
    $removed = 0
    foreach ($blk in ($enumTxt -split '(?:\r?\n){2,}')) {
        if ($blk -match $InfRegex -and $blk -match [regex]::Escape($Ver) -and $blk -match '(oem\d+\.inf)') {
            $oem = $Matches[1]
            $r = Run-Native 'pnputil.exe' @('/delete-driver', $oem, '/uninstall', '/force')
            Log "  已卸载并移除 $Label $Ver ($oem, rc=$($r.Code))" 'Yellow'
            $removed++
        }
    }
    if ($removed -eq 0) {
        Log "  未在 DriverStore 中找到 $Label $Ver 驱动包。" 'Gray'
    }
    return $removed
}

function Invoke-Rollback {
    Log '=== TB710FU 自动亮度与平滑调光修复回滚 ===' 'Cyan'
    $r1 = Remove-DriverVersion 'tb710sensors\.inf' $TargetSnsVer 'tb710sensors'
    $r2 = Remove-DriverVersion 'adreno750\.inf'    $TargetGpuVer 'Adreno750'
    $total = $r1 + $r2
    if ($total -gt 0) {
        $null = Run-Native 'pnputil.exe' @('/scan-devices')
        $curSns = Get-PnpDriverInfo 'HwId' $SnsHwId
        $curGpu = Get-PnpDriverInfo 'Inst' 'ACPI\QCOM0750*'
        if ($curSns) { Log "  回滚后 tb710sensors: Ver=$($curSns.Version) Inf=$($curSns.Inf) Status=$($curSns.Status)" 'Green' }
        if ($curGpu) { Log "  回滚后 Adreno750   : Ver=$($curGpu.Version) Inf=$($curGpu.Inf) Status=$($curGpu.Status)" 'Green' }
        Log '  回滚完成，请重启平板以恢复原始传感器与显示状态。' 'Green'
    }
    if (-not $NoPrompt -and $total -gt 0) {
        $ans = Read-Host '是否立即重启平板？(Y/N)'
        if ($ans -match '^[Yy]') {
            Start-Process 'shutdown.exe' -ArgumentList '/r /t 2 /f'
        }
    }
}

try {
    if ($Rollback) {
        Invoke-Rollback
        exit 0
    }

    Log "=== TB710FU WoA 自动亮度与 12-bit 平滑调光修复补丁 ===" 'Cyan'
    Log "    tb710sensors v$TargetSnsVer + Adreno750 v$TargetGpuVer" 'Cyan'

    $ExpectedHashes = @{
        'tb710sensors.sys' = 'A30043AD55CE1EB03C2FB9FA1C450AE16995811D6C88370C74E754C76521CC1E'
        'tb710sensors.inf' = '9E0295709D4B9381B6B303D83707DBFFA550A4276CF122FBBA578FA9EE2A601D'
        'Adreno750.sys'    = 'E29A9B58D636AA5CCBC10E66030C01377581998C17C8E1F561205AA628187B4A'
        'Adreno750.inf'    = '16CD2CD43C275B61149DCBCCFDC707B6D301C66DE0AE41A2548B726C6E2C043B'
    }
    foreach ($rel in $ExpectedHashes.Keys) {
        $full = Join-Path $Src $rel
        if (-not (Test-Path -LiteralPath $full)) {
            throw "缺少补丁文件: $rel（请先完整解压压缩包再运行）"
        }
        $got = (Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash.ToUpper()
        if ($got -ne $ExpectedHashes[$rel]) {
            throw "文件完整性校验失败 $rel : got=$got"
        }
    }
    Log '[1/5] 补丁文件 SHA-256 校验通过。' 'Green'

    $bootOpts = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control' -Name 'SystemStartOptions' -ErrorAction SilentlyContinue).SystemStartOptions
    if ($bootOpts -and $bootOpts -notmatch 'TESTSIGNING') {
        Log '  [警告] 未检测到 TESTSIGNING 启动参数，若驱动加载失败请先开启测试签名模式。' 'Yellow'
    }

    $preSns = Get-PnpDriverInfo 'HwId' $SnsHwId
    $preGpu = Get-PnpDriverInfo 'Inst' 'ACPI\QCOM0750*'
    if (-not (Test-Path -LiteralPath $StateFile)) {
        New-Item -ItemType Directory -Force -Path $BackupRoot | Out-Null
        $state = [ordered]@{
            CreatedAt      = (Get-Date -Format 'o')
            PreSensorsVer  = if ($preSns) { $preSns.Version } else { $null }
            PreSensorsInf  = if ($preSns) { $preSns.Inf }     else { $null }
            PreAdrenoVer   = if ($preGpu) { $preGpu.Version } else { $null }
            PreAdrenoInf   = if ($preGpu) { $preGpu.Inf }     else { $null }
        }
        [System.IO.File]::WriteAllText($StateFile, ($state | ConvertTo-Json -Depth 3), [System.Text.UTF8Encoding]::new($false))
        if (Test-Path -LiteralPath 'C:\Windows\System32\drivers\Adreno750.sys') {
            Copy-Item -LiteralPath 'C:\Windows\System32\drivers\Adreno750.sys' -Destination (Join-Path $BackupRoot 'Adreno750.sys.bak') -Force
        }
        Log "  已备份当前驱动信息至 $BackupRoot (Sensors=$($state.PreSensorsVer), Adreno=$($state.PreAdrenoVer))" 'Gray'
    }

    $cert = Ensure-TestSignCert
    Log "[2/5] 使用测试签名证书: $($cert.Subject)" 'Gray'

    # ---- Install tb710sensors v2.0.0.11 ----
    $snsStage = Join-Path $env:TEMP 'tb710_autobright_sns_stage'
    if (Test-Path -LiteralPath $snsStage) { Remove-Item -Recurse -Force $snsStage }
    New-Item -ItemType Directory -Force -Path $snsStage | Out-Null
    try {
        Copy-Item -LiteralPath (Join-Path $Src 'tb710sensors.sys') -Destination (Join-Path $snsStage 'tb710sensors.sys') -Force
        Copy-Item -LiteralPath (Join-Path $Src 'tb710sensors.inf') -Destination (Join-Path $snsStage 'tb710sensors.inf') -Force

        $sigSns = Set-AuthenticodeSignature -FilePath (Join-Path $snsStage 'tb710sensors.sys') -Certificate $cert -HashAlgorithm SHA256
        if ($sigSns.Status -ne 'Valid') { throw "tb710sensors.sys 签名失败: $($sigSns.Status)" }
        $snsCat = Join-Path $snsStage 'tb710sensors.cat'
        New-FileCatalog -Path $snsStage -CatalogFilePath $snsCat -CatalogVersion 2 | Out-Null
        $sigSnsCat = Set-AuthenticodeSignature -FilePath $snsCat -Certificate $cert -HashAlgorithm SHA256
        if ($sigSnsCat.Status -ne 'Valid') { throw "tb710sensors.cat 签名失败: $($sigSnsCat.Status)" }

        if (-not $preSns) {
            Log "  未检测到 $SnsHwId 设备节点，正在创建..." 'Yellow'
            $hSet = [TbAbPatchApi]::SetupDiCreateDeviceInfoList([ref]$HidClassGuid, [IntPtr]::Zero)
            if ($hSet -eq [IntPtr](-1)) { throw "SetupDiCreateDeviceInfoList 失败: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
            try {
                $devData = New-Object TbAbPatchApi+SP_DEVINFO_DATA
                $devData.cbSize = [uint32][Runtime.InteropServices.Marshal]::SizeOf($devData)
                if (-not [TbAbPatchApi]::SetupDiCreateDeviceInfoW($hSet, 'HIDClass', [ref]$HidClassGuid, 'Lenovo TB710FU Sensors', [IntPtr]::Zero, 1, [ref]$devData)) {
                    throw "SetupDiCreateDeviceInfoW 失败: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
                }
                $hwBytes = [Text.Encoding]::Unicode.GetBytes($SnsHwId + "`0`0")
                if (-not [TbAbPatchApi]::SetupDiSetDeviceRegistryPropertyW($hSet, [ref]$devData, 1, $hwBytes, [uint32]$hwBytes.Length)) {
                    throw "SetupDiSetDeviceRegistryPropertyW 失败: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
                }
                if (-not [TbAbPatchApi]::SetupDiCallClassInstaller(0x19, $hSet, [ref]$devData)) {
                    throw "SetupDiCallClassInstaller 失败: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
                }
            } finally {
                [void][TbAbPatchApi]::SetupDiDestroyDeviceInfoList($hSet)
            }
        }

        Log "[3/5] 正在安装传感器驱动 tb710sensors v$TargetSnsVer..." 'Cyan'
        $snsInf = Join-Path $snsStage 'tb710sensors.inf'
        $pnp1 = Run-Native 'pnputil.exe' @('/add-driver', $snsInf)
        if ($pnp1.Out) { Write-Host $pnp1.Out -ForegroundColor DarkGray }
        if ($pnp1.Code -ne 0 -and $pnp1.Code -ne 3010 -and $pnp1.Code -ne 259) {
            throw "tb710sensors pnputil 添加失败 (rc=$($pnp1.Code))"
        }
        $snsReboot = $false
        $okSns = [TbAbPatchApi]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $SnsHwId, $snsInf, 1, [ref]$snsReboot)
        if (-not $okSns) {
            throw "tb710sensors 驱动更新失败 (err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
        }
        Log "  tb710sensors 更新完成 (reboot=$snsReboot)" 'Green'
    } finally {
        Remove-Item -Recurse -Force $snsStage -ErrorAction SilentlyContinue
    }

    # ---- Install Adreno750 v1.0.16.3 (preserving existing 64/32-bit UMDs) ----
    $gpuStage = Join-Path $env:TEMP 'tb710_autobright_gpu_stage'
    if (Test-Path -LiteralPath $gpuStage) { Remove-Item -Recurse -Force $gpuStage }
    New-Item -ItemType Directory -Force -Path $gpuStage | Out-Null
    try {
        Copy-Item -LiteralPath (Join-Path $Src 'Adreno750.inf') -Destination (Join-Path $gpuStage 'Adreno750.inf') -Force
        Copy-Item -LiteralPath (Join-Path $Src 'Adreno750.sys') -Destination (Join-Path $gpuStage 'Adreno750.sys') -Force

        $missing = @()
        foreach ($fn in @('adreno740_d3d11umd.dll', 'adreno740_d3d12umd.dll', 'vulkan_freedreno.dll', 'adreno740_ogl.dll', 'freedreno_icd.aarch64.json')) {
            $p = Find-ExistingUmd $fn $false
            if ($p) { Copy-Item -LiteralPath $p -Destination (Join-Path $gpuStage $fn) -Force } else { $missing += $fn }
        }
        foreach ($fn in @('adreno740_d3d11umd_x86.dll', 'adreno740_d3d12umd_x86.dll', 'vulkan_freedreno_x86.dll', 'adreno740_ogl_x86.dll', 'freedreno_icd.x86.json')) {
            $p = Find-ExistingUmd $fn $true
            if ($p) { Copy-Item -LiteralPath $p -Destination (Join-Path $gpuStage $fn) -Force } else { $missing += $fn }
        }
        if ($missing.Count -gt 0) {
            throw "系统中缺少现有 Adreno 750 UMD 文件，无法组装完整驱动包: $($missing -join ', ')"
        }

        Log "[4/5] 已复用本机 64/32 位 GPU UMD，正在签名并安装 Adreno750 v$TargetGpuVer..." 'Cyan'
        $sigGpu = Set-AuthenticodeSignature -FilePath (Join-Path $gpuStage 'Adreno750.sys') -Certificate $cert -HashAlgorithm SHA256
        if ($sigGpu.Status -ne 'Valid') { throw "Adreno750.sys 签名失败: $($sigGpu.Status)" }
        foreach ($dll in (Get-ChildItem -LiteralPath $gpuStage -Filter '*.dll' -File)) {
            $curSig = Get-AuthenticodeSignature -FilePath $dll.FullName -ErrorAction SilentlyContinue
            if (-not $curSig -or $curSig.Status -ne 'Valid') {
                $sigD = Set-AuthenticodeSignature -FilePath $dll.FullName -Certificate $cert -HashAlgorithm SHA256
                if ($sigD.Status -ne 'Valid') { throw "$($dll.Name) 签名失败: $($sigD.Status)" }
            }
        }
        $gpuCat = Join-Path $gpuStage 'Adreno750.cat'
        New-FileCatalog -Path $gpuStage -CatalogFilePath $gpuCat -CatalogVersion 2 | Out-Null
        $sigGpuCat = Set-AuthenticodeSignature -FilePath $gpuCat -Certificate $cert -HashAlgorithm SHA256
        if ($sigGpuCat.Status -ne 'Valid') { throw "Adreno750.cat 签名失败: $($sigGpuCat.Status)" }

        $pnp2 = Run-Native 'pnputil.exe' @('/add-driver', (Join-Path $gpuStage 'Adreno750.inf'), '/install')
        if ($pnp2.Out) { Write-Host $pnp2.Out -ForegroundColor DarkGray }
        if ($pnp2.Code -ne 0 -and $pnp2.Code -ne 3010 -and $pnp2.Code -ne 259) {
            throw "Adreno750 pnputil 安装失败 (rc=$($pnp2.Code))"
        }
    } finally {
        Remove-Item -Recurse -Force $gpuStage -ErrorAction SilentlyContinue
    }

    # ---- Ensure Windows Adaptive Brightness power policy is enabled on AC & DC ----
    Log '[5/5] 确保当前电源方案已启用自适应亮度 (AC/DC)...' 'Cyan'
    $null = Run-Native 'powercfg.exe' @('/setacvalueindex', 'SCHEME_CURRENT', 'SUB_VIDEO', 'ADAPTBRIGHT', '1')
    $null = Run-Native 'powercfg.exe' @('/setdcvalueindex', 'SCHEME_CURRENT', 'SUB_VIDEO', 'ADAPTBRIGHT', '1')
    $null = Run-Native 'powercfg.exe' @('/setactive', 'SCHEME_CURRENT')

    $postSns = Get-PnpDriverInfo 'HwId' $SnsHwId
    $postGpu = Get-PnpDriverInfo 'Inst' 'ACPI\QCOM0750*'
    Log ("安装成功！tb710sensors: Ver={0} Inf={1} Status={2}" -f $postSns.Version, $postSns.Inf, $postSns.Status) 'Green'
    Log ("安装成功！Adreno750   : Ver={0} Inf={1} Status={2}" -f $postGpu.Version, $postGpu.Inf, $postGpu.Status) 'Green'
    Log '请立即重启一次平板以恢复 ADSP 实时传感流，重启后自动亮度与平滑调光即完全生效。' 'Green'

    if (-not $NoPrompt) {
        $ans = Read-Host '是否立即重启平板使驱动完全生效？(Y/N)'
        if ($ans -match '^[Yy]') {
            Start-Process 'shutdown.exe' -ArgumentList '/r /t 2 /f'
        }
    }
} catch {
    Log "[ERROR] $($_.Exception.Message)" 'Red'
    exit 1
}
