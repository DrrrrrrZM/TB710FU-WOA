#!/bin/bash
set -u
R=/run/media/asus/Work/PadProGT/work/woa-drivers/upstream-ref/QualcommPEP
W=/run/media/asus/Work/PadProGT/work/woa-drivers/wdk-26100/c/Include
O=/tmp/pepobj; mkdir -p $O; rm -f $O/*.err $O/*.obj
INC="-I /tmp/pepstub -I /tmp/pepshim -I $R/Framework/PEP/inc -I $R/Framework/PEP/8845/inc -I $R/Framework/DeviceLib/inc -I $R/SystemLibs/GLINK/inc -I $R/SystemLibs/SCMI/inc -I $R/SystemLibs/SCMI/8845/inc -I $R/SystemLibs/ARC/inc -I $R/SystemLibs/CmdDb/inc -I $R/SystemLibs/DAL/inc -I $R/SystemLibs/ICB/8845/inc -I $R/SystemLibs/NPA/inc -I $R/SystemLibs/PPP/8845/inc -I $R/SystemLibs/RPMh/8845/inc -I $R/SystemLibs/TLMM/8845/inc -I $R/SystemLibs/Tsens/inc -I $R/SystemLibs/clock/8845/inc -I $R/api -I $W/10.0.26100.0/km -I $W/10.0.26100.0/km/crt -I $W/10.0.26100.0/shared -I $W/10.0.26100.0/ucrt -I $W/wdf/kmdf/1.33"
DEF="-D_ARM64_ -D_WIN64 -DNTDDI_VERSION=0x0A000010 -D_WIN32_WINNT=0x0A00 -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=33"
cd $R/qcpep8845
python3 -I - <<'PY' > /tmp/pepsrc.txt
import re
x=open('QcPep8845.vcxproj',encoding='utf-8',errors='ignore').read()
for m in re.findall(r'<ClCompile Include="([^"]+)"',x):
    print(m.replace('\\','/'))
PY
cat /tmp/pepsrc.txt | xargs -P 8 -I{} bash -c 'src="{}"; base=$(basename "$src"); clang-cl --target=aarch64-pc-windows-msvc -c -std=c17 -Wno-everything '"$INC $DEF"' "$src" -Fo'"$O"'/"${base%.*}.obj" 2>'"$O"'/"${base%.*}.err" || echo "FAIL $src"'
echo "=== errors ==="; cat $O/*.err 2>/dev/null | head -60; echo "=== objs ==="; ls $O/*.obj 2>/dev/null | wc -l
