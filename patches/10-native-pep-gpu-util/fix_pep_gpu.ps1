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

$Src          = $PSScriptRoot
$TargetGpuVer = '1.0.16.5'
$TargetPepVer = '1.0.1'
$ExpectedUefi = '75EEEE15EC9ABA8CF21FBFF4E5B330BC87491BEBA33D22167A7E636EC80F6851'
$BackupRoot   = 'C:\ProgramData\TB710FU_Patches\pep_gpu_util_20261213\backup'
$StateFile    = Join-Path $BackupRoot 'state_backup.json'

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

function Find-WoaVolumePath {
    $v = Get-Volume -ErrorAction SilentlyContinue | Where-Object { $_.FileSystemLabel -eq 'WOA' } | Select-Object -First 1
    if ($v -and $v.Path) { return $v.Path }
    return $null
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
            # Running kernel driver image is locked; move aside so new file loads on next boot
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

function Invoke-Rollback {
    Log '=== TB710FU 原生 CPU PEP / 插槽 / GPU 占用率修复回滚 ===' 'Cyan'
    $state = $null
    if (Test-Path -LiteralPath $StateFile) {
        $state = Get-Content -LiteralPath $StateFile -Raw -Encoding UTF8 | ConvertFrom-Json
    } else {
        Log '  [提示] 未找到安装备份记录，将执行通用卸载清理。' 'Yellow'
    }

    # 1. Roll back Adreno750 v1.0.16.5
    Log '[1/3] 回滚 Adreno750 驱动包...' 'Cyan'
    $enumTxt = (Run-Native 'pnputil.exe' @('/enum-drivers')).Out
    $removedGpu = 0
    foreach ($blk in ($enumTxt -split '(?:\r?\n){2,}')) {
        if ($blk -match 'adreno750\.inf' -and $blk -match [regex]::Escape($TargetGpuVer) -and $blk -match '(oem\d+\.inf)') {
            $oem = $Matches[1]
            $r = Run-Native 'pnputil.exe' @('/delete-driver', $oem, '/uninstall', '/force')
            Log "  已卸载并移除 Adreno750 $TargetGpuVer ($oem, rc=$($r.Code))" 'Yellow'
            $removedGpu++
        }
    }
    if ($removedGpu -eq 0) {
        Log "  未在 DriverStore 中找到 Adreno750 $TargetGpuVer。" 'Gray'
    } else {
        $null = Run-Native 'pnputil.exe' @('/scan-devices')
        $curGpu = Get-AdrenoPnpInfo
        if ($curGpu) {
            Log "  回滚后 Adreno750: Ver=$($curGpu.Version) Inf=$($curGpu.Inf) Status=$($curGpu.Status)" 'Green'
        }
    }

    # 2. Roll back tb710pep and restore legacy tb710cpu if previously present
    Log '[2/3] 回滚 tb710pep 并恢复原有 CPU 调频驱动状态...' 'Cyan'
    $pepDst = 'C:\Windows\System32\drivers\tb710pep.sys'
    $pepBak = Join-Path $BackupRoot 'tb710pep.sys.bak'
    if ($state -and $state.HadTb710Pep -and (Test-Path -LiteralPath $pepBak)) {
        Copy-DriverSafe $pepBak $pepDst
        $pepStart = if ($null -ne $state.Tb710PepStart) { [int]$state.Tb710PepStart } else { 1 }
        $pepReg = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710pep'
        if (Test-Path -LiteralPath $pepReg) {
            Set-ItemProperty -Path $pepReg -Name 'Start' -Type DWord -Value $pepStart
            Write-DwordMap "$pepReg\Parameters" $state.Tb710PepParams
        }
        Log '  已恢复安装前版本的 tb710pep.sys 与参数（重启生效）。' 'Yellow'
    } else {
        $pepReg = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710pep'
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

    # 3. Restore UEFI mu-p1-win11.bin
    Log '[3/3] 恢复原 WOA UEFI 固件...' 'Cyan'
    $uefiBak = Join-Path $BackupRoot 'mu-p1-win11.bin.bak'
    if (Test-Path -LiteralPath $uefiBak) {
        $woaPath = Find-WoaVolumePath
        if ($woaPath) {
            $uefiDst = Join-Path $woaPath 'EFI\WOA\mu-p1-win11.bin'
            Copy-Item -LiteralPath $uefiBak -Destination $uefiDst -Force
            $bakHash = (Get-FileHash -LiteralPath $uefiBak -Algorithm SHA256).Hash.ToUpper()
            $dstHash = (Get-FileHash -LiteralPath $uefiDst -Algorithm SHA256).Hash.ToUpper()
            if ($bakHash -ne $dstHash) { throw "恢复 UEFI 固件校验失败: $dstHash" }
            Log '  已恢复原 EFI\WOA\mu-p1-win11.bin 并通过 SHA-256 校验。' 'Green'
        } else {
            Log '  [警告] 未找到卷标为 WOA 的分区，未能恢复 mu-p1-win11.bin。' 'Yellow'
        }
    } else {
        Log '  未找到原 UEFI 固件备份，跳过固件恢复。' 'Gray'
    }

    Log '回滚完成，请立即重启平板使所有回滚生效。' 'Green'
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

    Log '=== TB710FU WoA 原生 CPU 调频 PEP / 插槽显示 / GPU 占用率免重刷修复补丁 ===' 'Cyan'
    Log "    UEFI dbg112 + tb710pep v$TargetPepVer + Adreno750 v$TargetGpuVer (Mesa 27.0 Vulkan)" 'Cyan'

    $ExpectedHashes = [ordered]@{
        'mu-p1-win11.bin'          = $ExpectedUefi
        'tb710pep.sys'             = '12BAAD67AFB21893AB83948F473E34DE05399F51EE304BD38F764B455EDB34AB'
        'Adreno750.inf'            = '4D024C03B5669417479CB300B7A41D04226B4051D3165500B468C025679879D2'
        'Adreno750.sys'            = 'AFC0F4BBCC05DC9B0913C56D0B60652D5B468338B49AECCF97B8EDE4228B0B0A'
        'vulkan_freedreno.dll'     = '487A58B0EB094414EF8FD886963EB9BB464FE9CE14143D70FDDDDB22DB8482C8'
        'vulkan_freedreno_x86.dll' = 'DB3610E75257B76E9A7E0CE2E081FC757088ADE2EDC5969739393A7E0F9F70BE'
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
    Log '[1/5] 补丁全部 6 个文件 SHA-256 校验通过。' 'Green'

    $bootOpts = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control' -Name 'SystemStartOptions' -ErrorAction SilentlyContinue).SystemStartOptions
    if ($bootOpts -and $bootOpts -notmatch 'TESTSIGNING') {
        Log '  [警告] 未检测到 TESTSIGNING 启动参数，若驱动加载失败请先开启测试签名模式。' 'Yellow'
    }

    # Preflight: locate WOA volume and existing unchanged Adreno750 companion UMDs before making changes
    $woaPath = Find-WoaVolumePath
    if (-not $woaPath) {
        throw '未找到卷标为 WOA 的分区，无法更新 EFI\WOA\mu-p1-win11.bin。'
    }
    $uefiDst = Join-Path $woaPath 'EFI\WOA\mu-p1-win11.bin'
    if (-not (Test-Path -LiteralPath $uefiDst)) {
        throw "未找到现有 UEFI 固件: $uefiDst"
    }

    $reusedUmds = [ordered]@{}
    $missingUmd = @()
    foreach ($fn in @('adreno740_d3d11umd.dll', 'adreno740_d3d12umd.dll', 'adreno740_ogl.dll', 'freedreno_icd.aarch64.json')) {
        $p = Find-ExistingUmd $fn $false
        if ($p) { $reusedUmds[$fn] = $p } else { $missingUmd += $fn }
    }
    foreach ($fn in @('adreno740_d3d11umd_x86.dll', 'adreno740_d3d12umd_x86.dll', 'adreno740_ogl_x86.dll', 'freedreno_icd.x86.json')) {
        $p = Find-ExistingUmd $fn $true
        if ($p) { $reusedUmds[$fn] = $p } else { $missingUmd += $fn }
    }
    if ($missingUmd.Count -gt 0) {
        throw "系统中缺少现有 Adreno 750 UMD 文件，无法组装完整驱动包: $($missingUmd -join ', ')"
    }

    # One-time pre-patch backup
    $preGpu = Get-AdrenoPnpInfo
    if (-not (Test-Path -LiteralPath $StateFile)) {
        New-Item -ItemType Directory -Force -Path $BackupRoot | Out-Null
        $cpuReg = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710cpu'
        $pepReg = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710pep'
        $cpuProps = Get-ItemProperty -LiteralPath $cpuReg -ErrorAction SilentlyContinue
        $pepProps = Get-ItemProperty -LiteralPath $pepReg -ErrorAction SilentlyContinue

        Copy-Item -LiteralPath $uefiDst -Destination (Join-Path $BackupRoot 'mu-p1-win11.bin.bak') -Force
        if (Test-Path -LiteralPath 'C:\Windows\System32\drivers\Adreno750.sys') {
            Copy-Item -LiteralPath 'C:\Windows\System32\drivers\Adreno750.sys' -Destination (Join-Path $BackupRoot 'Adreno750.sys.bak') -Force
        }
        if (Test-Path -LiteralPath 'C:\Windows\System32\drivers\tb710cpu.sys') {
            Copy-Item -LiteralPath 'C:\Windows\System32\drivers\tb710cpu.sys' -Destination (Join-Path $BackupRoot 'tb710cpu.sys.bak') -Force
        }
        if (Test-Path -LiteralPath 'C:\Windows\System32\drivers\tb710pep.sys') {
            Copy-Item -LiteralPath 'C:\Windows\System32\drivers\tb710pep.sys' -Destination (Join-Path $BackupRoot 'tb710pep.sys.bak') -Force
        }

        $state = [ordered]@{
            CreatedAt           = (Get-Date -Format 'o')
            PreUefiSha256       = (Get-FileHash -LiteralPath $uefiDst -Algorithm SHA256).Hash.ToUpper()
            PreAdrenoVer        = if ($preGpu) { $preGpu.Version } else { $null }
            PreAdrenoInf        = if ($preGpu) { $preGpu.Inf }     else { $null }
            HadTb710Cpu         = [bool]($null -ne $cpuProps)
            Tb710CpuStart       = if ($cpuProps) { [int]$cpuProps.Start } else { $null }
            Tb710CpuDisplayName = if ($cpuProps) { [string]$cpuProps.DisplayName } else { $null }
            Tb710CpuParams      = Read-DwordMap "$cpuReg\Parameters"
            HadTb710Pep         = [bool]($null -ne $pepProps)
            Tb710PepStart       = if ($pepProps) { [int]$pepProps.Start } else { $null }
            Tb710PepParams      = Read-DwordMap "$pepReg\Parameters"
        }
        [System.IO.File]::WriteAllText($StateFile, ($state | ConvertTo-Json -Depth 4), [System.Text.UTF8Encoding]::new($false))
        Log "  已备份原始状态至 $BackupRoot (Adreno=$($state.PreAdrenoVer), tb710cpu=$($state.HadTb710Cpu), tb710pep=$($state.HadTb710Pep))" 'Gray'
    }

    $cert = Ensure-TestSignCert
    Log "  使用测试签名证书: $($cert.Subject)" 'Gray'

    # 2. Update UEFI firmware (PPTT + SMBIOS Type 4/17)
    Log '[2/5] 更新 WOA 分区 UEFI 固件 (dbg112: CPU 插槽=1 + 内存速率修复)...' 'Cyan'
    Copy-Item -LiteralPath (Join-Path $Src 'mu-p1-win11.bin') -Destination $uefiDst -Force
    $dstUefiHash = (Get-FileHash -LiteralPath $uefiDst -Algorithm SHA256).Hash.ToUpper()
    if ($dstUefiHash -ne $ExpectedUefi) {
        throw "UEFI 固件写入校验失败: $dstUefiHash"
    }
    Log '  EFI\WOA\mu-p1-win11.bin 更新完成并通过 SHA-256 校验。' 'Green'

    # 3. Uninstall legacy tb710cpu.sys
    Log '[3/5] 卸载旧版轮询调频驱动 tb710cpu.sys...' 'Cyan'
    $hadCpuSvc = Test-Path -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710cpu'
    $cpuSysDst = 'C:\Windows\System32\drivers\tb710cpu.sys'
    if ($hadCpuSvc -or (Test-Path -LiteralPath $cpuSysDst)) {
        $null = Run-Native 'sc.exe' @('stop', 'tb710cpu')
        Start-Sleep -Milliseconds 600
        $rDelCpu = Run-Native 'sc.exe' @('delete', 'tb710cpu')
        if (Test-Path -LiteralPath $cpuSysDst) {
            try {
                Remove-Item -LiteralPath $cpuSysDst -Force
            } catch {
                Move-Item -LiteralPath $cpuSysDst -Destination ("$cpuSysDst.old" + [DateTime]::Now.Ticks) -Force
            }
        }
        Remove-Item -LiteralPath 'C:\Windows\tb710cpu.log' -Force -ErrorAction SilentlyContinue
        Log "  已卸载旧版 tb710cpu 服务与驱动文件 (sc rc=$($rDelCpu.Code))。" 'Green'
    } else {
        Log '  未检测到旧版 tb710cpu，跳过。' 'Gray'
    }

    # 4. Sign and install native PPM PEP tb710pep.sys v1.0.1
    Log "[4/5] 签名并安装原生 PPM PEP 驱动 tb710pep.sys v$TargetPepVer..." 'Cyan'
    $pepTmp = Join-Path $env:TEMP 'tb710pep_patch_signed.sys'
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
            'create', 'tb710pep',
            'type=', 'kernel',
            'start=', 'system',
            'error=', 'ignore',
            'group=', 'Base',
            'binPath=', 'System32\drivers\tb710pep.sys',
            'DisplayName=', 'Lenovo TB710FU Native PPM PEP (SM8650)'
        )
    } else {
        $rPep = Run-Native 'sc.exe' @(
            'config', 'tb710pep',
            'type=', 'kernel',
            'start=', 'system',
            'error=', 'ignore',
            'group=', 'Base',
            'binPath=', 'System32\drivers\tb710pep.sys',
            'DisplayName=', 'Lenovo TB710FU Native PPM PEP (SM8650)'
        )
    }
    if ($rPep.Code -eq 1072) {
        throw 'tb710pep 服务正处于等待删除状态（刚执行过回滚尚未重启），请先重启平板后再运行安装补丁。'
    }
    if ($rPep.Code -ne 0) {
        throw "配置 tb710pep 服务失败 (rc=$($rPep.Code)): $($rPep.Out)"
    }

    $pepParamReg = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710pep\Parameters'
    if (-not (Test-Path -LiteralPath $pepParamReg)) { New-Item -Path $pepParamReg -Force | Out-Null }
    Set-ItemProperty -Path $pepParamReg -Name 'Disable'    -Type DWord -Value 0
    Set-ItemProperty -Path $pepParamReg -Name 'ScaleL3'    -Type DWord -Value 1
    Set-ItemProperty -Path $pepParamReg -Name 'ScaleDdr'   -Type DWord -Value 0
    Set-ItemProperty -Path $pepParamReg -Name 'ThermalCap' -Type DWord -Value 1
    Set-ItemProperty -Path $pepParamReg -Name 'MaxTempC'   -Type DWord -Value 72
    Log "  tb710pep v$TargetPepVer 已部署为 SYSTEM_START (Base 组)，将在下次开机随 FxPPM 启动。" 'Green'

    # 5. Stage, sign, and install Adreno750 v1.0.16.5 + Mesa 27.0 Vulkan ICDs
    Log "[5/5] 组装、签名并安装 Adreno750 v$TargetGpuVer（含 64/32 位 Mesa Vulkan GPU 占用统计）..." 'Cyan'
    $gpuStage = Join-Path $env:TEMP 'tb710_pep_gpu_util_stage'
    if (Test-Path -LiteralPath $gpuStage) { Remove-Item -Recurse -Force $gpuStage }
    New-Item -ItemType Directory -Force -Path $gpuStage | Out-Null
    try {
        foreach ($f in @('Adreno750.inf', 'Adreno750.sys', 'vulkan_freedreno.dll', 'vulkan_freedreno_x86.dll')) {
            Copy-Item -LiteralPath (Join-Path $Src $f) -Destination (Join-Path $gpuStage $f) -Force
        }
        foreach ($fn in $reusedUmds.Keys) {
            Copy-Item -LiteralPath $reusedUmds[$fn] -Destination (Join-Path $gpuStage $fn) -Force
        }

        foreach ($f in @('Adreno750.sys', 'vulkan_freedreno.dll', 'vulkan_freedreno_x86.dll')) {
            $sig = Set-AuthenticodeSignature -FilePath (Join-Path $gpuStage $f) -Certificate $cert -HashAlgorithm SHA256
            if ($sig.Status -ne 'Valid') { throw "$f 签名失败: $($sig.Status)" }
        }
        foreach ($dll in (Get-ChildItem -LiteralPath $gpuStage -Filter '*.dll' -File)) {
            $curSig = Get-AuthenticodeSignature -FilePath $dll.FullName -ErrorAction SilentlyContinue
            if (-not $curSig -or $curSig.Status -ne 'Valid') {
                $sigD = Set-AuthenticodeSignature -FilePath $dll.FullName -Certificate $cert -HashAlgorithm SHA256
                if ($sigD.Status -ne 'Valid') { throw "$($dll.Name) 签名失败: $($sigD.Status)" }
            }
        }

        $gpuCat = Join-Path $gpuStage 'Adreno750.cat'
        New-FileCatalog -Path $gpuStage -CatalogFilePath $gpuCat -CatalogVersion 2 | Out-Null
        $sigCat = Set-AuthenticodeSignature -FilePath $gpuCat -Certificate $cert -HashAlgorithm SHA256
        if ($sigCat.Status -ne 'Valid') { throw "Adreno750.cat 签名失败: $($sigCat.Status)" }

        $pnp = Run-Native 'pnputil.exe' @('/add-driver', (Join-Path $gpuStage 'Adreno750.inf'), '/install')
        if ($pnp.Out) { Write-Host $pnp.Out -ForegroundColor DarkGray }
        if ($pnp.Code -ne 0 -and $pnp.Code -ne 3010 -and $pnp.Code -ne 259) {
            throw "Adreno750 pnputil 安装失败 (rc=$($pnp.Code))"
        }
    } finally {
        Remove-Item -Recurse -Force $gpuStage -ErrorAction SilentlyContinue
    }

    $postGpu = Get-AdrenoPnpInfo
    Log '=== 全部更新已就绪 ===' 'Green'
    Log '  1. UEFI 固件 : dbg112 (PPTT 单插槽 + SMBIOS Type 4/17)' 'Green'
    Log "  2. CPU 调频  : tb710pep.sys v$TargetPepVer (原生 FxPPM PEP，已卸载旧 tb710cpu.sys)" 'Green'
    if ($postGpu) {
        Log ("  3. GPU 驱动  : Adreno750 Ver={0} Inf={1} Status={2}" -f $postGpu.Version, $postGpu.Inf, $postGpu.Status) 'Green'
    }
    Log '请立即重启一次平板，重启后任务管理器插槽=1、原生 CPU 实时频率与 GPU 占用率将同步生效。' 'Green'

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
