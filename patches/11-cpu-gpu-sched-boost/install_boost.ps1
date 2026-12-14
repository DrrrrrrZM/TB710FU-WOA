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

$Src            = $PSScriptRoot
$TargetPepVer   = '1.2.1'
$TargetTouchVer = '1.0.0.5'
$TargetGpuVer   = '1.0.16.6'
$SchemeGuid     = '78d08d95-ecd9-4f7d-bfea-5ea233381112'
$BalancedGuid   = '381b4222-f694-41f0-9685-ff5bb260df2e'
$BoostDir       = 'C:\TB710_TOOLS'
$BoostExe       = Join-Path $BoostDir 'tb710boost.exe'
$TaskPath       = '\TB710FU\'
$TaskName       = 'LaunchBoost'
$BackupRoot     = 'C:\ProgramData\TB710FU_Patches\sched_boost_20261213\backup'
$StateFile      = Join-Path $BackupRoot 'state_backup.json'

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

function Get-AdrenoPnpInfo {
    $dev = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
        ($_.InstanceId -like 'ACPI\QCOM0750*') -or ($_.InstanceId -like 'ACPI\TB710GPU*')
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

function Get-TouchPnpInfo {
    $dev = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
        $_.InstanceId -like 'ACPI\NVT36532*'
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

function Copy-DriverSafe([string]$SrcFile, [string]$DstFile) {
    $dir = Split-Path -Parent $DstFile
    $leaf = Split-Path -Leaf $DstFile
    Get-ChildItem -LiteralPath $dir -Filter "$leaf.old*" -ErrorAction SilentlyContinue |
        Remove-Item -Force -ErrorAction SilentlyContinue
    if (Test-Path -LiteralPath $DstFile) {
        try {
            Copy-Item -LiteralPath $SrcFile -Destination $DstFile -Force
        } catch {
            Move-Item -LiteralPath $DstFile -Destination ("$DstFile.old" + [DateTime]::Now.Ticks) -Force
            Copy-Item -LiteralPath $SrcFile -Destination $DstFile -Force
        }
    } else {
        Copy-Item -LiteralPath $SrcFile -Destination $DstFile -Force
    }
}

function Read-DwordMap([string]$RegPath) {
    $map = [ordered]@{}
    if (-not (Test-Path -LiteralPath $RegPath)) { return $map }
    $item = Get-ItemProperty -LiteralPath $RegPath -ErrorAction SilentlyContinue
    if (-not $item) { return $map }
    foreach ($prop in $item.PSObject.Properties) {
        if ($prop.Name -like 'PS*') { continue }
        if ($prop.Value -is [int] -or $prop.Value -is [long] -or $prop.Value -is [uint32]) {
            $map[$prop.Name] = [int]$prop.Value
        }
    }
    return $map
}

function Write-DwordMap([string]$RegPath, $Obj) {
    if (-not $Obj) { return }
    if (-not (Test-Path -LiteralPath $RegPath)) {
        New-Item -Path $RegPath -Force | Out-Null
    }
    foreach ($prop in $Obj.PSObject.Properties) {
        Set-ItemProperty -Path $RegPath -Name $prop.Name -Type DWord -Value ([int]$prop.Value)
    }
}

function Get-ActivePowerSchemeGuid {
    $r = Run-Native 'powercfg.exe' @('/getactivescheme')
    $m = [regex]::Match($r.Out, '[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}')
    if ($m.Success) { return $m.Value.ToLower() }
    return $null
}

function Test-PowerSchemeExists([string]$Guid) {
    $r = Run-Native 'powercfg.exe' @('/list')
    return ($r.Out -match [regex]::Escape($Guid))
}

function Get-RegValueOrNull([string]$Path, [string]$Name) {
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    $obj = Get-ItemProperty -LiteralPath $Path -Name $Name -ErrorAction SilentlyContinue
    if ($null -eq $obj) { return $null }
    return $obj.$Name
}

function Read-MmcssTask([string]$Task) {
    $p = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile\Tasks\$Task"
    return [ordered]@{
        SchedulingCategory = Get-RegValueOrNull $p 'Scheduling Category'
        SfioPriority       = Get-RegValueOrNull $p 'SFIO Priority'
        Priority           = Get-RegValueOrNull $p 'Priority'
        GpuPriority        = Get-RegValueOrNull $p 'GPU Priority'
    }
}

function Restore-RegVal([string]$Path, [string]$Name, $Value, [string]$Type) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    if ($null -eq $Value) {
        Remove-ItemProperty -LiteralPath $Path -Name $Name -ErrorAction SilentlyContinue
    } else {
        Set-ItemProperty -Path $Path -Name $Name -Type $Type -Value $Value
    }
}

function Invoke-Rollback {
    Log '=== TB710FU WoA CPU/GPU 调度流畅度优化补丁回滚 ===' 'Cyan'
    $state = $null
    if (Test-Path -LiteralPath $StateFile) {
        $state = Get-Content -LiteralPath $StateFile -Raw -Encoding UTF8 | ConvertFrom-Json
    } else {
        Log '  [提示] 未找到安装备份记录，将执行通用卸载清理。' 'Yellow'
    }

    # 1. Remove Adreno750 v1.0.16.6 & restore MaxGpuMhz
    Log "[1/6] 回滚 Adreno750 v$TargetGpuVer 驱动与 GPU 参数..." 'Cyan'
    $enumTxt = (Run-Native 'pnputil.exe' @('/enum-drivers')).Out
    $removedGpu = 0
    foreach ($blk in ($enumTxt -split '(?:\r?\n){2,}')) {
        if ($blk -match 'adreno750\.inf' -and $blk -match [regex]::Escape($TargetGpuVer) -and $blk -match '(oem\d+\.inf)') {
            $oem = $Matches[1]
            $r = Run-Native 'pnputil.exe' @('/delete-driver', $oem, '/uninstall', '/force')
            Log "  已卸载 Adreno750 $TargetGpuVer ($oem, rc=$($r.Code))" 'Yellow'
            $removedGpu++
        }
    }
    if ($removedGpu -eq 0) {
        Log "  未在 DriverStore 中找到 Adreno750 $TargetGpuVer。" 'Gray'
    }
    $gpuParamReg = 'HKLM:\SYSTEM\CurrentControlSet\Services\Adreno750\Parameters'
    if ($state) {
        if ($null -ne $state.PreMaxGpuMhz) {
            if (-not (Test-Path -LiteralPath $gpuParamReg)) { New-Item -Path $gpuParamReg -Force | Out-Null }
            Set-ItemProperty -Path $gpuParamReg -Name 'MaxGpuMhz' -Type DWord -Value ([int]$state.PreMaxGpuMhz)
        } elseif (Test-Path -LiteralPath $gpuParamReg) {
            Remove-ItemProperty -LiteralPath $gpuParamReg -Name 'MaxGpuMhz' -ErrorAction SilentlyContinue
        }
    } elseif (Test-Path -LiteralPath $gpuParamReg) {
        Remove-ItemProperty -LiteralPath $gpuParamReg -Name 'MaxGpuMhz' -ErrorAction SilentlyContinue
    }

    # 2. Remove tb710touch v1.0.0.5
    Log "[2/6] 回滚 tb710touch v$TargetTouchVer 触控驱动..." 'Cyan'
    $removedTouch = 0
    foreach ($blk in ($enumTxt -split '(?:\r?\n){2,}')) {
        if ($blk -match 'tb710touch\.inf' -and $blk -match [regex]::Escape($TargetTouchVer) -and $blk -match '(oem\d+\.inf)') {
            $oem = $Matches[1]
            $r = Run-Native 'pnputil.exe' @('/delete-driver', $oem, '/uninstall', '/force')
            Log "  已卸载 tb710touch $TargetTouchVer ($oem, rc=$($r.Code))" 'Yellow'
            $removedTouch++
        }
    }
    if ($removedTouch -eq 0) {
        Log "  未在 DriverStore 中找到 tb710touch $TargetTouchVer。" 'Gray'
    }
    if ($removedGpu -gt 0 -or $removedTouch -gt 0) {
        $null = Run-Native 'pnputil.exe' @('/scan-devices')
        Start-Sleep -Seconds 2
    }

    # 3. Roll back tb710pep & restore tb710cpu if previously present
    Log '[3/6] 回滚 tb710pep 并恢复原 CPU 调频驱动状态...' 'Cyan'
    $pepDst = 'C:\Windows\System32\drivers\tb710pep.sys'
    $pepBak = Join-Path $BackupRoot 'tb710pep.sys.bak'
    $pepReg = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710pep'
    if ($state -and $state.HadTb710Pep -and (Test-Path -LiteralPath $pepBak)) {
        Copy-DriverSafe $pepBak $pepDst
        $pepStart = if ($null -ne $state.Tb710PepStart) { [int]$state.Tb710PepStart } else { 1 }
        if (Test-Path -LiteralPath $pepReg) {
            Set-ItemProperty -Path $pepReg -Name 'Start' -Type DWord -Value $pepStart
            $paramPath = "$pepReg\Parameters"
            if (Test-Path -LiteralPath $paramPath) {
                Remove-Item -LiteralPath $paramPath -Recurse -Force -ErrorAction SilentlyContinue
            }
            Write-DwordMap $paramPath $state.Tb710PepParams
        }
        Log '  已恢复安装前版本的 tb710pep.sys 与参数（重启生效）。' 'Yellow'
    } else {
        if (Test-Path -LiteralPath $pepReg) {
            Set-ItemProperty -Path $pepReg -Name 'Start' -Type DWord -Value 4
        }
        $rDel = Run-Native 'sc.exe' @('delete', 'tb710pep')
        Remove-Item -LiteralPath $pepDst -Force -ErrorAction SilentlyContinue
        Log "  已禁用并移除 tb710pep 服务 (sc rc=$($rDel.Code))。" 'Yellow'
    }

    $cpuDst = 'C:\Windows\System32\drivers\tb710cpu.sys'
    $cpuBak = Join-Path $BackupRoot 'tb710cpu.sys.bak'
    if ($state -and $state.HadTb710Cpu -and (Test-Path -LiteralPath $cpuBak)) {
        Copy-DriverSafe $cpuBak $cpuDst
        $cpuReg = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710cpu'
        if (-not (Test-Path -LiteralPath $cpuReg)) { New-Item -Path $cpuReg -Force | Out-Null }
        $cpuStart = if ($null -ne $state.Tb710CpuStart) { [int]$state.Tb710CpuStart } else { 2 }
        $cpuDisp  = if ($state.Tb710CpuDisplayName) { [string]$state.Tb710CpuDisplayName } else { 'Lenovo TB710FU CPU/L3/DDR Frequency Governor (SM8650)' }
        Set-ItemProperty -Path $cpuReg -Name 'Type'         -Type DWord        -Value 1
        Set-ItemProperty -Path $cpuReg -Name 'Start'        -Type DWord        -Value $cpuStart
        Set-ItemProperty -Path $cpuReg -Name 'ErrorControl' -Type DWord        -Value 0
        Set-ItemProperty -Path $cpuReg -Name 'DisplayName'  -Type String       -Value $cpuDisp
        Set-ItemProperty -Path $cpuReg -Name 'ImagePath'    -Type ExpandString -Value 'system32\drivers\tb710cpu.sys'
        Write-DwordMap "$cpuReg\Parameters" $state.Tb710CpuParams
        Log "  已恢复原 tb710cpu.sys 与服务配置 (Start=$cpuStart，重启生效)。" 'Green'
    }

    # 4. Remove tb710boost.exe & scheduled task
    Log '[4/6] 停止并移除前台切换提频守护进程 (tb710boost.exe)...' 'Cyan'
    Get-Process -Name 'tb710boost' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Unregister-ScheduledTask -TaskPath $TaskPath -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $BoostExe -Force -ErrorAction SilentlyContinue
    if ((Test-Path -LiteralPath $BoostDir) -and -not (Get-ChildItem -LiteralPath $BoostDir -ErrorAction SilentlyContinue)) {
        Remove-Item -LiteralPath $BoostDir -Force -ErrorAction SilentlyContinue
    }
    Log '  已移除 \TB710FU\LaunchBoost 计划任务与 tb710boost.exe。' 'Yellow'

    # 5. Restore power scheme
    Log '[5/6] 恢复原电源方案...' 'Cyan'
    $restoreGuid = $BalancedGuid
    if ($state -and $state.PrePowerSchemeGuid -and ($state.PrePowerSchemeGuid.ToLower() -ne $SchemeGuid)) {
        if (Test-PowerSchemeExists $state.PrePowerSchemeGuid) {
            $restoreGuid = $state.PrePowerSchemeGuid
        }
    }
    $rAct = Run-Native 'powercfg.exe' @('/setactive', $restoreGuid)
    Log "  已切换回电源方案: $restoreGuid (rc=$($rAct.Code))" 'Yellow'
    if (Test-PowerSchemeExists $SchemeGuid) {
        $null = Run-Native 'powercfg.exe' @('/delete', $SchemeGuid)
        Log "  已删除 TB710FU Smooth-Balanced 电源方案 ($SchemeGuid)。" 'Gray'
    }

    # 6. Restore registry, MMCSS, and Defender preferences
    Log '[6/6] 恢复注册表、MMCSS 与 Defender 原始配置...' 'Cyan'
    if ($state) {
        Restore-RegVal 'HKLM:\SYSTEM\CurrentControlSet\Control\PriorityControl' 'Win32PrioritySeparation' $state.PreWin32PrioritySeparation 'DWord'
        Restore-RegVal 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile' 'SystemResponsiveness' $state.PreSystemResponsiveness 'DWord'
        foreach ($tName in @('Window Manager', 'Games')) {
            $orig = $state.PreMmcss.$tName
            if ($orig) {
                $tp = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile\Tasks\$tName"
                Restore-RegVal $tp 'Scheduling Category' $orig.SchedulingCategory 'String'
                Restore-RegVal $tp 'SFIO Priority'       $orig.SfioPriority       'String'
                Restore-RegVal $tp 'Priority'            $orig.Priority           'DWord'
                Restore-RegVal $tp 'GPU Priority'        $orig.GpuPriority        'DWord'
            }
        }
        if ($state.PreDefender -and $state.PreDefender.Available) {
            try {
                if ($null -ne $state.PreDefender.ScanAvgCPULoadFactor) {
                    Set-MpPreference -ScanAvgCPULoadFactor ([byte]$state.PreDefender.ScanAvgCPULoadFactor) -ErrorAction Stop
                }
                if ($null -ne $state.PreDefender.EnableLowCpuPriority) {
                    Set-MpPreference -EnableLowCpuPriority ([bool]$state.PreDefender.EnableLowCpuPriority) -ErrorAction Stop
                }
            } catch {
                Log "  [提示] 跳过 Defender 恢复: $($_.Exception.Message)" 'Gray'
            }
        }
    } else {
        Set-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\PriorityControl' -Name 'Win32PrioritySeparation' -Type DWord -Value 2
        Set-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile' -Name 'SystemResponsiveness' -Type DWord -Value 20
        try { Set-MpPreference -ScanAvgCPULoadFactor 50 -EnableLowCpuPriority $false -ErrorAction SilentlyContinue } catch {}
    }

    Log '回滚完成，请立即重启平板使所有驱动和调度配置完全还原。' 'Green'
    if (-not $NoPrompt) {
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

    Log '=== TB710FU WoA CPU/GPU 调度流畅度与触控提频深度优化补丁 (2026-12-13) ===' 'Cyan'
    Log "    tb710pep v$TargetPepVer + tb710boost + tb710touch v$TargetTouchVer + Adreno750 v$TargetGpuVer (231-903 MHz)" 'Cyan'

    $ExpectedHashes = [ordered]@{
        'tb710pep.sys'   = 'DA94E8D41DB5A0AF3805BA32800C2154389B42217EACA6C66E2E67A34D343429'
        'tb710boost.exe' = 'C942B2C056B4A487000B8AB7B9BDD69C29FBAB4DF9E566B935EE38AA898CE7FE'
        'tb710touch.sys' = 'DA7DD1A363189E02050E1F7BBD06700EC89FDEFE0C2F63179AB784E06160FBC7'
        'tb710touch.inf' = '673D995B03D6686885EE872C86069C5A66A1E16213E3876BC472C9C4DAFAEEDA'
        'Adreno750.sys'  = 'C0E44D2B9447F81F33E11EAB80CBB1A762F6E6666A737217D8346ED4CCB2FCCB'
        'Adreno750.inf'  = '2461075773547C64DE52EAE4ABA819BA447A48336F44175969019C09C59EAC2B'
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
    Log '[预检] 全部 6 个补丁文件 SHA-256 校验通过。' 'Green'

    $bootOpts = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control' -Name 'SystemStartOptions' -ErrorAction SilentlyContinue).SystemStartOptions
    if ($bootOpts -and $bootOpts -notmatch 'TESTSIGNING') {
        Log '  [警告] 未检测到 TESTSIGNING 启动参数，若驱动加载失败请先开启测试签名模式。' 'Yellow'
    }

    $preGpu   = Get-AdrenoPnpInfo
    $preTouch = Get-TouchPnpInfo
    if (-not $preGpu) {
        throw '未检测到 ACPI\QCOM0750 / TB710GPU 显卡节点，请确认本机为 TB710FU WoA 系统且已安装基础显卡驱动。'
    }
    if (-not $preTouch) {
        throw '未检测到 ACPI\NVT36532 触控设备节点，请确认本机为 TB710FU WoA 系统。'
    }

    # Locate all 10 existing Adreno750 companion UMDs (preserves Patch #10 Mesa 27.0 Vulkan GPU util & all D3D/OGL UMDs)
    $reusedUmds = [ordered]@{}
    $missingUmd = @()
    foreach ($fn in @('adreno740_d3d11umd.dll', 'adreno740_d3d12umd.dll', 'vulkan_freedreno.dll', 'adreno740_ogl.dll', 'freedreno_icd.aarch64.json')) {
        $p = Find-ExistingUmd $fn $false
        if ($p) { $reusedUmds[$fn] = $p } else { $missingUmd += $fn }
    }
    foreach ($fn in @('adreno740_d3d11umd_x86.dll', 'adreno740_d3d12umd_x86.dll', 'vulkan_freedreno_x86.dll', 'adreno740_ogl_x86.dll', 'freedreno_icd.x86.json')) {
        $p = Find-ExistingUmd $fn $true
        if ($p) { $reusedUmds[$fn] = $p } else { $missingUmd += $fn }
    }
    if ($missingUmd.Count -gt 0) {
        throw "系统中缺少现有 Adreno 750 UMD 文件，无法组装驱动包: $($missingUmd -join ', ')"
    }

    # One-time pre-patch backup
    if (-not (Test-Path -LiteralPath $StateFile)) {
        New-Item -ItemType Directory -Force -Path $BackupRoot | Out-Null
        $cpuReg   = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710cpu'
        $pepReg   = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710pep'
        $cpuProps = Get-ItemProperty -LiteralPath $cpuReg -ErrorAction SilentlyContinue
        $pepProps = Get-ItemProperty -LiteralPath $pepReg -ErrorAction SilentlyContinue

        foreach ($drv in @('Adreno750.sys', 'tb710touch.sys', 'tb710pep.sys', 'tb710cpu.sys')) {
            $srcDrv = Join-Path 'C:\Windows\System32\drivers' $drv
            if (Test-Path -LiteralPath $srcDrv) {
                Copy-Item -LiteralPath $srcDrv -Destination (Join-Path $BackupRoot "$drv.bak") -Force
            }
        }

        $defState = [ordered]@{ Available = $false; ScanAvgCPULoadFactor = $null; EnableLowCpuPriority = $null }
        try {
            $mp = Get-MpPreference -ErrorAction Stop
            $defState.Available = $true
            $defState.ScanAvgCPULoadFactor = [int]$mp.ScanAvgCPULoadFactor
            $defState.EnableLowCpuPriority = [bool]$mp.EnableLowCpuPriority
        } catch {}

        $state = [ordered]@{
            CreatedAt                   = (Get-Date -Format 'o')
            PreAdrenoVer                = $preGpu.Version
            PreAdrenoInf                = $preGpu.Inf
            PreMaxGpuMhz                = Get-RegValueOrNull 'HKLM:\SYSTEM\CurrentControlSet\Services\Adreno750\Parameters' 'MaxGpuMhz'
            PreTouchVer                 = $preTouch.Version
            PreTouchInf                 = $preTouch.Inf
            HadTb710Cpu                 = [bool]($null -ne $cpuProps)
            Tb710CpuStart               = if ($cpuProps) { [int]$cpuProps.Start } else { $null }
            Tb710CpuDisplayName         = if ($cpuProps) { [string]$cpuProps.DisplayName } else { $null }
            Tb710CpuParams              = Read-DwordMap "$cpuReg\Parameters"
            HadTb710Pep                 = [bool]($null -ne $pepProps)
            Tb710PepStart               = if ($pepProps) { [int]$pepProps.Start } else { $null }
            Tb710PepParams              = Read-DwordMap "$pepReg\Parameters"
            PrePowerSchemeGuid          = Get-ActivePowerSchemeGuid
            PreWin32PrioritySeparation  = Get-RegValueOrNull 'HKLM:\SYSTEM\CurrentControlSet\Control\PriorityControl' 'Win32PrioritySeparation'
            PreSystemResponsiveness     = Get-RegValueOrNull 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile' 'SystemResponsiveness'
            PreMmcss                    = [ordered]@{
                'Window Manager' = Read-MmcssTask 'Window Manager'
                'Games'          = Read-MmcssTask 'Games'
            }
            PreDefender                 = $defState
        }
        [System.IO.File]::WriteAllText($StateFile, ($state | ConvertTo-Json -Depth 5), [System.Text.UTF8Encoding]::new($false))
        Log "  已备份安装前全部驱动与系统配置至 $BackupRoot" 'Gray'
    }

    $cert = Ensure-TestSignCert
    Log "  使用测试签名证书: $($cert.Subject)" 'Gray'

    # [1/6] CPU PEP tb710pep.sys v1.2.1 (and cleanly remove legacy tb710cpu.sys if present)
    Log "[1/6] 安装原生 CPU 调频与提频引擎 tb710pep.sys v$TargetPepVer..." 'Cyan'
    $hadCpuSvc = Test-Path -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710cpu'
    $cpuSysDst = 'C:\Windows\System32\drivers\tb710cpu.sys'
    if ($hadCpuSvc -or (Test-Path -LiteralPath $cpuSysDst)) {
        $null = Run-Native 'sc.exe' @('stop', 'tb710cpu')
        Start-Sleep -Milliseconds 500
        $null = Run-Native 'sc.exe' @('delete', 'tb710cpu')
        if (Test-Path -LiteralPath $cpuSysDst) {
            try { Remove-Item -LiteralPath $cpuSysDst -Force }
            catch { Move-Item -LiteralPath $cpuSysDst -Destination ("$cpuSysDst.old" + [DateTime]::Now.Ticks) -Force }
        }
        Log '  已自动卸载旧版轮询驱动 tb710cpu.sys，避免双驱动冲突。' 'Gray'
    }

    $pepTmp = Join-Path $env:TEMP 'tb710pep_v121_signed.sys'
    try {
        Copy-Item -LiteralPath (Join-Path $Src 'tb710pep.sys') -Destination $pepTmp -Force
        $sigPep = Set-AuthenticodeSignature -FilePath $pepTmp -Certificate $cert -HashAlgorithm SHA256
        if ($sigPep.Status -ne 'Valid') { throw "tb710pep.sys 签名失败: $($sigPep.Status)" }
        Copy-DriverSafe $pepTmp 'C:\Windows\System32\drivers\tb710pep.sys'
    } finally {
        Remove-Item -LiteralPath $pepTmp -Force -ErrorAction SilentlyContinue
    }

    $qPep = Run-Native 'sc.exe' @('query', 'tb710pep')
    if ($qPep.Code -ne 0) {
        $rPep = Run-Native 'sc.exe' @(
            'create', 'tb710pep', 'type=', 'kernel', 'start=', 'system', 'error=', 'ignore',
            'group=', 'Base', 'binPath=', 'System32\drivers\tb710pep.sys',
            'DisplayName=', 'Lenovo TB710FU Native PPM PEP (SM8650)'
        )
    } else {
        $rPep = Run-Native 'sc.exe' @(
            'config', 'tb710pep', 'type=', 'kernel', 'start=', 'system', 'error=', 'ignore',
            'group=', 'Base', 'binPath=', 'System32\drivers\tb710pep.sys',
            'DisplayName=', 'Lenovo TB710FU Native PPM PEP (SM8650)'
        )
    }
    if ($rPep.Code -eq 1072) {
        throw 'tb710pep 服务正处于等待删除状态（刚执行过回滚尚未重启），请先重启平板后再运行安装。'
    }
    if ($rPep.Code -ne 0) { throw "配置 tb710pep 服务失败 (rc=$($rPep.Code)): $($rPep.Out)" }

    $pepParamReg = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710pep\Parameters'
    if (-not (Test-Path -LiteralPath $pepParamReg)) { New-Item -Path $pepParamReg -Force | Out-Null }
    Set-ItemProperty -Path $pepParamReg -Name 'Disable'     -Type DWord -Value 0
    Set-ItemProperty -Path $pepParamReg -Name 'ScaleL3'     -Type DWord -Value 1
    Set-ItemProperty -Path $pepParamReg -Name 'ScaleDdr'    -Type DWord -Value 0
    Set-ItemProperty -Path $pepParamReg -Name 'ThermalCap'  -Type DWord -Value 1
    Set-ItemProperty -Path $pepParamReg -Name 'MaxTempC'    -Type DWord -Value 80
    Set-ItemProperty -Path $pepParamReg -Name 'TouchBoost'  -Type DWord -Value 1
    Set-ItemProperty -Path $pepParamReg -Name 'LaunchBoost' -Type DWord -Value 1
    Set-ItemProperty -Path $pepParamReg -Name 'HeteroScale' -Type DWord -Value 1
    Log "  tb710pep v$TargetPepVer 已部署（ScaleDdr=0 防 ADSP 假死, TouchBoost/LaunchBoost+GPU 广播已开启）。" 'Green'

    # [2/6] TouchBoost driver tb710touch.sys v1.0.0.5
    Log "[2/6] 签名并安装触控提频驱动 tb710touch v$TargetTouchVer..." 'Cyan'
    $touchStage = Join-Path $env:TEMP 'tb710_sched_touch_stage'
    if (Test-Path -LiteralPath $touchStage) { Remove-Item -Recurse -Force $touchStage }
    New-Item -ItemType Directory -Force -Path $touchStage | Out-Null
    try {
        Copy-Item -LiteralPath (Join-Path $Src 'tb710touch.inf') -Destination (Join-Path $touchStage 'tb710touch.inf') -Force
        Copy-Item -LiteralPath (Join-Path $Src 'tb710touch.sys') -Destination (Join-Path $touchStage 'tb710touch.sys') -Force
        $sigT = Set-AuthenticodeSignature -FilePath (Join-Path $touchStage 'tb710touch.sys') -Certificate $cert -HashAlgorithm SHA256
        if ($sigT.Status -ne 'Valid') { throw "tb710touch.sys 签名失败: $($sigT.Status)" }
        $tCat = Join-Path $touchStage 'tb710touch.cat'
        New-FileCatalog -Path $touchStage -CatalogFilePath $tCat -CatalogVersion 2 | Out-Null
        $sigTCat = Set-AuthenticodeSignature -FilePath $tCat -Certificate $cert -HashAlgorithm SHA256
        if ($sigTCat.Status -ne 'Valid') { throw "tb710touch.cat 签名失败: $($sigTCat.Status)" }

        $tInf = Join-Path $touchStage 'tb710touch.inf'
        $pnpT = Run-Native 'pnputil.exe' @('/add-driver', $tInf, '/install')
        if ($pnpT.Out) { Write-Host $pnpT.Out -ForegroundColor DarkGray }
        if ($pnpT.Code -ne 0 -and $pnpT.Code -ne 3010 -and $pnpT.Code -ne 259) {
            throw "tb710touch pnputil 安装失败 (rc=$($pnpT.Code))"
        }
        Start-Sleep -Seconds 1
        $postTouch = Get-TouchPnpInfo
        if (-not $postTouch -or $postTouch.Version -ne $TargetTouchVer) {
            Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TbTouchUpNative {
    [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr hwndParent, string HardwareId, string FullInfPath, uint InstallFlags, out bool bRebootRequired);
}
'@ -ErrorAction SilentlyContinue
            $rb = $false
            $null = [TbTouchUpNative]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, 'ACPI\NVT36532', $tInf, 1, [ref]$rb)
            Start-Sleep -Seconds 1
        }
    } finally {
        Remove-Item -Recurse -Force $touchStage -ErrorAction SilentlyContinue
    }

    # [3/6] GPU driver Adreno750.sys v1.0.16.6 (231-903 MHz prop45 + Touch/Launch GPU sync, reusing existing UMDs)
    Log "[3/6] 组装、签名并安装显卡调度优化驱动 Adreno750 v$TargetGpuVer..." 'Cyan'
    $gpuStage = Join-Path $env:TEMP 'tb710_sched_gpu_stage'
    if (Test-Path -LiteralPath $gpuStage) { Remove-Item -Recurse -Force $gpuStage }
    New-Item -ItemType Directory -Force -Path $gpuStage | Out-Null
    try {
        Copy-Item -LiteralPath (Join-Path $Src 'Adreno750.inf') -Destination (Join-Path $gpuStage 'Adreno750.inf') -Force
        Copy-Item -LiteralPath (Join-Path $Src 'Adreno750.sys') -Destination (Join-Path $gpuStage 'Adreno750.sys') -Force
        foreach ($fn in $reusedUmds.Keys) {
            Copy-Item -LiteralPath $reusedUmds[$fn] -Destination (Join-Path $gpuStage $fn) -Force
        }
        $sigG = Set-AuthenticodeSignature -FilePath (Join-Path $gpuStage 'Adreno750.sys') -Certificate $cert -HashAlgorithm SHA256
        if ($sigG.Status -ne 'Valid') { throw "Adreno750.sys 签名失败: $($sigG.Status)" }
        foreach ($dll in (Get-ChildItem -LiteralPath $gpuStage -Filter '*.dll' -File)) {
            $curSig = Get-AuthenticodeSignature -FilePath $dll.FullName -ErrorAction SilentlyContinue
            if (-not $curSig -or $curSig.Status -ne 'Valid') {
                $sigD = Set-AuthenticodeSignature -FilePath $dll.FullName -Certificate $cert -HashAlgorithm SHA256
                if ($sigD.Status -ne 'Valid') { throw "$($dll.Name) 签名失败: $($sigD.Status)" }
            }
        }
        $gCat = Join-Path $gpuStage 'Adreno750.cat'
        New-FileCatalog -Path $gpuStage -CatalogFilePath $gCat -CatalogVersion 2 | Out-Null
        $sigGCat = Set-AuthenticodeSignature -FilePath $gCat -Certificate $cert -HashAlgorithm SHA256
        if ($sigGCat.Status -ne 'Valid') { throw "Adreno750.cat 签名失败: $($sigGCat.Status)" }

        $pnpG = Run-Native 'pnputil.exe' @('/add-driver', (Join-Path $gpuStage 'Adreno750.inf'), '/install')
        if ($pnpG.Out) { Write-Host $pnpG.Out -ForegroundColor DarkGray }
        if ($pnpG.Code -ne 0 -and $pnpG.Code -ne 3010 -and $pnpG.Code -ne 259) {
            throw "Adreno750 pnputil 安装失败 (rc=$($pnpG.Code))"
        }
    } finally {
        Remove-Item -Recurse -Force $gpuStage -ErrorAction SilentlyContinue
    }
    $gpuParamReg = 'HKLM:\SYSTEM\CurrentControlSet\Services\Adreno750\Parameters'
    if (-not (Test-Path -LiteralPath $gpuParamReg)) { New-Item -Path $gpuParamReg -Force | Out-Null }
    Set-ItemProperty -Path $gpuParamReg -Name 'MaxGpuMhz' -Type DWord -Value 903

    # [4/6] Foreground-switch LaunchBoost helper (tb710boost.exe) & universal logon task
    Log '[4/6] 部署零轮询前台切换提频助手 tb710boost.exe 与登录自启任务...' 'Cyan'
    Get-Process -Name 'tb710boost' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300
    New-Item -ItemType Directory -Force -Path $BoostDir | Out-Null
    Copy-Item -LiteralPath (Join-Path $Src 'tb710boost.exe') -Destination $BoostExe -Force
    $null = Set-AuthenticodeSignature -FilePath $BoostExe -Certificate $cert -HashAlgorithm SHA256 -ErrorAction SilentlyContinue

    $action    = New-ScheduledTaskAction -Execute $BoostExe
    $trigger   = New-ScheduledTaskTrigger -AtLogOn
    $principal = New-ScheduledTaskPrincipal -GroupId 'S-1-5-32-545' -RunLevel Highest
    $settings  = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
        -ExecutionTimeLimit (New-TimeSpan -Seconds 0) -MultipleInstances IgnoreNew -StartWhenAvailable
    Register-ScheduledTask -TaskPath $TaskPath -TaskName $TaskName -Action $action -Trigger $trigger `
        -Principal $principal -Settings $settings -Force | Out-Null
    Log "  已注册计划任务 $TaskPath$TaskName（支持任意用户登录自动启动，空闲 CPU 0%）。" 'Green'

    # [5/6] Power scheme: TB710FU Smooth-Balanced (AC & DC aligned)
    Log '[5/6] 配置并启用 TB710FU Smooth-Balanced 电源方案（插电/离电一致流畅）...' 'Cyan'
    if (-not (Test-PowerSchemeExists $SchemeGuid)) {
        $rDup = Run-Native 'powercfg.exe' @('/duplicatescheme', $BalancedGuid, $SchemeGuid)
        if ($rDup.Code -ne 0) { throw "创建电源方案失败 (rc=$($rDup.Code)): $($rDup.Out)" }
    }
    $null = Run-Native 'powercfg.exe' @('/changename', $SchemeGuid, 'TB710FU Smooth-Balanced', 'TB710FU WoA CPU/GPU Smooth-Balanced (AC/DC Aligned)')

    $powerSettings = @(
        # SubgroupGUID, SettingGUID, ACValue, DCValue
        @('2e601130-5351-4d9d-8e04-252966bad054', 'c36f0eb4-2988-4a70-8eee-0884fc2c2433', 5000, 50), # SUB_IR IO Coalescing Timeout
        @('54533251-82be-4824-96c1-47b60b740d00', '06cadf0e-64ed-448a-8927-ce7bf90eb35d',   85, 90), # PERFINCTHRESHOLD
        @('54533251-82be-4824-96c1-47b60b740d00', '06cadf0e-64ed-448a-8927-ce7bf90eb35e',   85, 90), # PERFINCTHRESHOLD1
        @('54533251-82be-4824-96c1-47b60b740d00', '0cc5b647-c1df-4637-891a-dec35c318584',   20, 20), # CPMINCORES1 (keep 1 big core online)
        @('54533251-82be-4824-96c1-47b60b740d00', '1facfc65-a930-4bc5-9f38-504ec097bbc0',   65, 62), # Class 1 initial perf on unpark
        @('54533251-82be-4824-96c1-47b60b740d00', '36687f9e-e3a5-4dbf-b1dc-15eb381c6863',   35, 40), # PERFEPP
        @('54533251-82be-4824-96c1-47b60b740d00', '36687f9e-e3a5-4dbf-b1dc-15eb381c6864',   35, 40), # PERFEPP1
        @('54533251-82be-4824-96c1-47b60b740d00', '36687f9e-e3a5-4dbf-b1dc-15eb381c6865',   35, 40), # PERFEPP2
        @('54533251-82be-4824-96c1-47b60b740d00', '45bcc044-d885-43e2-8605-ee0ec6e96b59',   40, 60), # PERFBOOSTPOL
        @('54533251-82be-4824-96c1-47b60b740d00', '4b92d758-5a24-4851-a470-815d78aee119',   20, 20), # IDLEDEMOTE
        @('54533251-82be-4824-96c1-47b60b740d00', '4d2b0152-7d5c-498b-88e2-34345392a2c5',   15, 15), # PERFCHECK (15 ms)
        @('54533251-82be-4824-96c1-47b60b740d00', '616cdaa5-695e-4545-97ad-97dc2d1bdd89',   70, 60), # Latency hint min unparked class 1
        @('54533251-82be-4824-96c1-47b60b740d00', '619b7505-003b-4e82-b7a6-4dd29c300972',   70, 68), # Latency hint perf class 1
        @('54533251-82be-4824-96c1-47b60b740d00', '619b7505-003b-4e82-b7a6-4dd29c300973',   70, 68), # Latency hint perf class 2
        @('54533251-82be-4824-96c1-47b60b740d00', '7b224883-b3cc-4d79-819f-8374152cbe7c',   40, 40), # IDLEPROMOTE
        @('54533251-82be-4824-96c1-47b60b740d00', '93b8b6dc-0698-4d1c-9ee4-0644e900c85d',    5,  5), # SCHEDPOLICY (Prefer efficient + spillover)
        @('54533251-82be-4824-96c1-47b60b740d00', '94d3a615-a899-4ac5-ae2b-e4d8f634367f',    0,  0), # SYSCOOLPOL (Passive, aligns AC/DC)
        @('54533251-82be-4824-96c1-47b60b740d00', 'bae08b81-2d5e-4688-ad6a-13243356654b',    2,  2), # SHORTSCHEDPOLICY (Prefer performant)
        @('54533251-82be-4824-96c1-47b60b740d00', 'd8edeb9b-95cf-4f95-a73c-b061973693c8',    4,  3), # PERFDECTIME
        @('54533251-82be-4824-96c1-47b60b740d00', 'd8edeb9b-95cf-4f95-a73c-b061973693c9',    4,  3), # PERFDECTIME1
        @('54533251-82be-4824-96c1-47b60b740d00', 'dfd10d17-d5eb-45dd-877a-9a34ddd15c82',    6,  5), # Core parking decrease time
        @('7516b95f-f776-4464-8c53-06167f40cc99', '684c3e69-a4f7-4014-8754-d45179a56167',    0,  0)  # SUB_VIDEO Advanced Color Quality Bias
    )
    $skippedPow = 0
    foreach ($ps in $powerSettings) {
        $rAc = Run-Native 'powercfg.exe' @('/setacvalueindex', $SchemeGuid, $ps[0], $ps[1], "$($ps[2])")
        $rDc = Run-Native 'powercfg.exe' @('/setdcvalueindex', $SchemeGuid, $ps[0], $ps[1], "$($ps[3])")
        if ($rAc.Code -ne 0 -or $rDc.Code -ne 0) { $skippedPow++ }
    }
    $rSet = Run-Native 'powercfg.exe' @('/setactive', $SchemeGuid)
    if ($rSet.Code -ne 0) { throw "激活电源方案失败 (rc=$($rSet.Code)): $($rSet.Out)" }
    Log ("  已激活 TB710FU Smooth-Balanced 方案 ($SchemeGuid，跳过不支持项: $skippedPow)。") 'Green'

    # [6/6] Foreground responsiveness, MMCSS priority, and Defender low-CPU background scan
    Log '[6/6] 优化前台调度时间片、MMCSS 渲染优先级与 Defender 后台限制...' 'Cyan'
    Set-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\PriorityControl' -Name 'Win32PrioritySeparation' -Type DWord -Value 38
    Set-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile' -Name 'SystemResponsiveness' -Type DWord -Value 10
    foreach ($tName in @('Window Manager', 'Games')) {
        $tp = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile\Tasks\$tName"
        if (Test-Path -LiteralPath $tp) {
            Set-ItemProperty -Path $tp -Name 'Scheduling Category' -Type String -Value 'High'
            Set-ItemProperty -Path $tp -Name 'SFIO Priority'       -Type String -Value 'High'
            Set-ItemProperty -Path $tp -Name 'Priority'            -Type DWord  -Value 6
            Set-ItemProperty -Path $tp -Name 'GPU Priority'        -Type DWord  -Value 8
        }
    }
    try {
        Set-MpPreference -ScanAvgCPULoadFactor 20 -EnableLowCpuPriority $true -ErrorAction Stop
        Log '  Windows Defender 后台扫描已限流至 20% 且低优先级（实时保护保持开启）。' 'Gray'
    } catch {
        Log '  [提示] 当前系统未启用 Windows Defender 或受策略限制，已跳过此项。' 'Gray'
    }

    $postGpu   = Get-AdrenoPnpInfo
    $postTouch = Get-TouchPnpInfo
    Log '=== 全部优化修复补丁已部署就绪 ===' 'Green'
    Log "  1. CPU 调频  : tb710pep v$TargetPepVer (异构刻度/平滑温控/触控+启动提频/GPU联动)" 'Green'
    if ($postTouch) {
        Log ("  2. 触控驱动  : tb710touch Ver={0} Status={1}" -f $postTouch.Version, $postTouch.Status) 'Green'
    }
    if ($postGpu) {
        Log ("  3. 显卡驱动  : Adreno750 Ver={0} Status={1} (231-903 MHz prop45 平滑调度)" -f $postGpu.Version, $postGpu.Status) 'Green'
    }
    Log "  4. 启动加速  : $BoostExe + 计划任务 $TaskPath$TaskName" 'Green'
    Log "  5. 电源方案  : TB710FU Smooth-Balanced ($SchemeGuid，插电/离电对齐)" 'Green'
    Log '请立即重启平板一次，重启后全部驱动与 CPU/GPU 调度优化将完整生效。' 'Green'

    if (-not $NoPrompt) {
        $ans = Read-Host '是否立即重启平板使全部更新生效？(Y/N)'
        if ($ans -match '^[Yy]') {
            Start-Process 'shutdown.exe' -ArgumentList '/r /t 2 /f'
        }
    }
} catch {
    Log "[ERROR] $($_.Exception.Message)" 'Red'
    exit 1
}
