/*
 * tb710touch.sys — Native Windows 11 ARM64 WDM HID Multi-Touch Minidriver
 * for Lenovo Xiaoxin Pad Pro GT (TB710FU / SM8650)
 *
 * Hardware:
 *   - Novatek NT36532 TDDI touch IC (3200x2000 super-resolution 10x -> 32000x20000)
 *   - Qualcomm GENI QUPv3 Wrap1 SE4 SPI @ 0x00A90000 (DMA mode, SMMU SID 0xA3)
 *   - TLMM GPIO 161 = RESX (0x0F1A1000), GPIO 162 = INT (0x0F1A2000)
 *   - Firmware embedded from novatek_nt36532_fw.bin (HW-CRC cascade download)
 */

#include "wdm_arm64.h"
#include "nvt_fw_blob.h"
#include "tb710touch_sync.h"

#define SE4_PHYS           0x00A90000ULL
#define TLMM_GPIO161_PHYS  0x0F1A1000ULL
#define TLMM_GPIO162_PHYS  0x0F1A2000ULL
#define DISP_CC_MDP_PHYS   0x0AF08000ULL /* +0x00C = DISP_CC_MDSS_MDP_CBCR */
#define DPU_INTF1_PHYS     0x0AE36000ULL /* +0x0B0 = DPU_INTF_LINE_COUNT_REG */

#define DMA_ALLOC_SIZE     8192u
#define DMA_TX_OFF         0u
#define DMA_RX_OFF         4096u
#define NVT_XFER_CHUNK     2048u

#define NVT_SUPER_RES_N    10u
#define TOUCH_MAX_WIDTH    (3200u * NVT_SUPER_RES_N)  /* 32000 */
#define TOUCH_MAX_HEIGHT   (2000u * NVT_SUPER_RES_N)  /* 20000 */
#define TOUCH_MAX_FINGERS  10u
#define POINT_DATA_LEN     108u
#define POINT_CHECKSUM_LEN 65u

/* Novatek NT36532 register addresses (identical for cascade and single maps) */
#define NVT_ENG_RST_ADDR          0x7FFF80u
#define NVT_CHIP_VER_TRIM_ADDR    0x1FB104u
#define NVT_ENB_CASC_ADDR         0x1FB12Cu
#define NVT_SWRST_SIF_ADDR        0x1FB43Eu
#define NVT_G_ILM_CHECKSUM_ADDR   0x1FB500u
#define NVT_G_DLM_CHECKSUM_ADDR   0x1FB504u
#define NVT_BOOT_RDY_ADDR         0x1FB50Du
#define NVT_ILM_LENGTH_ADDR       0x1FB518u
#define NVT_R_ILM_CHECKSUM_ADDR   0x1FB520u
#define NVT_R_DLM_CHECKSUM_ADDR   0x1FB524u
#define NVT_ILM_DES_ADDR          0x1FB528u
#define NVT_DLM_DES_ADDR          0x1FB52Cu
#define NVT_DLM_LENGTH_ADDR       0x1FB530u
#define NVT_BLD_CRC_ADDR          0x1FB533u
#define NVT_ACI_ERR_CLR_ADDR      0x1FB605u
#define NVT_TX_AUTO_COPY_EN       0x1FC925u
#define NVT_EVENT_BUF_ADDR        0x125800u
#define NVT_EVENT_HOST_CMD        0x50u
#define NVT_EVENT_RESET_COMPLETE  0x60u
#define NVT_EVENT_FWINFO          0x78u

#define HID_REPORT_ID_TOUCH       1u
#define HID_REPORT_ID_MAXCOUNT    2u
#define HID_REPORT_ID_THQA        3u
#define HID_REPORT_ID_PEN         4u
#define HID_TOUCH_REPORT_LEN      10u

_Static_assert(TBT_PEN_REPORT_LEN == HID_TOUCH_REPORT_LEN,
               "pen and touch HID reports must share the queue slot size");
_Static_assert(TBT_PEN_REPORT_ID == HID_REPORT_ID_PEN,
               "pen HID descriptor report id must match the pen report builder");

#define MAX_PENDING_IRPS          16u
#define REPORT_QUEUE_CAP          64u

#define TLOG(...) DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "TB710TOUCH: " __VA_ARGS__)

/* Minimal freestanding memory helpers in case compiler generates calls */
void *memcpy(void *dst, const void *src, size_t n) {
    UCHAR *d = (UCHAR *)dst;
    const UCHAR *s = (const UCHAR *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

void *memset(void *dst, int v, size_t n) {
    UCHAR *d = (UCHAR *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (UCHAR)v;
    return dst;
}

/* Windows 11 Multi-Touch HID Report Descriptor (Hybrid Mode, 10 contacts, 32000x20000) */
static const UCHAR g_HidReportDesc[] = {
    0x05, 0x0D,                         /* Usage Page (Digitizers) */
    0x09, 0x04,                         /* Usage (Touch Screen) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, HID_REPORT_ID_TOUCH,          /*   Report ID (1) */
    0x09, 0x22,                         /*   Usage (Finger) */
    0xA1, 0x02,                         /*   Collection (Logical) */
    0x09, 0x42,                         /*     Usage (Tip Switch) */
    0x15, 0x00,                         /*     Logical Minimum (0) */
    0x25, 0x01,                         /*     Logical Maximum (1) */
    0x75, 0x01,                         /*     Report Size (1) */
    0x95, 0x01,                         /*     Report Count (1) */
    0x81, 0x02,                         /*     Input (Data, Var, Abs) */
    0x75, 0x01,                         /*     Report Size (1) */
    0x95, 0x07,                         /*     Report Count (7) - padding */
    0x81, 0x03,                         /*     Input (Const, Var, Abs) */
    0x09, 0x51,                         /*     Usage (Contact Identifier) */
    0x15, 0x00,                         /*     Logical Minimum (0) */
    0x26, 0xFF, 0x00,                   /*     Logical Maximum (255) */
    0x75, 0x08,                         /*     Report Size (8) */
    0x95, 0x01,                         /*     Report Count (1) */
    0x81, 0x02,                         /*     Input (Data, Var, Abs) */
    0x05, 0x01,                         /*     Usage Page (Generic Desktop) */
    0x09, 0x30,                         /*     Usage (X) */
    0x55, 0x0E,                         /*     Unit Exponent (-2: 0.1 mm) */
    0x65, 0x11,                         /*     Unit (SI Linear: cm) */
    0x35, 0x00,                         /*     Physical Minimum (0) */
    0x46, 0x56, 0x09,                   /*     Physical Maximum (2390 -> 239.0 mm) */
    0x15, 0x00,                         /*     Logical Minimum (0) */
    0x26, 0x00, 0x7D,                   /*     Logical Maximum (32000) */
    0x75, 0x10,                         /*     Report Size (16) */
    0x95, 0x01,                         /*     Report Count (1) */
    0x81, 0x02,                         /*     Input (Data, Var, Abs) */
    0x09, 0x31,                         /*     Usage (Y) */
    0x46, 0xD6, 0x05,                   /*     Physical Maximum (1494 -> 149.4 mm) */
    0x26, 0x20, 0x4E,                   /*     Logical Maximum (20000) */
    0x81, 0x02,                         /*     Input (Data, Var, Abs) */
    0xC0,                               /*   End Collection (Finger) */
    0x05, 0x0D,                         /*   Usage Page (Digitizers) */
    0x55, 0x0C,                         /*   Unit Exponent (-4: 100 us) */
    0x66, 0x01, 0x10,                   /*   Unit (SI Linear: Seconds) */
    0x35, 0x00,                         /*   Physical Minimum (0) */
    0x45, 0x00,                         /*   Physical Maximum (0) */
    0x09, 0x56,                         /*   Usage (Scan Time) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x27, 0xFF, 0xFF, 0x00, 0x00,       /*   Logical Maximum (65535) */
    0x75, 0x10,                         /*   Report Size (16) */
    0x95, 0x01,                         /*   Report Count (1) */
    0x81, 0x02,                         /*   Input (Data, Var, Abs) */
    0x55, 0x00,                         /*   Unit Exponent (0) */
    0x65, 0x00,                         /*   Unit (None) */
    0x09, 0x54,                         /*   Usage (Contact Count) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x25, TOUCH_MAX_FINGERS,            /*   Logical Maximum (10) */
    0x75, 0x08,                         /*   Report Size (8) */
    0x95, 0x01,                         /*   Report Count (1) */
    0x81, 0x02,                         /*   Input (Data, Var, Abs) */
    0x85, HID_REPORT_ID_MAXCOUNT,       /*   Report ID (2) */
    0x09, 0x55,                         /*   Usage (Contact Count Maximum) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x25, TOUCH_MAX_FINGERS,            /*   Logical Maximum (10) */
    0x75, 0x08,                         /*   Report Size (8) */
    0x95, 0x01,                         /*   Report Count (1) */
    0xB1, 0x02,                         /*   Feature (Data, Var, Abs) */
    0x85, HID_REPORT_ID_THQA,           /*   Report ID (3) */
    0x06, 0x00, 0xFF,                   /*   Usage Page (Vendor Defined 0xFF00) */
    0x09, 0xC5,                         /*   Usage (0xC5 - Device Certification Status) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x26, 0xFF, 0x00,                   /*   Logical Maximum (255) */
    0x75, 0x08,                         /*   Report Size (8) */
    0x96, 0x00, 0x01,                   /*   Report Count (256) */
    0xB1, 0x02,                         /*   Feature (Data, Var, Abs) */
    0xC0,                               /* End Collection (Touch Screen) */
    /* ---- Second top-level collection: Pen (report ID 4) ----
     * 10-byte input report (HID_TOUCH_REPORT_LEN, shared queue slot):
     *   [0] report id 4, [1] flags, [2..3] X, [4..5] Y, [6..7] pressure,
     *   [8..9] scan time.  Field bit order is the declaration order below. */
    0x05, 0x0D,                         /* Usage Page (Digitizers) */
    0x09, 0x02,                         /* Usage (Pen) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, HID_REPORT_ID_PEN,            /*   Report ID (4) */
    0x09, 0x20,                         /*   Usage (Stylus) */
    0xA1, 0x00,                         /*   Collection (Physical) */
    0x09, 0x42,                         /*     Usage (Tip Switch) */
    0x09, 0x32,                         /*     Usage (In Range) */
    0x09, 0x44,                         /*     Usage (Barrel Switch) */
    0x09, 0x45,                         /*     Usage (Eraser) */
    0x15, 0x00,                         /*     Logical Minimum (0) */
    0x25, 0x01,                         /*     Logical Maximum (1) */
    0x75, 0x01,                         /*     Report Size (1) */
    0x95, 0x04,                         /*     Report Count (4) */
    0x81, 0x02,                         /*     Input (Data, Var, Abs) */
    0x75, 0x01,                         /*     Report Size (1) */
    0x95, 0x04,                         /*     Report Count (4) - padding */
    0x81, 0x03,                         /*     Input (Const, Var, Abs) */
    0x05, 0x01,                         /*     Usage Page (Generic Desktop) */
    0x09, 0x30,                         /*     Usage (X) */
    0x55, 0x0E,                         /*     Unit Exponent (-2: 0.1 mm) */
    0x65, 0x11,                         /*     Unit (SI Linear: cm) */
    0x35, 0x00,                         /*     Physical Minimum (0) */
    0x46, 0x56, 0x09,                   /*     Physical Maximum (2390) */
    0x15, 0x00,                         /*     Logical Minimum (0) */
    0x26, 0x00, 0x7D,                   /*     Logical Maximum (32000) */
    0x75, 0x10,                         /*     Report Size (16) */
    0x95, 0x01,                         /*     Report Count (1) */
    0x81, 0x02,                         /*     Input (Data, Var, Abs) */
    0x09, 0x31,                         /*     Usage (Y) */
    0x46, 0xD6, 0x05,                   /*     Physical Maximum (1494) */
    0x26, 0x20, 0x4E,                   /*     Logical Maximum (20000) */
    0x81, 0x02,                         /*     Input (Data, Var, Abs) */
    0x05, 0x0D,                         /*     Usage Page (Digitizers) */
    0x09, 0x30,                         /*     Usage (Tip Pressure) */
    0x15, 0x00,                         /*     Logical Minimum (0) */
    0x26, 0xFF, 0x0F,                   /*     Logical Maximum (4095) */
    0x75, 0x10,                         /*     Report Size (16) */
    0x95, 0x01,                         /*     Report Count (1) */
    0x81, 0x02,                         /*     Input (Data, Var, Abs) */
    0x55, 0x0C,                         /*     Unit Exponent (-4: 100 us) */
    0x66, 0x01, 0x10,                   /*     Unit (SI Linear: Seconds) */
    0x35, 0x00,                         /*     Physical Minimum (0) */
    0x45, 0x00,                         /*     Physical Maximum (0) */
    0x09, 0x56,                         /*     Usage (Scan Time) */
    0x15, 0x00,                         /*     Logical Minimum (0) */
    0x27, 0xFF, 0xFF, 0x00, 0x00,       /*     Logical Maximum (65535) */
    0x75, 0x10,                         /*     Report Size (16) */
    0x95, 0x01,                         /*     Report Count (1) */
    0x81, 0x02,                         /*     Input (Data, Var, Abs) */
    0x55, 0x00,                         /*     Unit Exponent (0) */
    0x65, 0x00,                         /*     Unit (None) */
    0xC0,                               /*   End Collection (Stylus) */
    0xC0                                /* End Collection (Pen) */
};

/* Standard Microsoft Windows 8/10/11 THQA certification blob (256 bytes) */
static const UCHAR g_ThqaBlob[256] = {
    0xFC, 0x28, 0xFE, 0x84, 0x40, 0xCB, 0x9A, 0x87, 0x0D, 0xBE, 0x57, 0x3C, 0xB6, 0x70, 0x09, 0x88,
    0x07, 0x97, 0x2D, 0x2B, 0xE3, 0x38, 0x34, 0xB6, 0x6C, 0xED, 0xB0, 0xF7, 0xE5, 0x9C, 0xF6, 0xC2,
    0x2E, 0x84, 0x1B, 0xE8, 0xB4, 0x51, 0x78, 0x43, 0x1F, 0x28, 0x4B, 0x7C, 0x2D, 0x53, 0xAF, 0xFC,
    0x47, 0x70, 0x1B, 0x59, 0x6F, 0x74, 0x43, 0xC4, 0xF3, 0x47, 0x18, 0x53, 0x1A, 0xA2, 0xA1, 0x71,
    0xC7, 0x95, 0x0E, 0x31, 0x55, 0x21, 0xD3, 0xB5, 0x1E, 0xE9, 0x0C, 0xBA, 0xEC, 0xB8, 0x89, 0x19,
    0x3E, 0xB3, 0xAF, 0x75, 0x81, 0x9D, 0x53, 0xB9, 0x41, 0x57, 0xF4, 0x6D, 0x39, 0x25, 0x29, 0x7C,
    0x87, 0xD9, 0xB4, 0x98, 0x45, 0x7D, 0xA7, 0x26, 0x9C, 0x65, 0x3B, 0x85, 0x68, 0x89, 0xD7, 0x3B,
    0xBD, 0xFF, 0x14, 0x67, 0xF2, 0x2B, 0xF0, 0x2A, 0x41, 0x54, 0xF0, 0xFD, 0x2C, 0x66, 0x7C, 0xF8,
    0xC0, 0x8F, 0x33, 0x13, 0x03, 0xF1, 0xD3, 0xC1, 0x0B, 0x89, 0xD9, 0x1B, 0x62, 0xCD, 0x51, 0xB7,
    0x80, 0xB8, 0xAF, 0x3A, 0x10, 0xC1, 0x8A, 0x5B, 0xE8, 0x8A, 0x56, 0xF0, 0x8C, 0xAA, 0xFA, 0x35,
    0xE9, 0x42, 0xC4, 0xD8, 0x55, 0xC3, 0x38, 0xCC, 0x2B, 0x53, 0x5C, 0x69, 0x52, 0xD5, 0xC8, 0x73,
    0x02, 0x38, 0x7C, 0x73, 0xB6, 0x41, 0xE7, 0xFF, 0x05, 0xD8, 0x2B, 0x79, 0x9A, 0xE2, 0x34, 0x60,
    0x8F, 0xA3, 0x32, 0x1F, 0x09, 0x78, 0x62, 0xBC, 0x80, 0xE3, 0x0F, 0xBD, 0x65, 0x20, 0x08, 0x13,
    0xC1, 0xE2, 0xEE, 0x53, 0x2D, 0x86, 0x7E, 0xA7, 0x5A, 0xC5, 0xD3, 0x7D, 0x98, 0xBE, 0x31, 0x48,
    0x1F, 0xFB, 0xDA, 0xAF, 0xA2, 0xA8, 0x6A, 0x89, 0xD6, 0xBF, 0xF2, 0xD3, 0x32, 0x2A, 0x9A, 0xE4,
    0xCF, 0x17, 0xB7, 0xB8, 0xF4, 0xE1, 0x33, 0x08, 0x24, 0x8B, 0xC4, 0x43, 0xA5, 0xE5, 0x24, 0xC2
};

typedef struct _NVT_BIN_PART {
    ULONG BinAddr;
    ULONG SramAddr;
    ULONG Size;
    ULONG Crc;
} NVT_BIN_PART;

typedef struct _TOUCH_DEV_EXT {
    PDEVICE_OBJECT Self;
    KSPIN_LOCK     Lock;
    PIRP           PendingIrps[MAX_PENDING_IRPS];
    UCHAR          ReportQueue[REPORT_QUEUE_CAP][HID_TOUCH_REPORT_LEN];
    ULONG          QueueHead;
    ULONG          QueueTail;
    ULONG          QueueCount;

    PUCHAR         SeBase;
    PUCHAR         Gpio161Base;
    PUCHAR         Gpio162Base;
    PUCHAR         DispCcBase;
    PUCHAR         Intf1Base;
    PUCHAR         DmaVa;
    ULONG          DmaPa;

    volatile LONG  StopFlag;
    volatile LONG  Running;
    volatile LONG  DisplayOff;
    volatile LONG  ChargerOn;     /* -1 = unknown, 0 = DC/battery, 1 = AC/charging */
    BOOLEAN        TimerResSet;
    PVOID          PowerCbReg;
    PVOID          AcDcCbReg;
    PVOID          PepBoostCb;
    KEVENT         WakeEvent;
    KEVENT         PollEvent;
    PEX_TIMER      PollTimer;
    PVOID          ThreadObj;

    ULONG          SclkDiv;
    UCHAR          ChipId[6];
    UCHAR          FwVer;
    UCHAR          FwVerInv;
    UCHAR          IsCascade;
    UCHAR          PenEnabled;
    ULONG          FlashOkCount;
    ULONG          FlashFailCount;
    ULONG          SpiErrors;
    ULONG          CsumErrors;
    ULONG          ProtoSkips;
    ULONG          WdtReflashes;
    ULONG          ReportsSent;
    ULONG          QueueHits;
    ULONG          IntEdgeCount;
    ULONG          PllHits;
    ULONG          FallbackReads;
    ULONG          WatchdogReads;
    ULONG          BoostSignals;

    CHAR           LogBuf[4096];
    ULONG          LogLen;
} TOUCH_DEV_EXT, *PTOUCH_DEV_EXT;

static const GUID GUID_CONSOLE_DISPLAY_STATE = {
    0x6FE69556u, 0x704Au, 0x47A0u, { 0x8Fu, 0x24u, 0xC2u, 0x8Du, 0x93u, 0x6Fu, 0xDAu, 0x47u }
};

static const GUID GUID_ACDC_POWER_SOURCE = {
    0x5D3E9A59u, 0xE9D5u, 0x4B00u, { 0xA6u, 0xBDu, 0xFFu, 0x34u, 0xFFu, 0x51u, 0x65u, 0x48u }
};

static NTSTATUS TouchPowerSettingCb(LPCGUID SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (VOID)SettingGuid;
    PTOUCH_DEV_EXT E = (PTOUCH_DEV_EXT)Context;
    if (E != NULL && Value != NULL && ValueLength >= sizeof(ULONG)) {
        ULONG st = *(const ULONG *)Value;
        LONG off = (st == 0u) ? 1 : 0;
        LONG prev = __atomic_exchange_n(&E->DisplayOff, off, __ATOMIC_SEQ_CST);
        if (prev != off) {
            KeSetEvent(&E->WakeEvent, IO_NO_INCREMENT, FALSE);
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS TouchAcDcSettingCb(LPCGUID SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (VOID)SettingGuid;
    PTOUCH_DEV_EXT E = (PTOUCH_DEV_EXT)Context;
    if (E != NULL && Value != NULL && ValueLength >= sizeof(ULONG)) {
        ULONG cond = *(const ULONG *)Value;
        LONG chg = (TbTouchChargerCmdForAcDc(cond) == NVT_CMD_CHARGER_ON) ? 1 : 0;
        LONG prev = __atomic_exchange_n(&E->ChargerOn, chg, __ATOMIC_SEQ_CST);
        if (prev != chg && !__atomic_load_n(&E->DisplayOff, __ATOMIC_ACQUIRE)) {
            KeSetEvent(&E->WakeEvent, IO_NO_INCREMENT, FALSE);
        }
    }
    return STATUS_SUCCESS;
}

static PTOUCH_DEV_EXT GetMiniExt(PDEVICE_OBJECT DevObj) {
    PHID_DEVICE_EXTENSION hidExt = (PHID_DEVICE_EXTENSION)DevObj->DeviceExtension;
    return (PTOUCH_DEV_EXT)hidExt->MiniDeviceExtension;
}

static PDEVICE_OBJECT GetNextDev(PDEVICE_OBJECT DevObj) {
    PHID_DEVICE_EXTENSION hidExt = (PHID_DEVICE_EXTENSION)DevObj->DeviceExtension;
    return hidExt->NextDeviceObject;
}

/* ---- Simple ring-to-file boot log (written at PASSIVE_LEVEL to \SystemRoot\tb710touch.log) ---- */
static VOID LogAppendStr(PTOUCH_DEV_EXT E, PCSTR s) {
    while (*s && E->LogLen + 1 < sizeof(E->LogBuf)) {
        E->LogBuf[E->LogLen++] = *s++;
    }
    E->LogBuf[E->LogLen] = 0;
}

static VOID LogAppendHex(PTOUCH_DEV_EXT E, ULONG v, ULONG digits) {
    static const CHAR hex[] = "0123456789ABCDEF";
    for (LONG i = (LONG)digits - 1; i >= 0; i--) {
        if (E->LogLen + 1 < sizeof(E->LogBuf)) {
            E->LogBuf[E->LogLen++] = hex[(v >> (i * 4)) & 0xFu];
        }
    }
    E->LogBuf[E->LogLen] = 0;
}

static VOID LogAppendDec(PTOUCH_DEV_EXT E, ULONG v) {
    CHAR tmp[12];
    ULONG n = 0;
    if (v == 0u) {
        tmp[n++] = '0';
    } else {
        while (v != 0u && n < sizeof(tmp)) {
            tmp[n++] = (CHAR)('0' + (v % 10u));
            v /= 10u;
        }
    }
    while (n > 0u && E->LogLen + 1 < sizeof(E->LogBuf)) {
        E->LogBuf[E->LogLen++] = tmp[--n];
    }
    E->LogBuf[E->LogLen] = 0;
}

static VOID LogFlushToFile(PTOUCH_DEV_EXT E) {
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    NTSTATUS st;

    RtlInitUnicodeString(&path, L"\\SystemRoot\\tb710touch.log");
    InitObjAttr(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE);
    st = ZwCreateFile(&h, GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL,
                      FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF,
                      FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (NT_SUCCESS(st) && h != NULL) {
        ZwWriteFile(h, NULL, NULL, NULL, &iosb, E->LogBuf, E->LogLen, NULL, NULL);
        ZwClose(h);
    }
}

static VOID DelayMs(ULONG ms) {
    LARGE_INTEGER dly;
    dly.QuadPart = -10000LL * (LONGLONG)ms;
    KeDelayExecutionThread(KernelMode, FALSE, &dly);
}

static VOID TouchTimerCb(PEX_TIMER Timer, PVOID Ctx) {
    (VOID)Timer;
    PTOUCH_DEV_EXT E = (PTOUCH_DEV_EXT)Ctx;
    if (E != NULL) {
        KeSetEvent(&E->PollEvent, IO_MOUSE_INCREMENT, FALSE);
    }
}

static VOID TouchWaitUs(PTOUCH_DEV_EXT E, ULONG us) {
    if (E->PollTimer != NULL) {
        EXT_SET_PARAMETERS params;
        PVOID objs[2] = { &E->WakeEvent, &E->PollEvent };
        params.Version = 0u;
        params.Reserved = 0u;
        params.NoWakeTolerance = 0LL;
        KeClearEvent(&E->PollEvent);
        (void)ExSetTimer(E->PollTimer, -10LL * (LONGLONG)us, 0LL, &params);
        NTSTATUS st = KeWaitForMultipleObjects(2u, objs, WaitAny, Executive, KernelMode, FALSE, NULL, NULL);
        if (st == STATUS_WAIT_0) {
            (void)ExCancelTimer(E->PollTimer, NULL);
            if (!E->StopFlag && !__atomic_load_n(&E->DisplayOff, __ATOMIC_ACQUIRE)) {
                KeClearEvent(&E->WakeEvent);
            }
        }
        return;
    }
    DelayMs((us + 999u) / 1000u);
}

static VOID Gpio162ConfigureEdgeLatch(PTOUCH_DEV_EXT E, BOOLEAN logRegs) {
    if (E->Gpio162Base == NULL) return;
    ULONG origCtl  = ReadReg32((volatile ULONG *)(E->Gpio162Base + TLMM_GPIO_CTL_OFF));
    ULONG origIo   = ReadReg32((volatile ULONG *)(E->Gpio162Base + TLMM_GPIO_IO_OFF));
    ULONG origIcfg = ReadReg32((volatile ULONG *)(E->Gpio162Base + TLMM_GPIO_INTR_CFG_OFF));
    ULONG newCtl   = TbTouchGpioCtlForInput(origCtl);
    ULONG newIcfg  = TbTouchGpioIntrCfgRisingLatch(origIcfg);

    WriteReg32((volatile ULONG *)(E->Gpio162Base + TLMM_GPIO_CTL_OFF), newCtl);
    WriteReg32((volatile ULONG *)(E->Gpio162Base + TLMM_GPIO_INTR_CFG_OFF), newIcfg);
    /* Clear any spurious latch from enabling RAW_STATUS_EN (pinctrl-msm.c:1176) */
    WriteReg32((volatile ULONG *)(E->Gpio162Base + TLMM_GPIO_INTR_STATUS_OFF), 0u);

    if (logRegs) {
        LogAppendStr(E, "G162 ctl="); LogAppendHex(E, origCtl, 4);
        LogAppendStr(E, "->"); LogAppendHex(E, newCtl, 4);
        LogAppendStr(E, " io="); LogAppendHex(E, origIo, 1);
        LogAppendStr(E, " icfg="); LogAppendHex(E, origIcfg, 4);
        LogAppendStr(E, "->"); LogAppendHex(E, newIcfg, 4);
        LogAppendStr(E, "\r\n");
    }
}

static ULONG ReadDpuScanLine(PTOUCH_DEV_EXT E) {
    if (E->DispCcBase == NULL || E->Intf1Base == NULL) return 0xFFFFFFFFu;
    if (__atomic_load_n(&E->DisplayOff, __ATOMIC_ACQUIRE)) return 0xFFFFFFFFu;
    /* Only touch MDP MMIO while DISP_CC_MDSS_MDP_CBCR CLK_OFF (bit 31) is clear */
    if ((ReadReg32((volatile ULONG *)(E->DispCcBase + 0x00Cu)) & 0x80000000u) != 0u) return 0xFFFFFFFFu;
    return ReadReg32((volatile ULONG *)(E->Intf1Base + 0x0B0u));
}

static BOOLEAN Gpio162TakeEdge(PTOUCH_DEV_EXT E) {
    if (E->Gpio162Base == NULL) return FALSE;
    if ((ReadReg32((volatile ULONG *)(E->Gpio162Base + TLMM_GPIO_INTR_STATUS_OFF)) & 1u) != 0u) {
        /* Ack before SPI read so any new edge arriving during SPI transfer latches cleanly */
        WriteReg32((volatile ULONG *)(E->Gpio162Base + TLMM_GPIO_INTR_STATUS_OFF), 0u);
        return TRUE;
    }
    return FALSE;
}

/* ---- GENI QUPv3 SE4 SPI DMA Engine (0x00A90000) ---- */
FORCEINLINE ULONG SeRd(PTOUCH_DEV_EXT E, ULONG off) {
    return ReadReg32((volatile ULONG *)(E->SeBase + off));
}

FORCEINLINE VOID SeWr(PTOUCH_DEV_EXT E, ULONG off, ULONG val) {
    WriteReg32((volatile ULONG *)(E->SeBase + off), val);
}

static BOOLEAN SeReinit(PTOUCH_DEV_EXT E, ULONG sclkDiv) {
    ULONG t, depth, fwRev, proto;

    fwRev = SeRd(E, 0x68);
    proto = (fwRev >> 8) & 0xFFu;
    if (proto != 1u) {
        TLOG("GENI SE4 fw_rev=0x%08X proto=%u (expected SPI=1)\n", fwRev, proto);
        LogAppendStr(E, "SE4 bad fw_rev=0x"); LogAppendHex(E, fwRev, 8); LogAppendStr(E, "\r\n");
        return FALSE;
    }

    SeWr(E, 0x604, 4u); /* M_CMD_CANCEL */
    for (t = 0; t < 1000 && !(SeRd(E, 0x610) & 0x10u); t++) KeStallExecutionProcessor(10);
    if (!(SeRd(E, 0x610) & 0x10u)) {
        SeWr(E, 0x604, 2u); /* M_CMD_ABORT */
        for (t = 0; t < 1000 && !(SeRd(E, 0x610) & 0x20u); t++) KeStallExecutionProcessor(10);
    }
    SeWr(E, 0xC58, 1u);
    SeWr(E, 0xD58, 1u);
    KeStallExecutionProcessor(2000);

    SeWr(E, 0xE18, 0u);
    SeWr(E, 0x618, 0xFFFFFFFFu);
    SeWr(E, 0x648, 0xFFFFFFFFu);
    SeWr(E, 0xC44, 0xFFFFFFFFu);
    SeWr(E, 0xD44, 0xFFFFFFFFu);
    SeWr(E, 0xE1C, 0xFFFFFFFFu);

    SeWr(E, 0x28, SeRd(E, 0x28) | 0x7Fu);
    SeWr(E, 0xE30, SeRd(E, 0xE30) | 0xFu);
    SeWr(E, 0x24, 0x7Fu);
    SeWr(E, 0x20, 1u);
    SeWr(E, 0x258, SeRd(E, 0x258) & ~1u);

    depth = (SeRd(E, 0xE24) >> 16) & 0x3Fu;
    if (depth < 4u) depth = 16u;
    SeWr(E, 0x810, depth - 3u);
    SeWr(E, 0x814, depth - 2u);
    SeWr(E, 0x614, SeRd(E, 0x614) | 0x7FC0007Fu);
    SeWr(E, 0x644, SeRd(E, 0x644) | 0x3Eu | 0x3E00u | 0x3000000u);

    SeWr(E, 0x22C, 0u);
    SeWr(E, 0x250, 0u);
    SeWr(E, 0x224, 0u); /* CPHA=0 */
    SeWr(E, 0x230, 0u); /* CPOL=0 */
    SeWr(E, 0x24C, 0u);
    SeWr(E, 0x25C, SeRd(E, 0x25C) & ~2u); /* no CS toggle */
    SeWr(E, 0x260, 0x7F8FEu);
    SeWr(E, 0x264, 0xFFEFEu);
    SeWr(E, 0x284, 0x7F8FEu);
    SeWr(E, 0x288, 0xFFEFEu);
    SeWr(E, 0x254, 0u);
    SeWr(E, 0x268, 4u); /* 8-bit words */
    SeWr(E, 0x7C, 0u);
    if (sclkDiv == 0) sclkDiv = 2u;
    SeWr(E, 0x48, (sclkDiv << 4) | 1u);
    E->SclkDiv = sclkDiv;
    return TRUE;
}

static BOOLEAN GeniSpiXfer(PTOUCH_DEV_EXT E, const UCHAR *tx, UCHAR *rx, ULONG len) {
    ULONG t, td = 0, rd = 0, m = 0;
    PUCHAR txb = E->DmaVa + DMA_TX_OFF;
    PUCHAR rxb = E->DmaVa + DMA_RX_OFF;
    ULONG txPa = E->DmaPa + DMA_TX_OFF;
    ULONG rxPa = E->DmaPa + DMA_RX_OFF;

    if (len == 0 || len > 4096u) return FALSE;

    if (tx != NULL) {
        memcpy(txb, tx, len);
    } else {
        memset(txb, 0, len);
    }
    if (rx != NULL) {
        memset(rxb, 0xEE, len);
    }
    KeMemoryBarrier();

    SeWr(E, 0xE18, 0u);
    SeWr(E, 0x618, 0xFFFFFFFFu);
    SeWr(E, 0x648, 0xFFFFFFFFu);
    SeWr(E, 0xC44, 0xFFFFFFFFu);
    SeWr(E, 0xD44, 0xFFFFFFFFu);
    SeWr(E, 0xE1C, 0xFFFFFFFFu);
    SeWr(E, 0x614, SeRd(E, 0x614) & ~(0x1u | 0x40000000u | 0x4000000u | 0x8000000u));
    SeWr(E, 0x258, SeRd(E, 0x258) | 1u); /* DMA_MODE_EN */
    SeWr(E, 0x26C, len);
    SeWr(E, 0x270, len);
    SeWr(E, 0x600, 3u << 27); /* SPI_TX_ONLY | SPI_RX_ONLY */

    /* Arm RX DMA then TX DMA */
    SeWr(E, 0xD4C, 7u);
    SeWr(E, 0xD30, rxPa);
    SeWr(E, 0xD34, 0u);
    SeWr(E, 0xD38, 0u);
    SeWr(E, 0xD3C, len);

    SeWr(E, 0xC4C, 7u);
    SeWr(E, 0xC30, txPa);
    SeWr(E, 0xC34, 0u);
    SeWr(E, 0xC38, 1u); /* EOT */
    SeWr(E, 0xC3C, len);

    for (t = 0; t < 150000u; t++) {
        td |= SeRd(E, 0xC40);
        rd |= SeRd(E, 0xD40);
        m  |= SeRd(E, 0x610);
        if ((td & 4u) || (rd & 4u) || (m & 0x3300003Eu)) break;
        if ((td & 1u) && (rd & 1u)) break;
        KeStallExecutionProcessor(2);
    }

    if (!(td & 1u) || !(rd & 1u) || (td & 4u) || (rd & 4u)) {
        E->SpiErrors++;
        SeWr(E, 0x604, 4u);
        KeStallExecutionProcessor(2000);
        SeWr(E, 0xC58, 1u);
        SeWr(E, 0xD58, 1u);
        KeStallExecutionProcessor(2000);
        SeWr(E, 0x618, 0xFFFFFFFFu);
        SeWr(E, 0xC44, 0xFFFFFFFFu);
        SeWr(E, 0xD44, 0xFFFFFFFFu);
        return FALSE;
    }

    for (t = 0; t < 10000u && (SeRd(E, 0x610) & 1u) == 0; t++) {
        KeStallExecutionProcessor(2);
    }
    SeWr(E, 0x618, 0xFFFFFFFFu);
    SeWr(E, 0xC44, 0xFFFFFFFFu);
    SeWr(E, 0xD44, 0xFFFFFFFFu);
    KeMemoryBarrier();

    if (rx != NULL) {
        memcpy(rx, rxb, len);
    }
    return TRUE;
}

/* ---- Novatek NT36532 SPI Protocol (exact port of NT36XXX_SPI) ---- */
static BOOLEAN NvtSpiWrite(PTOUCH_DEV_EXT E, UCHAR *buf, ULONG len) {
    buf[0] = (UCHAR)(buf[0] | 0x80u);
    for (ULONG r = 0; r < 5u; r++) {
        if (GeniSpiXfer(E, buf, NULL, len)) return TRUE;
    }
    return FALSE;
}

static BOOLEAN NvtSpiRead(PTOUCH_DEV_EXT E, UCHAR *buf, ULONG len) {
    /* Linux NT36XXX_SPI: DUMMY_BYTES = 1, copy rbuf[2..len] -> buf[1..len-1] */
    UCHAR tx[128];
    UCHAR rx[128];
    if (len == 0 || len + 1u > sizeof(tx)) return FALSE;
    memset(tx, 0, len + 1u);
    tx[0] = (UCHAR)(buf[0] & 0x7Fu);
    for (ULONG r = 0; r < 5u; r++) {
        if (GeniSpiXfer(E, tx, rx, len + 1u)) {
            if (len > 1u) memcpy(buf + 1, rx + 2, len - 1u);
            return TRUE;
        }
    }
    return FALSE;
}

static BOOLEAN NvtSetPage(PTOUCH_DEV_EXT E, ULONG addr) {
    UCHAR buf[3];
    buf[0] = 0xFFu;
    buf[1] = (UCHAR)((addr >> 15) & 0xFFu);
    buf[2] = (UCHAR)((addr >> 7) & 0xFFu);
    return NvtSpiWrite(E, buf, 3u);
}

static BOOLEAN NvtWriteAddr(PTOUCH_DEV_EXT E, ULONG addr, UCHAR val) {
    UCHAR buf[2];
    if (!NvtSetPage(E, addr)) return FALSE;
    buf[0] = (UCHAR)(addr & 0x7Fu);
    buf[1] = val;
    return NvtSpiWrite(E, buf, 2u);
}

static VOID NvtSetResetPin(PTOUCH_DEV_EXT E, BOOLEAN high) {
    if (E->Gpio161Base == NULL) return;
    /* Ensure GPIO 161 is output (bit 9 = OE, func 0) */
    WriteReg32((volatile ULONG *)(E->Gpio161Base + 0x00), 0x200u);
    WriteReg32((volatile ULONG *)(E->Gpio161Base + 0x04), high ? 2u : 0u);
}

static VOID NvtEngReset(PTOUCH_DEV_EXT E) {
    NvtWriteAddr(E, NVT_ENG_RST_ADDR, 0x5Au);
    DelayMs(2);
}

static VOID NvtBootloaderReset(PTOUCH_DEV_EXT E) {
    NvtWriteAddr(E, NVT_SWRST_SIF_ADDR, 0x69u);
    DelayMs(6);
}

static VOID NvtClearAciError(PTOUCH_DEV_EXT E) {
    NvtWriteAddr(E, NVT_ACI_ERR_CLR_ADDR, 0xA5u);
    NvtSetPage(E, NVT_EVENT_BUF_ADDR);
}

/* Write NT36532 charger mode cmd (0x53=ON, 0x51=OFF) to EVENT_MAP_HOST_CMD (0x50) */
static BOOLEAN NvtSetCharger(PTOUCH_DEV_EXT E, BOOLEAN chargerOn, BOOLEAN quick, UCHAR *outRb, ULONG *outTries) {
    UCHAR cmdByte = chargerOn ? NVT_CMD_CHARGER_ON : NVT_CMD_CHARGER_OFF;
    UCHAR rb = 0xFFu;
    ULONG tries = 0u;
    BOOLEAN ok = FALSE;

    if (!NvtSetPage(E, NVT_EVENT_BUF_ADDR | NVT_EVENT_HOST_CMD)) {
        if (outRb) *outRb = rb;
        if (outTries) *outTries = tries;
        return FALSE;
    }

    ULONG maxTries = quick ? 1u : 3u;
    for (ULONG t = 0u; t < maxTries; t++) {
        UCHAR wbuf[2];
        tries = t + 1u;
        wbuf[0] = NVT_EVENT_HOST_CMD;
        wbuf[1] = cmdByte;
        if (!NvtSpiWrite(E, wbuf, 2u)) {
            ok = FALSE;
            break;
        }
        ok = TRUE;
        if (quick) break;

        /* Poll 0x50 until FW consumes cmd (clears to 0x00) */
        for (ULONG w = 0u; w < 4u; w++) {
            UCHAR rbuf[2];
            DelayMs(5);
            rbuf[0] = NVT_EVENT_HOST_CMD;
            rbuf[1] = 0xFFu;
            if (NvtSpiRead(E, rbuf, 2u)) {
                rb = rbuf[1];
                if (rb == 0x00u) break;
            }
        }
        if (rb == 0x00u) break;
    }

    NvtSetPage(E, NVT_EVENT_BUF_ADDR);
    if (outRb) *outRb = rb;
    if (outTries) *outTries = tries;
    return ok && (quick || rb == 0x00u);
}

/* Write NT36532 active-pen enable command (0x7B, sub-cmd 0x01) to
 * EVENT_MAP_HOST_CMD (0x50).  Exact port of Linux nvt_support_pen_set():
 * 3-byte write {0x50, 0x7B, 0x01}, 20 ms settle, poll 0x50 until FW clears
 * it to 0x00, up to 5 attempts.  A full firmware (re)load clears FW RAM, so
 * this must be re-issued after every NvtDownloadFirmware(). */
#define NVT_PEN_CMD_TRIES 5u

static BOOLEAN NvtSupportPenSet(PTOUCH_DEV_EXT E, UCHAR status) {
    UCHAR rb = 0xFFu;
    BOOLEAN ok = FALSE;

    if (!NvtSetPage(E, NVT_EVENT_BUF_ADDR | NVT_EVENT_HOST_CMD)) return FALSE;

    for (ULONG t = 0u; t < NVT_PEN_CMD_TRIES; t++) {
        UCHAR wbuf[3];
        wbuf[0] = NVT_EVENT_HOST_CMD;
        wbuf[1] = NVT_CMD_SUPPORT_PEN;
        wbuf[2] = status;
        if (!NvtSpiWrite(E, wbuf, 3u)) {
            ok = FALSE;
            break;
        }
        ok = TRUE;
        DelayMs(20);
        UCHAR rbuf[2];
        rbuf[0] = NVT_EVENT_HOST_CMD;
        rbuf[1] = 0xFFu;
        if (NvtSpiRead(E, rbuf, 2u)) {
            rb = rbuf[1];
            if (rb == 0x00u) break;
        }
    }

    NvtSetPage(E, NVT_EVENT_BUF_ADDR);
    return ok && (rb == 0x00u);
}

static BOOLEAN NvtCheckChipId(PTOUCH_DEV_EXT E) {
    UCHAR buf[8];
    for (ULONG retry = 0; retry < 5u; retry++) {
        NvtBootloaderReset(E);
        NvtSetPage(E, NVT_CHIP_VER_TRIM_ADDR);
        memset(buf, 0, sizeof(buf));
        buf[0] = (UCHAR)(NVT_CHIP_VER_TRIM_ADDR & 0x7Fu);
        NvtSpiWrite(E, buf, 7u);

        memset(buf, 0, sizeof(buf));
        buf[0] = (UCHAR)(NVT_CHIP_VER_TRIM_ADDR & 0x7Fu);
        if (!NvtSpiRead(E, buf, 7u)) {
            DelayMs(10);
            continue;
        }
        memcpy(E->ChipId, buf + 1, 6u);
        if (buf[4] == 0x32u && buf[5] == 0x65u && buf[6] == 0x03u) {
            /* Check cascade bit at 0x1FB12C */
            NvtSetPage(E, NVT_ENB_CASC_ADDR);
            buf[0] = (UCHAR)(NVT_ENB_CASC_ADDR & 0x7Fu);
            buf[1] = 0;
            NvtSpiRead(E, buf, 2u);
            E->IsCascade = (buf[1] & 1u) ? 0 : 1;
            return TRUE;
        }
        DelayMs(10);
    }
    return FALSE;
}

static ULONG RdLe32(const UCHAR *p) {
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

static VOID NvtSetBldCrcBank(PTOUCH_DEV_EXT E, ULONG desAddr, ULONG sramAddr,
                             ULONG lenAddr, ULONG size, ULONG gCsumAddr, ULONG crc) {
    UCHAR buf[5];
    NvtSetPage(E, desAddr);

    buf[0] = (UCHAR)(desAddr & 0x7Fu);
    buf[1] = (UCHAR)(sramAddr & 0xFFu);
    buf[2] = (UCHAR)((sramAddr >> 8) & 0xFFu);
    buf[3] = (UCHAR)((sramAddr >> 16) & 0xFFu);
    NvtSpiWrite(E, buf, 4u);

    buf[0] = (UCHAR)(lenAddr & 0x7Fu);
    buf[1] = (UCHAR)(size & 0xFFu);
    buf[2] = (UCHAR)((size >> 8) & 0xFFu);
    buf[3] = (UCHAR)((size >> 16) & 0xFFu);
    NvtSpiWrite(E, buf, 4u); /* HWCRC_LEN_3Bytes */

    buf[0] = (UCHAR)(gCsumAddr & 0x7Fu);
    buf[1] = (UCHAR)(crc & 0xFFu);
    buf[2] = (UCHAR)((crc >> 8) & 0xFFu);
    buf[3] = (UCHAR)((crc >> 16) & 0xFFu);
    buf[4] = (UCHAR)((crc >> 24) & 0xFFu);
    NvtSpiWrite(E, buf, 5u);
}

static BOOLEAN NvtWriteSram(PTOUCH_DEV_EXT E, ULONG sramAddr, ULONG binAddr, ULONG totalBytes) {
    static UCHAR s_Chunk[NVT_XFER_CHUNK + 4u];
    ULONG rem = totalBytes;

    while (rem > 0) {
        ULONG chunk = (rem < NVT_XFER_CHUNK) ? rem : NVT_XFER_CHUNK;
        if (!NvtSetPage(E, sramAddr)) return FALSE;
        s_Chunk[0] = (UCHAR)(sramAddr & 0x7Fu);
        memcpy(s_Chunk + 1, g_NvtFwBlob + binAddr, chunk);
        if (!NvtSpiWrite(E, s_Chunk, chunk + 1u)) return FALSE;
        sramAddr += chunk;
        binAddr  += chunk;
        rem      -= chunk;
    }
    return TRUE;
}

static BOOLEAN NvtWaitAutoCopy(PTOUCH_DEV_EXT E) {
    UCHAR buf[2];
    for (ULONG i = 0; i < 200u; i++) {
        NvtSetPage(E, NVT_TX_AUTO_COPY_EN);
        buf[0] = (UCHAR)(NVT_TX_AUTO_COPY_EN & 0x7Fu);
        buf[1] = 0xFFu;
        if (NvtSpiRead(E, buf, 2u) && buf[1] == 0x00u) return TRUE;
        DelayMs(1);
    }
    return FALSE;
}

static BOOLEAN NvtCheckResetState(PTOUCH_DEV_EXT E, UCHAR minState) {
    UCHAR buf[6];
    NvtSetPage(E, NVT_EVENT_BUF_ADDR | NVT_EVENT_RESET_COMPLETE);
    for (ULONG retry = 0; retry < 25u; retry++) {
        memset(buf, 0, sizeof(buf));
        buf[0] = NVT_EVENT_RESET_COMPLETE;
        if (NvtSpiRead(E, buf, 6u) && buf[1] >= minState && buf[1] <= 0xAFu) {
            return TRUE;
        }
        DelayMs(10);
    }
    return FALSE;
}

static BOOLEAN NvtGetFwInfo(PTOUCH_DEV_EXT E) {
    UCHAR buf[40];
    for (ULONG r = 0; r < 5u; r++) {
        NvtSetPage(E, NVT_EVENT_BUF_ADDR | NVT_EVENT_FWINFO);
        memset(buf, 0, sizeof(buf));
        buf[0] = NVT_EVENT_FWINFO;
        if (NvtSpiRead(E, buf, 39u) && (UCHAR)(buf[1] + buf[2]) == 0xFFu && buf[1] != 0u) {
            E->FwVer = buf[1];
            E->FwVerInv = buf[2];
            return TRUE;
        }
        DelayMs(20);
    }
    return FALSE;
}

static BOOLEAN NvtDownloadFirmware(PTOUCH_DEV_EXT E) {
    NVT_BIN_PART parts[32];
    ULONG headerEnd = RdLe32(g_NvtFwBlob + 0);
    UCHAR casc2nd   = (g_NvtFwBlob[0x20] & 0x02u) >> 1;
    UCHAR ovlyInfo  = (g_NvtFwBlob[0x28] & 0x10u) >> 4;
    UCHAR ovlyNum   = ovlyInfo ? (g_NvtFwBlob[0x28] & 0x0Fu) : 0u;
    ULONG infoNum   = 0;
    ULONG pos       = 0x30u;
    ULONG limit     = casc2nd ? (headerEnd / 2u) : headerEnd;
    while (pos < limit) { infoNum++; pos += 0x10u; }
    if (casc2nd) infoNum++;

    ULONG partCount = 2u + infoNum + ovlyNum;
    if (partCount > 32u) return FALSE;

    BOOLEAN foundBinHdr = FALSE;
    for (ULONG i = 0; i < partCount; i++) {
        if (i < 2u) {
            parts[i].BinAddr  = RdLe32(g_NvtFwBlob + i * 12u);
            parts[i].SramAddr = RdLe32(g_NvtFwBlob + 4u + i * 12u);
            parts[i].Size     = RdLe32(g_NvtFwBlob + 8u + i * 12u);
            parts[i].Crc      = RdLe32(g_NvtFwBlob + 0x18u + i * 4u);
        } else if (i < 2u + infoNum) {
            ULONG p = (!foundBinHdr) ? (0x30u + 0x10u * (i - 2u)) : (headerEnd - 0x10u);
            parts[i].SramAddr = RdLe32(g_NvtFwBlob + p);
            parts[i].Size     = RdLe32(g_NvtFwBlob + p + 4u);
            parts[i].BinAddr  = RdLe32(g_NvtFwBlob + p + 8u);
            parts[i].Crc      = RdLe32(g_NvtFwBlob + p + 12u);
            if (parts[i].BinAddr < headerEnd && parts[i].Size != 0u) foundBinHdr = TRUE;
        } else {
            ULONG p = parts[1].BinAddr + 0x10u * (i - 2u - infoNum);
            parts[i].SramAddr = RdLe32(g_NvtFwBlob + p);
            parts[i].Size     = RdLe32(g_NvtFwBlob + p + 4u);
            parts[i].BinAddr  = RdLe32(g_NvtFwBlob + p + 8u);
            parts[i].Crc      = RdLe32(g_NvtFwBlob + p + 12u);
        }
        if (parts[i].BinAddr + parts[i].Size >= NVT_FW_BLOB_SIZE) return FALSE;
    }

    for (ULONG retry = 0; retry < 3u; retry++) {
        BOOLEAN ok = TRUE;
        UCHAR cmd[8];

        NvtBootloaderReset(E);
        NvtSetBldCrcBank(E, NVT_ILM_DES_ADDR, parts[0].SramAddr,
                         NVT_ILM_LENGTH_ADDR, parts[0].Size,
                         NVT_G_ILM_CHECKSUM_ADDR, parts[0].Crc);
        NvtSetBldCrcBank(E, NVT_DLM_DES_ADDR, parts[1].SramAddr,
                         NVT_DLM_LENGTH_ADDR, parts[1].Size,
                         NVT_G_DLM_CHECKSUM_ADDR, parts[1].Crc);

        if (casc2nd) {
            /* CHECK_TX_AUTO_COPY_EN: write 0x56 to 0x1FC925 */
            NvtWriteAddr(E, NVT_TX_AUTO_COPY_EN, 0x56u);
        }

        for (ULONG i = 0; i < partCount; i++) {
            if (parts[i].Size == 0u) continue;
            if (!NvtWriteSram(E, parts[i].SramAddr, parts[i].BinAddr, parts[i].Size + 1u)) {
                ok = FALSE;
                break;
            }
        }
        if (!ok) continue;

        if (casc2nd && !NvtWaitAutoCopy(E)) {
            continue;
        }

        /* nvt_fw_crc_enable() */
        NvtSetPage(E, NVT_EVENT_BUF_ADDR);
        memset(cmd, 0, sizeof(cmd));
        cmd[0] = NVT_EVENT_RESET_COMPLETE;
        NvtSpiWrite(E, cmd, 7u);
        cmd[0] = NVT_EVENT_HOST_CMD;
        cmd[1] = 0xAEu;
        cmd[2] = 0x00u;
        NvtSpiWrite(E, cmd, 3u);

        /* nvt_boot_ready() */
        NvtWriteAddr(E, NVT_BOOT_RDY_ADDR, 0x01u);
        DelayMs(5);

        if (!NvtCheckResetState(E, 0xA0u)) continue;
        if (!NvtGetFwInfo(E)) continue;

        /* Leave page on EVENT_BUF_ADDR for coordinate reads */
        NvtSetPage(E, NVT_EVENT_BUF_ADDR);
        return TRUE;
    }
    return FALSE;
}

static BOOLEAN NvtBootAndFlash(PTOUCH_DEV_EXT E) {
    /* Hardware reset pulse on GPIO 161 (RESX) + eng reset (exact Linux sequence) */
    NvtSetResetPin(E, FALSE);
    DelayMs(2);
    NvtEngReset(E);
    NvtSetResetPin(E, TRUE);
    DelayMs(15);

    if (!NvtCheckChipId(E)) {
        /* Fallback to slower SCLK (6.4 MHz) if 9.6 MHz failed */
        if (E->SclkDiv != 3u) {
            SeReinit(E, 3u);
            NvtSetResetPin(E, FALSE);
            DelayMs(2);
            NvtEngReset(E);
            NvtSetResetPin(E, TRUE);
            DelayMs(15);
            if (!NvtCheckChipId(E)) {
                E->FlashFailCount++;
                return FALSE;
            }
        } else {
            E->FlashFailCount++;
            return FALSE;
        }
    }

    if (!NvtDownloadFirmware(E)) {
        E->FlashFailCount++;
        return FALSE;
    }
    /* Enable active pen after every FW (re)load; FW RAM is cleared by the reload. */
    E->PenEnabled = NvtSupportPenSet(E, 0x01u) ? 1u : 0u;
    TLOG("NT36532 pen enable=%u\n", E->PenEnabled);
    E->FlashOkCount++;
    return TRUE;
}

/* ---- HID Report Queue & Pending Read IRP Completion ---- */
static VOID TouchCancelReadIrp(PDEVICE_OBJECT DevObj, PIRP Irp) {
    PTOUCH_DEV_EXT E = GetMiniExt(DevObj);
    KIRQL oldIrql;

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->Lock);
    for (ULONG i = 0; i < MAX_PENDING_IRPS; i++) {
        if (E->PendingIrps[i] == Irp) {
            E->PendingIrps[i] = NULL;
            break;
        }
    }
    KeReleaseSpinLock(&E->Lock, oldIrql);

    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
}

static VOID TouchPushHidReport(PTOUCH_DEV_EXT E, const UCHAR rpt[HID_TOUCH_REPORT_LEN]) {
    PIRP irpToComplete = NULL;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->Lock);

    for (ULONG i = 0; i < MAX_PENDING_IRPS; i++) {
        PIRP cand = E->PendingIrps[i];
        if (cand != NULL) {
            if (IoSetCancelRoutine(cand, NULL) != NULL) {
                E->PendingIrps[i] = NULL;
                irpToComplete = cand;
                break;
            }
            /* Cancel routine is running; leave it to cancel routine */
            E->PendingIrps[i] = NULL;
        }
    }

    if (irpToComplete == NULL) {
        if (E->QueueCount == REPORT_QUEUE_CAP) {
            E->QueueHead = (E->QueueHead + 1u) % REPORT_QUEUE_CAP;
            E->QueueCount--;
        }
        memcpy(E->ReportQueue[E->QueueTail], rpt, HID_TOUCH_REPORT_LEN);
        E->QueueTail = (E->QueueTail + 1u) % REPORT_QUEUE_CAP;
        E->QueueCount++;
        E->QueueHits++;
    }

    KeReleaseSpinLock(&E->Lock, oldIrql);

    if (irpToComplete != NULL) {
        PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irpToComplete);
        if (irpToComplete->UserBuffer != NULL && sp->Parameters.DeviceIoControl.OutputBufferLength >= HID_TOUCH_REPORT_LEN) {
            memcpy(irpToComplete->UserBuffer, rpt, HID_TOUCH_REPORT_LEN);
            irpToComplete->IoStatus.Status = STATUS_SUCCESS;
            irpToComplete->IoStatus.Information = HID_TOUCH_REPORT_LEN;
            E->ReportsSent++;
        } else {
            irpToComplete->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            irpToComplete->IoStatus.Information = 0;
        }
        IofCompleteRequest(irpToComplete, IO_MOUSE_INCREMENT);
    }
}

/* Emit one out-of-range pen report (all-zero flags/X/Y/pressure). */
static VOID TouchReleasePen(PTOUCH_DEV_EXT E, BOOLEAN *penInRange) {
    if (penInRange != NULL && *penInRange) {
        UCHAR rpt[HID_TOUCH_REPORT_LEN];
        TbTouchBuildPenReport((const TB_PEN_SAMPLE *)0, 0u, rpt);
        TouchPushHidReport(E, rpt);
        *penInRange = FALSE;
    }
}

static VOID TouchCancelAllPendingIrps(PTOUCH_DEV_EXT E) {
    PIRP list[MAX_PENDING_IRPS];
    ULONG count = 0;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->Lock);

    for (ULONG i = 0; i < MAX_PENDING_IRPS; i++) {
        PIRP cand = E->PendingIrps[i];
        if (cand != NULL) {
            E->PendingIrps[i] = NULL;
            if (IoSetCancelRoutine(cand, NULL) != NULL) {
                list[count++] = cand;
            }
        }
    }
    E->QueueHead = E->QueueTail = E->QueueCount = 0;
    KeReleaseSpinLock(&E->Lock, oldIrql);

    for (ULONG i = 0; i < count; i++) {
        list[i]->IoStatus.Status = STATUS_CANCELLED;
        list[i]->IoStatus.Information = 0;
        IofCompleteRequest(list[i], IO_NO_INCREMENT);
    }
}

/* ---- Polling Thread: Reads NT36532 108-byte frames & emits Windows HID reports ---- */
static BOOLEAN VerifyPointChecksum(const UCHAR *pt) {
    UCHAR sum = 0;
    for (ULONG i = 0; i < POINT_CHECKSUM_LEN - 1u; i++) {
        sum = (UCHAR)(sum + pt[i + 1u]);
    }
    sum = (UCHAR)((~sum) + 1u);
    return (sum == pt[POINT_CHECKSUM_LEN]);
}

static VOID TouchReleaseAllContacts(PTOUCH_DEV_EXT E, BOOLEAN prevDown[TOUCH_MAX_FINGERS],
                                    const USHORT prevX[TOUCH_MAX_FINGERS], const USHORT prevY[TOUCH_MAX_FINGERS],
                                    ULONGLONG qpc, ULONGLONG freq) {
    UCHAR ids[TOUCH_MAX_FINGERS];
    ULONG cnt = 0u;
    for (ULONG s = 0u; s < TOUCH_MAX_FINGERS; s++) {
        if (prevDown[s]) {
            ids[cnt++] = (UCHAR)s;
            prevDown[s] = FALSE;
        }
    }
    if (cnt == 0u) return;
    USHORT scanTime = TbTouchQpcToScanTime100us(qpc, freq);
    for (ULONG k = 0u; k < cnt; k++) {
        UCHAR s = ids[k];
        UCHAR rpt[HID_TOUCH_REPORT_LEN];
        rpt[0] = HID_REPORT_ID_TOUCH;
        rpt[1] = 0u; /* tip up */
        rpt[2] = s;
        rpt[3] = (UCHAR)(prevX[s] & 0xFFu);
        rpt[4] = (UCHAR)((prevX[s] >> 8) & 0xFFu);
        rpt[5] = (UCHAR)(prevY[s] & 0xFFu);
        rpt[6] = (UCHAR)((prevY[s] >> 8) & 0xFFu);
        rpt[7] = (UCHAR)(scanTime & 0xFFu);
        rpt[8] = (UCHAR)((scanTime >> 8) & 0xFFu);
        rpt[9] = (k == 0u) ? (UCHAR)cnt : 0u;
        TouchPushHidReport(E, rpt);
    }
}

static VOID TouchThread(PVOID Ctx) {
    PTOUCH_DEV_EXT E = (PTOUCH_DEV_EXT)Ctx;
    UCHAR pt[POINT_DATA_LEN + 4u];
    BOOLEAN prevDown[TOUCH_MAX_FINGERS];
    USHORT  prevX[TOUCH_MAX_FINGERS];
    USHORT  prevY[TOUCH_MAX_FINGERS];
    LARGE_INTEGER freq;
    ULONG badRun = 0;
    ULONG wdtRecovRun = 0;
    ULONG fwRecovRun = 0;
    ULONG statsLogs = 0;
    ULONG chgLogs = 0;
    LONG  appliedCharger = -1;
    BOOLEAN anyDown = FALSE;
    BOOLEAN penInRange = FALSE;
    ULONGLONG lastReadQpc = 0;
    ULONGLONG lastEventQpc = 0;
    ULONGLONG lastHealthQpc = 0;
    ULONGLONG lastRetryQpc = 0;
    ULONGLONG lastChgRetryQpc = 0;
    ULONGLONG prevFrameQpc = 0;
    ULONGLONG lastEdgeQpc = 0;
    ULONGLONG lastBoostQpc = 0;
    ULONG pllPeriodUs = 0;
    ULONG gestFrames = 0;
    ULONG gestDup = 0;
    ULONG gestDtCnt = 0;
    ULONG gestDtMinUs = 0xFFFFFFFFu;
    ULONG gestDtMaxUs = 0;
    ULONGLONG gestDtSumUs = 0;
    ULONG gestLnMin = 0xFFFFFFFFu;
    ULONG gestLnMax = 0;
    ULONG gestTxMin = 0xFFFFFFFFu;
    ULONG gestTxMax = 0;

    KeSetPriorityThread(KeGetCurrentThread(), 24);
    memset(prevDown, 0, sizeof(prevDown));
    memset(prevX, 0, sizeof(prevX));
    memset(prevY, 0, sizeof(prevY));
    KeQueryPerformanceCounter(&freq);
    if (freq.QuadPart <= 0) freq.QuadPart = 19200000LL;

    LogAppendStr(E, "TB710FU NT36532 touch driver v1.0.0.6 start (TouchBoost PEP link, active pen)\r\n");

    if (!SeReinit(E, 2u)) {
        LogAppendStr(E, "SeReinit failed!\r\n");
        LogFlushToFile(E);
        E->Running = 0;
        PsTerminateSystemThread(STATUS_SUCCESS);
        return;
    }

    if (NvtBootAndFlash(E)) {
        TLOG("NT36532 ready: id=%02X %02X %02X %02X %02X %02X casc=%u fw=0x%02X/~0x%02X\n",
             E->ChipId[0], E->ChipId[1], E->ChipId[2], E->ChipId[3], E->ChipId[4], E->ChipId[5],
             E->IsCascade, E->FwVer, E->FwVerInv);
        LogAppendStr(E, "NT36532 OK id=");
        for (ULONG k = 0; k < 6u; k++) { LogAppendHex(E, E->ChipId[k], 2); }
        LogAppendStr(E, " casc="); LogAppendHex(E, E->IsCascade, 1);
        LogAppendStr(E, " fw=0x"); LogAppendHex(E, E->FwVer, 2);
        LogAppendStr(E, " sclkDiv="); LogAppendHex(E, E->SclkDiv, 1);
        LogAppendStr(E, " hiRes="); LogAppendDec(E, E->PollTimer != NULL ? 1u : 0u);
        LogAppendStr(E, " pen="); LogAppendDec(E, E->PenEnabled);
        LogAppendStr(E, "\r\n");
        Gpio162ConfigureEdgeLatch(E, TRUE);
    } else {
        TLOG("NT36532 init failed: id=%02X %02X %02X %02X %02X %02X spiErr=%u\n",
             E->ChipId[0], E->ChipId[1], E->ChipId[2], E->ChipId[3], E->ChipId[4], E->ChipId[5], E->SpiErrors);
        LogAppendStr(E, "NT36532 INIT FAIL id=");
        for (ULONG k = 0; k < 6u; k++) { LogAppendHex(E, E->ChipId[k], 2); }
        LogAppendStr(E, " spiErr=0x"); LogAppendHex(E, E->SpiErrors, 8);
        LogAppendStr(E, "\r\n");
    }
    LogFlushToFile(E);

    {
        ULONGLONG tInit = (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;
        lastReadQpc = tInit;
        lastHealthQpc = tInit;
        lastRetryQpc = tInit;
    }

    while (!E->StopFlag) {
        if (__atomic_load_n(&E->DisplayOff, __ATOMIC_ACQUIRE)) {
            if (anyDown) {
                ULONGLONG tOff = (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;
                TouchReleaseAllContacts(E, prevDown, prevX, prevY, tOff, (ULONGLONG)freq.QuadPart);
                anyDown = FALSE;
                pllPeriodUs = 0u;
            }
            TouchReleasePen(E, &penInRange);
            if (E->FlashOkCount > 0u) {
                /* Put NT36532 touch MCU into Deep Sleep (0x11) while display is off (Linux nvt_ts_suspend). */
                (void)NvtWriteAddr(E, NVT_EVENT_BUF_ADDR | NVT_EVENT_HOST_CMD, 0x11u);
            }
            if (E->TimerResSet) {
                ExSetTimerResolution(10000u, FALSE);
                E->TimerResSet = FALSE;
            }
            KeClearEvent(&E->WakeEvent);
            if (E->StopFlag) break;
            if (__atomic_load_n(&E->DisplayOff, __ATOMIC_ACQUIRE)) {
                (void)KeWaitForSingleObject(&E->WakeEvent, Executive, KernelMode, FALSE, NULL);
            }
            KeClearEvent(&E->WakeEvent);
            if (!E->StopFlag && !__atomic_load_n(&E->DisplayOff, __ATOMIC_ACQUIRE) && E->FlashOkCount > 0u) {
                /* TDDI display sleep (DCS 0x28 + VIDEO_MODE_EN=0) + 0x11 halts the NT36532 MCU while
                 * leaving static SRAM intact; wait briefly for display wake then re-flash (Linux nvt_ts_resume). */
                DelayMs(40);
                if (!E->StopFlag && !__atomic_load_n(&E->DisplayOff, __ATOMIC_ACQUIRE)) {
                    SeReinit(E, E->SclkDiv);
                    BOOLEAN wakeOk = NvtBootAndFlash(E);
                    Gpio162ConfigureEdgeLatch(E, FALSE);
                    appliedCharger = -1;
                    lastChgRetryQpc = 0ULL;
                    lastHealthQpc = (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;
                    pllPeriodUs = 0u;
                    badRun = 0u;
                    if (chgLogs < 24u) {
                        chgLogs++;
                        LogAppendStr(E, "WAKE flash="); LogAppendDec(E, wakeOk ? 1u : 0u);
                        LogAppendStr(E, " fw=0x"); LogAppendHex(E, E->FwVer, 2);
                        LogAppendStr(E, "\r\n");
                        LogFlushToFile(E);
                    }
                }
            }
            continue;
        }
        if (E->PollTimer == NULL && !E->TimerResSet) {
            ExSetTimerResolution(10000u, TRUE);
            E->TimerResSet = TRUE;
        }

        /* Apply NT36532 charger noise-rejection mode (0x53=AC, 0x51=DC) on state change / boot / resume / reflash */
        if (E->FlashOkCount > 0u) {
            LONG wantChg = __atomic_load_n(&E->ChargerOn, __ATOMIC_ACQUIRE);
            if (wantChg >= 0 && wantChg != appliedCharger) {
                ULONGLONG tChg = (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;
                if (lastChgRetryQpc == 0ULL || (((tChg - lastChgRetryQpc) * 1000ULL) / (ULONGLONG)freq.QuadPart >= 500ULL)) {
                    UCHAR rb = 0xFFu;
                    ULONG tries = 0u;
                    BOOLEAN chgOk = NvtSetCharger(E, wantChg != 0, anyDown, &rb, &tries);
                    if (chgOk) {
                        appliedCharger = wantChg;
                        lastChgRetryQpc = 0ULL;
                    } else {
                        lastChgRetryQpc = tChg;
                        if (!anyDown && (rb == NVT_CMD_CHARGER_OFF || rb == NVT_CMD_CHARGER_ON)) {
                            /* MCU did not consume host cmd -> TDDI MCU halted; reflash to recover. */
                            SeReinit(E, E->SclkDiv);
                            if (NvtBootAndFlash(E)) {
                                Gpio162ConfigureEdgeLatch(E, FALSE);
                            }
                        }
                    }
                    TLOG("NT36532 charger=%ld ok=%u rb=0x%02X tries=%u quick=%u\n",
                         wantChg, chgOk ? 1u : 0u, rb, tries, anyDown ? 1u : 0u);
                    if (chgLogs < 24u) {
                        chgLogs++;
                        LogAppendStr(E, "CHG mode="); LogAppendStr(E, wantChg ? "AC(0x53)" : "DC(0x51)");
                        LogAppendStr(E, " ok="); LogAppendDec(E, chgOk ? 1u : 0u);
                        LogAppendStr(E, " rb=0x"); LogAppendHex(E, rb, 2);
                        LogAppendStr(E, " tr="); LogAppendDec(E, tries);
                        LogAppendStr(E, "\r\n");
                        LogFlushToFile(E);
                    }
                }
            }
        }

        ULONGLONG nowQpc = (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;
        BOOLEAN edgeLatched = FALSE;
        BOOLEAN pllCaptured = FALSE;

        if (anyDown && E->IntEdgeCount > 0u && pllPeriodUs >= TOUCH_PLL_MIN_PERIOD_US && lastEdgeQpc > 0ULL && nowQpc >= lastEdgeQpc) {
            ULONGLONG elapsedUs = ((nowQpc - lastEdgeQpc) * 1000000ULL) / (ULONGLONG)freq.QuadPart;
            UCHAR doSpin = 0u;
            ULONG sleepUs = TbTouchPllPlanSleepUs(pllPeriodUs, elapsedUs, &doSpin);
            if (sleepUs > 0u) {
                TouchWaitUs(E, sleepUs);
                if (E->StopFlag) break;
            }
            if (doSpin && !__atomic_load_n(&E->DisplayOff, __ATOMIC_ACQUIRE)) {
                ULONGLONG spinStart = (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;
                ULONGLONG spinMaxTicks = ((ULONGLONG)TOUCH_PLL_SPIN_CAP_US * (ULONGLONG)freq.QuadPart) / 1000000ULL;
                for (;;) {
                    if (Gpio162TakeEdge(E)) {
                        edgeLatched = TRUE;
                        pllCaptured = TRUE;
                        break;
                    }
                    if (E->StopFlag || __atomic_load_n(&E->DisplayOff, __ATOMIC_ACQUIRE)) break;
                    ULONGLONG cur = (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;
                    if (cur >= spinStart && (cur - spinStart) >= spinMaxTicks) {
                        pllPeriodUs = 0u; /* edge missed (lift or Hz switch); exit PLL cleanly */
                        break;
                    }
                    KeStallExecutionProcessor(15);
                }
            }
        } else {
            ULONGLONG sinceEvtUs = (lastEventQpc > 0ULL && nowQpc >= lastEventQpc)
                                 ? (((nowQpc - lastEventQpc) * 1000000ULL) / (ULONGLONG)freq.QuadPart)
                                 : TOUCH_DEEP_IDLE_AFTER_US;
            TouchWaitUs(E, TbTouchNextWaitUs(anyDown ? 1u : 0u, sinceEvtUs));
        }
        if (E->StopFlag) break;

        nowQpc = (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;

        /* If never flashed successfully yet, retry every 2 seconds */
        if (E->FlashOkCount == 0u) {
            if (((nowQpc - lastRetryQpc) * 1000ULL) / (ULONGLONG)freq.QuadPart >= 2000ULL) {
                lastRetryQpc = nowQpc;
                SeReinit(E, E->SclkDiv);
                if (NvtBootAndFlash(E)) {
                    Gpio162ConfigureEdgeLatch(E, TRUE);
                    appliedCharger = -1;
                    LogAppendStr(E, "Retry NT36532 OK fw=0x"); LogAppendHex(E, E->FwVer, 2); LogAppendStr(E, "\r\n");
                    LogFlushToFile(E);
                }
            }
            continue;
        }

        /* Sync SPI reads strictly to NT36532 GPIO 162 rising-edge latch (fail-safe fallback if no edges) */
        if (!edgeLatched) {
            edgeLatched = Gpio162TakeEdge(E);
        }
        ULONGLONG scanQpc = edgeLatched ? (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart : nowQpc;
        ULONG edgeLine = edgeLatched ? ReadDpuScanLine(E) : 0xFFFFFFFFu;
        ULONGLONG sinceReadUs = (scanQpc >= lastReadQpc)
                              ? (((scanQpc - lastReadQpc) * 1000000ULL) / (ULONGLONG)freq.QuadPart)
                              : 0ULL;
        TOUCH_READ_MODE mode = TbTouchDecideRead(edgeLatched ? 1u : 0u, E->IntEdgeCount, anyDown ? 1u : 0u, sinceReadUs);
        if (mode == TOUCH_READ_NONE) {
            /* Periodic 5-second health check while idle (matches Linux nvt_fw_health_work) */
            if (!anyDown && (((scanQpc - lastHealthQpc) * 1000ULL) / (ULONGLONG)freq.QuadPart >= 5000ULL)) {
                lastHealthQpc = scanQpc;
                if (!NvtGetFwInfo(E)) {
                    TLOG("NT36532 idle health check failed, reflashing\n");
                    TouchReleasePen(E, &penInRange);
                    SeReinit(E, E->SclkDiv);
                    if (NvtBootAndFlash(E)) {
                        Gpio162ConfigureEdgeLatch(E, FALSE);
                        appliedCharger = -1;
                    }
                } else {
                    NvtSetPage(E, NVT_EVENT_BUF_ADDR);
                }
            }
            continue;
        }
        if (mode == TOUCH_READ_INT_EDGE) {
            E->IntEdgeCount++;
            if (pllCaptured) E->PllHits++;
            if (lastEdgeQpc > 0ULL && scanQpc > lastEdgeQpc) {
                ULONG eDtUs = (ULONG)(((scanQpc - lastEdgeQpc) * 1000000ULL) / (ULONGLONG)freq.QuadPart);
                pllPeriodUs = TbTouchPllUpdatePeriodUs(pllPeriodUs, eDtUs);
            }
            lastEdgeQpc = scanQpc;
        } else if (mode == TOUCH_READ_FALLBACK) {
            E->FallbackReads++;
        } else if (mode == TOUCH_READ_WATCHDOG) {
            E->WatchdogReads++;
        }
        lastReadQpc = scanQpc;

        /* Read 108-byte touch frame from EVENT_BUF_ADDR (offset 0x00) */
        memset(pt, 0, sizeof(pt));
        pt[0] = 0x00u;
        if (!NvtSpiRead(E, pt, POINT_DATA_LEN + 1u)) {
            badRun++;
            if (badRun >= 20u) {
                badRun = 0;
                SeReinit(E, E->SclkDiv);
                NvtSetPage(E, NVT_EVENT_BUF_ADDR);
            }
            continue;
        }

        /* WDT (0xFD/0xFE x6, >10 frames) & FW-recovery (0x77 x6, >=3 frames) before checksum */
        TOUCH_FRAME_KIND fkind = TbTouchClassifyFrame(pt);
        if (fkind == TOUCH_FRAME_WDT_FD || fkind == TOUCH_FRAME_WDT_FE || fkind == TOUCH_FRAME_FW_RECOVERY) {
            if (TbTouchTrackRecovery(fkind, &wdtRecovRun, &fwRecovRun)) {
                TLOG("NT36532 recovery kind=%u sig=0x%02X, reflashing\n", (ULONG)fkind, pt[1]);
                E->WdtReflashes++;
                if (anyDown) {
                    TouchReleaseAllContacts(E, prevDown, prevX, prevY, scanQpc, (ULONGLONG)freq.QuadPart);
                    anyDown = FALSE;
                }
                TouchReleasePen(E, &penInRange);
                if (fkind == TOUCH_FRAME_WDT_FE) {
                    NvtClearAciError(E);
                }
                if (NvtBootAndFlash(E)) {
                    Gpio162ConfigureEdgeLatch(E, FALSE);
                    appliedCharger = -1;
                }
                pllPeriodUs = 0u;
                badRun = 0u;
                if (chgLogs < 24u) {
                    chgLogs++;
                    LogAppendStr(E, "RECOV kind="); LogAppendDec(E, (ULONG)fkind);
                    LogAppendStr(E, " sig=0x"); LogAppendHex(E, pt[1], 2);
                    LogAppendStr(E, " cnt="); LogAppendDec(E, E->WdtReflashes);
                    LogAppendStr(E, "\r\n");
                    LogFlushToFile(E);
                }
            }
            continue;
        }
        (void)TbTouchTrackRecovery(fkind, &wdtRecovRun, &fwRecovRun);

        if (!VerifyPointChecksum(pt)) {
            E->CsumErrors++;
            badRun++;
            if (badRun >= 30u) {
                badRun = 0;
                if (!NvtGetFwInfo(E)) {
                    TLOG("NT36532 FW dead (csum fail), reflashing\n");
                    if (anyDown) {
                        TouchReleaseAllContacts(E, prevDown, prevX, prevY, scanQpc, (ULONGLONG)freq.QuadPart);
                        anyDown = FALSE;
                    }
                    TouchReleasePen(E, &penInRange);
                    SeReinit(E, E->SclkDiv);
                    if (NvtBootAndFlash(E)) {
                        Gpio162ConfigureEdgeLatch(E, FALSE);
                        appliedCharger = -1;
                    }
                    pllPeriodUs = 0u;
                } else {
                    NvtSetPage(E, NVT_EVENT_BUF_ADDR);
                }
            }
            continue;
        }
        badRun = 0;

        /* Skip non-coordinate DATA_PROTOCOL (id==30) status frames without dropping held fingers */
        if (fkind == TOUCH_FRAME_PROTOCOL) {
            E->ProtoSkips++;
            continue;
        }

        /* Parse up to 10 contacts (NVT_SUPER_RESOLUTION_N = 10 -> X:0..32000, Y:0..20000) */
        BOOLEAN nowDown[TOUCH_MAX_FINGERS];
        USHORT  nowX[TOUCH_MAX_FINGERS];
        USHORT  nowY[TOUCH_MAX_FINGERS];
        BOOLEAN stillDown = FALSE;

        memset(nowDown, 0, sizeof(nowDown));
        for (ULONG i = 0; i < TOUCH_MAX_FINGERS; i++) {
            ULONG pos = 1u + 6u * i;
            UCHAR b0  = pt[pos];
            UCHAR id  = (UCHAR)(b0 >> 3);
            UCHAR evt = (UCHAR)(b0 & 0x07u);
            if (id == 0u || id > TOUCH_MAX_FINGERS) continue;
            if (evt == 1u || evt == 2u) {
                ULONG x = ((ULONG)pt[pos + 1u] << 8) | (ULONG)pt[pos + 2u];
                ULONG y = ((ULONG)pt[pos + 3u] << 8) | (ULONG)pt[pos + 4u];
                if (x > TOUCH_MAX_WIDTH || y > TOUCH_MAX_HEIGHT) continue;
                UCHAR slot = (UCHAR)(id - 1u);
                nowDown[slot] = TRUE;
                nowX[slot] = (USHORT)x;
                nowY[slot] = (USHORT)y;
                stillDown = TRUE;
            }
        }

        /* Build Hybrid-Mode list: currently down + just released */
        struct { UCHAR tip; UCHAR id; USHORT x; USHORT y; } ev[TOUCH_MAX_FINGERS];
        ULONG evCnt = 0;
        BOOLEAN sameAsPrev = TRUE;
        for (ULONG s = 0; s < TOUCH_MAX_FINGERS; s++) {
            if (nowDown[s] != prevDown[s] || (nowDown[s] && (nowX[s] != prevX[s] || nowY[s] != prevY[s]))) {
                sameAsPrev = FALSE;
            }
            if (nowDown[s]) {
                ev[evCnt].tip = 1u;
                ev[evCnt].id  = (UCHAR)s;
                ev[evCnt].x   = nowX[s];
                ev[evCnt].y   = nowY[s];
                evCnt++;
            } else if (prevDown[s]) {
                ev[evCnt].tip = 0u;
                ev[evCnt].id  = (UCHAR)s;
                ev[evCnt].x   = prevX[s];
                ev[evCnt].y   = prevY[s];
                evCnt++;
            }
        }

        if (evCnt > 0u) {
            lastEventQpc = scanQpc;
            lastHealthQpc = scanQpc;
            USHORT scanTime = TbTouchQpcToScanTime100us(scanQpc, (ULONGLONG)freq.QuadPart);
            for (ULONG k = 0; k < evCnt; k++) {
                UCHAR rpt[HID_TOUCH_REPORT_LEN];
                rpt[0] = HID_REPORT_ID_TOUCH;
                rpt[1] = ev[k].tip;
                rpt[2] = ev[k].id;
                rpt[3] = (UCHAR)(ev[k].x & 0xFFu);
                rpt[4] = (UCHAR)((ev[k].x >> 8) & 0xFFu);
                rpt[5] = (UCHAR)(ev[k].y & 0xFFu);
                rpt[6] = (UCHAR)((ev[k].y >> 8) & 0xFFu);
                rpt[7] = (UCHAR)(scanTime & 0xFFu);
                rpt[8] = (UCHAR)((scanTime >> 8) & 0xFFu);
                rpt[9] = (k == 0u) ? (UCHAR)evCnt : 0u;
                TouchPushHidReport(E, rpt);
            }

            if (E->PepBoostCb != NULL) {
                ULONGLONG sinceBoostUs = (lastBoostQpc > 0ULL && scanQpc >= lastBoostQpc)
                                       ? (((scanQpc - lastBoostQpc) * 1000000ULL) / (ULONGLONG)freq.QuadPart)
                                       : TOUCH_BOOST_MIN_INTERVAL_US;
                if (TbTouchShouldSignalBoost(anyDown ? 1u : 0u, stillDown ? 1u : 0u, sameAsPrev ? 1u : 0u, sinceBoostUs)) {
                    ExNotifyCallback(E->PepBoostCb, (PVOID)(ULONG_PTR)1u, (PVOID)(ULONG_PTR)250u);
                    lastBoostQpc = scanQpc;
                    E->BoostSignals++;
                }
            }

            ULONG txLine = ReadDpuScanLine(E);
            if (edgeLine != 0xFFFFFFFFu) {
                if (edgeLine < gestLnMin) gestLnMin = edgeLine;
                if (edgeLine > gestLnMax) gestLnMax = edgeLine;
            }
            if (txLine != 0xFFFFFFFFu) {
                if (txLine < gestTxMin) gestTxMin = txLine;
                if (txLine > gestTxMax) gestTxMax = txLine;
            }

            if (prevFrameQpc != 0ULL && anyDown && scanQpc > prevFrameQpc) {
                ULONG dtUs = (ULONG)(((scanQpc - prevFrameQpc) * 1000000ULL) / (ULONGLONG)freq.QuadPart);
                if (dtUs < gestDtMinUs) gestDtMinUs = dtUs;
                if (dtUs > gestDtMaxUs) gestDtMaxUs = dtUs;
                gestDtSumUs += dtUs;
                gestDtCnt++;
            }
            if (sameAsPrev && anyDown) gestDup++;
            gestFrames++;
            prevFrameQpc = scanQpc;

            /* Flush concise gesture telemetry ONLY after finger release (zero I/O during touch!) */
            if (anyDown && !stillDown && statsLogs < 24u) {
                ULONG avgUs = (gestDtCnt > 0u) ? (ULONG)(gestDtSumUs / gestDtCnt) : 0u;
                ULONG minUs = (gestDtCnt > 0u) ? gestDtMinUs : 0u;
                statsLogs++;
                LogAppendStr(E, "GEST n="); LogAppendDec(E, gestFrames);
                LogAppendStr(E, " dup="); LogAppendDec(E, gestDup);
                LogAppendStr(E, " dt="); LogAppendDec(E, minUs);
                LogAppendStr(E, "/"); LogAppendDec(E, avgUs);
                LogAppendStr(E, "/"); LogAppendDec(E, gestDtMaxUs);
                LogAppendStr(E, "us ln="); LogAppendDec(E, gestLnMin == 0xFFFFFFFFu ? 0u : gestLnMin);
                LogAppendStr(E, "-"); LogAppendDec(E, gestLnMax);
                LogAppendStr(E, " tx="); LogAppendDec(E, gestTxMin == 0xFFFFFFFFu ? 0u : gestTxMin);
                LogAppendStr(E, "-"); LogAppendDec(E, gestTxMax);
                LogAppendStr(E, " pll="); LogAppendDec(E, E->PllHits);
                LogAppendStr(E, "/"); LogAppendDec(E, E->IntEdgeCount);
                LogAppendStr(E, " q="); LogAppendDec(E, E->QueueHits);
                LogAppendStr(E, " c="); LogAppendDec(E, E->CsumErrors);
                LogAppendStr(E, " p="); LogAppendDec(E, E->ProtoSkips);
                LogAppendStr(E, " chg="); LogAppendDec(E, appliedCharger > 0 ? 1u : 0u);
                LogAppendStr(E, " tb="); LogAppendDec(E, E->BoostSignals);
                LogAppendStr(E, "\r\n");
                LogFlushToFile(E);
            }
            if (!stillDown) {
                gestFrames = 0;
                gestDup = 0;
                gestDtCnt = 0;
                gestDtMinUs = 0xFFFFFFFFu;
                gestDtMaxUs = 0;
                gestDtSumUs = 0;
                gestLnMin = 0xFFFFFFFFu;
                gestLnMax = 0;
                gestTxMin = 0xFFFFFFFFu;
                gestTxMax = 0;
                prevFrameQpc = 0ULL;
                pllPeriodUs = 0u;
            }
            anyDown = stillDown;
            memcpy(prevDown, nowDown, sizeof(prevDown));
            memcpy(prevX, nowX, sizeof(prevX));
            memcpy(prevY, nowY, sizeof(prevY));
        } else if (!anyDown && (((scanQpc - lastHealthQpc) * 1000ULL) / (ULONGLONG)freq.QuadPart >= 5000ULL)) {
            /* Periodic 5-second health check while idle in fallback mode */
            lastHealthQpc = scanQpc;
            if (!NvtGetFwInfo(E)) {
                TLOG("NT36532 idle health check failed, reflashing\n");
                TouchReleasePen(E, &penInRange);
                SeReinit(E, E->SclkDiv);
                if (NvtBootAndFlash(E)) {
                    Gpio162ConfigureEdgeLatch(E, FALSE);
                    appliedCharger = -1;
                }
            } else {
                NvtSetPage(E, NVT_EVENT_BUF_ADDR);
            }
        }

        /* ---- Active pen payload (pt[66..79], parsed from the same 109-byte frame) ----
         * Report while the pen is in range (distance||pressure) and emit a
         * single release report when it leaves range or the payload becomes
         * 0xFF (no pen).  0xF0/0xF1 payloads (pen MAC/id) are ignored. */
        {
            TB_PEN_SAMPLE ps;
            uint8_t pfmt = pt[NVT_PEN_DATA_OFFSET];
            USHORT penScanTime = TbTouchQpcToScanTime100us(scanQpc, (ULONGLONG)freq.QuadPart);
            if (TbTouchPenParse(pt, &ps)) {
                uint8_t inRange = TbTouchPenInRange(&ps);
                if (inRange || penInRange) {
                    UCHAR rpt[HID_TOUCH_REPORT_LEN];
                    TbTouchBuildPenReport(&ps, penScanTime, rpt);
                    TouchPushHidReport(E, rpt);
                }
                penInRange = (inRange != 0u) ? TRUE : FALSE;
            } else if (pfmt == NVT_PEN_FORMAT_NONE) {
                if (penInRange) {
                    TouchReleasePen(E, &penInRange);
                }
            }
        }
    }

    E->Running = 0;
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS TouchStartHw(PTOUCH_DEV_EXT E) {
    PHYSICAL_ADDRESS pa, lo, hi, bnd;
    OBJECT_ATTRIBUTES oa;
    HANDLE hThread = NULL;
    NTSTATUS st;

    if (E->Running) return STATUS_SUCCESS;

    if (E->SeBase == NULL) {
        pa.QuadPart = (LONGLONG)SE4_PHYS;
        E->SeBase = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        if (E->SeBase == NULL) return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (E->Gpio161Base == NULL) {
        pa.QuadPart = (LONGLONG)TLMM_GPIO161_PHYS;
        E->Gpio161Base = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    }
    if (E->Gpio162Base == NULL) {
        pa.QuadPart = (LONGLONG)TLMM_GPIO162_PHYS;
        E->Gpio162Base = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    }
    if (E->DispCcBase == NULL) {
        pa.QuadPart = (LONGLONG)DISP_CC_MDP_PHYS;
        E->DispCcBase = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    }
    if (E->Intf1Base == NULL) {
        pa.QuadPart = (LONGLONG)DPU_INTF1_PHYS;
        E->Intf1Base = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    }
    if (E->DmaVa == NULL) {
        lo.QuadPart = 0;
        hi.QuadPart = 0xFFFFFFFFLL; /* below 4 GB for SMMU 0..4GB identity map */
        bnd.QuadPart = 0;
        E->DmaVa = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(DMA_ALLOC_SIZE, lo, hi, bnd, MmNonCached);
        if (E->DmaVa == NULL) return STATUS_INSUFFICIENT_RESOURCES;
        E->DmaPa = (ULONG)MmGetPhysicalAddress(E->DmaVa).QuadPart;
    }

    if (E->PollTimer == NULL) {
        E->PollTimer = ExAllocateTimer(TouchTimerCb, E, EX_TIMER_HIGH_RESOLUTION);
    }
    if (E->PollTimer == NULL && !E->TimerResSet) {
        ExSetTimerResolution(10000u, TRUE);
        E->TimerResSet = TRUE;
    }

    E->StopFlag = 0;
    E->Running = 1;
    E->ChargerOn = -1;
    InitObjAttr(&oa, NULL, OBJ_KERNEL_HANDLE);
    st = PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, &oa, NULL, NULL, TouchThread, E);
    if (!NT_SUCCESS(st)) {
        E->Running = 0;
        if (E->PollTimer != NULL) {
            (void)ExDeleteTimer(E->PollTimer, TRUE, TRUE, NULL);
            E->PollTimer = NULL;
        }
        return st;
    }
    ObReferenceObjectByHandle(hThread, THREAD_ALL_ACCESS, NULL, KernelMode, &E->ThreadObj, NULL);
    ZwClose(hThread);
    if (E->PowerCbReg == NULL) {
        (VOID)PoRegisterPowerSettingCallback(NULL, &GUID_CONSOLE_DISPLAY_STATE, TouchPowerSettingCb, E, &E->PowerCbReg);
    }
    if (E->AcDcCbReg == NULL) {
        (VOID)PoRegisterPowerSettingCallback(NULL, &GUID_ACDC_POWER_SOURCE, TouchAcDcSettingCb, E, &E->AcDcCbReg);
    }
    if (E->PepBoostCb == NULL) {
        UNICODE_STRING cbName;
        OBJECT_ATTRIBUTES cbOa;
        RtlInitUnicodeString(&cbName, L"\\Callback\\Tb710PepBoost");
        InitObjAttr(&cbOa, &cbName, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT | OBJ_KERNEL_HANDLE);
        (VOID)ExCreateCallback(&E->PepBoostCb, &cbOa, TRUE, TRUE);
    }
    return STATUS_SUCCESS;
}

static VOID TouchStopHw(PTOUCH_DEV_EXT E) {
    if (E->AcDcCbReg != NULL) {
        (VOID)PoUnregisterPowerSettingCallback(E->AcDcCbReg);
        E->AcDcCbReg = NULL;
    }
    if (E->PowerCbReg != NULL) {
        (VOID)PoUnregisterPowerSettingCallback(E->PowerCbReg);
        E->PowerCbReg = NULL;
    }
    E->StopFlag = 1;
    KeSetEvent(&E->WakeEvent, IO_NO_INCREMENT, FALSE);
    if (E->ThreadObj != NULL) {
        KeWaitForSingleObject(E->ThreadObj, Executive, KernelMode, FALSE, NULL);
        ObfDereferenceObject(E->ThreadObj);
        E->ThreadObj = NULL;
    }
    if (E->PepBoostCb != NULL) {
        ObfDereferenceObject(E->PepBoostCb);
        E->PepBoostCb = NULL;
    }
    if (E->PollTimer != NULL) {
        (void)ExDeleteTimer(E->PollTimer, TRUE, TRUE, NULL);
        E->PollTimer = NULL;
    }
    TouchCancelAllPendingIrps(E);
    if (E->TimerResSet) {
        ExSetTimerResolution(10000u, FALSE);
        E->TimerResSet = FALSE;
    }
    if (E->DmaVa != NULL) {
        MmFreeContiguousMemorySpecifyCache(E->DmaVa, DMA_ALLOC_SIZE, MmNonCached);
        E->DmaVa = NULL;
        E->DmaPa = 0;
    }
    if (E->SeBase != NULL) {
        MmUnmapIoSpace(E->SeBase, 0x1000);
        E->SeBase = NULL;
    }
    if (E->Gpio161Base != NULL) {
        MmUnmapIoSpace(E->Gpio161Base, 0x1000);
        E->Gpio161Base = NULL;
    }
    if (E->Gpio162Base != NULL) {
        MmUnmapIoSpace(E->Gpio162Base, 0x1000);
        E->Gpio162Base = NULL;
    }
    if (E->DispCcBase != NULL) {
        MmUnmapIoSpace(E->DispCcBase, 0x1000);
        E->DispCcBase = NULL;
    }
    if (E->Intf1Base != NULL) {
        MmUnmapIoSpace(E->Intf1Base, 0x1000);
        E->Intf1Base = NULL;
    }
}

/* ---- WDM HID Minidriver Dispatch Routines ---- */
static NTSTATUS SyncCompletion(PDEVICE_OBJECT DevObj, PIRP Irp, PVOID Ctx) {
    (VOID)DevObj;
    (VOID)Irp;
    KeSetEvent((PKEVENT)Ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS TouchAddDevice(PDRIVER_OBJECT DrvObj, PDEVICE_OBJECT FunctionalDevObj) {
    (VOID)DrvObj;
    PTOUCH_DEV_EXT E = GetMiniExt(FunctionalDevObj);
    memset(E, 0, sizeof(*E));
    E->Self = FunctionalDevObj;
    KeInitializeSpinLock(&E->Lock);
    KeInitializeEvent(&E->WakeEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&E->PollEvent, SynchronizationEvent, FALSE);
    TLOG("AddDevice FDO=%p\n", FunctionalDevObj);
    return STATUS_SUCCESS;
}

static NTSTATUS TouchCreateClose(PDEVICE_OBJECT DevObj, PIRP Irp) {
    (VOID)DevObj;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS TouchInternalIoctl(PDEVICE_OBJECT DevObj, PIRP Irp) {
    PTOUCH_DEV_EXT E = GetMiniExt(DevObj);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code   = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS st  = STATUS_NOT_SUPPORTED;
    ULONG_PTR info = 0;

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        if (Irp->UserBuffer == NULL || outLen < sizeof(HID_DESCRIPTOR)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            PHID_DESCRIPTOR desc = (PHID_DESCRIPTOR)Irp->UserBuffer;
            desc->bLength = sizeof(HID_DESCRIPTOR);
            desc->bDescriptorType = 0x21u; /* HID_HID_DESCRIPTOR_TYPE */
            desc->bcdHID = 0x0111u;
            desc->bCountry = 0x00u;
            desc->bNumDescriptors = 1u;
            desc->DescriptorList[0].bReportType = 0x22u; /* HID_REPORT_DESCRIPTOR_TYPE */
            desc->DescriptorList[0].wReportLength = (USHORT)sizeof(g_HidReportDesc);
            info = sizeof(HID_DESCRIPTOR);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        if (Irp->UserBuffer == NULL || outLen < sizeof(g_HidReportDesc)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            memcpy(Irp->UserBuffer, g_HidReportDesc, sizeof(g_HidReportDesc));
            info = sizeof(g_HidReportDesc);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (Irp->UserBuffer == NULL || outLen < sizeof(HID_DEVICE_ATTRIBUTES)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            PHID_DEVICE_ATTRIBUTES attr = (PHID_DEVICE_ATTRIBUTES)Irp->UserBuffer;
            memset(attr, 0, sizeof(*attr));
            attr->Size          = sizeof(HID_DEVICE_ATTRIBUTES);
            attr->VendorID      = 0x17EFu; /* Lenovo */
            attr->ProductID     = 0x710Fu; /* TB710FU NT36532 */
            attr->VersionNumber = 0x0100u;
            info = sizeof(HID_DEVICE_ATTRIBUTES);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_READ_REPORT: {
        if (Irp->UserBuffer == NULL || outLen < HID_TOUCH_REPORT_LEN) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->Lock);
        if (E->QueueCount > 0u) {
            memcpy(Irp->UserBuffer, E->ReportQueue[E->QueueHead], HID_TOUCH_REPORT_LEN);
            E->QueueHead = (E->QueueHead + 1u) % REPORT_QUEUE_CAP;
            E->QueueCount--;
            E->ReportsSent++;
            KeReleaseSpinLock(&E->Lock, oldIrql);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            Irp->IoStatus.Information = HID_TOUCH_REPORT_LEN;
            IofCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_SUCCESS;
        }

        ULONG slot = MAX_PENDING_IRPS;
        for (ULONG i = 0; i < MAX_PENDING_IRPS; i++) {
            if (E->PendingIrps[i] == NULL) { slot = i; break; }
        }
        if (slot == MAX_PENDING_IRPS) {
            KeReleaseSpinLock(&E->Lock, oldIrql);
            st = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        IoMarkIrpPending(Irp);
        IoSetCancelRoutine(Irp, TouchCancelReadIrp);
        if (Irp->Cancel) {
            if (IoSetCancelRoutine(Irp, NULL) != NULL) {
                KeReleaseSpinLock(&E->Lock, oldIrql);
                Irp->IoStatus.Status = STATUS_CANCELLED;
                Irp->IoStatus.Information = 0;
                IofCompleteRequest(Irp, IO_NO_INCREMENT);
                return STATUS_CANCELLED;
            }
            /* Cancel routine will complete it */
            KeReleaseSpinLock(&E->Lock, oldIrql);
            return STATUS_PENDING;
        }
        E->PendingIrps[slot] = Irp;
        KeReleaseSpinLock(&E->Lock, oldIrql);
        return STATUS_PENDING;
    }

    case IOCTL_HID_GET_FEATURE: {
        PHID_XFER_PACKET pkt = (PHID_XFER_PACKET)Irp->UserBuffer;
        if (pkt == NULL || pkt->reportBuffer == NULL) {
            st = STATUS_INVALID_PARAMETER;
        } else if (pkt->reportId == HID_REPORT_ID_MAXCOUNT) {
            if (pkt->reportBufferLen < 2u) {
                st = STATUS_BUFFER_TOO_SMALL;
            } else {
                pkt->reportBuffer[0] = HID_REPORT_ID_MAXCOUNT;
                pkt->reportBuffer[1] = TOUCH_MAX_FINGERS;
                info = 2u;
                st = STATUS_SUCCESS;
            }
        } else if (pkt->reportId == HID_REPORT_ID_THQA) {
            if (pkt->reportBufferLen < 257u) {
                st = STATUS_BUFFER_TOO_SMALL;
            } else {
                pkt->reportBuffer[0] = HID_REPORT_ID_THQA;
                memcpy(pkt->reportBuffer + 1, g_ThqaBlob, 256u);
                info = 257u;
                st = STATUS_SUCCESS;
            }
        } else {
            st = STATUS_INVALID_DEVICE_REQUEST;
        }
        break;
    }

    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        st = STATUS_SUCCESS;
        info = 0;
        break;

    default:
        st = STATUS_NOT_SUPPORTED;
        info = 0;
        break;
    }

    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS TouchPnP(PDEVICE_OBJECT DevObj, PIRP Irp) {
    PTOUCH_DEV_EXT E = GetMiniExt(DevObj);
    PDEVICE_OBJECT nextDev = GetNextDev(DevObj);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    UCHAR minor = sp->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        KEVENT ev;
        KeInitializeEvent(&ev, NotificationEvent, FALSE);
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, SyncCompletion, &ev);
        NTSTATUS st = IofCallDriver(nextDev, Irp);
        if (st == STATUS_PENDING) {
            KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
            st = Irp->IoStatus.Status;
        }
        if (NT_SUCCESS(st)) {
            st = TouchStartHw(E);
        }
        Irp->IoStatus.Status = st;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }

    if (minor == IRP_MN_STOP_DEVICE ||
        minor == IRP_MN_REMOVE_DEVICE ||
        minor == IRP_MN_SURPRISE_REMOVAL) {
        TouchStopHw(E);
    }

    IoCopyCurrentIrpStackLocationToNext(Irp);
    return IofCallDriver(nextDev, Irp);
}

static NTSTATUS TouchPower(PDEVICE_OBJECT DevObj, PIRP Irp) {
    PoStartNextPowerIrp(Irp);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    return PoCallDriver(GetNextDev(DevObj), Irp);
}

static NTSTATUS TouchSystemControl(PDEVICE_OBJECT DevObj, PIRP Irp) {
    IoCopyCurrentIrpStackLocationToNext(Irp);
    return IofCallDriver(GetNextDev(DevObj), Irp);
}

static VOID TouchUnload(PDRIVER_OBJECT DrvObj) {
    (VOID)DrvObj;
    TLOG("Unload\n");
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    HID_MINIDRIVER_REGISTRATION reg;

    DriverObject->DriverExtension->AddDevice                  = TouchAddDevice;
    DriverObject->DriverUnload                                = TouchUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE]                = TouchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]                 = TouchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = TouchInternalIoctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                   = TouchPnP;
    DriverObject->MajorFunction[IRP_MJ_POWER]                 = TouchPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL]        = TouchSystemControl;

    memset(&reg, 0, sizeof(reg));
    reg.Revision            = HID_REVISION;
    reg.DriverObject        = DriverObject;
    reg.RegistryPath        = RegistryPath;
    reg.DeviceExtensionSize = sizeof(TOUCH_DEV_EXT);
    reg.DevicesArePolled    = FALSE;

    NTSTATUS st = HidRegisterMinidriver(&reg);
    TLOG("DriverEntry HidRegisterMinidriver -> 0x%08X\n", (ULONG)st);
    return st;
}
