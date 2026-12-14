/*
 * tb710bl.sys - Native Windows 11 ARM64 Monitor Lower Filter Driver
 * for Lenovo Xiaoxin Pad Pro GT (TB710FU / Qualcomm SM8650)
 *
 * Drives BOTH Silergy SY7758 6-channel LED backlight controllers (7-bit I2C 0x2E)
 * via true open-drain TLMM GPIO I2C (zero GENI/GPI/DMA/SMMU dependency, because
 * SM8650 QUPv3 Wrap1 SE6 & SE2 have FIFO_IF_DISABLE=1 and TZ-owned GPI mode):
 *   - Master  : TLMM GPIO 56 (SDA @ 0x0F138000), GPIO 57 (SCL @ 0x0F139000)
 *   - Follower: TLMM GPIO 40 (SDA @ 0x0F128000), GPIO 41 (SCL @ 0x0F129000)
 *
 * Intercepts Windows monitor.sys Brightness V2 IOCTLs (0x00230C00..0x00230C14)
 * on DISPLAY\DEFAULT_MONITOR\1&8713bca&0&UID0 (works directly on BasicDisplay.sys
 * without modifying any Microsoft inbox binary) and handles D0/D3 display blanking.
 */

#include "wdm_bl.h"

/* ---- SM8650 TLMM GPIO Addresses & Register Bits (verified from pinctrl-sm8650.c) ---- */
#define TLMM_GPIO40_PHYS        0x0F128000ULL /* I2C2 SDA (Follower SY7758) */
#define TLMM_GPIO41_PHYS        0x0F129000ULL /* I2C2 SCL (Follower SY7758) */
#define TLMM_GPIO56_PHYS        0x0F138000ULL /* I2C6 SDA (Master   SY7758) */
#define TLMM_GPIO57_PHYS        0x0F139000ULL /* I2C6 SCL (Master   SY7758) */

#define TLMM_CTL_OFF            0x00u
#define TLMM_IO_OFF             0x04u
#define TLMM_MUX_MASK           (0xFu << 2)
#define TLMM_OE_BIT             (1u << 9)
#define TLMM_IN_BIT             (1u << 0)
#define TLMM_OUT_BIT            (1u << 1)

/* ~100 kHz Standard Mode I2C half-period (5 us -> 10 us period = 100 kHz) */
#define I2C_HALF_US             5u

/* ---- Silergy SY7758 ---- */
#define SY7758_I2C_ADDR         0x2Eu
#define SY7758_REG_DEV_CTL      0x01u
#define SY7758_REG_DEV_ID       0x03u
#define SY7758_REG_BRT_L        0x10u
#define SY7758_REG_BRT_H        0x11u
#define SY7758_REG_OTP_CFG0     0xA0u
#define SY7758_REG_OTP_CFG1     0xA1u
#define SY7758_REG_OTP_CFG2     0xA2u
#define SY7758_REG_OTP_CFG5     0xA5u
#define SY7758_REG_OTP_CFG9     0xA9u
#define SY7758_EXPECTED_ID      0x63u
#define SY7758_MIN_ACTIVE_HW    40u
#define SY7758_MAX_HW           4080u

/* ---- Windows monitor.sys Brightness V2 IOCTLs (verified from ARM64 monitor.sys 26300) ---- */
#define IOCTL_MON_QUERY_CAPS            0x00230C00u /* Out: 8 B   { ULONG Ver=2; ULONG Caps=0; } */
#define IOCTL_MON_QUERY_LEVELS          0x00230C04u /* Out: 208 B { ULONG Ver=2; UCHAR Cnt; UCHAR Lvls[]; } */
#define IOCTL_MON_QUERY_BRIGHTNESS      0x00230C08u /* Out: 12 B  { ULONG Ver=2; UCHAR Lvl; } */
#define IOCTL_MON_SET_BRIGHTNESS        0x00230C0Cu /* In:  32 B  { ULONG Ver; UCHAR Lvl; } */
#define IOCTL_MON_SET_STATE             0x00230C10u /* In:  4 B */
#define IOCTL_MON_SET_OPTIMIZATION      0x00230C14u /* In:  4 B */

#define LOG_BUF_CAP 8192u

typedef struct _GPIO_PIN {
    PUCHAR Base;
    ULONG  OrigCtl;
    ULONG  BaseCfg; /* func=0, OE=0, preserves original pull / i2c_pull / drv */
} GPIO_PIN, *PGPIO_PIN;

typedef struct _GPIO_I2C_BUS {
    GPIO_PIN Sda;
    GPIO_PIN Scl;
} GPIO_I2C_BUS, *PGPIO_I2C_BUS;

typedef struct _TB_BL_EXT {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  Pdo;
    PDEVICE_OBJECT  LowerDevice;
    KSPIN_LOCK      Lock;

    GPIO_I2C_BUS    BusMaster;   /* GPIO 56/57 (I2C6) */
    GPIO_I2C_BUS    BusFollower; /* GPIO 40/41 (I2C2) */

    BOOLEAN         HwReady;
    BOOLEAN         MasterOk;
    BOOLEAN         FollowerOk;
    BOOLEAN         DisplayOff;
    UCHAR           CurrentLevel;   /* 0..100 */
    ULONG           CurrentHwBrt;   /* 0..4080 */
    ULONG           SetCount;
    ULONG           I2cErrors;

    ULONG           LogLen;
    CHAR            LogBuf[LOG_BUF_CAP];
} TB_BL_EXT, *PTB_BL_EXT;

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

static VOID LogAppendStr(PTB_BL_EXT E, PCSTR s) {
    while (*s && E->LogLen < LOG_BUF_CAP - 1u) {
        E->LogBuf[E->LogLen++] = *s++;
    }
}

static VOID LogAppendU32(PTB_BL_EXT E, ULONG v) {
    CHAR tmp[16];
    ULONG n = 0;
    if (v == 0) { tmp[n++] = '0'; }
    else { while (v > 0 && n < 12) { tmp[n++] = (CHAR)('0' + (v % 10u)); v /= 10u; } }
    while (n > 0 && E->LogLen < LOG_BUF_CAP - 1u) E->LogBuf[E->LogLen++] = tmp[--n];
}

static VOID LogAppendHex(PTB_BL_EXT E, ULONG v) {
    static const CHAR hex[] = "0123456789ABCDEF";
    LogAppendStr(E, "0x");
    for (int sh = 28; sh >= 0; sh -= 4) {
        if (E->LogLen < LOG_BUF_CAP - 1u) {
            E->LogBuf[E->LogLen++] = hex[(v >> sh) & 0xFu];
        }
    }
}

static VOID LogAppendHex8(PTB_BL_EXT E, ULONG v) {
    static const CHAR hex[] = "0123456789ABCDEF";
    LogAppendStr(E, "0x");
    if (E->LogLen < LOG_BUF_CAP - 1u) E->LogBuf[E->LogLen++] = hex[(v >> 4) & 0xFu];
    if (E->LogLen < LOG_BUF_CAP - 1u) E->LogBuf[E->LogLen++] = hex[v & 0xFu];
}

/* PASSIVE_LEVEL ONLY! */
static VOID LogFlushFile(PTB_BL_EXT E) {
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile = NULL;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\tb710bl.log");
    InitObjAttr(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE);
    memset(&iosb, 0, sizeof(iosb));
    NTSTATUS st = ZwCreateFile(
        &hFile, GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF,
        FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (NT_SUCCESS(st) && hFile) {
        LARGE_INTEGER off;
        off.QuadPart = 0;
        ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, E->LogBuf, E->LogLen, &off, NULL);
        ZwClose(hFile);
    }
}

/* ---- Perceptual Curve: 0..100 <-> 40..4080 ---- */
static ULONG LevelToHw(UCHAR lvl) {
    if (lvl > 100u) lvl = 100u;
    ULONG x = (ULONG)lvl;
    ULONG hw = SY7758_MIN_ACTIVE_HW + ((SY7758_MAX_HW - SY7758_MIN_ACTIVE_HW) * x * x + 5000u) / 10000u;
    if (hw > SY7758_MAX_HW) hw = SY7758_MAX_HW;
    return hw;
}

static UCHAR HwToLevel(ULONG hw) {
    if (hw <= SY7758_MIN_ACTIVE_HW) return 0u;
    if (hw >= SY7758_MAX_HW) return 100u;
    UCHAR best = 50u;
    ULONG bestDiff = 0xFFFFFFFFu;
    for (UCHAR l = 0; l <= 100u; l++) {
        ULONG h = LevelToHw(l);
        ULONG d = (h >= hw) ? (h - hw) : (hw - h);
        if (d < bestDiff) {
            bestDiff = d;
            best = l;
        }
    }
    return best;
}

/* ---- True Open-Drain TLMM GPIO I2C Bit-Bang Engine ---- */
FORCEINLINE VOID PinReleaseHigh(PGPIO_PIN p) {
    WriteReg32((volatile ULONG *)(p->Base + TLMM_CTL_OFF), p->BaseCfg);
}

FORCEINLINE VOID PinDriveLow(PGPIO_PIN p) {
    WriteReg32((volatile ULONG *)(p->Base + TLMM_IO_OFF), 0u);
    WriteReg32((volatile ULONG *)(p->Base + TLMM_CTL_OFF), p->BaseCfg | TLMM_OE_BIT);
}

FORCEINLINE BOOLEAN PinReadIn(PGPIO_PIN p) {
    return (ReadReg32((volatile ULONG *)(p->Base + TLMM_IO_OFF)) & TLMM_IN_BIT) != 0u;
}

static BOOLEAN SclReleaseWaitHigh(PGPIO_I2C_BUS bus) {
    PinReleaseHigh(&bus->Scl);
    KeStallExecutionProcessor(I2C_HALF_US);
    for (ULONG t = 0; t < 200u; t++) {
        if (PinReadIn(&bus->Scl)) return TRUE;
        KeStallExecutionProcessor(5);
    }
    return FALSE;
}

static VOID GpioI2cStart(PGPIO_I2C_BUS bus) {
    PinReleaseHigh(&bus->Sda);
    SclReleaseWaitHigh(bus);
    PinDriveLow(&bus->Sda);
    KeStallExecutionProcessor(I2C_HALF_US);
    PinDriveLow(&bus->Scl);
    KeStallExecutionProcessor(I2C_HALF_US);
}

static VOID GpioI2cStop(PGPIO_I2C_BUS bus) {
    PinDriveLow(&bus->Sda);
    KeStallExecutionProcessor(I2C_HALF_US);
    SclReleaseWaitHigh(bus);
    PinReleaseHigh(&bus->Sda);
    KeStallExecutionProcessor(I2C_HALF_US);
}

static BOOLEAN GpioI2cWriteByte(PGPIO_I2C_BUS bus, UCHAR b) {
    for (int bit = 7; bit >= 0; bit--) {
        if ((b >> bit) & 1u) {
            PinReleaseHigh(&bus->Sda);
        } else {
            PinDriveLow(&bus->Sda);
        }
        KeStallExecutionProcessor(I2C_HALF_US);
        if (!SclReleaseWaitHigh(bus)) return FALSE;
        PinDriveLow(&bus->Scl);
        KeStallExecutionProcessor(I2C_HALF_US);
    }
    /* Read ACK (slave pulls SDA low during 9th clock) */
    PinReleaseHigh(&bus->Sda);
    KeStallExecutionProcessor(I2C_HALF_US);
    if (!SclReleaseWaitHigh(bus)) return FALSE;
    BOOLEAN ack = !PinReadIn(&bus->Sda);
    PinDriveLow(&bus->Scl);
    KeStallExecutionProcessor(I2C_HALF_US);
    return ack;
}

static BOOLEAN GpioI2cReadByte(PGPIO_I2C_BUS bus, PUCHAR outVal, BOOLEAN sendAck) {
    UCHAR v = 0;
    PinReleaseHigh(&bus->Sda);
    for (int bit = 7; bit >= 0; bit--) {
        KeStallExecutionProcessor(I2C_HALF_US);
        if (!SclReleaseWaitHigh(bus)) return FALSE;
        if (PinReadIn(&bus->Sda)) v |= (UCHAR)(1u << bit);
        PinDriveLow(&bus->Scl);
        KeStallExecutionProcessor(I2C_HALF_US);
    }
    /* Send ACK (low) or NACK (high) */
    if (sendAck) {
        PinDriveLow(&bus->Sda);
    } else {
        PinReleaseHigh(&bus->Sda);
    }
    KeStallExecutionProcessor(I2C_HALF_US);
    if (!SclReleaseWaitHigh(bus)) return FALSE;
    PinDriveLow(&bus->Scl);
    PinReleaseHigh(&bus->Sda);
    KeStallExecutionProcessor(I2C_HALF_US);
    *outVal = v;
    return TRUE;
}

static VOID GpioI2cRecoverBus(PGPIO_I2C_BUS bus) {
    PinReleaseHigh(&bus->Sda);
    PinReleaseHigh(&bus->Scl);
    KeStallExecutionProcessor(10);
    if (PinReadIn(&bus->Sda) && PinReadIn(&bus->Scl)) return;
    for (ULONG i = 0; i < 9u; i++) {
        PinDriveLow(&bus->Scl);
        KeStallExecutionProcessor(10);
        PinReleaseHigh(&bus->Scl);
        KeStallExecutionProcessor(10);
        if (PinReadIn(&bus->Sda)) break;
    }
    GpioI2cStop(bus);
}

static BOOLEAN GpioI2cWriteReg(PGPIO_I2C_BUS bus, UCHAR addr7, UCHAR reg, UCHAR val) {
    if (!bus || !bus->Sda.Base || !bus->Scl.Base) return FALSE;
    GpioI2cStart(bus);
    BOOLEAN ok = GpioI2cWriteByte(bus, (UCHAR)((addr7 << 1) | 0u)) &&
                 GpioI2cWriteByte(bus, reg) &&
                 GpioI2cWriteByte(bus, val);
    GpioI2cStop(bus);
    if (!ok) GpioI2cRecoverBus(bus);
    return ok;
}

static BOOLEAN GpioI2cReadReg(PGPIO_I2C_BUS bus, UCHAR addr7, UCHAR reg, PUCHAR outVal) {
    if (!bus || !bus->Sda.Base || !bus->Scl.Base || !outVal) return FALSE;
    GpioI2cStart(bus);
    BOOLEAN ok = GpioI2cWriteByte(bus, (UCHAR)((addr7 << 1) | 0u)) &&
                 GpioI2cWriteByte(bus, reg);
    if (ok) {
        /* Repeated START */
        GpioI2cStart(bus);
        ok = GpioI2cWriteByte(bus, (UCHAR)((addr7 << 1) | 1u)) &&
             GpioI2cReadByte(bus, outVal, FALSE);
    }
    GpioI2cStop(bus);
    if (!ok) GpioI2cRecoverBus(bus);
    return ok;
}

static PUCHAR MapPage(ULONGLONG phys) {
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)phys;
    return (PUCHAR)MmMapIoSpaceEx(pa, 0x1000u, PAGE_READWRITE | PAGE_NOCACHE);
}

static BOOLEAN InitPinOpenDrain(PTB_BL_EXT E, PGPIO_PIN p, ULONGLONG phys, PCSTR name) {
    p->Base = MapPage(phys);
    if (!p->Base) {
        LogAppendStr(E, name); LogAppendStr(E, " map FAILED\r\n");
        return FALSE;
    }
    p->OrigCtl = ReadReg32((volatile ULONG *)(p->Base + TLMM_CTL_OFF));
    /* Preserve pull (incl. bit13 i2c_pull) & drive, switch func->0 (GPIO) & OE->0 (Hi-Z HIGH) */
    p->BaseCfg = (p->OrigCtl & ~(TLMM_MUX_MASK | TLMM_OE_BIT)) | 3u;
    WriteReg32((volatile ULONG *)(p->Base + TLMM_IO_OFF), 0u);
    WriteReg32((volatile ULONG *)(p->Base + TLMM_CTL_OFF), p->BaseCfg);
    KeStallExecutionProcessor(5);
    ULONG rbCtl = ReadReg32((volatile ULONG *)(p->Base + TLMM_CTL_OFF));
    ULONG rbIo  = ReadReg32((volatile ULONG *)(p->Base + TLMM_IO_OFF));

    LogAppendStr(E, name);
    LogAppendStr(E, " orig="); LogAppendHex(E, p->OrigCtl);
    LogAppendStr(E, " cfg="); LogAppendHex(E, rbCtl);
    LogAppendStr(E, " in="); LogAppendU32(E, rbIo & 1u);
    LogAppendStr(E, "\r\n");
    return TRUE;
}

static VOID RestoreAndUnmapPin(PGPIO_PIN p) {
    if (p->Base) {
        WriteReg32((volatile ULONG *)(p->Base + TLMM_CTL_OFF), p->OrigCtl);
        MmUnmapIoSpace(p->Base, 0x1000u);
        p->Base = NULL;
    }
}

static VOID UnmapHardware(PTB_BL_EXT E) {
    RestoreAndUnmapPin(&E->BusMaster.Sda);
    RestoreAndUnmapPin(&E->BusMaster.Scl);
    RestoreAndUnmapPin(&E->BusFollower.Sda);
    RestoreAndUnmapPin(&E->BusFollower.Scl);
    E->HwReady = FALSE;
    E->MasterOk = FALSE;
    E->FollowerOk = FALSE;
}

static BOOLEAN Sy7758ProbeOne(PTB_BL_EXT E, PGPIO_I2C_BUS bus, PCSTR tag, PULONG outHwBrt) {
    UCHAR devId = 0, devCtl = 0, brtL = 0, brtH = 0, cfg2 = 0, cfg5 = 0;

    GpioI2cRecoverBus(bus);

    if (!GpioI2cReadReg(bus, SY7758_I2C_ADDR, SY7758_REG_DEV_ID, &devId)) {
        LogAppendStr(E, tag);
        LogAppendStr(E, " probe DEV_ID NACK/fail sda="); LogAppendU32(E, PinReadIn(&bus->Sda));
        LogAppendStr(E, " scl="); LogAppendU32(E, PinReadIn(&bus->Scl));
        LogAppendStr(E, "\r\n");
        return FALSE;
    }

    (void)GpioI2cReadReg(bus, SY7758_I2C_ADDR, SY7758_REG_DEV_CTL, &devCtl);
    (void)GpioI2cReadReg(bus, SY7758_I2C_ADDR, SY7758_REG_BRT_L, &brtL);
    (void)GpioI2cReadReg(bus, SY7758_I2C_ADDR, SY7758_REG_BRT_H, &brtH);
    (void)GpioI2cReadReg(bus, SY7758_I2C_ADDR, SY7758_REG_OTP_CFG2, &cfg2);
    (void)GpioI2cReadReg(bus, SY7758_I2C_ADDR, SY7758_REG_OTP_CFG5, &cfg5);

    ULONG hwBrt = (((ULONG)(brtH & 0x0Fu)) << 8) | (ULONG)brtL;
    if (outHwBrt) *outHwBrt = hwBrt;

    LogAppendStr(E, tag);
    LogAppendStr(E, " SY7758: id="); LogAppendHex8(E, devId);
    LogAppendStr(E, " ctl="); LogAppendHex8(E, devCtl);
    LogAppendStr(E, " brt="); LogAppendU32(E, hwBrt);
    LogAppendStr(E, " cfg2="); LogAppendHex8(E, cfg2);
    LogAppendStr(E, " cfg5="); LogAppendHex8(E, cfg5);
    LogAppendStr(E, "\r\n");

    if (devId != SY7758_EXPECTED_ID) {
        LogAppendStr(E, tag);
        LogAppendStr(E, " WARNING: unexpected DEV_ID (expected 0x63)\r\n");
        return FALSE;
    }

    /* Full Linux sy7758_init() sequence (drivers/video/backlight/sy7758.c):
     *   DEV_CTL  (0x01) = 0x85 (FAST | BRT_MODE=2 I2C | BL_CTLB=1)
     *   OTP_CFG5 (0xA5) = 0x04 (PS_MODE=0 non-burst | PWM_FREQ=4)
     *   OTP_CFG0 (0xA0) = 0x55 (85, current low)
     *   OTP_CFG1 (0xA1) = 0x9A (PDET_STDBY | CURRENT_MAX=1 | CURRENT_HIGH=10)
     *   OTP_CFG9 (0xA9) = 0x80 (VBST_MAX=4)
     *   OTP_CFG2 (0xA2) = 0x28 (UVLO_EN | BL_ON -- REQUIRED to enable LED boost!)
     */
    (void)GpioI2cWriteReg(bus, SY7758_I2C_ADDR, SY7758_REG_DEV_CTL,  0x85u);
    (void)GpioI2cWriteReg(bus, SY7758_I2C_ADDR, SY7758_REG_OTP_CFG5, 0x04u);
    (void)GpioI2cWriteReg(bus, SY7758_I2C_ADDR, SY7758_REG_OTP_CFG0, 0x55u);
    (void)GpioI2cWriteReg(bus, SY7758_I2C_ADDR, SY7758_REG_OTP_CFG1, 0x9Au);
    (void)GpioI2cWriteReg(bus, SY7758_I2C_ADDR, SY7758_REG_OTP_CFG9, 0x80u);
    (void)GpioI2cWriteReg(bus, SY7758_I2C_ADDR, SY7758_REG_OTP_CFG2, 0x28u);

    UCHAR rbCtl = 0, rbCfg2 = 0, rbCfg5 = 0;
    (void)GpioI2cReadReg(bus, SY7758_I2C_ADDR, SY7758_REG_DEV_CTL,  &rbCtl);
    (void)GpioI2cReadReg(bus, SY7758_I2C_ADDR, SY7758_REG_OTP_CFG2, &rbCfg2);
    (void)GpioI2cReadReg(bus, SY7758_I2C_ADDR, SY7758_REG_OTP_CFG5, &rbCfg5);
    LogAppendStr(E, tag);
    LogAppendStr(E, " init done: ctl="); LogAppendHex8(E, rbCtl);
    LogAppendStr(E, " cfg2="); LogAppendHex8(E, rbCfg2);
    LogAppendStr(E, " cfg5="); LogAppendHex8(E, rbCfg5);
    LogAppendStr(E, "\r\n");

    return TRUE;
}

static BOOLEAN Sy7758WriteBothLocked(PTB_BL_EXT E, ULONG hwBrt) {
    if (hwBrt > SY7758_MAX_HW) hwBrt = SY7758_MAX_HW;
    UCHAR lo = (UCHAR)(hwBrt & 0xFFu);
    UCHAR hi = (UCHAR)((hwBrt >> 8) & 0x0Fu);
    BOOLEAN ok = TRUE;

    if (E->MasterOk) {
        if (!GpioI2cWriteReg(&E->BusMaster, SY7758_I2C_ADDR, SY7758_REG_BRT_L, lo) ||
            !GpioI2cWriteReg(&E->BusMaster, SY7758_I2C_ADDR, SY7758_REG_BRT_H, hi)) {
            E->I2cErrors++;
            ok = FALSE;
        }
    }
    if (E->FollowerOk) {
        if (!GpioI2cWriteReg(&E->BusFollower, SY7758_I2C_ADDR, SY7758_REG_BRT_L, lo) ||
            !GpioI2cWriteReg(&E->BusFollower, SY7758_I2C_ADDR, SY7758_REG_BRT_H, hi)) {
            E->I2cErrors++;
            ok = FALSE;
        }
    }
    if (ok) {
        E->CurrentHwBrt = hwBrt;
    }
    return ok;
}

static BOOLEAN Sy7758HardwareInit(PTB_BL_EXT E) {
    E->LogLen = 0;
    LogAppendStr(E, "TB710BL v1.0.0.3 starting (dual SY7758 TLMM open-drain GPIO-I2C)\r\n");
    LogFlushFile(E);

    BOOLEAN mPins = InitPinOpenDrain(E, &E->BusMaster.Sda,   TLMM_GPIO56_PHYS, "GPIO56(I2C6_SDA)") &&
                    InitPinOpenDrain(E, &E->BusMaster.Scl,   TLMM_GPIO57_PHYS, "GPIO57(I2C6_SCL)");
    BOOLEAN fPins = InitPinOpenDrain(E, &E->BusFollower.Sda, TLMM_GPIO40_PHYS, "GPIO40(I2C2_SDA)") &&
                    InitPinOpenDrain(E, &E->BusFollower.Scl, TLMM_GPIO41_PHYS, "GPIO41(I2C2_SCL)");
    LogFlushFile(E);

    ULONG brtM = 1024u, brtF = 1024u;
    if (mPins) {
        E->MasterOk = Sy7758ProbeOne(E, &E->BusMaster, "MASTER(I2C6)", &brtM);
        LogFlushFile(E);
    }
    if (fPins) {
        E->FollowerOk = Sy7758ProbeOne(E, &E->BusFollower, "FOLLOWER(I2C2)", &brtF);
        LogFlushFile(E);
    }

    E->HwReady = (E->MasterOk || E->FollowerOk);
    ULONG initHw = E->MasterOk ? brtM : (E->FollowerOk ? brtF : 1024u);
    E->CurrentHwBrt = initHw;
    E->CurrentLevel = HwToLevel(initHw);
    E->DisplayOff   = FALSE;

    LogAppendStr(E, "INIT RESULT: MasterOk="); LogAppendU32(E, E->MasterOk);
    LogAppendStr(E, " FollowerOk="); LogAppendU32(E, E->FollowerOk);
    LogAppendStr(E, " initHw="); LogAppendU32(E, initHw);
    LogAppendStr(E, " initLevel="); LogAppendU32(E, E->CurrentLevel);
    LogAppendStr(E, "%\r\n");
    LogFlushFile(E);
    return E->HwReady;
}

/* ---- WDM Sync Forward Helper ---- */
static NTSTATUS TbBlSyncComplete(PDEVICE_OBJECT Dev, PIRP Irp, PVOID Ctx) {
    (void)Dev; (void)Irp;
    KeSetEvent((PKEVENT)Ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS TbBlForwardSync(PTB_BL_EXT E, PIRP Irp) {
    KEVENT ev;
    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, TbBlSyncComplete, &ev);
    NTSTATUS st = IofCallDriver(E->LowerDevice, Irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
        st = Irp->IoStatus.Status;
    }
    return st;
}

/* ---- Dispatch Routines ---- */
static NTSTATUS TbBlPassThrough(PDEVICE_OBJECT Dev, PIRP Irp) {
    PTB_BL_EXT E = (PTB_BL_EXT)Dev->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(E->LowerDevice, Irp);
}

static NTSTATUS TbBlDeviceControl(PDEVICE_OBJECT Dev, PIRP Irp) {
    PTB_BL_EXT E = (PTB_BL_EXT)Dev->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code   = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG inLen  = sp->Parameters.DeviceIoControl.InputBufferLength;
    PUCHAR buf   = (PUCHAR)Irp->SystemBuffer;

    if (!E->HwReady) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(E->LowerDevice, Irp);
    }

    switch (code) {
    case IOCTL_MON_QUERY_CAPS: {
        if (!buf || outLen < 8u) {
            Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            Irp->IoStatus.Information = 0;
            IofCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_BUFFER_TOO_SMALL;
        }
        ULONG *out = (ULONG *)buf;
        out[0] = 2u; /* Version = 2 (V1/V2 brightness path) */
        out[1] = 0u; /* Caps = 0 */
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 8u;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }

    case IOCTL_MON_QUERY_LEVELS: {
        if (!buf || outLen < 208u) {
            Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            Irp->IoStatus.Information = 0;
            IofCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_BUFFER_TOO_SMALL;
        }
        memset(buf, 0, 208u);
        *(ULONG *)(buf + 0) = 2u;   /* Version = 2 */
        buf[4] = 101u;              /* Count = 101 (0..100 inclusive) */
        for (UCHAR i = 0; i <= 100u; i++) {
            buf[5u + i] = i;
        }
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 208u;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }

    case IOCTL_MON_QUERY_BRIGHTNESS: {
        if (!buf || outLen < 12u) {
            Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            Irp->IoStatus.Information = 0;
            IofCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_BUFFER_TOO_SMALL;
        }
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&E->Lock);
        UCHAR lvl = E->CurrentLevel;
        KeReleaseSpinLock(&E->Lock, irql);

        memset(buf, 0, 12u);
        *(ULONG *)(buf + 0) = 2u;
        buf[4] = lvl;
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 12u;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }

    case IOCTL_MON_SET_BRIGHTNESS: {
        if (!buf || inLen < 5u) {
            Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
            Irp->IoStatus.Information = 0;
            IofCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_INVALID_PARAMETER;
        }
        UCHAR lvl = buf[4];
        if (lvl > 100u) lvl = 100u;
        ULONG hw = LevelToHw(lvl);

        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&E->Lock);
        E->CurrentLevel = lvl;
        E->SetCount++;
        ULONG sc = E->SetCount;
        BOOLEAN ok = TRUE;
        if (!E->DisplayOff) {
            ok = Sy7758WriteBothLocked(E, hw);
        }
        KeReleaseSpinLock(&E->Lock, irql);

        if (sc <= 16u || (sc % 10u) == 0u || !ok) {
            UCHAR rbLoM = 0, rbHiM = 0, rbLoF = 0, rbHiF = 0;
            KIRQL irql2 = KeAcquireSpinLockRaiseToDpc(&E->Lock);
            if (E->MasterOk) {
                (void)GpioI2cReadReg(&E->BusMaster, SY7758_I2C_ADDR, SY7758_REG_BRT_L, &rbLoM);
                (void)GpioI2cReadReg(&E->BusMaster, SY7758_I2C_ADDR, SY7758_REG_BRT_H, &rbHiM);
            }
            if (E->FollowerOk) {
                (void)GpioI2cReadReg(&E->BusFollower, SY7758_I2C_ADDR, SY7758_REG_BRT_L, &rbLoF);
                (void)GpioI2cReadReg(&E->BusFollower, SY7758_I2C_ADDR, SY7758_REG_BRT_H, &rbHiF);
            }
            KeReleaseSpinLock(&E->Lock, irql2);
            ULONG rbM = (((ULONG)(rbHiM & 0x0Fu)) << 8) | (ULONG)rbLoM;
            ULONG rbF = (((ULONG)(rbHiF & 0x0Fu)) << 8) | (ULONG)rbLoF;
            if (E->LogLen > LOG_BUF_CAP - 256u) E->LogLen = 0u;
            LogAppendStr(E, "SET #"); LogAppendU32(E, sc);
            LogAppendStr(E, ": lvl="); LogAppendU32(E, lvl);
            LogAppendStr(E, "% hw="); LogAppendU32(E, hw);
            LogAppendStr(E, " rbM="); LogAppendU32(E, rbM);
            LogAppendStr(E, " rbF="); LogAppendU32(E, rbF);
            LogAppendStr(E, " ok="); LogAppendU32(E, ok);
            LogAppendStr(E, " err="); LogAppendU32(E, E->I2cErrors);
            LogAppendStr(E, "\r\n");
            LogFlushFile(E);
        }

        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }

    case IOCTL_MON_SET_STATE:
    case IOCTL_MON_SET_OPTIMIZATION: {
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }

    default:
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(E->LowerDevice, Irp);
    }
}

static NTSTATUS TbBlPower(PDEVICE_OBJECT Dev, PIRP Irp) {
    PTB_BL_EXT E = (PTB_BL_EXT)Dev->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);

    if (E->HwReady && sp->MinorFunction == IRP_MN_SET_POWER &&
        sp->Parameters.Power.Type == DevicePowerState) {
        ULONG devState = sp->Parameters.Power.State;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&E->Lock);
        if (devState == PowerDeviceD0) {
            E->DisplayOff = FALSE;
            Sy7758WriteBothLocked(E, LevelToHw(E->CurrentLevel));
        } else if (devState > PowerDeviceD0) {
            E->DisplayOff = TRUE;
            Sy7758WriteBothLocked(E, 0u);
        }
        KeReleaseSpinLock(&E->Lock, irql);
    }

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(E->LowerDevice, Irp);
}

static NTSTATUS TbBlPnp(PDEVICE_OBJECT Dev, PIRP Irp) {
    PTB_BL_EXT E = (PTB_BL_EXT)Dev->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS st;

    switch (sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        st = TbBlForwardSync(E, Irp);
        if (NT_SUCCESS(st) && !E->HwReady) {
            (void)Sy7758HardwareInit(E);
        }
        Irp->IoStatus.Status = st;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;

    case IRP_MN_REMOVE_DEVICE:
        UnmapHardware(E);
        IoSkipCurrentIrpStackLocation(Irp);
        st = IofCallDriver(E->LowerDevice, Irp);
        IoDetachDevice(E->LowerDevice);
        IoDeleteDevice(Dev);
        return st;

    case IRP_MN_SURPRISE_REMOVAL:
        UnmapHardware(E);
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(E->LowerDevice, Irp);

    default:
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(E->LowerDevice, Irp);
    }
}

static NTSTATUS TbBlAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo) {
    PDEVICE_OBJECT fido = NULL;
    NTSTATUS st = IoCreateDevice(
        DriverObject, sizeof(TB_BL_EXT), NULL, FILE_DEVICE_VIDEO,
        FILE_DEVICE_SECURE_OPEN, FALSE, &fido);
    if (!NT_SUCCESS(st)) return st;

    PTB_BL_EXT E = (PTB_BL_EXT)fido->DeviceExtension;
    memset(E, 0, sizeof(*E));
    E->Self = fido;
    E->Pdo  = Pdo;
    KeInitializeSpinLock(&E->Lock);

    E->LowerDevice = IoAttachDeviceToDeviceStack(fido, Pdo);
    if (!E->LowerDevice) {
        IoDeleteDevice(fido);
        return STATUS_NO_SUCH_DEVICE;
    }

    fido->Flags |= (E->LowerDevice->Flags & (DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE));
    fido->Flags &= ~DO_DEVICE_INITIALIZING;

    /* Initialize dual SY7758 immediately in AddDevice BEFORE monitor.sys runs MonitorAddDevice/MonitorBrightnessInit! */
    (void)Sy7758HardwareInit(E);
    return STATUS_SUCCESS;
}

static VOID TbBlUnload(PDRIVER_OBJECT DriverObject) {
    (void)DriverObject;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    (void)RegistryPath;
    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
        DriverObject->MajorFunction[i] = TbBlPassThrough;
    }
    DriverObject->DriverExtension->AddDevice                    = TbBlAddDevice;
    DriverObject->DriverUnload                                  = TbBlUnload;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = TbBlPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = TbBlPower;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL]          = TbBlDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = TbBlDeviceControl;
    return STATUS_SUCCESS;
}
