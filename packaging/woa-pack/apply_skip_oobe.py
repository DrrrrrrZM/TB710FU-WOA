#!/usr/bin/env python3
"""Apply the skip-OOBE / auto-Administrator-login patch to the TB710FU WoA BSP
package and repack both release archives.

Run from anywhere:
    python3 -B /run/media/asus/Work/PadProGT/work/woa-pack/apply_skip_oobe.py

What it does (all steps idempotent):
  1. Write scripts/winpe/unattend.xml (UTF-8 BOM + CRLF).
  2. INSTALL_WIN11.BAT: stage it into W:\\Windows\\Panther\\ + System32\\Sysprep\\.
  3. build_super_esp.py: include it in the generated WIN11\\ payload.
  4. finalize_package.py: add it to checksums.txt and to the BOM/CRLF normalizer.
  5. Append a short note to README.zh-CN.md / RELEASE_NOTES.md.
  6. Re-run finalize_package.py, then repack the .zip / .7z and their .sha256.

Requires: the package directory already extracted (7z x tb710fu-woa-uefi-20261211.zip).
"""
import hashlib
import os
import subprocess
import sys

ROOT = "/run/media/asus/Work/PadProGT"
PKG = os.path.join(ROOT, "out-woa/tb710fu-woa-uefi-20261211")
OUT = os.path.join(ROOT, "out-woa")
FINALIZE = os.path.join(ROOT, "work/woa-pack/finalize_package.py")

UNATTEND = """<?xml version="1.0" encoding="utf-8"?>
<unattend xmlns="urn:schemas-microsoft-com:unattend">
  <settings pass="specialize">
    <component name="Microsoft-Windows-Shell-Setup" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <ComputerName>TB710FU</ComputerName>
      <TimeZone>China Standard Time</TimeZone>
    </component>
    <component name="Microsoft-Windows-Deployment" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <RunSynchronous>
        <RunSynchronousCommand wcm:action="add">
          <Order>1</Order>
          <Path>cmd /c net user Administrator /active:yes</Path>
          <Description>Enable the built-in Administrator account</Description>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>2</Order>
          <Path>cmd /c net user Administrator 123456</Path>
          <Description>Set the built-in Administrator password</Description>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>3</Order>
          <Path>cmd /c net accounts /maxpwage:unlimited</Path>
          <Description>Never expire the local account password</Description>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>4</Order>
          <Path>reg add HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\OOBE /v BypassNRO /t REG_DWORD /d 1 /f</Path>
          <Description>Allow local account without network</Description>
        </RunSynchronousCommand>
      </RunSynchronous>
    </component>
  </settings>
  <settings pass="oobeSystem">
    <component name="Microsoft-Windows-International-Core" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <InputLocale>0804:00000804</InputLocale>
      <SystemLocale>zh-CN</SystemLocale>
      <UILanguage>zh-CN</UILanguage>
      <UserLocale>zh-CN</UserLocale>
    </component>
    <component name="Microsoft-Windows-Shell-Setup" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <OOBE>
        <HideEULAPage>true</HideEULAPage>
        <HideLocalAccountScreen>true</HideLocalAccountScreen>
        <HideOEMRegistrationScreen>true</HideOEMRegistrationScreen>
        <HideOnlineAccountScreens>true</HideOnlineAccountScreens>
        <HideWirelessSetupInOOBE>true</HideWirelessSetupInOOBE>
        <ProtectYourPC>3</ProtectYourPC>
        <NetworkLocation>Work</NetworkLocation>
        <SkipMachineOOBE>true</SkipMachineOOBE>
        <SkipUserOOBE>true</SkipUserOOBE>
      </OOBE>
      <AutoLogon>
        <Enabled>true</Enabled>
        <LogonCount>999</LogonCount>
        <Username>Administrator</Username>
        <Password>
          <Value>123456</Value>
          <PlainText>true</PlainText>
        </Password>
      </AutoLogon>
      <FirstLogonCommands>
        <SynchronousCommand wcm:action="add">
          <Order>1</Order>
          <CommandLine>cmd.exe /c net user Administrator /active:yes</CommandLine>
          <Description>Ensure Administrator stays enabled</Description>
        </SynchronousCommand>
        <SynchronousCommand wcm:action="add">
          <Order>2</Order>
          <CommandLine>powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\\TB710_DRIVERS\\INSTALL_ALL_DRIVERS.ps1 -NoRebootHint</CommandLine>
          <Description>Install all TB710FU drivers on first logon</Description>
        </SynchronousCommand>
        <SynchronousCommand wcm:action="add">
          <Order>3</Order>
          <CommandLine>cmd.exe /c powercfg /h off</CommandLine>
          <Description>Disable unsupported S4 hibernate</Description>
        </SynchronousCommand>
      </FirstLogonCommands>
    </component>
  </settings>
</unattend>
"""

INSTALL_STAGE_OLD = (
    'mkdir "W:\\Windows\\Setup\\Scripts" 2>nul\r\n'
    'copy /Y "%ESP%\\WIN11\\SetupComplete.cmd" "W:\\Windows\\Setup\\Scripts\\SetupComplete.cmd" >> "%LOG%" 2>&1\r\n'
)

INSTALL_STAGE_NEW = (
    'mkdir "W:\\Windows\\Setup\\Scripts" 2>nul\r\n'
    'copy /Y "%ESP%\\WIN11\\SetupComplete.cmd" "W:\\Windows\\Setup\\Scripts\\SetupComplete.cmd" >> "%LOG%" 2>&1\r\n'
    'rem Unattended answer file: skips interactive OOBE and auto-logs on Administrator.\r\n'
    'mkdir "W:\\Windows\\Panther" 2>nul\r\n'
    'mkdir "W:\\Windows\\System32\\Sysprep" 2>nul\r\n'
    'copy /Y "%ESP%\\WIN11\\unattend.xml" "W:\\Windows\\Panther\\unattend.xml" >> "%LOG%" 2>&1\r\n'
    'copy /Y "%ESP%\\WIN11\\unattend.xml" "W:\\Windows\\System32\\Sysprep\\unattend.xml" >> "%LOG%" 2>&1\r\n'
    'if exist "W:\\Windows\\Panther\\unattend.xml" (\r\n'
    '    echo Unattend.xml staged >> "%LOG%"\r\n'
    ') else (\r\n'
    '    echo [WARN] unattend.xml staging failed, OOBE will run interactively >> "%LOG%"\r\n'
    ')\r\n'
)

BUILD_ANCHOR = (
    '        copy_writable(os.path.join(winpe_scripts, "SetupComplete.cmd"), '
    'os.path.join(stage, "WIN11", "SetupComplete.cmd"))\n'
)

BUILD_ADD = (
    '        copy_writable(os.path.join(winpe_scripts, "unattend.xml"), '
    'os.path.join(stage, "WIN11", "unattend.xml"))\n'
)

README_NOTE = """
---

## 四、首次启动即跳过 OOBE（自动登录 Administrator）

本包会在 WinPE 阶段把无人值守应答文件写入：

- `C:\\Windows\\Panther\\unattend.xml`
- `C:\\Windows\\System32\\Sysprep\\unattend.xml`

行为：`specialize` 阶段自动启用内置 **Administrator** 账户并设密码 **`123456`**；`oobeSystem` 阶段
`SkipMachineOOBE` / `SkipUserOOBE` 均为 true，开机跳过 OOBE 界面直接自动登录桌面，并在首次登录时
自动安装全部 TB710FU 驱动（`C:\\TB710_DRIVERS\\INSTALL_ALL_DRIVERS.ps1`）并关闭 S4 休眠。

> 这同时避开了"Windows 安装程序无法将 Windows 配置为在此计算机的硬件上运行"的交互式 OOBE 阶段。
> 安全提示：默认密码 `123456` 仅为开箱可用，进入桌面后请立即修改。
"""


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_unattend():
    path = os.path.join(PKG, "scripts/winpe/unattend.xml")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    text = UNATTEND.replace("\r\n", "\n").replace("\n", "\r\n")
    with open(path, "wb") as f:
        f.write(b"\xef\xbb\xbf" + text.encode("utf-8"))
    print(f"[1/6] wrote {path} ({os.path.getsize(path)} B)")


def patch_text(path, old, new, marker):
    with open(path, "rb") as f:
        raw = f.read()
    if marker.encode() in raw:
        print(f"      skip (already patched): {os.path.basename(path)}")
        return
    text = raw.decode("utf-8")
    if old not in text:
        raise SystemExit(f"[错误] 锚点未找到，未修改 {path}")
    with open(path, "wb") as f:
        f.write(text.replace(old, new, 1).encode("utf-8"))
    print(f"      patched: {os.path.basename(path)}")


def patch_install():
    p = os.path.join(PKG, "scripts/winpe/INSTALL_WIN11.BAT")
    with open(p, "rb") as f:
        raw = f.read()
    if b"unattend.xml" in raw:
        print("      skip (already patched): INSTALL_WIN11.BAT")
        return
    text = raw.decode("ascii")
    if INSTALL_STAGE_OLD not in text:
        raise SystemExit("[错误] INSTALL_WIN11.BAT 锚点未找到")
    text = text.replace(INSTALL_STAGE_OLD, INSTALL_STAGE_NEW, 1)
    with open(p, "wb") as f:
        f.write(text.encode("ascii"))
    print("      patched: INSTALL_WIN11.BAT")


def patch_builder():
    p = os.path.join(PKG, "scripts/build_super_esp.py")
    with open(p, "rb") as f:
        raw = f.read()
    if b"unattend.xml" in raw:
        print("      skip (already patched): build_super_esp.py")
        return
    text = raw.decode("utf-8")
    if BUILD_ANCHOR not in text:
        raise SystemExit("[错误] build_super_esp.py 锚点未找到")
    text = text.replace(BUILD_ANCHOR, BUILD_ANCHOR + BUILD_ADD, 1)
    with open(p, "wb") as f:
        f.write(text.encode("utf-8"))
    print("      patched: build_super_esp.py")


def patch_finalizer():
    with open(FINALIZE, "rb") as f:
        text = f.read().decode("utf-8")
    if '"scripts/winpe/unattend.xml",\n' in text:
        print("      skip (already patched): finalize_package.py")
        return
    marker = "# Generate checksums.txt"
    if marker not in text:
        raise SystemExit("[错误] finalize_package.py 未找到 checksum 段标记")
    head, tail = text.split(marker, 1)

    bom_anchor = '        "OOBE报错.txt",\n'
    if bom_anchor not in head:
        raise SystemExit("[错误] finalize_package.py 未找到 UTF-8 BOM 列表锚点")
    head = head.replace(bom_anchor, bom_anchor + '        "scripts/winpe/unattend.xml",\n', 1)

    ck_anchor = '        "scripts/winpe/SetupComplete.cmd",\n'
    if ck_anchor not in tail:
        raise SystemExit("[错误] finalize_package.py 未找到 checksum 列表锚点")
    tail = tail.replace(ck_anchor, ck_anchor + '        "scripts/winpe/unattend.xml",\n', 1)

    with open(FINALIZE, "wb") as f:
        f.write((head + marker + tail).encode("utf-8"))
    print("      patched: finalize_package.py")


def append_doc(rel, note):
    p = os.path.join(PKG, rel)
    with open(p, "rb") as f:
        text = f.read().decode("utf-8-sig")
    if "自动登录 Administrator" in text:
        print(f"      skip (already documented): {rel}")
        return
    text = text.rstrip("\n") + "\n" + note
    with open(p, "wb") as f:
        f.write(b"\xef\xbb\xbf" + text.replace("\r\n", "\n").replace("\n", "\r\n").encode("utf-8"))
    print(f"      documented: {rel}")


def verify_encodings():
    """Fail loudly if any Windows-facing text file would render garbled."""
    bom_utf8 = [
        "scripts/flash.ps1", "scripts/lib-fastboot.ps1", "scripts/check_env.ps1",
        "scripts/verify_files.ps1", "drivers/INSTALL_ALL_DRIVERS.ps1",
        "README.zh-CN.md", "RELEASE_NOTES.md", "OOBE报错.txt",
        "scripts/winpe/unattend.xml",
    ]
    ascii_crlf = [
        "flash.bat", "check_env.bat", "verify_files.bat",
        "scripts/winpe/INSTALL_WIN11.BAT", "scripts/winpe/SetupComplete.cmd",
        "scripts/winpe/startnet.cmd",
    ]
    problems = []
    for rel in bom_utf8:
        p = os.path.join(PKG, rel)
        if not os.path.isfile(p):
            problems.append(f"{rel}: 缺失")
            continue
        b = open(p, "rb").read()
        if not b.startswith(b"\xef\xbb\xbf"):
            problems.append(f"{rel}: 缺 UTF-8 BOM（Windows 下会乱码）")
        if b.count(b"\n") != b.count(b"\r\n"):
            problems.append(f"{rel}: 含裸 LF")
    for rel in ascii_crlf:
        p = os.path.join(PKG, rel)
        if not os.path.isfile(p):
            problems.append(f"{rel}: 缺失")
            continue
        b = open(p, "rb").read()
        if any(c > 127 for c in b):
            problems.append(f"{rel}: 含非 ASCII 字节")
        if b"^" in b:
            problems.append(f"{rel}: 含 caret 转义")
        if b.count(b"\n") != b.count(b"\r\n"):
            problems.append(f"{rel}: 含裸 LF")
    if problems:
        raise SystemExit("[错误] 编码校验未通过：\n  " + "\n  ".join(problems))
    print(f"      OK: {len(bom_utf8)} 个 UTF-8 BOM + {len(ascii_crlf)} 个纯 ASCII 脚本通过校验")


def repack():
    for name in ("tb710fu-woa-uefi-20261211.zip", "tb710fu-woa-uefi-20261211.7z"):
        for p in (os.path.join(OUT, name), os.path.join(OUT, name + ".sha256")):
            if os.path.exists(p):
                os.remove(p)
    zip_path = os.path.join(OUT, "tb710fu-woa-uefi-20261211.zip")
    seven = os.path.join(OUT, "tb710fu-woa-uefi-20261211.7z")
    subprocess.run(["7z", "a", "-tzip", "-mm=Deflate", "-mx=5", "-mcu=on", zip_path,
                    "tb710fu-woa-uefi-20261211", "-xr!logs", "-xr!*.iso",
                    "-xr!super_esp.img"], cwd=OUT, check=True,
                   stdout=subprocess.DEVNULL)
    subprocess.run(["7z", "a", "-t7z", "-m0=LZMA2:d=16m", "-mf=off", "-mx=5", seven,
                    "tb710fu-woa-uefi-20261211", "-xr!logs", "-xr!*.iso",
                    "-xr!super_esp.img"], cwd=OUT, check=True,
                   stdout=subprocess.DEVNULL)
    for p in (zip_path, seven):
        digest = sha256(p)
        with open(p + ".sha256", "w", encoding="utf-8", newline="\n") as f:
            f.write(f"{digest}  {os.path.basename(p)}\n")
        print(f"      {os.path.basename(p):<38} {os.path.getsize(p):>10} B  {digest}")


def main():
    if not os.path.isdir(os.path.join(PKG, "scripts/winpe")):
        raise SystemExit(
            f"[错误] 包目录不存在或未解压：{PKG}\n"
            f"请先执行： cd {OUT} && 7z x -y tb710fu-woa-uefi-20261211.zip"
        )
    print("== 1. unattend.xml")
    write_unattend()
    print("== 2. WinPE 安装器注入无人值守文件")
    patch_install()
    print("== 3. 镜像生成器打包 unattend.xml")
    patch_builder()
    print("== 4. 校验清单/编码规范化")
    patch_finalizer()
    print("== 5. 文档说明")
    append_doc("README.zh-CN.md", README_NOTE)
    print("== 6. finalize + 编码校验 + 重新打包")
    subprocess.run([sys.executable, "-B", FINALIZE], check=True)
    verify_encodings()
    repack()
    print("\nDONE: 改动已落地并重新打包。下一步：")
    print("  cd %s && ./flash.sh --rebuild" % PKG)


if __name__ == "__main__":
    main()
