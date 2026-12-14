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

$Src        = $PSScriptRoot
$TargetVer  = '1.0.16.2'
$BackupRoot = 'C:\ProgramData\TB710FU_Patches\refresh_144hz_20261213\backup'
$StateFile  = Join-Path $BackupRoot 'state_backup.json'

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
    $dev = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ACPI\QCOM0750*' } | Select-Object -First 1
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

function Invoke-Rollback {
    Log '=== TB710FU 屏幕刷新率修复回滚 ===' 'Cyan'
    $enumTxt = (Run-Native 'pnputil.exe' @('/enum-drivers')).Out
    $removed = 0
    foreach ($blk in ($enumTxt -split '(?:\r?\n){2,}')) {
        if ($blk -match 'adreno750\.inf' -and $blk -match [regex]::Escape($TargetVer) -and $blk -match '(oem\d+\.inf)') {
            $oem = $Matches[1]
            $r = Run-Native 'pnputil.exe' @('/delete-driver', $oem, '/uninstall', '/force')
            Log "  已卸载并移除 Adreno750 $TargetVer ($oem, rc=$($r.Code))" 'Yellow'
            $removed++
        }
    }
    if ($removed -eq 0) {
        Log "  未在 DriverStore 中找到 Adreno750 $TargetVer 驱动包。" 'Gray'
    } else {
        $null = Run-Native 'pnputil.exe' @('/scan-devices')
        $cur = Get-AdrenoPnpInfo
        if ($cur) {
            Log "  回滚后当前驱动: Ver=$($cur.Version) Inf=$($cur.Inf) Status=$($cur.Status)" 'Green'
        }
        Log '  回滚完成，请重启平板以恢复原始显示状态。' 'Green'
    }
    if (-not $NoPrompt -and $removed -gt 0) {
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

    Log "=== TB710FU WoA 屏幕刷新率修复及 144Hz/90Hz 启用补丁 (Adreno750 v$TargetVer) ===" 'Cyan'

    $ExpectedHashes = @{
        'Adreno750.sys' = '301D14E1DAE6F48B44609AB4C028F5537CE1A6EC4D34E478583863513A81DA52'
        'Adreno750.inf' = 'F81EFFEBB44CFF3B3FDA7012906D081EF5283F77DC36B1E09874FDAB20297FB0'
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
    Log '[1/4] 补丁文件 SHA-256 校验通过。' 'Green'

    $bootOpts = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control' -Name 'SystemStartOptions' -ErrorAction SilentlyContinue).SystemStartOptions
    if ($bootOpts -and $bootOpts -notmatch 'TESTSIGNING') {
        Log '  [警告] 未检测到 TESTSIGNING 启动参数，若驱动加载失败请先开启测试签名模式。' 'Yellow'
    }

    $preGpu = Get-AdrenoPnpInfo
    if (-not (Test-Path -LiteralPath $StateFile)) {
        New-Item -ItemType Directory -Force -Path $BackupRoot | Out-Null
        $state = [ordered]@{
            CreatedAt    = (Get-Date -Format 'o')
            PreAdrenoVer = if ($preGpu) { $preGpu.Version } else { $null }
            PreAdrenoInf = if ($preGpu) { $preGpu.Inf } else { $null }
        }
        [System.IO.File]::WriteAllText($StateFile, ($state | ConvertTo-Json -Depth 3), [System.Text.UTF8Encoding]::new($false))
        if (Test-Path -LiteralPath 'C:\Windows\System32\drivers\Adreno750.sys') {
            Copy-Item -LiteralPath 'C:\Windows\System32\drivers\Adreno750.sys' -Destination (Join-Path $BackupRoot 'Adreno750.sys.bak') -Force
        }
        Log "  已备份当前驱动信息至 $BackupRoot (原版本: $($state.PreAdrenoVer))" 'Gray'
    }

    $cert = Ensure-TestSignCert
    Log "[2/4] 使用测试签名证书: $($cert.Subject)" 'Gray'

    $stage = Join-Path $env:TEMP 'tb710_refresh_144hz_stage'
    if (Test-Path -LiteralPath $stage) { Remove-Item -Recurse -Force $stage }
    New-Item -ItemType Directory -Force -Path $stage | Out-Null

    try {
        Copy-Item -LiteralPath (Join-Path $Src 'Adreno750.inf') -Destination (Join-Path $stage 'Adreno750.inf') -Force
        Copy-Item -LiteralPath (Join-Path $Src 'Adreno750.sys') -Destination (Join-Path $stage 'Adreno750.sys') -Force

        $missing = @()
        foreach ($fn in @('adreno740_d3d11umd.dll', 'adreno740_d3d12umd.dll', 'vulkan_freedreno.dll', 'adreno740_ogl.dll', 'freedreno_icd.aarch64.json')) {
            $p = Find-ExistingUmd $fn $false
            if ($p) { Copy-Item -LiteralPath $p -Destination (Join-Path $stage $fn) -Force } else { $missing += $fn }
        }
        foreach ($fn in @('adreno740_d3d11umd_x86.dll', 'adreno740_d3d12umd_x86.dll', 'vulkan_freedreno_x86.dll', 'adreno740_ogl_x86.dll', 'freedreno_icd.x86.json')) {
            $p = Find-ExistingUmd $fn $true
            if ($p) { Copy-Item -LiteralPath $p -Destination (Join-Path $stage $fn) -Force } else { $missing += $fn }
        }
        if ($missing.Count -gt 0) {
            throw "系统中缺少现有 Adreno 750 UMD 文件，无法组装完整驱动包: $($missing -join ', ')"
        }
        Log '[3/4] 已复用并保留本机全部 64/32 位 GPU UMD 组件，正在签名与生成目录...' 'Cyan'

        $sigSys = Set-AuthenticodeSignature -FilePath (Join-Path $stage 'Adreno750.sys') -Certificate $cert -HashAlgorithm SHA256
        if ($sigSys.Status -ne 'Valid') { throw "Adreno750.sys 签名失败: $($sigSys.Status)" }

        foreach ($dll in (Get-ChildItem -LiteralPath $stage -Filter '*.dll' -File)) {
            $curSig = Get-AuthenticodeSignature -FilePath $dll.FullName -ErrorAction SilentlyContinue
            if (-not $curSig -or $curSig.Status -ne 'Valid') {
                $sigD = Set-AuthenticodeSignature -FilePath $dll.FullName -Certificate $cert -HashAlgorithm SHA256
                if ($sigD.Status -ne 'Valid') { throw "$($dll.Name) 签名失败: $($sigD.Status)" }
            }
        }

        $cat = Join-Path $stage 'Adreno750.cat'
        New-FileCatalog -Path $stage -CatalogFilePath $cat -CatalogVersion 2 | Out-Null
        $sigCat = Set-AuthenticodeSignature -FilePath $cat -Certificate $cert -HashAlgorithm SHA256
        if ($sigCat.Status -ne 'Valid') { throw "Adreno750.cat 签名失败: $($sigCat.Status)" }

        Log '[4/4] 正在通过 pnputil 安装 Adreno750 v1.0.16.2...' 'Cyan'
        $pnp = Run-Native 'pnputil.exe' @('/add-driver', (Join-Path $stage 'Adreno750.inf'), '/install')
        if ($pnp.Out) { Write-Host $pnp.Out -ForegroundColor DarkGray }
        if ($pnp.Code -ne 0 -and $pnp.Code -ne 3010 -and $pnp.Code -ne 259) {
            throw "pnputil 安装失败 (rc=$($pnp.Code))"
        }

        $postGpu = Get-AdrenoPnpInfo
        Log ("安装成功！当前 Adreno 750 驱动: Ver={0} Inf={1} Status={2}" -f $postGpu.Version, $postGpu.Inf, $postGpu.Status) 'Green'
        Log '建议立即重启一次平板，重启后即可在显示设置中无黑屏切换 144/120/90/60/30 Hz。' 'Green'
    } finally {
        Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
    }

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
