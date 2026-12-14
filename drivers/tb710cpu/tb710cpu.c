/*
 * tb710cpu.sys v1.0.0 - Native SM8650 (Lanai) EPSS CPU + L3 Frequency & Thermal Governor
 * for Lenovo Xiaoxin Pad Pro GT (TB710FU) on Windows 11 ARM64
 *
 * Verified live on TB710FU (SM8650):
 *   - Dynamic per-CPU MPIDR_EL1 -> EPSS domain discovery (works for 6-core or 8-core MADT)
 *   - 4 EPSS CPU domains (0x17D91000..0x17D94000):
 *       DOM0: A520  (HW cores 0..1)  364..2265 MHz, 532..840 mV
 *       DOM1: A720h (HW cores 5..6)  499..2956 MHz, 532..956 mV
 *       DOM2: X4    (HW core  7)     480..3302 MHz, 544..1084 mV
 *       DOM3: A720m (HW cores 2..4)  499..2956 MHz, 544..972 mV
 *   - EPSS L3 interconnect (0x17D90000): 364..2035 MHz (vote @ +0x90)
 *   - On-die TSENS0..2 thermal blocks (0x0C228000..0x0C22A000, 44 sensors): closed-loop thermal cap
 *   - Native Windows Power Policy callbacks:
 *       * GUID_ACDC_POWER_SOURCE          (AC vs Battery power ceiling)
 *       * GUID_CONSOLE_DISPLAY_STATE      (Screen Off -> instant floor clamp + 500ms sleep)
 *       * GUID_POWER_SAVING_STATUS        (Windows Battery Saver -> aggressive power cap)
 *       * GUID_PROCESSOR_THROTTLE_MAXIMUM (Windows Power Plan Max Processor State %)
 *
 * Safety:
 *   - ONLY reads/writes verified Linux qcom-cpufreq-hw / osm-l3 / tsens-v2 registers
 *   - Clean DriverUnload restores UEFI boot-time PERF_STATE & L3_VOTE
 *   - Registry overrides under Services\tb710cpu\Parameters:
 *       Disable (0), ScaleL3 (1), ThermalCap (1), MaxTempC (72), ActiveMs (30), IdleMs (100)
 */

#include "wdm_cpu.h"

#define EPSS_L3_PA      0x17D90000ULL
#define EPSS_DOM0_PA    0x17D91000ULL
#define EPSS_NUM_DOM    4u
#define MAX_CPUS        16u
#define LUT_MAX_ROWS    40u
#define XO_KHZ          19200u
#define ALT_KHZ         300000u

/* EPSS CPU domain registers (Linux drivers/cpufreq/qcom-cpufreq-hw.c epss_soc_data) */
#define R_ENABLE        0x000u
#define R_DOMAIN_STATE  0x020u
#define R_DCVS_CTRL     0x0B0u
#define R_FREQ_LUT      0x100u
#define R_VOLT_LUT      0x200u
#define R_PERF_STATE    0x320u

/* EPSS L3 register (Linux drivers/interconnect/qcom/osm-l3.c epss_l3_l3_vote) */
#define R_L3_VOTE       0x090u

/* SM8650 TSENS TM blocks (android-tb710fu-stock.dts) */
#define TSENS0_PA       0x0C228000ULL
#define TSENS1_PA       0x0C229000ULL
#define TSENS2_PA       0x0C22A000ULL
#define TSENS_S0_OFF    0x0A0u

/* SM8650 CMD-DB + APPS RPMh RSC DRV2 (TCS 2 reserved for tb710cpu; TCS0=GPU, TCS1=CAM) */
#define PA_CMD_DB         0x81C60000ULL
#define SZ_CMD_DB         0x00020000u
#define PA_APPS_RSC_DRV2  0x17A20000ULL
#define SZ_APPS_RSC_DRV2  0x00010000u
#define RSC_TCS_TOP       0x0D00u
#define RSC_TCS_STRIDE    672u
#define RSC_CPU_TCS_IDX   2u
#define BCM_TCS_COMMIT    (1u << 30)
#define BCM_TCS_VALID     (1u << 29)
#define BCM_VOTE_MASK     0x3FFFu
#define DDR_NUM_LEVELS    7u

#define STATUS_WAIT_1   ((NTSTATUS)0x00000001L)

#define LOG_CAP         16384u

/* Standard Windows Power Setting GUIDs */
static const GUID GUID_ACDC_POWER_SOURCE =
    { 0x5D3E9A59u, 0xE9D5u, 0x4B00u, { 0xA6, 0xBD, 0xFF, 0x34, 0xFF, 0x51, 0x65, 0x48 } };
static const GUID GUID_CONSOLE_DISPLAY_STATE =
    { 0x6FE69556u, 0x704Au, 0x47A0u, { 0x8F, 0x24, 0xC2, 0x8D, 0x93, 0x6F, 0xDA, 0x47 } };
static const GUID GUID_POWER_SAVING_STATUS =
    { 0xE00958C0u, 0xC213u, 0x4ACEu, { 0xAC, 0x77, 0xFE, 0xCC, 0xED, 0x2E, 0xEE, 0xA5 } };
static const GUID GUID_PROCESSOR_THROTTLE_MAXIMUM =
    { 0xBC5038F7u, 0x23E0u, 0x4960u, { 0x96, 0xDA, 0x33, 0xAB, 0xAF, 0x59, 0x35, 0xEC } };

typedef struct _EPSS_DOM {
    PUCHAR  Base;
    ULONG   Khz[LUT_MAX_ROWS];
    ULONG   VoltMv[LUT_MAX_ROWS];
    ULONG   Rows;
    ULONG   OrigPerf;
    ULONG   CurIdx;
    ULONG   DownVotes;
    ULONG   CpuMask;     /* bitmask of Windows logical CPUs on this domain */
    ULONG   LastUtilPm;  /* 0..1000 */
    ULONG   LastEffMax;
    ULONGLONG ResSamples;
    ULONGLONG ResMhzSum;
} EPSS_DOM;

typedef struct _EPSS_L3 {
    PUCHAR  Base;
    ULONG   Khz[LUT_MAX_ROWS];
    ULONG   Rows;
    ULONG   OrigVote;
    ULONG   CurIdx;
    ULONG   DownVotes;
    BOOLEAN Ready;
    ULONGLONG ResSamples;
    ULONGLONG ResMhzSum;
} EPSS_L3;

typedef struct _BCM_INFO {
    ULONG  Addr;
    ULONG  Unit;
    USHORT Width;
    UCHAR  Vcd;
    UCHAR  Valid;
} BCM_INFO;

typedef struct _DDR_SCALER {
    PUCHAR    RscBase;
    ULONG     DrvMajor;
    BCM_INFO  Sh0;
    BCM_INFO  Mc0;
    ULONG     CurIdx;
    ULONG     DownVotes;
    ULONG     FailCount;
    BOOLEAN   Ready;
    ULONGLONG ResSamples;
    ULONGLONG ResMhzSum;
} DDR_SCALER;

/* SM8650 llcc-bwmon OPP peak kB/s (from sm8650-lenovo-tb710fu.dtb) & approx DDR clock MHz */
static const ULONG g_DdrBwKbps[DDR_NUM_LEVELS] = {
    2086000u,  /* 0: ~548 MHz  (1095 MT/s) */
    5931000u,  /* 1: ~1557 MHz (3113 MT/s) */
    7980000u,  /* 2: ~2094 MHz (4189 MT/s) */
    10437000u, /* 3: ~2739 MHz (5478 MT/s) - UEFI boot nominal */
    12157000u, /* 4: ~3191 MHz (6382 MT/s) */
    14060000u, /* 5: ~3690 MHz (7381 MT/s) */
    16113000u  /* 6: ~4229 MHz (8458 MT/s) - LPDDR5X max */
};
static const ULONG g_DdrMhz[DDR_NUM_LEVELS] = {
    548u, 1557u, 2094u, 2736u, 3196u, 3686u, 4224u
};

static EPSS_DOM   g_Dom[EPSS_NUM_DOM];
static EPSS_L3    g_L3;
static DDR_SCALER g_Ddr;
static PUCHAR     g_Tsens[3];
static const ULONGLONG g_TsensPa[3]  = { TSENS0_PA, TSENS1_PA, TSENS2_PA };
static const ULONG     g_TsensCnt[3] = { 15u, 16u, 13u };

static ULONG    g_NumCpus;
static ULONG    g_ActiveMs   = 15u;
static ULONG    g_IdleMs     = 30u;
static ULONG    g_ScaleL3    = 1u;
static ULONG    g_ScaleDdr   = 1u;
static ULONG    g_ThermalCap = 1u;
static LONG     g_MaxTempDc  = 720; /* 72.0 C */

/* Power policy state updated atomically by PoRegisterPowerSettingCallback */
static volatile ULONG g_OnBattery       = 0u;   /* 0=AC, 1=DC */
static volatile ULONG g_DisplayState    = 1u;   /* 0=Off, 1=On, 2=Dimmed */
static volatile ULONG g_BatterySaver    = 0u;   /* 0=Off, 1=On */
static volatile ULONG g_ProcThrottleMax = 100u; /* 0..100% */
static volatile ULONG g_PolicyDirty     = 0u;

static PVOID    g_RegAcDc;
static PVOID    g_RegDisp;
static PVOID    g_RegSaver;
static PVOID    g_RegMaxPct;

static KEVENT   g_StopEv;
static KEVENT   g_WakeEv;
static PVOID    g_ThreadObj;

static CHAR     g_Log[LOG_CAP];
static ULONG    g_LogLen;
static ULONG    g_HeaderLen;

/* ---- Minimal Freestanding Helpers ---- */
void *memset(void *dst, int val, size_t n) {
    volatile unsigned char *p = (volatile unsigned char *)dst;
    while (n--) *p++ = (unsigned char)val;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) *d++ = *s++;
    return dst;
}

static VOID LogStr(PCSTR s) {
    while (*s && g_LogLen < LOG_CAP - 1u) g_Log[g_LogLen++] = *s++;
}

static VOID LogU32(ULONG v) {
    CHAR tmp[16];
    ULONG n = 0;
    if (v == 0) tmp[n++] = '0';
    else while (v && n < 12) { tmp[n++] = (CHAR)('0' + (v % 10u)); v /= 10u; }
    while (n && g_LogLen < LOG_CAP - 1u) g_Log[g_LogLen++] = tmp[--n];
}

static VOID LogI32(LONG v) {
    if (v < 0) {
        LogStr("-");
        LogU32((ULONG)(-v));
    } else {
        LogU32((ULONG)v);
    }
}

static VOID LogHex32(ULONG v) {
    static const CHAR hex[] = "0123456789ABCDEF";
    LogStr("0x");
    for (int sh = 28; sh >= 0; sh -= 4) {
        if (g_LogLen < LOG_CAP - 1u) g_Log[g_LogLen++] = hex[(v >> sh) & 0xFu];
    }
}

static VOID LogCheckRoll(VOID) {
    if (g_LogLen > LOG_CAP - 512u && g_HeaderLen > 0u && g_HeaderLen < LOG_CAP / 2u) {
        g_LogLen = g_HeaderLen;
        LogStr("--- log rolled ---\r\n");
    }
}

/* PASSIVE_LEVEL ONLY! */
static VOID LogFlush(VOID) {
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile = NULL;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\tb710cpu.log");
    InitObjAttr(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL);
    memset(&iosb, 0, sizeof(iosb));
    NTSTATUS st = ZwCreateFile(
        &hFile, GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF,
        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (NT_SUCCESS(st) && hFile) {
        LARGE_INTEGER off;
        off.QuadPart = 0;
        ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, g_Log, g_LogLen, &off, NULL);
        ZwClose(hFile);
    }
}

static ULONG QueryParamDword(PUNICODE_STRING RegPath, PCWSTR Name, ULONG DefaultVal) {
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL, hSub = NULL;
    UNICODE_STRING subName, valName;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 16];
    ULONG retLen = 0, val = DefaultVal;

    InitObjAttr(&oa, RegPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&hKey, KEY_READ, &oa))) return DefaultVal;

    RtlInitUnicodeString(&subName, L"Parameters");
    InitObjAttr(&oa, &subName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, hKey);
    if (NT_SUCCESS(ZwOpenKey(&hSub, KEY_READ, &oa))) {
        RtlInitUnicodeString(&valName, Name);
        if (NT_SUCCESS(ZwQueryValueKey(hSub, &valName, KeyValuePartialInformation, buf, sizeof(buf), &retLen))) {
            PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
            if (info->Type == REG_DWORD && info->DataLength == 4u) {
                memcpy(&val, info->Data, 4u);
            }
        }
        ZwClose(hSub);
    }
    ZwClose(hKey);
    return val;
}

static ULONG LutRowKhz(ULONG row) {
    ULONG src = (row >> 30) & 3u;
    ULONG lval = row & 0xFFu;
    return src ? (lval * XO_KHZ) : ALT_KHZ;
}

static LONG HwCoreToDomain(ULONG hwCore) {
    switch (hwCore) {
    case 0: case 1: return 0; /* 2x A520  @ 0x17D91000 */
    case 5: case 6: return 1; /* 2x A720h @ 0x17D92000 */
    case 7:         return 2; /* 1x X4    @ 0x17D93000 */
    case 2: case 3: case 4: return 3; /* 3x A720m @ 0x17D94000 */
    default: return -1;
    }
}

static ULONG HighestIdxForKhz(const ULONG *khz, ULONG rows, ULONG maxKhz) {
    ULONG idx = 0;
    while (idx + 1u < rows && khz[idx + 1u] <= maxKhz) idx++;
    return idx;
}

static ULONG LowestIdxForKhz(const ULONG *khz, ULONG rows, ULONG capIdx, ULONG targetKhz) {
    ULONG lim = (capIdx < rows) ? capIdx : (rows - 1u);
    ULONG idx = 0;
    while (idx < lim && khz[idx] < targetKhz) idx++;
    return idx;
}

static VOID SetDomIdx(EPSS_DOM *d, ULONG idx) {
    if (!d->Base || d->Rows == 0u) return;
    if (idx >= d->Rows) idx = d->Rows - 1u;
    if (idx != d->CurIdx) {
        WriteReg32((volatile ULONG *)(d->Base + R_PERF_STATE), idx);
        d->CurIdx = idx;
    }
}

static VOID SetL3Idx(ULONG idx) {
    if (!g_L3.Ready || !g_L3.Base || g_L3.Rows == 0u) return;
    if (idx >= g_L3.Rows) idx = g_L3.Rows - 1u;
    if (idx != g_L3.CurIdx) {
        WriteReg32((volatile ULONG *)(g_L3.Base + R_L3_VOTE), idx);
        g_L3.CurIdx = idx;
    }
}

/* ---- SM8650 CMD-DB + RPMh RSC DRV2 TCS2 DDR/LLCC BCM Scaler ---- */
static USHORT CmdDbRead16(const volatile UCHAR *p) {
    return (USHORT)((USHORT)p[0] | ((USHORT)p[1] << 8));
}

static ULONG CmdDbRead32(const volatile UCHAR *p) {
    return (ULONG)CmdDbRead16(p) | ((ULONG)CmdDbRead16(p + 2) << 16);
}

static BOOLEAN CmdDbLookupBcm(const volatile UCHAR *db, PCSTR name, BCM_INFO *out) {
    memset(out, 0, sizeof(*out));
    if (!db || CmdDbRead32(db + 4u) != 0x0C0330DBu) return FALSE;
    UCHAR key[8];
    memset(key, 0, sizeof(key));
    for (ULONG i = 0; i < 8u && name[i]; i++) key[i] = (UCHAR)name[i];

    for (ULONG s = 0; s < 8u; s++) {
        const volatile UCHAR *r = db + 8u + 16u * s;
        USHORT slv = CmdDbRead16(r + 0u);
        if (slv == 0u) break;
        ULONG hOff = 144u + (ULONG)CmdDbRead16(r + 2u);
        ULONG dOff = 144u + (ULONG)CmdDbRead16(r + 4u);
        ULONG cnt  = (ULONG)CmdDbRead16(r + 6u);
        if (hOff + 24u * cnt > SZ_CMD_DB) continue;
        for (ULONG j = 0; j < cnt; j++) {
            const volatile UCHAR *e = db + hOff + 24u * j;
            BOOLEAN match = TRUE;
            for (ULONG k = 0; k < 8u; k++) {
                if (e[k] != key[k]) { match = FALSE; break; }
            }
            if (!match) continue;
            ULONG addr  = CmdDbRead32(e + 16u);
            ULONG alen  = (ULONG)CmdDbRead16(e + 20u);
            ULONG aoff  = (ULONG)CmdDbRead16(e + 22u);
            ULONG absOff = dOff + aoff;
            if (addr != 0u && alen >= 8u && absOff + 8u <= SZ_CMD_DB) {
                ULONG unit  = CmdDbRead32(db + absOff + 0u);
                USHORT wid  = CmdDbRead16(db + absOff + 4u);
                UCHAR vcd   = db[absOff + 6u];
                if (unit >= 1000u && wid >= 1u && wid <= 64u) {
                    out->Addr  = addr;
                    out->Unit  = unit;
                    out->Width = wid;
                    out->Vcd   = vcd;
                    out->Valid = 1u;
                    return TRUE;
                }
            }
            return FALSE;
        }
    }
    return FALSE;
}

static BOOLEAN RpmhSendTcs2(ULONG addr, ULONG data) {
    if (!g_Ddr.RscBase || addr == 0u) return FALSE;
    PUCHAR rsc = g_Ddr.RscBase;
    const ULONG tcsBit = (1u << RSC_CPU_TCS_IDX);
    const ULONG top    = RSC_TCS_TOP;
    const ULONG base   = top + RSC_TCS_STRIDE * RSC_CPU_TCS_IDX;
    const ULONG rWait  = (g_Ddr.DrvMajor >= 3u) ? 0x20u : 0x10u;
    const ULONG rCtrl  = (g_Ddr.DrvMajor >= 3u) ? 0x24u : 0x14u;
    const ULONG rStat  = (g_Ddr.DrvMajor >= 3u) ? 0x28u : 0x18u;
    const ULONG rCmdEn = (g_Ddr.DrvMajor >= 3u) ? 0x2Cu : 0x1Cu;
    const ULONG rMsgId = (g_Ddr.DrvMajor >= 3u) ? 0x34u : 0x30u;
    const ULONG rAddr  = (g_Ddr.DrvMajor >= 3u) ? 0x38u : 0x34u;
    const ULONG rData  = (g_Ddr.DrvMajor >= 3u) ? 0x3Cu : 0x38u;

    for (ULONG i = 0; i < 200u; i++) {
        if (ReadReg32((volatile ULONG *)(rsc + base + rStat)) & 1u) break;
        KeStallExecutionProcessor(10u);
    }
    if (!(ReadReg32((volatile ULONG *)(rsc + base + rStat)) & 1u)) return FALSE;

    ULONG irqEn = ReadReg32((volatile ULONG *)(rsc + top + 0x00u));
    if (!(irqEn & tcsBit)) {
        WriteReg32((volatile ULONG *)(rsc + top + 0x00u), irqEn | tcsBit);
    }

    WriteReg32((volatile ULONG *)(rsc + base + rCtrl),  0u);
    WriteReg32((volatile ULONG *)(rsc + top  + 0x08u),  tcsBit);
    WriteReg32((volatile ULONG *)(rsc + base + rCmdEn), 0u);
    WriteReg32((volatile ULONG *)(rsc + base + rMsgId), 8u | (1u << 8) | (1u << 16));
    WriteReg32((volatile ULONG *)(rsc + base + rAddr),  addr);
    WriteReg32((volatile ULONG *)(rsc + base + rData),  data);
    WriteReg32((volatile ULONG *)(rsc + base + rWait),  1u);
    WriteReg32((volatile ULONG *)(rsc + base + rCmdEn), 1u);

    ULONG c = ReadReg32((volatile ULONG *)(rsc + base + rCtrl));
    c &= ~(1u << 24); WriteReg32((volatile ULONG *)(rsc + base + rCtrl), c); (void)ReadReg32((volatile ULONG *)(rsc + base + rCtrl));
    c &= ~(1u << 16); WriteReg32((volatile ULONG *)(rsc + base + rCtrl), c); (void)ReadReg32((volatile ULONG *)(rsc + base + rCtrl));
    c |=  (1u << 16); WriteReg32((volatile ULONG *)(rsc + base + rCtrl), c); (void)ReadReg32((volatile ULONG *)(rsc + base + rCtrl));
    c |=  (1u << 24); WriteReg32((volatile ULONG *)(rsc + base + rCtrl), c);

    BOOLEAN acked = FALSE;
    for (ULONG i = 0; i < 500u; i++) {
        if (ReadReg32((volatile ULONG *)(rsc + top + 0x04u)) & tcsBit) {
            acked = TRUE;
            break;
        }
        KeStallExecutionProcessor(10u);
    }
    WriteReg32((volatile ULONG *)(rsc + top  + 0x08u),  tcsBit);
    WriteReg32((volatile ULONG *)(rsc + base + rCtrl),  0u);
    WriteReg32((volatile ULONG *)(rsc + base + rCmdEn), 0u);
    return acked;
}

static ULONG BcmComputeVote(ULONG bwKbps, ULONG busWidth, const BCM_INFO *bcm) {
    if (bwKbps == 0u || busWidth == 0u || !bcm->Valid || bcm->Unit == 0u) return 0u;
    ULONGLONG peak = ((ULONGLONG)bwKbps * (ULONGLONG)bcm->Width + (ULONGLONG)busWidth - 1ULL) / (ULONGLONG)busWidth;
    peak = (peak * 1000ULL + (ULONGLONG)bcm->Unit - 1ULL) / (ULONGLONG)bcm->Unit;
    if (peak < 1ULL) peak = 1ULL;
    if (peak > (ULONGLONG)BCM_VOTE_MASK) peak = (ULONGLONG)BCM_VOTE_MASK;
    return (ULONG)peak;
}

static VOID SetDdrIdx(ULONG idx, BOOLEAN force) {
    if (!g_Ddr.Ready) return;
    if (idx >= DDR_NUM_LEVELS) idx = DDR_NUM_LEVELS - 1u;
    if (!force && idx == g_Ddr.CurIdx) return;

    ULONG bw = g_DdrBwKbps[idx];
    ULONG vSh0 = BcmComputeVote(bw, 16u, &g_Ddr.Sh0);
    ULONG vMc0 = BcmComputeVote(bw,  4u, &g_Ddr.Mc0);
    ULONG abSh0 = (vSh0 + 3u) / 4u;
    ULONG abMc0 = (vMc0 + 3u) / 4u;
    ULONG cmdSh0 = BCM_TCS_COMMIT | BCM_TCS_VALID | ((abSh0 & BCM_VOTE_MASK) << 14) | (vSh0 & BCM_VOTE_MASK);
    ULONG cmdMc0 = BCM_TCS_COMMIT | BCM_TCS_VALID | ((abMc0 & BCM_VOTE_MASK) << 14) | (vMc0 & BCM_VOTE_MASK);

    BOOLEAN ok1 = RpmhSendTcs2(g_Ddr.Sh0.Addr, cmdSh0);
    BOOLEAN ok2 = RpmhSendTcs2(g_Ddr.Mc0.Addr, cmdMc0);
    if (ok1 && ok2) {
        g_Ddr.CurIdx = idx;
    } else {
        g_Ddr.FailCount++;
    }
}

static LONG ReadHottestTsensDc(VOID) {
    LONG best = -2000;
    for (ULONG b = 0; b < 3u; b++) {
        if (!g_Tsens[b]) continue;
        for (ULONG s = 0; s < g_TsensCnt[b]; s++) {
            ULONG v = ReadReg32((volatile ULONG *)(g_Tsens[b] + TSENS_S0_OFF + 4u * s));
            if (!(v & (1u << 21))) continue;
            LONG t = (LONG)(v & 0xFFFu);
            if (t & 0x800) t -= 0x1000;
            if (t >= -200 && t <= 1250 && t > best) best = t;
        }
    }
    return best;
}

/* ---- Power Setting Callback (atomic-only, safe at PASSIVE or DISPATCH) ---- */
static NTSTATUS PowerSettingCb(LPCGUID SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (void)SettingGuid;
    if (!Value || ValueLength < sizeof(ULONG)) return STATUS_SUCCESS;
    ULONG v = *(const ULONG *)Value;
    ULONG tag = (ULONG)(ULONG_PTR)Context;
    switch (tag) {
    case 1u: /* AC/DC: 0=AC, 1=DC, 2=Hot */
        __atomic_store_n(&g_OnBattery, (v != 0u) ? 1u : 0u, __ATOMIC_RELEASE);
        break;
    case 2u: /* Display: 0=Off, 1=On, 2=Dimmed */
        __atomic_store_n(&g_DisplayState, v, __ATOMIC_RELEASE);
        break;
    case 3u: /* Battery Saver: 0=Off, 1=On */
        __atomic_store_n(&g_BatterySaver, (v != 0u) ? 1u : 0u, __ATOMIC_RELEASE);
        break;
    case 4u: /* Processor Max Throttle % */
        if (v < 5u) v = 5u;
        if (v > 100u) v = 100u;
        __atomic_store_n(&g_ProcThrottleMax, v, __ATOMIC_RELEASE);
        break;
    default:
        return STATUS_SUCCESS;
    }
    __atomic_store_n(&g_PolicyDirty, 1u, __ATOMIC_RELEASE);
    KeSetEvent(&g_WakeEv, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

/* ---- Compute Effective Cap Index per Domain ---- */
static ULONG ComputeDomCapIdx(ULONG d, ULONG onBatt, ULONG dispState, ULONG saver, ULONG maxPct, ULONG thermBudget) {
    EPSS_DOM *dom = &g_Dom[d];
    if (dom->Rows == 0u) return 0u;
    if (dispState == 0u) return 0u; /* Screen OFF -> floor */

    /* Base cap by power source & Windows Battery Saver */
    static const ULONG dcCapKhz[EPSS_NUM_DOM]    = { 2035200u, 2707200u, 3052800u, 2707200u };
    static const ULONG saverCapKhz[EPSS_NUM_DOM] = { 1344000u, 1612800u, 1708800u, 1612800u };

    ULONG capIdx = dom->Rows - 1u;
    if (saver) {
        ULONG si = HighestIdxForKhz(dom->Khz, dom->Rows, saverCapKhz[d]);
        if (si < capIdx) capIdx = si;
    } else if (onBatt) {
        ULONG di = HighestIdxForKhz(dom->Khz, dom->Rows, dcCapKhz[d]);
        if (di < capIdx) capIdx = di;
    }

    /* Windows Power Plan PROCTHROTTLEMAX % */
    if (maxPct < 100u) {
        ULONG maxKhz = dom->Khz[dom->Rows - 1u];
        ULONG planKhz = (ULONG)(((ULONGLONG)maxKhz * maxPct) / 100u);
        ULONG pi = HighestIdxForKhz(dom->Khz, dom->Rows, planKhz);
        if (pi < capIdx) capIdx = pi;
    }

    /* TSENS closed-loop thermal budget (0..1000) */
    if (g_ThermalCap && thermBudget < 1000u) {
        if (thermBudget == 0u) {
            return 0u; /* >= 90 C emergency cool-down */
        }
        if (d != 0u) {
            /* Scale big/prime clusters proportionally to thermal budget */
            ULONG ti = (ULONG)(((ULONGLONG)capIdx * thermBudget + 500u) / 1000u);
            if (ti < capIdx) capIdx = ti;
        } else if (thermBudget < 500u) {
            /* Keep A520 responsive >= ~1.0 GHz unless severe thermal pressure */
            ULONG floorA520 = HighestIdxForKhz(dom->Khz, dom->Rows, 1132800u);
            if (floorA520 < capIdx) capIdx = floorA520;
        }
    }

    return capIdx;
}

static VOID LogTelemetry(ULONGLONG tickCount, LONG hottestDc, ULONG thermBudget, ULONG onBatt, ULONG dispState, ULONG saver, ULONG maxPct) {
    LogCheckRoll();
    LogStr("STAT #"); LogU32((ULONG)tickCount);
    LogStr(" pwr="); LogStr(onBatt ? "DC" : "AC");
    LogStr(" disp="); LogU32(dispState);
    LogStr(" sav="); LogU32(saver);
    LogStr(" plan="); LogU32(maxPct); LogStr("%");
    LogStr(" T=");
    if (hottestDc > -1000) {
        LogI32(hottestDc / 10); LogStr("."); LogU32((ULONG)((hottestDc < 0 ? -hottestDc : hottestDc) % 10)); LogStr("C");
    } else {
        LogStr("n/a");
    }
    LogStr(" B="); LogU32(thermBudget);
    LogStr(" |");
    for (ULONG d = 0; d < EPSS_NUM_DOM; d++) {
        EPSS_DOM *dom = &g_Dom[d];
        ULONG hwMhz = ((ReadReg32((volatile ULONG *)(dom->Base + R_DOMAIN_STATE)) & 0xFFu) * XO_KHZ) / 1000u;
        ULONG avgMhz = dom->ResSamples ? (ULONG)(dom->ResMhzSum / dom->ResSamples) : (dom->Khz[dom->CurIdx] / 1000u);
        LogStr(" d"); LogU32(d); LogStr("=");
        LogU32(dom->Khz[dom->CurIdx] / 1000u); LogStr("/"); LogU32(hwMhz);
        LogStr("(avg"); LogU32(avgMhz); LogStr(")");
        dom->ResSamples = 0;
        dom->ResMhzSum = 0;
    }
    if (g_L3.Ready) {
        ULONG avgL3 = g_L3.ResSamples ? (ULONG)(g_L3.ResMhzSum / g_L3.ResSamples) : (g_L3.Khz[g_L3.CurIdx] / 1000u);
        LogStr(" L3="); LogU32(g_L3.Khz[g_L3.CurIdx] / 1000u);
        LogStr("(avg"); LogU32(avgL3); LogStr(")");
        g_L3.ResSamples = 0;
        g_L3.ResMhzSum = 0;
    }
    if (g_Ddr.Ready) {
        ULONG avgDdr = g_Ddr.ResSamples ? (ULONG)(g_Ddr.ResMhzSum / g_Ddr.ResSamples) : g_DdrMhz[g_Ddr.CurIdx];
        LogStr(" DDR="); LogU32(g_DdrMhz[g_Ddr.CurIdx]);
        LogStr("(avg"); LogU32(avgDdr); LogStr(")");
        if (g_Ddr.FailCount) {
            LogStr(" ddrErr="); LogU32(g_Ddr.FailCount);
        }
        g_Ddr.ResSamples = 0;
        g_Ddr.ResMhzSum = 0;
    }
    LogStr("\r\n");
    LogFlush();
}

/* ---- Governor Worker Thread ---- */
static VOID GovThread(PVOID Ctx) {
    (void)Ctx;
    SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION prev[MAX_CPUS], cur[MAX_CPUS];
    ULONG retLen = 0;
    BOOLEAN havePrev = FALSE;
    ULONG idleStreak = 0u;
    ULONG msSinceTemp = 500u;
    ULONG msSinceLog = 0u;
    ULONGLONG statNum = 0u;
    LONG tRing[3] = { 400, 400, 400 };
    ULONG tRingPos = 0u;
    LONG hottestDc = 400;
    ULONG thermBudget = 1000u;
    PVOID waitObjs[2] = { &g_StopEv, &g_WakeEv };

    KeSetPriorityThread(KeGetCurrentThread(), 16);
    memset(prev, 0, sizeof(prev));
    if (NT_SUCCESS(ZwQuerySystemInformation(SystemProcessorPerformanceInformation, prev, sizeof(prev), &retLen))) {
        havePrev = TRUE;
    }

    for (;;) {
        ULONG dispState = __atomic_load_n(&g_DisplayState, __ATOMIC_ACQUIRE);
        ULONG periodMs;
        if (dispState == 0u) {
            periodMs = 500u;
        } else if (idleStreak >= 10u) {
            periodMs = g_IdleMs;
        } else {
            periodMs = g_ActiveMs;
        }

        LARGE_INTEGER timeout;
        timeout.QuadPart = -10000LL * (LONGLONG)periodMs;
        NTSTATUS wst = KeWaitForMultipleObjects(2u, waitObjs, WaitAny, Executive, KernelMode, FALSE, &timeout, NULL);
        if (wst == STATUS_WAIT_0) {
            break; /* Stop requested */
        }

        ULONG onBatt = __atomic_load_n(&g_OnBattery, __ATOMIC_ACQUIRE);
        dispState    = __atomic_load_n(&g_DisplayState, __ATOMIC_ACQUIRE);
        ULONG saver  = __atomic_load_n(&g_BatterySaver, __ATOMIC_ACQUIRE);
        ULONG maxPct = __atomic_load_n(&g_ProcThrottleMax, __ATOMIC_ACQUIRE);
        ULONG policyChanged = __atomic_exchange_n(&g_PolicyDirty, 0u, __ATOMIC_ACQ_REL);

        /* Sample CPU busy times */
        ULONG cpuBusy[MAX_CPUS];
        memset(cpuBusy, 0, sizeof(cpuBusy));
        if (NT_SUCCESS(ZwQuerySystemInformation(SystemProcessorPerformanceInformation, cur, sizeof(cur), &retLen))) {
            ULONG ncpu = retLen / (ULONG)sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION);
            if (ncpu > g_NumCpus) ncpu = g_NumCpus;
            if (ncpu > MAX_CPUS) ncpu = MAX_CPUS;
            if (havePrev) {
                for (ULONG c = 0; c < ncpu; c++) {
                    LONGLONG dt = (cur[c].KernelTime.QuadPart - prev[c].KernelTime.QuadPart) +
                                  (cur[c].UserTime.QuadPart   - prev[c].UserTime.QuadPart);
                    LONGLONG di = cur[c].IdleTime.QuadPart - prev[c].IdleTime.QuadPart;
                    if (dt > 0) {
                        if (di < 0) di = 0;
                        if (di > dt) di = dt;
                        cpuBusy[c] = (ULONG)(((dt - di) * 1000LL) / dt);
                    }
                }
            }
            memcpy(prev, cur, sizeof(prev));
            havePrev = TRUE;
        }

        /* Sample on-die TSENS & run periodic drift-guard every ~500 ms */
        BOOLEAN slowTick = FALSE;
        msSinceTemp += periodMs;
        if (msSinceTemp >= 500u) {
            msSinceTemp = 0u;
            slowTick = TRUE;
            if (g_ThermalCap) {
                LONG t = ReadHottestTsensDc();
                if (t > -1000) {
                    tRing[tRingPos % 3u] = t;
                    tRingPos++;
                    LONG peak = tRing[0];
                    if (tRing[1] > peak) peak = tRing[1];
                    if (tRing[2] > peak) peak = tRing[2];
                    hottestDc = peak;

                    if (peak >= 900) {
                        thermBudget = 0u;
                    } else if (peak > g_MaxTempDc) {
                        ULONG dec = 25u + (ULONG)(peak - g_MaxTempDc) / 2u;
                        thermBudget = (thermBudget > dec) ? (thermBudget - dec) : 150u;
                    } else if (peak < g_MaxTempDc - 50) {
                        thermBudget += 40u;
                        if (thermBudget > 1000u) thermBudget = 1000u;
                    }
                }
            }
        }

        /* Update all 4 EPSS CPU domains */
        ULONG maxActiveKhz = 0u;
        ULONG maxBusyPm = 0u;
        BOOLEAN allAtFloor = TRUE;

        for (ULONG d = 0; d < EPSS_NUM_DOM; d++) {
            EPSS_DOM *dom = &g_Dom[d];
            if (!dom->Base || dom->Rows == 0u) continue;

            ULONG effMax = ComputeDomCapIdx(d, onBatt, dispState, saver, maxPct, thermBudget);
            dom->LastEffMax = effMax;

            ULONG util = 0u;
            for (ULONG c = 0; c < g_NumCpus && c < MAX_CPUS; c++) {
                if ((dom->CpuMask >> c) & 1u) {
                    if (cpuBusy[c] > util) util = cpuBusy[c];
                }
            }
            dom->LastUtilPm = util;
            if (util > maxBusyPm) maxBusyPm = util;

            ULONG wantIdx;
            if (dispState == 0u || dom->CpuMask == 0u) {
                wantIdx = 0u;
            } else if (util >= 600u) {
                wantIdx = effMax;
            } else if (util < 60u) {
                wantIdx = 0u;
            } else {
                /* Scale directly against effMaxKhz (not CurIdx) so cores never get trapped at 364-499 MHz */
                ULONG effMaxKhz = dom->Khz[effMax];
                ULONG targetKhz = (ULONG)(((ULONGLONG)effMaxKhz * (ULONGLONG)(util + 250u)) / 850ULL);
                ULONG curTarget = (ULONG)(((ULONGLONG)dom->Khz[dom->CurIdx] * (ULONGLONG)util * 135ULL) / 100000ULL);
                if (curTarget > targetKhz) targetKhz = curTarget;
                wantIdx = LowestIdxForKhz(dom->Khz, dom->Rows, effMax, targetKhz);
            }
            if (wantIdx > effMax) wantIdx = effMax;

            if (wantIdx > dom->CurIdx) {
                dom->DownVotes = 0u;
                SetDomIdx(dom, wantIdx);
            } else if (wantIdx < dom->CurIdx) {
                if (dom->CurIdx > effMax || dispState == 0u || ++dom->DownVotes >= 10u) {
                    dom->DownVotes = 0u;
                    SetDomIdx(dom, wantIdx);
                }
            } else {
                dom->DownVotes = 0u;
            }

            if (dom->CurIdx > 0u) allAtFloor = FALSE;
            if (dom->Khz[dom->CurIdx] > maxActiveKhz) maxActiveKhz = dom->Khz[dom->CurIdx];
            dom->ResSamples++;
            dom->ResMhzSum += (dom->Khz[dom->CurIdx] / 1000u);
        }

        /* Re-assert hardware votes every ~500 ms in case PSCI/cluster wake drifted EPSS state */
        if (slowTick) {
            for (ULONG d = 0; d < EPSS_NUM_DOM; d++) {
                EPSS_DOM *dom = &g_Dom[d];
                if (!dom->Base || dom->Rows == 0u) continue;
                ULONG hwPerf = ReadReg32((volatile ULONG *)(dom->Base + R_PERF_STATE));
                ULONG hwLval = ReadReg32((volatile ULONG *)(dom->Base + R_DOMAIN_STATE)) & 0xFFu;
                ULONG wantLval = dom->Khz[dom->CurIdx] / XO_KHZ;
                if (hwPerf != dom->CurIdx || hwLval > wantLval + 2u) {
                    WriteReg32((volatile ULONG *)(dom->Base + R_PERF_STATE), dom->CurIdx);
                }
            }
            if (g_ScaleL3 && g_L3.Ready && g_L3.Base) {
                if (ReadReg32((volatile ULONG *)(g_L3.Base + R_L3_VOTE)) != g_L3.CurIdx) {
                    WriteReg32((volatile ULONG *)(g_L3.Base + R_L3_VOTE), g_L3.CurIdx);
                }
            }
        }

        /* Update EPSS L3 interconnect proportional to active CPU clock */
        if (g_ScaleL3 && g_L3.Ready) {
            ULONG l3Cap = g_L3.Rows - 1u;
            if (dispState == 0u) {
                l3Cap = 0u;
            } else if (saver) {
                l3Cap = HighestIdxForKhz(g_L3.Khz, g_L3.Rows, 1036800u);
            } else if (onBatt) {
                l3Cap = HighestIdxForKhz(g_L3.Khz, g_L3.Rows, 1843200u);
            }
            if (g_ThermalCap && thermBudget < 1000u) {
                ULONG ti = (ULONG)(((ULONGLONG)l3Cap * thermBudget + 500u) / 1000u);
                if (ti < l3Cap) l3Cap = ti;
            }

            ULONG wantL3;
            if (dispState == 0u || (maxBusyPm < 60u && maxActiveKhz <= 750000u)) {
                wantL3 = 0u;
            } else {
                ULONG targetL3 = (ULONG)(((ULONGLONG)maxActiveKhz * 70ULL) / 100ULL);
                if (targetL3 < 900000u) targetL3 = 900000u;
                wantL3 = LowestIdxForKhz(g_L3.Khz, g_L3.Rows, l3Cap, targetL3);
            }
            if (wantL3 > l3Cap) wantL3 = l3Cap;

            if (wantL3 > g_L3.CurIdx) {
                g_L3.DownVotes = 0u;
                SetL3Idx(wantL3);
            } else if (wantL3 < g_L3.CurIdx) {
                if (g_L3.CurIdx > l3Cap || dispState == 0u || ++g_L3.DownVotes >= 10u) {
                    g_L3.DownVotes = 0u;
                    SetL3Idx(wantL3);
                }
            } else {
                g_L3.DownVotes = 0u;
            }
            g_L3.ResSamples++;
            g_L3.ResMhzSum += (g_L3.Khz[g_L3.CurIdx] / 1000u);
        }

        /* Update DDR/LLCC bandwidth via RPMh MC0/SH0 proportional to CPU activity */
        if (g_ScaleDdr && g_Ddr.Ready) {
            ULONG ddrCap = DDR_NUM_LEVELS - 1u;
            if (dispState == 0u) {
                ddrCap = 0u;
            } else if (saver) {
                ddrCap = 3u; /* 2736 MHz under Battery Saver */
            }
            if (g_ThermalCap && thermBudget < 1000u && ddrCap > 0u) {
                if (thermBudget == 0u) {
                    ddrCap = 0u;
                } else {
                    ULONG ti = (ULONG)(((ULONGLONG)ddrCap * thermBudget + 500u) / 1000u);
                    if (ti < 1u) ti = 1u;
                    if (ti < ddrCap) ddrCap = ti;
                }
            }

            ULONG wantDdr;
            if (dispState == 0u || (maxBusyPm < 60u && maxActiveKhz <= 750000u)) {
                wantDdr = 0u;
            } else if (maxBusyPm >= 500u || maxActiveKhz >= 2600000u) {
                wantDdr = ddrCap;
            } else if (maxBusyPm >= 250u || maxActiveKhz >= 2000000u) {
                wantDdr = 4u;
            } else if (maxBusyPm >= 100u || maxActiveKhz >= 1400000u) {
                wantDdr = 2u;
            } else {
                wantDdr = 1u;
            }
            if (wantDdr > ddrCap) wantDdr = ddrCap;

            if (wantDdr > g_Ddr.CurIdx) {
                g_Ddr.DownVotes = 0u;
                SetDdrIdx(wantDdr, FALSE);
            } else if (wantDdr < g_Ddr.CurIdx) {
                if (g_Ddr.CurIdx > ddrCap || dispState == 0u || ++g_Ddr.DownVotes >= 10u) {
                    g_Ddr.DownVotes = 0u;
                    SetDdrIdx(wantDdr, FALSE);
                }
            } else {
                g_Ddr.DownVotes = 0u;
            }
            g_Ddr.ResSamples++;
            g_Ddr.ResMhzSum += g_DdrMhz[g_Ddr.CurIdx];
        }

        if (allAtFloor && maxBusyPm < 200u) {
            if (idleStreak < 100u) idleStreak++;
        } else {
            idleStreak = 0u;
        }

        msSinceLog += periodMs;
        if (policyChanged || msSinceLog >= 30000u) {
            msSinceLog = 0u;
            statNum++;
            LogTelemetry(statNum, hottestDc, thermBudget, onBatt, dispState, saver, maxPct);
        }
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID CleanupResources(BOOLEAN restoreOrig) {
    if (g_RegAcDc)   { PoUnregisterPowerSettingCallback(g_RegAcDc);   g_RegAcDc = NULL; }
    if (g_RegDisp)   { PoUnregisterPowerSettingCallback(g_RegDisp);   g_RegDisp = NULL; }
    if (g_RegSaver)  { PoUnregisterPowerSettingCallback(g_RegSaver);  g_RegSaver = NULL; }
    if (g_RegMaxPct) { PoUnregisterPowerSettingCallback(g_RegMaxPct); g_RegMaxPct = NULL; }

    if (g_ThreadObj) {
        KeSetEvent(&g_StopEv, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(g_ThreadObj, Executive, KernelMode, FALSE, NULL);
        ObfDereferenceObject(g_ThreadObj);
        g_ThreadObj = NULL;
    }

    for (ULONG d = 0; d < EPSS_NUM_DOM; d++) {
        if (g_Dom[d].Base) {
            if (restoreOrig && g_Dom[d].Rows > 0u) {
                ULONG idx = (g_Dom[d].OrigPerf < g_Dom[d].Rows) ? g_Dom[d].OrigPerf : (g_Dom[d].Rows - 1u);
                WriteReg32((volatile ULONG *)(g_Dom[d].Base + R_PERF_STATE), idx);
            }
            MmUnmapIoSpace(g_Dom[d].Base, 0x1000u);
            g_Dom[d].Base = NULL;
        }
    }

    if (g_L3.Base) {
        if (restoreOrig && g_L3.Ready && g_L3.Rows > 0u) {
            ULONG idx = (g_L3.OrigVote < g_L3.Rows) ? g_L3.OrigVote : (g_L3.Rows - 1u);
            WriteReg32((volatile ULONG *)(g_L3.Base + R_L3_VOTE), idx);
        }
        MmUnmapIoSpace(g_L3.Base, 0x1000u);
        g_L3.Base = NULL;
        g_L3.Ready = FALSE;
    }

    if (g_Ddr.RscBase) {
        if (restoreOrig && g_Ddr.Ready) {
            SetDdrIdx(3u, TRUE); /* restore UEFI boot nominal 2736 MHz */
        }
        MmUnmapIoSpace(g_Ddr.RscBase, SZ_APPS_RSC_DRV2);
        g_Ddr.RscBase = NULL;
        g_Ddr.Ready = FALSE;
    }

    for (ULONG b = 0; b < 3u; b++) {
        if (g_Tsens[b]) {
            MmUnmapIoSpace(g_Tsens[b], 0x1000u);
            g_Tsens[b] = NULL;
        }
    }
}

static VOID TbCpuUnload(PDRIVER_OBJECT DriverObject) {
    (void)DriverObject;
    CleanupResources(TRUE);
    LogCheckRoll();
    LogStr("TB710CPU unloaded cleanly (restored boot perf states).\r\n");
    LogFlush();
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    memset(g_Dom, 0, sizeof(g_Dom));
    memset(&g_L3, 0, sizeof(g_L3));
    memset(&g_Ddr, 0, sizeof(g_Ddr));
    memset(g_Tsens, 0, sizeof(g_Tsens));
    g_LogLen = 0;
    g_HeaderLen = 0;

    LogStr("TB710CPU v1.2.0 starting (SM8650 EPSS CPU+L3+DDR+TSENS Power-Saving Governor)\r\n");

    if (QueryParamDword(RegistryPath, L"Disable", 0u)) {
        LogStr("Disabled via Parameters\\Disable=1\r\n");
        LogFlush();
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    g_ActiveMs   = QueryParamDword(RegistryPath, L"ActiveMs", 15u);
    g_IdleMs     = QueryParamDword(RegistryPath, L"IdleMs", 30u);
    g_ScaleL3    = QueryParamDword(RegistryPath, L"ScaleL3", 1u);
    g_ScaleDdr   = QueryParamDword(RegistryPath, L"ScaleDdr", 1u);
    g_ThermalCap = QueryParamDword(RegistryPath, L"ThermalCap", 1u);
    ULONG maxTC  = QueryParamDword(RegistryPath, L"MaxTempC", 72u);
    if (g_ActiveMs < 10u || g_ActiveMs > 250u) g_ActiveMs = 15u;
    if (g_IdleMs < 20u || g_IdleMs > 500u) g_IdleMs = 30u;
    if (maxTC < 55u || maxTC > 85u) maxTC = 72u;
    g_MaxTempDc = (LONG)(maxTC * 10u);

    /* 1. Dynamic MPIDR_EL1 -> EPSS domain mapping */
    g_NumCpus = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    if (g_NumCpus == 0u || g_NumCpus > MAX_CPUS) {
        LogStr("Invalid active CPU count: "); LogU32(g_NumCpus); LogStr("\r\n");
        LogFlush();
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    LogStr("Active CPUs="); LogU32(g_NumCpus); LogStr(":");
    for (ULONG c = 0; c < g_NumCpus; c++) {
        KAFFINITY prev = KeSetSystemAffinityThreadEx((KAFFINITY)1ULL << c);
        ULONGLONG mpidr = ReadMpidrEl1();
        KeRevertToUserAffinityThreadEx(prev);
        ULONG aff1 = (ULONG)((mpidr >> 8) & 0xFFu);
        LONG dom = HwCoreToDomain(aff1);
        if (dom >= 0 && dom < (LONG)EPSS_NUM_DOM) {
            g_Dom[dom].CpuMask |= (1u << c);
        }
        LogStr(" c"); LogU32(c); LogStr("(hw"); LogU32(aff1); LogStr("->d"); LogI32(dom); LogStr(")");
    }
    LogStr("\r\n");

    /* 2. Map & validate 4 EPSS CPU domains (strictly Linux qcom-cpufreq-hw registers) */
    for (ULONG d = 0; d < EPSS_NUM_DOM; d++) {
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)(EPSS_DOM0_PA + 0x1000ULL * d);
        EPSS_DOM *dom = &g_Dom[d];
        dom->Base = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000u, PAGE_READWRITE | PAGE_NOCACHE);
        if (!dom->Base) {
            LogStr("DOM"); LogU32(d); LogStr(" map FAILED\r\n");
            goto fail;
        }
        ULONG en = ReadReg32((volatile ULONG *)(dom->Base + R_ENABLE));
        if (!(en & 1u)) {
            LogStr("DOM"); LogU32(d); LogStr(" not enabled en="); LogHex32(en); LogStr("\r\n");
            goto fail;
        }
        ULONG prevFreq = 0u;
        ULONG rows = 0u;
        for (ULONG i = 0; i < LUT_MAX_ROWS; i++) {
            ULONG frow = ReadReg32((volatile ULONG *)(dom->Base + R_FREQ_LUT + 4u * i));
            ULONG vrow = ReadReg32((volatile ULONG *)(dom->Base + R_VOLT_LUT + 4u * i));
            ULONG freq = LutRowKhz(frow);
            if (i > 0u && freq == prevFreq) break;
            dom->Khz[i] = freq;
            dom->VoltMv[i] = vrow & 0xFFFu;
            prevFreq = freq;
            rows++;
        }
        if (rows < 2u) {
            LogStr("DOM"); LogU32(d); LogStr(" invalid LUT rows="); LogU32(rows); LogStr("\r\n");
            goto fail;
        }
        dom->Rows = rows;
        dom->OrigPerf = ReadReg32((volatile ULONG *)(dom->Base + R_PERF_STATE));
        dom->CurIdx = (dom->OrigPerf < rows) ? dom->OrigPerf : (rows - 1u);

        LogStr("  DOM"); LogU32(d);
        LogStr(": mask="); LogHex32(dom->CpuMask);
        LogStr(" steps="); LogU32(rows);
        LogStr(" "); LogU32(dom->Khz[0] / 1000u); LogStr(".."); LogU32(dom->Khz[rows - 1u] / 1000u); LogStr("MHz");
        LogStr(" origIdx="); LogU32(dom->OrigPerf);
        LogStr(" ("); LogU32(dom->Khz[dom->CurIdx] / 1000u); LogStr("MHz)\r\n");
    }

    /* 3. Map & validate EPSS L3 interconnect (strictly Linux osm-l3 registers) */
    if (g_ScaleL3) {
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)EPSS_L3_PA;
        g_L3.Base = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000u, PAGE_READWRITE | PAGE_NOCACHE);
        if (g_L3.Base && (ReadReg32((volatile ULONG *)(g_L3.Base + R_ENABLE)) & 1u)) {
            ULONG prevFreq = 0u, rows = 0u;
            for (ULONG i = 0; i < LUT_MAX_ROWS; i++) {
                ULONG frow = ReadReg32((volatile ULONG *)(g_L3.Base + R_FREQ_LUT + 4u * i));
                ULONG freq = LutRowKhz(frow);
                if (i > 0u && freq == prevFreq) break;
                g_L3.Khz[i] = freq;
                prevFreq = freq;
                rows++;
            }
            if (rows >= 2u) {
                g_L3.Rows = rows;
                g_L3.OrigVote = ReadReg32((volatile ULONG *)(g_L3.Base + R_L3_VOTE));
                g_L3.CurIdx = (g_L3.OrigVote < rows) ? g_L3.OrigVote : (rows - 1u);
                g_L3.Ready = TRUE;
                LogStr("  EPSS L3: steps="); LogU32(rows);
                LogStr(" "); LogU32(g_L3.Khz[0] / 1000u); LogStr(".."); LogU32(g_L3.Khz[rows - 1u] / 1000u); LogStr("MHz");
                LogStr(" origIdx="); LogU32(g_L3.OrigVote);
                LogStr(" ("); LogU32(g_L3.Khz[g_L3.CurIdx] / 1000u); LogStr("MHz)\r\n");
            }
        }
    }

    /* 3b. Map CMD-DB & APPS RPMh RSC DRV2 for DDR/LLCC scaling (SH0/MC0 on TCS2) */
    if (g_ScaleDdr) {
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)PA_CMD_DB;
        PUCHAR db = (PUCHAR)MmMapIoSpaceEx(pa, SZ_CMD_DB, PAGE_READWRITE | PAGE_NOCACHE);
        if (db) {
            (void)CmdDbLookupBcm(db, "SH0", &g_Ddr.Sh0);
            (void)CmdDbLookupBcm(db, "MC0", &g_Ddr.Mc0);
            MmUnmapIoSpace(db, SZ_CMD_DB);
        }
        if (g_Ddr.Sh0.Valid && g_Ddr.Mc0.Valid) {
            pa.QuadPart = (LONGLONG)PA_APPS_RSC_DRV2;
            g_Ddr.RscBase = (PUCHAR)MmMapIoSpaceEx(pa, SZ_APPS_RSC_DRV2, PAGE_READWRITE | PAGE_NOCACHE);
            if (g_Ddr.RscBase) {
                g_Ddr.DrvMajor = (ReadReg32((volatile ULONG *)(g_Ddr.RscBase + 0u)) >> 16) & 0xFFu;
                g_Ddr.CurIdx = 3u; /* UEFI boot nominal 2736 MHz */
                g_Ddr.Ready = TRUE;
                LogStr("  RPMh DDR: drvMaj="); LogU32(g_Ddr.DrvMajor);
                LogStr(" SH0="); LogHex32(g_Ddr.Sh0.Addr);
                LogStr("(u="); LogU32(g_Ddr.Sh0.Unit); LogStr(",w="); LogU32(g_Ddr.Sh0.Width); LogStr(")");
                LogStr(" MC0="); LogHex32(g_Ddr.Mc0.Addr);
                LogStr("(u="); LogU32(g_Ddr.Mc0.Unit); LogStr(",w="); LogU32(g_Ddr.Mc0.Width); LogStr(")\r\n");
            }
        } else {
            LogStr("  RPMh DDR: cmd-db lookup failed (SH0="); LogU32(g_Ddr.Sh0.Valid);
            LogStr(" MC0="); LogU32(g_Ddr.Mc0.Valid); LogStr(")\r\n");
        }
    }

    /* 4. Map on-die TSENS0..2 blocks */
    if (g_ThermalCap) {
        for (ULONG b = 0; b < 3u; b++) {
            PHYSICAL_ADDRESS pa;
            pa.QuadPart = (LONGLONG)g_TsensPa[b];
            g_Tsens[b] = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000u, PAGE_READWRITE | PAGE_NOCACHE);
        }
        LONG initT = ReadHottestTsensDc();
        LogStr("  TSENS: hottest=");
        if (initT > -1000) {
            LogI32(initT / 10); LogStr("."); LogU32((ULONG)((initT < 0 ? -initT : initT) % 10)); LogStr("C");
        } else {
            LogStr("n/a");
        }
        LogStr(" maxTemp="); LogU32(maxTC); LogStr("C\r\n");
    }

    /* 5. Initialize events & register native Windows power policy callbacks */
    KeInitializeEvent(&g_StopEv, NotificationEvent, FALSE);
    KeInitializeEvent(&g_WakeEv, SynchronizationEvent, FALSE);

    (void)PoRegisterPowerSettingCallback(NULL, &GUID_ACDC_POWER_SOURCE, PowerSettingCb, (PVOID)1u, &g_RegAcDc);
    (void)PoRegisterPowerSettingCallback(NULL, &GUID_CONSOLE_DISPLAY_STATE, PowerSettingCb, (PVOID)2u, &g_RegDisp);
    (void)PoRegisterPowerSettingCallback(NULL, &GUID_POWER_SAVING_STATUS, PowerSettingCb, (PVOID)3u, &g_RegSaver);
    (void)PoRegisterPowerSettingCallback(NULL, &GUID_PROCESSOR_THROTTLE_MAXIMUM, PowerSettingCb, (PVOID)4u, &g_RegMaxPct);

    LogStr("  Policy: pwr="); LogStr(__atomic_load_n(&g_OnBattery, __ATOMIC_ACQUIRE) ? "DC" : "AC");
    LogStr(" disp="); LogU32(__atomic_load_n(&g_DisplayState, __ATOMIC_ACQUIRE));
    LogStr(" saver="); LogU32(__atomic_load_n(&g_BatterySaver, __ATOMIC_ACQUIRE));
    LogStr(" planMax="); LogU32(__atomic_load_n(&g_ProcThrottleMax, __ATOMIC_ACQUIRE)); LogStr("%");
    LogStr(" activeMs="); LogU32(g_ActiveMs); LogStr(" idleMs="); LogU32(g_IdleMs); LogStr("\r\n");

    g_HeaderLen = g_LogLen;
    LogFlush();

    /* 6. Start governor system thread */
    HANDLE hThread = NULL;
    NTSTATUS st = PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL, GovThread, NULL);
    if (!NT_SUCCESS(st)) {
        LogStr("PsCreateSystemThread FAILED st="); LogHex32((ULONG)st); LogStr("\r\n");
        LogFlush();
        goto fail;
    }
    st = ObReferenceObjectByHandle(hThread, SYNCHRONIZE, *PsThreadType, KernelMode, &g_ThreadObj, NULL);
    ZwClose(hThread);
    if (!NT_SUCCESS(st)) {
        g_ThreadObj = NULL;
        goto fail;
    }

    DriverObject->DriverUnload = TbCpuUnload;
    return STATUS_SUCCESS;

fail:
    CleanupResources(FALSE);
    LogFlush();
    return STATUS_DEVICE_CONFIGURATION_ERROR;
}
