/*
 * tb710gpuprobe.c - Phase B1 Probe for TB710FU (SM8650)
 *
 * 1. Exact cmd-db ARC/BCM dump (cx/mx/mxc/gmxc/gfx/mmcx + SH0/MC0/ACV/CN0/MM0)
 * 2. Live DPU 10.0 INTF_1/2 VFP seamless refresh-rate test (60/90/48/30 -> restore 120 Hz)
 */
#include "../tb710cpu/wdm_cpu.h"

NTKERNELAPI LARGE_INTEGER KeQueryPerformanceCounter(PLARGE_INTEGER PerformanceFrequency);
NTKERNELAPI NTSTATUS KeDelayExecutionThread(CCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Interval);

#define LOG_CAP 32768u
static CHAR  g_Log[LOG_CAP];
static ULONG g_LogLen;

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

static VOID LStr(PCSTR s) {
    while (*s && g_LogLen < LOG_CAP - 1u) g_Log[g_LogLen++] = *s++;
}
static VOID LChr(CHAR c) {
    if (g_LogLen < LOG_CAP - 1u) g_Log[g_LogLen++] = c;
}
static VOID LU32(ULONG v) {
    CHAR tmp[16]; ULONG n = 0;
    if (!v) tmp[n++] = '0';
    else while (v && n < 12) { tmp[n++] = (CHAR)('0' + (v % 10u)); v /= 10u; }
    while (n) LChr(tmp[--n]);
}
static VOID LHex32(ULONG v) {
    static const CHAR h[] = "0123456789ABCDEF";
    LStr("0x");
    for (int sh = 28; sh >= 0; sh -= 4) LChr(h[(v >> sh) & 0xFu]);
}
static VOID LNl(VOID) { LStr("\r\n"); }

static __inline ULONG R32(volatile UCHAR *b, ULONG off) {
    __asm__ __volatile__("dmb sy" ::: "memory");
    ULONG v = *(volatile ULONG *)(b + off);
    __asm__ __volatile__("dmb sy" ::: "memory");
    return v;
}
static __inline VOID W32(volatile UCHAR *b, ULONG off, ULONG v) {
    __asm__ __volatile__("dmb sy" ::: "memory");
    *(volatile ULONG *)(b + off) = v;
    __asm__ __volatile__("dmb sy" ::: "memory");
}
static VOID SleepMs(ULONG ms) {
    LARGE_INTEGER dly;
    dly.QuadPart = -((LONGLONG)ms * 10000LL);
    KeDelayExecutionThread(KernelMode, FALSE, &dly);
}

static volatile UCHAR *MapIo(ULONGLONG pa, SIZE_T sz) {
    PHYSICAL_ADDRESS a; a.QuadPart = (LONGLONG)pa;
    return (volatile UCHAR *)MmMapIoSpaceEx(a, sz, PAGE_READWRITE | PAGE_NOCACHE);
}

static VOID LogFlush(VOID) {
    UNICODE_STRING path; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK iosb; HANDLE h = NULL;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\tb710gpuprobe.log");
    InitObjAttr(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL);
    memset(&iosb, 0, sizeof(iosb));
    NTSTATUS st = ZwCreateFile(&h, GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF,
        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (NT_SUCCESS(st) && h) {
        LARGE_INTEGER off; off.QuadPart = 0;
        ZwWriteFile(h, NULL, NULL, NULL, &iosb, g_Log, g_LogLen, &off, NULL);
        ZwClose(h);
    }
}

static VOID DumpCmdDb(VOID) {
    LStr("=== CMD_DB (0x81C60000) ==="); LNl();
    volatile UCHAR *db = MapIo(0x81C60000ULL, 0x20000u);
    if (!db) { LStr("MapIo failed"); LNl(); return; }
    ULONG ver = R32(db, 0), magic = R32(db, 4);
    LStr("ver="); LHex32(ver); LStr(" magic="); LHex32(magic); LNl();
    if (magic == 0x0C0330DBu) {
        for (ULONG i = 0; i < 8u; i++) {
            const volatile UCHAR *r = db + 8u + 16u * i;
            USHORT slv  = *(const volatile USHORT *)(r + 0);
            USHORT hOff = *(const volatile USHORT *)(r + 2);
            USHORT dOff = *(const volatile USHORT *)(r + 4);
            USHORT cnt  = *(const volatile USHORT *)(r + 6);
            if (slv == 0) break;
            LStr("SLV id="); LU32(slv); LStr(" cnt="); LU32(cnt);
            LStr(" hOff="); LHex32(hOff); LStr(" dOff="); LHex32(dOff); LNl();
            if (144u + hOff + 24u * cnt > 0x20000u) continue;
            const volatile UCHAR *e = db + 144u + hOff;
            for (ULONG j = 0; j < cnt; j++, e += 24u) {
                CHAR id[9];
                for (ULONG k = 0; k < 8u; k++) {
                    UCHAR c = e[k];
                    id[k] = (c >= 0x20 && c < 0x7F) ? (CHAR)c : 0;
                }
                id[8] = 0;
                ULONG addr = *(const volatile ULONG *)(e + 16);
                USHORT alen = *(const volatile USHORT *)(e + 20);
                USHORT aoff = *(const volatile USHORT *)(e + 22);
                ULONG absOff = 144u + dOff + aoff;
                if (slv == 3u) {
                    /* Dump ALL ARC rails */
                    LStr("  ARC "); LStr((PCSTR)id); LStr(" addr="); LHex32(addr);
                    LStr(" ("); LU32(addr); LStr(") len="); LU32(alen);
                    if (alen >= 2u && absOff + alen <= 0x20000u) {
                        const volatile USHORT *aux = (const volatile USHORT *)(db + absOff);
                        ULONG n = alen >> 1;
                        LStr(" lvls=[");
                        for (ULONG x = 0; x < n && x < 16u; x++) {
                            if (x) LChr(',');
                            LU32(aux[x]);
                        }
                        LStr("]");
                    }
                    LNl();
                } else if (slv == 5u) {
                    /* Dump GPU/display-relevant BCMs */
                    if ((id[0]=='S'&&id[1]=='H') || (id[0]=='M'&&id[1]=='C') ||
                        (id[0]=='A'&&id[1]=='C') || (id[0]=='C'&&id[1]=='N') ||
                        (id[0]=='M'&&id[1]=='M') || (id[0]=='M'&&id[1]=='N')) {
                        LStr("  BCM "); LStr((PCSTR)id); LStr(" addr="); LHex32(addr);
                        LStr(" ("); LU32(addr); LStr(") len="); LU32(alen);
                        if (alen >= 8u && absOff + 8u <= 0x20000u) {
                            const volatile UCHAR *aux = db + absOff;
                            ULONG unit = *(const volatile ULONG *)(aux + 0);
                            USHORT width = *(const volatile USHORT *)(aux + 4);
                            UCHAR vcd = aux[6];
                            LStr(" unit="); LU32(unit); LStr(" width="); LU32(width); LStr(" vcd="); LU32(vcd);
                        }
                        LNl();
                    }
                }
            }
        }
    }
    MmUnmapIoSpace((PVOID)db, 0x20000u);
}

static ULONG MeasureIntf1FpsX100(volatile UCHAR *mdp, ULONG ms) {
    LARGE_INTEGER freq, t0, t1;
    t0 = KeQueryPerformanceCounter(&freq);
    ULONG f0 = R32(mdp, 0x35000u + 0xACu);
    SleepMs(ms);
    ULONG f1 = R32(mdp, 0x35000u + 0xACu);
    t1 = KeQueryPerformanceCounter(NULL);
    ULONGLONG dtUs = (ULONGLONG)(t1.QuadPart - t0.QuadPart) * 1000000ULL / (ULONGLONG)freq.QuadPart;
    ULONG df = f1 - f0;
    return dtUs ? (ULONG)((ULONGLONG)df * 100000000ULL / dtUs) : 0u;
}

static VOID TestDpuVfpRefresh(VOID) {
    LStr("=== DPU 10.0 VFP REFRESH PROBE ==="); LNl();
    volatile UCHAR *cc = MapIo(0x0AF00000ULL, 0x10000u);
    if (!cc) return;
    BOOLEAN gateOpen = ((R32(cc, 0x8000u) & 1u) == 0u &&
                        (R32(cc, 0x800Cu) & 0x80000001u) == 1u &&
                        (R32(cc, 0x80A4u) & 0x80000001u) == 1u &&
                        (R32(cc, 0x9000u) & 0x80000007u) == 0x80000000u);
    MmUnmapIoSpace((PVOID)cc, 0x10000u);
    if (!gateOpen) { LStr("G116 CLOSED, skip"); LNl(); return; }

    volatile UCHAR *mdp = MapIo(0x0AE01000ULL, 0x40000u);
    volatile UCHAR *dsi0 = MapIo(0x0AE94000ULL, 0x1000u);
    volatile UCHAR *dsi1 = MapIo(0x0AE96000ULL, 0x1000u);
    if (!mdp || !dsi0 || !dsi1) goto out;

    ULONG hsync1 = R32(mdp, 0x35008u);
    ULONG htot = (hsync1 >> 16) & 0xFFFFu;
    ULONG origVper1 = R32(mdp, 0x3500Cu);
    ULONG origVper2 = R32(mdp, 0x3600Cu);
    ULONG origCfg1  = R32(mdp, 0x35004u);
    ULONG origCfg2  = R32(mdp, 0x36004u);
    ULONG origFetch1 = R32(mdp, 0x35170u);
    ULONG origFetch2 = R32(mdp, 0x36170u);
    ULONG origDsi0Tot = R32(dsi0, 0x2Cu);
    ULONG origDsi1Tot = R32(dsi1, 0x2Cu);
    ULONG intfAct = R32(mdp, 0x150F4u);
    LStr("orig htot="); LU32(htot); LStr(" vper1="); LHex32(origVper1);
    LStr(" cfg1="); LHex32(origCfg1); LStr(" fetch1="); LHex32(origFetch1);
    LStr(" intfAct="); LHex32(intfAct);
    LStr(" dsi0_tot="); LHex32(origDsi0Tot); LStr(" dsi1_tot="); LHex32(origDsi1Tot); LNl();

    if (htot != 589u || origVper1 != 2260u * 589u) {
        LStr("unexpected timing, abort VFP test"); LNl();
        goto out;
    }

    static const struct { ULONG hz; ULONG vtot; PCSTR tag; } kSteps[] = {
        { 120u, 2260u, "base120" },
        {  90u, 3013u, "test90"  },
        {  60u, 4520u, "test60"  },
        {  48u, 5650u, "test48"  },
        {  30u, 9040u, "test30"  },
        { 120u, 2260u, "rest120" },
    };

    ULONG fetchDelta1 = (origCfg1 & 0x80000000u) ? (origVper1 - origFetch1) : 0u;
    ULONG fetchDelta2 = (origCfg2 & 0x80000000u) ? (origVper2 - origFetch2) : 0u;

    for (ULONG s = 0; s < 6u; s++) {
        if (s > 0) {
            ULONG newVper = kSteps[s].vtot * htot;
            ULONG newDsi0 = (origDsi0Tot & 0xFFFFu) | (((kSteps[s].vtot - 1u) & 0xFFFFu) << 16);
            ULONG newDsi1 = (origDsi1Tot & 0xFFFFu) | (((kSteps[s].vtot - 1u) & 0xFFFFu) << 16);
            /* Exact TB710FU Linux idle_refresh_program() + idle_refresh_self_flush():
             * 1) Update DSI0/1 REG_DSI_TOTAL (0x2C) V_TOTAL = vtot - 1
             * 2) Update INTF_1/2 VSYNC_PERIOD_F0 + PROG_FETCH_START (if enabled)
             * 3) Write CTL0 CTL_INTF_FLUSH (0x110) = intfAct (0x6 = INTF_1|INTF_2)
             * 4) Write CTL0 CTL_FLUSH (0x018) = BIT(31) | BIT(17) */
            W32(dsi0, 0x2Cu, newDsi0);
            W32(dsi1, 0x2Cu, newDsi1);
            W32(mdp, 0x3500Cu, newVper);
            W32(mdp, 0x3600Cu, newVper);
            if (origCfg1 & 0x80000000u) W32(mdp, 0x35170u, newVper - fetchDelta1);
            if (origCfg2 & 0x80000000u) W32(mdp, 0x36170u, newVper - fetchDelta2);
            W32(mdp, 0x15110u, intfAct ? intfAct : 0x6u);
            W32(mdp, 0x15018u, (1u << 31) | (1u << 17));
            SleepMs(80u);
        }
        ULONG fps = MeasureIntf1FpsX100(mdp, 300u);
        LStr("  "); LStr(kSteps[s].tag); LStr(" (vtot="); LU32(kSteps[s].vtot);
        LStr("): meas_fps_x100="); LU32(fps);
        LStr(" ctl_fl="); LHex32(R32(mdp, 0x15018u));
        LStr(" intf_fl="); LHex32(R32(mdp, 0x15110u));
        LStr(" dsi0_tot="); LHex32(R32(dsi0, 0x2Cu));
        LStr(" dsi0_fifo="); LHex32(R32(dsi0, 0x0Cu));
        LStr(" dsi1_fifo="); LHex32(R32(dsi1, 0x0Cu)); LNl();
    }

    /* Guarantee clean restoration to 120 Hz */
    W32(dsi0, 0x2Cu, origDsi0Tot);
    W32(dsi1, 0x2Cu, origDsi1Tot);
    W32(mdp, 0x3500Cu, origVper1);
    W32(mdp, 0x3600Cu, origVper2);
    if (origCfg1 & 0x80000000u) W32(mdp, 0x35170u, origFetch1);
    if (origCfg2 & 0x80000000u) W32(mdp, 0x36170u, origFetch2);
    W32(mdp, 0x15110u, intfAct ? intfAct : 0x6u);
    W32(mdp, 0x15018u, (1u << 31) | (1u << 17));

out:
    if (dsi1) MmUnmapIoSpace((PVOID)dsi1, 0x1000u);
    if (dsi0) MmUnmapIoSpace((PVOID)dsi0, 0x1000u);
    if (mdp)  MmUnmapIoSpace((PVOID)mdp, 0x40000u);
}

static VOID ProbeUnload(PDRIVER_OBJECT drv) { (void)drv; }

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg) {
    (void)reg;
    drv->DriverUnload = ProbeUnload;
    g_LogLen = 0;
    LStr("TB710FU SM8650 Phase-B1 Probe (cmd-db + DPU VFP)"); LNl();
    DumpCmdDb();
    TestDpuVfpRefresh();
    LStr("=== PROBE DONE ==="); LNl();
    LogFlush();
    return STATUS_SUCCESS;
}
