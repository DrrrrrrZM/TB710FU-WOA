/*
 * tb710pogo.sys - TB710FU Pogo keyboard, root-enumerated KMDF + VHF driver.
 *
 * The device is UART only (QUP1 SE7, 0x00A9C000, 921600 8N1).  There is no
 * USB path, no ACPI node dependency, and no HID minidriver registration in
 * this build.  Windows enumerates the root device ("ROOT\TB710POGO"), vhf.sys
 * is its lower filter, and this driver creates the virtual HID collections.
 *
 * Power in this first root+VHF revision is still supplied by the T5 U-Boot
 * boot_a image (PM8550B LDO1B/LDO8B).  This driver deliberately never touches
 * RPMh/SPMI: the TCS/PPID/firewall questions remain target-validation items.
 */
#include <ntifs.h>
#include <wdf.h>
#include <vhf.h>
#include "pogo_hw.h"
#include "pogo_proto.h"
#include "pogo_keys.h"
#include "pogo_scan.h"
#include "pogo_touch.h"
#include "pogo_button.h"
#include "pogo_log.h"
#include "pogo_ptp_hqa.h"

/*
 * v1.0.0.18 on top of v1.0.0.17: keep strict FIFO, physical descriptor
 * geometry, feature reports, pacer and debounce; suppress ONLY the count0
 * followup removal after a full lift. A counted Tip0 release raw is then the
 * final report; non-empty active-only removals after a partial lift remain.
 */
/*
 * v1.0.0.16 restores the v1.0.0.14 canonical counted-Tip0 release followed
 * by its active-only next-tick removal.  The FIFO is now strictly in-order:
 * only the head is dispatched; Critical is an anti-eviction class and never
 * authorizes a later report to bypass an older raw sample.  Fresh movement
 * is not coalesced away; 125Hz pacer, FIFO cap and button debounce stay.
 */
#include "pogo_diag.h"

#define POGO_VID                  0x17EFu
#define POGO_PID                  0x61BAu
#define POGO_VERSION              0x0010u

#define POGO_MAX_REPORT_LEN       32u
#define POGO_REPORT_QUEUE_CAP     128u
#define POGO_TXQ_ITEMS            8u
#define POGO_TOUCH_REPORT_LEN     29u

#define POGO_REPORT_ID_TOUCH      3u
#define POGO_REPORT_ID_INPUT_MODE 4u
#define POGO_REPORT_ID_DEVICE_CAPS 5u
#define POGO_REPORT_ID_FUNCTION_SW 6u
#define POGO_REPORT_ID_PTPHQA      7u

#define POGO_PTP_INPUT_MODE      3u
#define POGO_PTP_BUTTON_TYPE_CLICKPAD 0u

#define POGO_POOL_TAG             'ogoT'

/* GUID_CONSOLE_DISPLAY_STATE {6FE69556-704A-47A0-8F24-C28D936FDA47} */
static const GUID g_ConsoleDisplayState = {
    0x6FE69556u, 0x704Au, 0x47A0u,
    { 0x8F, 0x24, 0xC2, 0x8D, 0x93, 0x6F, 0xDA, 0x47 }
};

/*
 * Report descriptor: Keyboard, Consumer Control, Windows Precision Touchpad
 * (Touch Pad + Device Configuration TLCs).  v1.0.0.17 changes ONLY physical
 * geometry entries: each of the four finger blocks declares cm units with
 * Unit Exponent -2 (0.1 mm), physical minimum 0 and physical maxima X=870
 * (87.0 mm) / Y=490 (49.0 mm); logical maxima remain 3211 / 1879.  Scan Time
 * adds physical minimum 0 and physical maximum 65535 while keeping its
 * logical range/unit.  Report layout, Feature reports and all runtime logic
 * are byte-for-byte the v1.0.0.16 strict-FIFO implementation.
 *
 * PTP input report ID 3 (29 bytes):
 *   [ID][4 * {flags,tip|confidence,ID8,X16,Y16}][scanTime16][count8][buttons8]
 * PTP feature reports: ID4 Input Mode, ID5 Device Caps, ID6 Function Switch,
 *                      ID7 PTPHQA certification status (256-byte blob).
 */
static const UCHAR g_HidReportDesc[] = {
    /* Keyboard: Usage Page 0x01, Usage 0x06 (Application). */
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
    0x85, POGO_REPORT_ID_KEYBOARD,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x01,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x75, 0x01, 0x95, 0x05, 0x91, 0x02,
    0x75, 0x03, 0x95, 0x01, 0x91, 0x01,
    0x05, 0x07, 0x19, 0x00, 0x2A, 0xFF, 0x00,
    0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x06, 0x81, 0x00,
    0xC0,

    /* Consumer control: Usage Page 0x0C, Usage 0x01. */
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01,
    0x85, POGO_REPORT_ID_CONSUMER,
    0x15, 0x00, 0x26, 0xFF, 0x03,
    0x19, 0x00, 0x2A, 0xFF, 0x03,
    0x75, 0x10, 0x95, 0x02, 0x81, 0x00,
    0xC0,

    /* Touch Pad: Digitizers 0x0D / Usage 0x05, Precision Touchpad. */
    0x05, 0x0D, 0x09, 0x05, 0xA1, 0x01,
    0x85, POGO_REPORT_ID_TOUCH,
    /* Finger 0 */
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02,
    0x09, 0x47, 0x09, 0x42, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0x09, 0x51, 0x15, 0x00, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0x05, 0x01,
    /* v1.0.0.17 physical geometry: cm, exponent -2 (0.1mm), X 87.0mm Y49.0mm. */
    0x55, 0x0E, 0x65, 0x11, 0x35, 0x00,
    0x09, 0x30, 0x15, 0x00, 0x26, 0x8B, 0x0C, 0x46, 0x66, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x31, 0x26, 0x57, 0x07, 0x46, 0xEA, 0x01, 0x81, 0x02,
    0xC0,
    /* Finger 1 */
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02,
    0x09, 0x47, 0x09, 0x42, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0x09, 0x51, 0x15, 0x00, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0x05, 0x01,
    0x55, 0x0E, 0x65, 0x11, 0x35, 0x00,
    0x09, 0x30, 0x15, 0x00, 0x26, 0x8B, 0x0C, 0x46, 0x66, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x31, 0x26, 0x57, 0x07, 0x46, 0xEA, 0x01, 0x81, 0x02,
    0xC0,
    /* Finger 2 */
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02,
    0x09, 0x47, 0x09, 0x42, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0x09, 0x51, 0x15, 0x00, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0x05, 0x01,
    0x55, 0x0E, 0x65, 0x11, 0x35, 0x00,
    0x09, 0x30, 0x15, 0x00, 0x26, 0x8B, 0x0C, 0x46, 0x66, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x31, 0x26, 0x57, 0x07, 0x46, 0xEA, 0x01, 0x81, 0x02,
    0xC0,
    /* Finger 3 */
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02,
    0x09, 0x47, 0x09, 0x42, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0x09, 0x51, 0x15, 0x00, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0x05, 0x01,
    0x55, 0x0E, 0x65, 0x11, 0x35, 0x00,
    0x09, 0x30, 0x15, 0x00, 0x26, 0x8B, 0x0C, 0x46, 0x66, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x31, 0x26, 0x57, 0x07, 0x46, 0xEA, 0x01, 0x81, 0x02,
    0xC0,

    /* Scan Time: 16-bit, unit 100 us (unit exponent -4, seconds). */
    0x05, 0x0D, 0x55, 0x0C, 0x66, 0x01, 0x10,
    0x09, 0x56, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00,
    0x35, 0x00, 0x47, 0xFF, 0xFF, 0x00, 0x00,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x55, 0x00, 0x65, 0x00,

    /* Contact Count 0..4. */
    0x09, 0x54, 0x15, 0x00, 0x25, 0x04,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x02,

    /* Button 1 (left) and Button 2 (right) + six pad bits. */
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,

    /* Device Capabilities feature: Contact Count Maximum, Pad Type. */
    0x05, 0x0D, 0x85, POGO_REPORT_ID_DEVICE_CAPS,
    0x09, 0x55, 0x09, 0x59, 0x15, 0x00, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x95, 0x02, 0xB1, 0x02,

    /* PTPHQA certification status feature (vendor page 0xFF00 / usage 0xC5). */
    0x06, 0x00, 0xFF, 0x85, POGO_REPORT_ID_PTPHQA,
    0x09, 0xC5, 0x15, 0x00, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x96, 0x00, 0x01, 0xB1, 0x02,
    0xC0,

    /* Device Configuration TLC: Windows sets Input Mode 3 (PTP). */
    0x05, 0x0D, 0x09, 0x0E, 0xA1, 0x01,
    0x85, POGO_REPORT_ID_INPUT_MODE, 0x09, 0x22, 0xA1, 0x02,
    0x09, 0x52, 0x15, 0x00, 0x25, 0x04,
    0x75, 0x08, 0x95, 0x01, 0xB1, 0x02,
    0xC0,
    0x85, POGO_REPORT_ID_FUNCTION_SW,
    0x09, 0x57, 0x09, 0x58, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x02, 0xB1, 0x02,
    0x75, 0x06, 0x95, 0x01, 0xB1, 0x03,
    0xC0,
};

typedef struct _POGO_TOUCH_SLOT {
    UCHAR  Tip;
    USHORT X;
    USHORT Y;
} POGO_TOUCH_SLOT;

/* v1.0.0.10: paced PTP report FIFO and 125 Hz output scheduler. */
#define POGO_PTP_FIFO_CAP       256u
#define POGO_PTP_KIND_RAW       1u
#define POGO_PTP_KIND_REMOVAL   2u
#define POGO_PTP_KIND_REPEAT    3u
#define POGO_PTP_MOVEMENT_MAX_AGE_US  16000ULL

typedef struct _POGO_PTP_SCHED_ITEM {
    UCHAR     Report[POGO_TOUCH_REPORT_LEN]; /* complete except ScanTime stamped at dispatch */
    UCHAR     Kind;          /* POGO_PTP_KIND_* */
    UCHAR     Critical;      /* release/removal/press/button edge: never drop */
    UCHAR     TipCount;      /* number of Tip=1 blocks (active contacts in snapshot) */
    UCHAR     RetainedTip0;  /* v1.0.0.13 removal: Tip0 blocks kept present beyond count */
    UCHAR     PresentBlocks; /* active + retained released blocks (before unused tail) */
    UCHAR     RawStored;     /* bytes valid in RawInput */
    ULONG     LinkId;        /* release raw + its removal share a nonzero id */
    ULONG     FrameSeq;      /* original decoded frame number for raw reports */
    ULONG     InputLen;      /* original decrypted payload length for raw */
    UCHAR     RawInput[POGO_DIAG_INPUT_BYTES];
    ULONGLONG QpcRecv;       /* raw arrival QPC, or removal/repeat creation QPC */
    ULONGLONG RawArrivalQpc; /* raw arrival; removal inherits source release */
    ULONG     BatchId, BatchSize, BatchIdx;
    LONG      InputMode, FunctionSwitch;
    ULONG     EdgeFlags;     /* release_frame / followup / repeat_snapshot */
    ULONGLONG EnqueuedQpc;
} POGO_PTP_SCHED_ITEM;

typedef struct _POGO_PTP_SCHEDULER {
    KSPIN_LOCK Lock;
    POGO_PTP_SCHED_ITEM Items[POGO_PTP_FIFO_CAP];
    ULONG     Head, Tail, Count;
    BOOLEAN   InFlightValid;
    POGO_PTP_SCHED_ITEM InFlight;
    ULONG     InFlightSlot, InFlightSeq;
    ULONG     InFlightDepth, InFlightTick, InFlightStream;
    BOOLEAN   InFlightFirst;
    BOOLEAN   Running;       /* state between paced ticks (not effective until first success) */
    ULONG     NextStreamId;
    ULONG     NextTickIndex;
    ULONGLONG NextDueQpc;
    ULONGLONG NextScanUw;
    UCHAR     LastReport[POGO_TOUCH_REPORT_LEN];
    UCHAR     LastTipCount;
    UCHAR     LastRetainedTip0;
    UCHAR     LastPresentBlocks;
    UCHAR     LastRawButtons;
    BOOLEAN   LastReportValid;
    volatile LONG LinkCounter;
    ULONG     EnqueuedRaw, EnqueuedRemoval, EnqueuedRepeat;
    ULONG     DroppedMovement, DroppedCritical, ExpiredMovement, CoalescedMovement, MaxDepth;
    ULONG     SubmittedTotal;
} POGO_PTP_SCHEDULER;

#define POGO_TOUCH_BATCH_MAX          8u
#define POGO_TOUCH_BATCH_PAYLOAD_MAX  64u
#define POGO_TOUCH_BATCH_QUIET_MS     1u

typedef struct _POGO_TOUCH_BATCH_ITEM {
    UCHAR    Payload[POGO_TOUCH_BATCH_PAYLOAD_MAX];
    ULONG    Len;       /* original decoded payload length */
    ULONG    FrameNo;   /* original PogoOnFrame frame sequence */
    ULONGLONG QpcRecv;  /* original QPC arrival tick (before descramble/work) */
} POGO_TOUCH_BATCH_ITEM;

typedef struct _POGO_DEV_EXT {
    WDFDEVICE      Device;
    PDEVICE_OBJECT DeviceObject;
    VHFHANDLE      Vhf;

    POGO_HW           Hw;
    POGO_FRAME_PARSER Parser;

    BOOLEAN D0Active;
    volatile LONG Connected;
    volatile LONG DisplayOn;
    volatile LONG PlugPresent;
    volatile LONG CapsLock;
    volatile LONG KeysDisabled;
    volatile LONG PtpInputMode;
    volatile LONG PtpFunctionSwitch;
    volatile LONG PtpFeatureGets;
    volatile LONG PtpFeatureSets;
    volatile LONG PtpLogPending;
    /* F-row lock/state owned by the polling worker (PogoOnFrame). */
    POGO_KEY_STATE Keys;
    /* Synthetic volume-key repeat state (Windows consumer controls don't typematic). */
    POGO_REPEAT_STATE Repeat;
    /* v1.0.0.5: shared 64-bit strictly increasing Scan Time allocator. */
    KSPIN_LOCK PtpScanLock;
    POGO_SCAN_COUNTER PtpScan;
    /* v1.0.0.7: active Contact IDs emitted by the previous PTP report. */
    KSPIN_LOCK TouchStateLock;
    POGO_TOUCH_ACTIVE TouchActive;
    ULONG TouchStateGen;
    /* v1.0.0.14: only raw payload[2]&3 feeds this pure Button1/2 debounce. */
    KSPIN_LOCK ButtonDebounceLock;
    POGO_BUTTON_DEBOUNCE ButtonDebounce;
    /* v1.0.0.8: glue frames delivered in one UART burst into a sample batch. */
    POGO_BATCH_CLOCK TouchBatchClock;
    ULONG TouchBatchNextId;
    ULONG TouchBatchCount;
    ULONGLONG TouchBatchQuietTicks;
    POGO_TOUCH_BATCH_ITEM TouchBatch[POGO_TOUCH_BATCH_MAX];
    POGO_PTP_SCHEDULER PtpSched;
    /* v1.0.0.11: true high-resolution 0.25ms worker tick (EX_TIMER). */
    PEX_TIMER PollTimer;
    KEVENT    PollTimerEvent;
    BOOLEAN   TimerResSet;
    ULONGLONG PollTimerWakeQpc;
    ULONGLONG VhfReadyQpc;
    /* v1.0.0.12: dedicated high-resolution 8ms PTP tick driven directly by
     * its timer callback, independent of worker poll/wait/event phase. */
    PEX_TIMER PtpTickTimer;
    ULONGLONG PtpTickNextDueQpc;
    volatile LONG PtpTickSerial;
    volatile LONG StopThread;
    KEVENT   ThreadStopped;
    HANDLE   ThreadHandle;
    PVOID    PowerSettingHandle;

    /* Report queue protected by ReportLock.  VhfReady is set by VHF's ready callback. */
    KSPIN_LOCK ReportLock;
    UCHAR      ReportQueue[POGO_REPORT_QUEUE_CAP][POGO_MAX_REPORT_LEN];
    UCHAR      ReportLen[POGO_REPORT_QUEUE_CAP];
    ULONG      ReportTraceSlot[POGO_REPORT_QUEUE_CAP];
    ULONG      ReportTraceSeq[POGO_REPORT_QUEUE_CAP];
    ULONG      ReportHead, ReportTail, ReportCount;
    BOOLEAN    VhfStarted;
    BOOLEAN    VhfReady;
    volatile LONG DroppedReports;
    volatile LONG ReportsSubmitted;
    volatile LONG ReportSubmitFailures;

    /* TX queue: scrambled + PPP-encoded frames ready for the wire. */
    KSPIN_LOCK TxLock;
    UCHAR      TxQueue[POGO_TXQ_ITEMS][POGO_FRAME_MAX];
    USHORT     TxQueueLen[POGO_TXQ_ITEMS];
    BOOLEAN    TxQueueRaw[POGO_TXQ_ITEMS];
    ULONG      TxHead, TxTail, TxCount;

    /* Touch slot state shares ReportLock so power callbacks cannot race it. */
    POGO_TOUCH_SLOT Slots[POGO_TOUCH_FINGER_MAX];
    volatile LONG SeedCounter;

    volatile LONG FramesReceived;
    volatile LONG BytesReceived;
    volatile LONG KeyboardFrames;
    volatile LONG ConsumerFrames;
    volatile LONG TouchFrames;
    volatile LONG InitCount;
    volatile LONG DetachCount;
    POGO_DIAG_STATE Diag;
} POGO_DEV_EXT, *PPOGO_DEV_EXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(POGO_DEV_EXT, PogoGetContext)

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD PogoEvtDeviceAdd;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP PogoEvtDriverCleanup;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP PogoEvtDeviceCleanup;
static EVT_WDF_DEVICE_D0_ENTRY PogoEvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT PogoEvtD0Exit;
static EVT_VHF_READY_FOR_NEXT_READ_REPORT PogoEvtVhfReady;
static EVT_VHF_ASYNC_OPERATION PogoEvtVhfWriteReport;
static EVT_VHF_ASYNC_OPERATION PogoEvtVhfGetFeature;
static EVT_VHF_ASYNC_OPERATION PogoEvtVhfSetFeature;
static VOID PogoPollTimerCallback(PEX_TIMER Timer, PVOID Context);
static VOID PogoPtpTickCallback(PEX_TIMER Timer, PVOID Context);

/* v1.0.0.10 paced PTP bridge (worker-thread producer and 125Hz dispatcher). */
static BOOLEAN PogoPtpSchedEnqueue(PPOGO_DEV_EXT E,
                                   const POGO_PTP_SCHED_ITEM *Item);
static VOID PogoPtpSchedulerReset(PPOGO_DEV_EXT E, BOOLEAN ClearStats);

/* ------------------------------------------------------------------------- */
/* Small helpers                                                              */
/* ------------------------------------------------------------------------- */

static VOID PogoDelay100ns(LONGLONG Relative100ns)
{
    LARGE_INTEGER interval;
    interval.QuadPart = -Relative100ns;
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

static VOID PogoSleepMs(PPOGO_DEV_EXT E, ULONG Milliseconds)
{
    while (Milliseconds > 0) {
        ULONG chunk = Milliseconds > 10 ? 10 : Milliseconds;
        if (InterlockedCompareExchange(&E->StopThread, 0, 0) != 0) {
            break;
        }
        PogoDelay100ns((LONGLONG)chunk * 10000LL);
        Milliseconds -= chunk;
    }
}

static VOID PogoDelayUs(ULONG Microseconds)
{
    PogoDelay100ns((LONGLONG)Microseconds * 10LL);
}

/*
 * v1.0.0.11: EX_TIMER_HIGH_RESOLUTION one-shot used by the worker as a
 * sub-millisecond wait source.  Plain KeDelayExecutionThread(250us) is
 * rounded up to the default ~15.6ms system tick and throttled the paced
 * touch output to ~63Hz in v1.0.0.10.
 */
static VOID PogoPollTimerCallback(PEX_TIMER Timer, PVOID Context)
{
    PPOGO_DEV_EXT E = (PPOGO_DEV_EXT)Context;
    UNREFERENCED_PARAMETER(Timer);
    if (E == NULL) {
        return;
    }
    E->PollTimerWakeQpc = PogoDiagQpc();
    InterlockedIncrement(&E->Diag.PollTimerWakes);
    KeSetEvent(&E->PollTimerEvent, IO_NO_INCREMENT, FALSE);
}

static VOID PogoWorkerWaitUs(PPOGO_DEV_EXT E, ULONG Microseconds)
{
    if (E->PollTimer != NULL) {
        EXT_SET_PARAMETERS params;
        params.Version = 0u;
        params.Reserved = 0u;
        params.NoWakeTolerance = 0LL;
        KeClearEvent(&E->PollTimerEvent);
        if (ExSetTimer(E->PollTimer, -10LL * (LONGLONG)Microseconds, 0LL,
                       &params)) {
            (VOID)KeWaitForSingleObject(&E->PollTimerEvent, Executive,
                                        KernelMode, FALSE, NULL);
            return;
        }
    }
    PogoDelayUs(Microseconds);
}

/* ------------------------------------------------------------------------- */
/* VHF report queue                                                           */
/* ------------------------------------------------------------------------- */

static VOID PogoVhfTrySubmit(PPOGO_DEV_EXT E)
{
    UCHAR report[POGO_MAX_REPORT_LEN];
    ULONG len = 0;
    ULONG traceSlot = 0, traceSeq = 0, depthBefore = 0;
    BOOLEAN requeued = FALSE;
    KIRQL oldIrql;
    VHFHANDLE vhf;
    HID_XFER_PACKET packet;
    NTSTATUS st;

    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
    if (!E->VhfStarted || !E->VhfReady || E->Vhf == NULL || E->ReportCount == 0) {
        KeReleaseSpinLock(&E->ReportLock, oldIrql);
        return;
    }

    len = E->ReportLen[E->ReportHead];
    memcpy(report, E->ReportQueue[E->ReportHead], len);
    traceSlot = E->ReportTraceSlot[E->ReportHead];
    traceSeq = E->ReportTraceSeq[E->ReportHead];
    depthBefore = E->ReportCount;
    E->ReportHead = (E->ReportHead + 1u) % POGO_REPORT_QUEUE_CAP;
    E->ReportCount--;
    E->VhfReady = FALSE;
    vhf = E->Vhf;
    KeReleaseSpinLock(&E->ReportLock, oldIrql);

    RtlZeroMemory(&packet, sizeof(packet));
    packet.reportBuffer = report;
    packet.reportBufferLen = len;
    packet.reportId = report[0];
    {
        ULONGLONG qpcBeforeCall = PogoDiagQpc();
        ULONGLONG qpcAfterCall;
        st = VhfReadReportSubmit(vhf, &packet);
        qpcAfterCall = PogoDiagQpc();
        if (traceSeq != 0) {
            PogoDiagNoteAttempt(&E->Diag, traceSlot, traceSeq, st,
                                qpcBeforeCall, qpcAfterCall, depthBefore);
        }
    }
    if (NT_SUCCESS(st)) {
        InterlockedIncrement(&E->ReportsSubmitted);
        return;
    }

    /*
     * Requeue at the head so the next ready callback / next produced report
     * retries it.  Do not spin here: a permanently dead VHF must not burn a
     * CPU, and cleanup calls VhfDelete(TRUE) after setting VhfStarted FALSE.
     */
    InterlockedIncrement(&E->ReportSubmitFailures);
    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
    if (E->VhfStarted) {
        if (E->ReportCount < POGO_REPORT_QUEUE_CAP) {
            E->ReportHead = (E->ReportHead + POGO_REPORT_QUEUE_CAP - 1u) %
                            POGO_REPORT_QUEUE_CAP;
            memcpy(E->ReportQueue[E->ReportHead], report, len);
            E->ReportLen[E->ReportHead] = (UCHAR)len;
            E->ReportTraceSlot[E->ReportHead] = traceSlot;
            E->ReportTraceSeq[E->ReportHead] = traceSeq;
            E->ReportCount++;
            requeued = TRUE;
        } else {
            E->DroppedReports++;
        }
        E->VhfReady = TRUE;
    }
    KeReleaseSpinLock(&E->ReportLock, oldIrql);
    if (!requeued && traceSeq != 0) {
        (VOID)InterlockedIncrement(&E->Diag.QueueFullDrops);
        PogoDiagMarkReportOutcome(&E->Diag, traceSlot, traceSeq,
                                  POGO_DIAG_SUBMIT_QUEUE_DROPPED, 0,
                                  PogoDiagQpc());
        PogoDiagAddEvent(&E->Diag, POGO_DIAG_EDGE_QUEUE_FULL, traceSeq,
                         depthBefore, PogoDiagQpc());
    }
}

static VOID PogoPushReportCommon(PPOGO_DEV_EXT E, const UCHAR *Report,
                                 ULONG Len, ULONG TraceSlot, ULONG TraceSeq)
{
    KIRQL oldIrql;
    ULONG depthBefore = 0, depthAfter = 0;
    ULONG evictedSlot = 0, evictedSeq = 0;
    BOOLEAN overflow = FALSE;

    if (Report == NULL || Len == 0 || Len > POGO_MAX_REPORT_LEN) {
        return;
    }

    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
    depthBefore = E->ReportCount;
    if (E->ReportCount == POGO_REPORT_QUEUE_CAP) {
        evictedSlot = E->ReportTraceSlot[E->ReportHead];
        evictedSeq = E->ReportTraceSeq[E->ReportHead];
        E->ReportHead = (E->ReportHead + 1u) % POGO_REPORT_QUEUE_CAP;
        E->ReportCount--;
        E->DroppedReports++;
        overflow = TRUE;
    }
    memcpy(E->ReportQueue[E->ReportTail], Report, Len);
    E->ReportLen[E->ReportTail] = (UCHAR)Len;
    E->ReportTraceSlot[E->ReportTail] = TraceSlot;
    E->ReportTraceSeq[E->ReportTail] = TraceSeq;
    E->ReportTail = (E->ReportTail + 1u) % POGO_REPORT_QUEUE_CAP;
    E->ReportCount++;
    depthAfter = E->ReportCount;
    KeReleaseSpinLock(&E->ReportLock, oldIrql);

    if (overflow) {
        (VOID)InterlockedIncrement(&E->Diag.QueueFullDrops);
        if (evictedSeq != 0) {
            PogoDiagMarkReportOutcome(&E->Diag, evictedSlot, evictedSeq,
                                      POGO_DIAG_SUBMIT_QUEUE_DROPPED, 0,
                                      PogoDiagQpc());
        }
        PogoDiagAddEvent(&E->Diag, POGO_DIAG_EDGE_QUEUE_FULL, evictedSeq,
                         depthBefore, PogoDiagQpc());
    }
    if (TraceSeq != 0) {
        PogoDiagSetQueue(&E->Diag, TraceSlot, TraceSeq,
                         depthBefore, depthAfter);
    }
    PogoVhfTrySubmit(E);
}

static VOID PogoPushReport(PPOGO_DEV_EXT E, const UCHAR *Report, ULONG Len)
{
    PogoPushReportCommon(E, Report, Len, 0, 0);
}

static VOID PogoPushReportTraced(PPOGO_DEV_EXT E, const UCHAR *Report,
                                 ULONG Len, ULONG TraceSlot, ULONG TraceSeq)
{
    PogoPushReportCommon(E, Report, Len, TraceSlot, TraceSeq);
}

static VOID PogoPurgeReports(PPOGO_DEV_EXT E)
{
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
    ULONG purged = 0;
    while (E->ReportCount != 0) {
        ULONG traceSlot = E->ReportTraceSlot[E->ReportHead];
        ULONG traceSeq = E->ReportTraceSeq[E->ReportHead];
        if (traceSeq != 0) {
            PogoDiagMarkReportOutcome(&E->Diag, traceSlot, traceSeq,
                                      POGO_DIAG_SUBMIT_PURGED, 0,
                                      PogoDiagQpc());
            purged++;
        }
        E->ReportHead = (E->ReportHead + 1u) % POGO_REPORT_QUEUE_CAP;
        E->ReportCount--;
    }
    E->ReportTail = E->ReportHead;
    KeReleaseSpinLock(&E->ReportLock, oldIrql);
    if (purged != 0) {
        PogoDiagAddEvent(&E->Diag, POGO_DIAG_EDGE_PURGED, purged, 0,
                         PogoDiagQpc());
    }
}

static VOID PogoEvtVhfReady(PVOID VhfClientContext)
{
    PPOGO_DEV_EXT E = (PPOGO_DEV_EXT)VhfClientContext;
    KIRQL oldIrql;
    ULONGLONG readyQpc;
    BOOLEAN counted = FALSE;

    if (E == NULL) {
        return;
    }
    readyQpc = PogoDiagQpc();
    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
    if (E->VhfStarted) {
        E->VhfReady = TRUE;
        E->VhfReadyQpc = readyQpc;
        counted = TRUE;
    }
    KeReleaseSpinLock(&E->ReportLock, oldIrql);
    if (counted) {
        InterlockedIncrement(&E->Diag.VhfReadyCallbacks);
    }
    PogoVhfTrySubmit(E);
}

/* ------------------------------------------------------------------------- */
/* TX queue and keyboard commands                                             */
/* ------------------------------------------------------------------------- */

static VOID PogoTxPush(PPOGO_DEV_EXT E, const UCHAR *Frame, USHORT Len, BOOLEAN Raw)
{
    KIRQL irql;

    if (Len == 0 || Len > POGO_FRAME_MAX) {
        return;
    }
    irql = KeAcquireSpinLockRaiseToDpc(&E->TxLock);
    if (E->TxCount == POGO_TXQ_ITEMS) {
        E->TxHead = (E->TxHead + 1u) % POGO_TXQ_ITEMS;
        E->TxCount--;
    }
    memcpy(E->TxQueue[E->TxTail], Frame, Len);
    E->TxQueueLen[E->TxTail] = Len;
    E->TxQueueRaw[E->TxTail] = Raw;
    E->TxTail = (E->TxTail + 1u) % POGO_TXQ_ITEMS;
    E->TxCount++;
    KeReleaseSpinLock(&E->TxLock, irql);
}

static VOID PogoQueueCommand(PPOGO_DEV_EXT E, const UCHAR *Payload, ULONG Len)
{
    UCHAR scrambled[POGO_PPP_DATA_MAX_LEN];
    UCHAR frame[POGO_FRAME_MAX];
    USHORT frameLen = 0;
    LARGE_INTEGER now;
    LONG seedCounter;
    UCHAR seed;

    if (Payload == NULL || Len == 0 || Len > POGO_PPP_DATA_MAX_LEN) {
        return;
    }
    now = KeQueryPerformanceCounter(NULL);
    seedCounter = InterlockedIncrement(&E->SeedCounter);
    seed = (UCHAR)(((now.LowPart >> 3) ^ (ULONG)seedCounter) & 0x7Fu);
    PogoScram(scrambled, Payload, (USHORT)Len, seed);
    if (!NT_SUCCESS(PogoPppEncode(scrambled, Len, seed, frame, &frameLen))) {
        POGO_LOG("PPP encode failed\n");
        return;
    }
    PogoTxPush(E, frame, frameLen, FALSE);
}

static VOID PogoQueueRaw(PPOGO_DEV_EXT E, const UCHAR *Bytes, ULONG Len)
{
    UCHAR tmp[16];
    if (Bytes == NULL || Len == 0 || Len > sizeof(tmp)) {
        return;
    }
    memcpy(tmp, Bytes, Len);
    PogoTxPush(E, tmp, (USHORT)Len, TRUE);
}

static VOID PogoTxDrain(PPOGO_DEV_EXT E)
{
    UCHAR frame[POGO_FRAME_MAX];
    USHORT len;
    BOOLEAN raw;
    KIRQL irql;

    for (;;) {
        irql = KeAcquireSpinLockRaiseToDpc(&E->TxLock);
        if (E->TxCount == 0) {
            KeReleaseSpinLock(&E->TxLock, irql);
            break;
        }
        len = E->TxQueueLen[E->TxHead];
        memcpy(frame, E->TxQueue[E->TxHead], len);
        raw = E->TxQueueRaw[E->TxHead];
        E->TxHead = (E->TxHead + 1u) % POGO_TXQ_ITEMS;
        E->TxCount--;
        KeReleaseSpinLock(&E->TxLock, irql);

        if (!E->Hw.ProtocolReady) {
            continue;
        }

        /* core.c:327-344, 415-423: raise TX-en, settle, write, wait TX, lower. */
        PogoHwTxEnable(&E->Hw, TRUE);
        KeStallExecutionProcessor(450);
        if (!PogoHwWrite(&E->Hw, frame, len)) {
            POGO_LOG("UART write failed (%u bytes, raw=%u)\n", len, raw ? 1u : 0u);
        }
        {
            ULONG us = (ULONG)(((ULONGLONG)len * 10000000ULL) / POGO_UART_BAUD);
            KeStallExecutionProcessor(us + 500u);
        }
        PogoHwTxEnable(&E->Hw, FALSE);
    }
}

/* ------------------------------------------------------------------------- */
/* Device events -> HID reports                                               */
/* ------------------------------------------------------------------------- */

/*
 * Allocate the Scan Time for one generated PTP input report.  Windows PTP
 * expects Scan Time in 100 us units; a duplicated value in two sequential
 * non-hybrid reports is a protocol error (and is consistent with short taps
 * being lost when the MCU hands us multiple transitions inside one 100 us
 * QPC bucket).  The lock serializes worker-generated touch reports and
 * synthetic empty reports from power/exit paths.
 */
static ULONGLONG PogoNextPtpScanUw(PPOGO_DEV_EXT E)
{
    LARGE_INTEGER ticks, freq;
    KIRQL oldIrql;
    ULONGLONG scanUw;

    ticks = KeQueryPerformanceCounter(&freq);
    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->PtpScanLock);
    scanUw = PogoScanNext(&E->PtpScan, (ULONGLONG)ticks.QuadPart,
                          freq.QuadPart > 0 ? (ULONGLONG)freq.QuadPart :
                          E->Diag.QpcFreq);
    KeReleaseSpinLock(&E->PtpScanLock, oldIrql);
    return scanUw;
}

/* Reserve an explicit reconstructed sample time, still strictly monotonic. */
static ULONGLONG PogoReservePtpScanUw(PPOGO_DEV_EXT E, ULONGLONG CandidateUw)
{
    ULONGLONG scanUw;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->PtpScanLock);
    scanUw = PogoScanNextAt(&E->PtpScan, CandidateUw);
    KeReleaseSpinLock(&E->PtpScanLock, oldIrql);
    return scanUw;
}

static VOID PogoResetPtpScan(PPOGO_DEV_EXT E)
{
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->PtpScanLock);
    PogoScanReset(&E->PtpScan);
    KeReleaseSpinLock(&E->PtpScanLock, oldIrql);
}

static VOID PogoResetTouchLifecycle(PPOGO_DEV_EXT E)
{
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->TouchStateLock);
    PogoTouchActiveClear(&E->TouchActive);
    E->TouchStateGen++;
    KeReleaseSpinLock(&E->TouchStateLock, oldIrql);
}

static VOID PogoButtonPublish(PPOGO_DEV_EXT E,
                              const POGO_BUTTON_DEBOUNCE *State)
{
    InterlockedExchange(&E->Diag.ButtonRawEdges, (LONG)State->RawEdges);
    InterlockedExchange(&E->Diag.ButtonRawDownEdges, (LONG)State->RawDownEdges);
    InterlockedExchange(&E->Diag.ButtonRawUpEdges, (LONG)State->RawUpEdges);
    InterlockedExchange(&E->Diag.ButtonDebouncedEdges, (LONG)State->DebouncedEdges);
    InterlockedExchange(&E->Diag.ButtonDebouncedDownEdges,
                        (LONG)State->DebouncedDownEdges);
    InterlockedExchange(&E->Diag.ButtonDebouncedUpEdges,
                        (LONG)State->DebouncedUpEdges);
}

static VOID PogoButtonDebounceResetDriver(PPOGO_DEV_EXT E)
{
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ButtonDebounceLock);
    PogoButtonDebounceReset(&E->ButtonDebounce);
    PogoButtonPublish(E, &E->ButtonDebounce);
    KeReleaseSpinLock(&E->ButtonDebounceLock, oldIrql);
}

static UCHAR PogoButtonDebounceRawDriver(PPOGO_DEV_EXT E, UCHAR RawBits,
                                        ULONGLONG QpcRecv,
                                        BOOLEAN *Committed)
{
    UCHAR result;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ButtonDebounceLock);
    result = PogoButtonDebounceRaw(&E->ButtonDebounce, RawBits, QpcRecv,
                                   E->Diag.QpcFreq, Committed);
    PogoButtonPublish(E, &E->ButtonDebounce);
    KeReleaseSpinLock(&E->ButtonDebounceLock, oldIrql);
    return result;
}

static UCHAR PogoButtonDebounceTickDriver(PPOGO_DEV_EXT E, ULONGLONG NowQpc,
                                         BOOLEAN *Committed,
                                         BOOLEAN *Pending)
{
    UCHAR result = 0;
    if (Committed != NULL) {
        *Committed = FALSE;
    }
    if (Pending != NULL) {
        *Pending = FALSE;
    }
    {
        KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ButtonDebounceLock);
        BOOLEAN committed = PogoButtonDebounceTick(&E->ButtonDebounce, NowQpc,
                                                   E->Diag.QpcFreq, &result, Pending);
        PogoButtonPublish(E, &E->ButtonDebounce);
        KeReleaseSpinLock(&E->ButtonDebounceLock, oldIrql);
        if (Committed != NULL) {
            *Committed = committed;
        }
    }
    return result;
}

static VOID PogoSendEmptyReports(PPOGO_DEV_EXT E)
{
    UCHAR kb[POGO_KEYBOARD_REPORT_LEN];
    UCHAR tp[POGO_TOUCH_REPORT_LEN];
    POGO_DIAG_RECORD diag;
    ULONG diagSlot;
    ULONGLONG now;
    ULONGLONG emptyScan;
    KIRQL oldIrql;
    ULONG i;

    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
    for (i = 0; i < POGO_TOUCH_FINGER_MAX; i++) {
        E->Slots[i].Tip = 0;
    }
    KeReleaseSpinLock(&E->ReportLock, oldIrql);
    /* A synthetic empty PTP report ends the contact lifecycle; it must never
     * be followed by a contact-lifecycle follow-up. */
    PogoResetTouchLifecycle(E);
    /* Power/unplug/stop path: discard pending paced snapshots and stop the
     * repeat stream; this is not a contact follow-up. */
    PogoPtpSchedulerReset(E, FALSE);
    PogoButtonDebounceResetDriver(E);

    memset(kb, 0, sizeof(kb));
    kb[0] = POGO_REPORT_ID_KEYBOARD;
    PogoPushReport(E, kb, sizeof(kb));

    memset(tp, 0, sizeof(tp));
    tp[0] = POGO_REPORT_ID_TOUCH;
    emptyScan = PogoNextPtpScanUw(E);
    PogoScanWriteReport(tp, emptyScan);
    PogoTouchAssignUnusedContactIds(tp, 0); /* empty report still IDs 0,1,2,3 */
    RtlZeroMemory(&diag, sizeof(diag));
    now = PogoDiagQpc();
    diag.FrameSeq = 0; /* synthetic report, not from a received 0x13 frame */
    diag.QpcRecv = now;
    diag.QpcBuild = now;
    diag.InputLen = 0;
    diag.InputStored = 0;
    diag.ScanUw = emptyScan;
    diag.InputMode = (LONG)InterlockedCompareExchange(&E->PtpInputMode, 0, 0);
    diag.FunctionSwitch = (LONG)InterlockedCompareExchange(&E->PtpFunctionSwitch, 0, 0);
    diag.ReportValid = 1;
    RtlCopyMemory(diag.Report, tp, sizeof(tp));
    diagSlot = PogoDiagAddFrame(&E->Diag, &diag);
    PogoPushReportTraced(E, tp, sizeof(tp), diagSlot, diag.Seq);
}

static VOID PogoTouchEvent(PPOGO_DEV_EXT E, const UCHAR *Payload, ULONG Len,
                           ULONG FrameNo, ULONGLONG QpcRecv,
                           ULONGLONG PlannedScanUw, ULONG BatchId,
                           ULONG BatchSize, ULONG BatchIdx)
{
    UCHAR report[POGO_TOUCH_REPORT_LEN];
    POGO_DIAG_RECORD diag;
    POGO_PTP_SCHED_ITEM item, removal;
    POGO_TOUCH_ACTIVE prevActive, newActive;
    POGO_PTP_SCHEDULER *S = &E->PtpSched;
    ULONG fingers;
    UCHAR buttons, debouncedButtons;
    LONG touchNo;
    LONG ptpMode;
    ULONG touchSnapGen;
    ULONG w, linkId = 0;
    BOOLEAN explicitRelease, implicitRelease, isRelease;
    BOOLEAN newContact = FALSE, rawButtonCommitted = FALSE, critical;
    KIRQL oldIrql;

    UNREFERENCED_PARAMETER(PlannedScanUw); /* ScanTime is now assigned at paced dispatch */
    if (Payload == NULL) {
        return;
    }
    RtlZeroMemory(&diag, sizeof(diag));
    diag.FrameSeq = FrameNo;
    diag.QpcRecv = QpcRecv;
    diag.RawArrivalQpc = QpcRecv;
    diag.BatchId = BatchId;
    diag.BatchSize = BatchSize;
    diag.BatchIdx = BatchIdx;
    diag.InputLen = Len;
    diag.InputStored = (UCHAR)(Len < POGO_DIAG_INPUT_BYTES ?
                               Len : POGO_DIAG_INPUT_BYTES);
    if (diag.InputStored != 0) {
        RtlCopyMemory(diag.Input, Payload, diag.InputStored);
    }
    diag.InputMode = (LONG)InterlockedCompareExchange(&E->PtpInputMode, 0, 0);
    diag.FunctionSwitch =
        (LONG)InterlockedCompareExchange(&E->PtpFunctionSwitch, 0, 0);

    /* Linux touchpad.c:21-22: finger_num = (buf[0] - 1) / 5. */
    if (Len < 3 || Payload[1] == 0) {
        diag.Reject = POGO_DIAG_REJECT_SHORT_HDR;
        (VOID)PogoDiagAddFrame(&E->Diag, &diag);
        return;
    }
    fingers = (ULONG)(Payload[1] - 1u) / 5u;
    if (fingers > POGO_TOUCH_FINGER_MAX) {
        diag.Reject = POGO_DIAG_REJECT_FINGERS_HIGH;
        (VOID)PogoDiagAddFrame(&E->Diag, &diag);
        return;
    }
    if (Len < 3u + 5u * fingers) {
        diag.Reject = POGO_DIAG_REJECT_LEN_SHORT;
        (VOID)PogoDiagAddFrame(&E->Diag, &diag);
        return;
    }
    buttons = (UCHAR)(Payload[2] & 0x3u); /* touchpad.c:31-32 */
    /* v1.0.0.14: only raw payload[2]&3 feeds Button1/Button2 debounce.
     * The 30ms stable candidate commits on raw sample or timer tick; only
     * that committed state may enter report[28]/PTP button edges. */
    debouncedButtons = PogoButtonDebounceRawDriver(E, buttons, QpcRecv,
                                                   &rawButtonCommitted);

    /*
     * v1.0.0.10 restores the v1.0.0.8 canonical contact report as the FIFO
     * producer: one block per RAWPT entry in raw order, Contact Count includes
     * Tip=0 release entries, which retain raw Contact ID and final X/Y.
     * ScanTime bytes remain zero here and are stamped at the actual 125Hz
     * dispatch tick by the direct high-resolution timer service.
     */
    memset(report, 0, sizeof(report));
    PogoTouchBuildReport(Payload, fingers, report);
    report[28] = (UCHAR)(debouncedButtons & 0x3u);

    /*
     * A frame is a release when any RAWPT entry has down=0 or when a
     * previously active Contact ID is absent from this report's active set.
     */
    explicitRelease = PogoTouchRawHasRelease(Payload, fingers);
    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->TouchStateLock);
    prevActive = E->TouchActive;
    touchSnapGen = E->TouchStateGen;
    KeReleaseSpinLock(&E->TouchStateLock, oldIrql);
    PogoTouchActiveFromReport(report, &newActive);
    implicitRelease = PogoTouchActiveLost(&prevActive, &newActive);
    isRelease = (explicitRelease || implicitRelease) ? TRUE : FALSE;
    for (w = 0; w < POGO_TOUCH_ACTIVE_WORDS; w++) {
        if ((newActive.Bits[w] & ~prevActive.Bits[w]) != 0) {
            newContact = TRUE;
        }
    }
    /*
     * A raw report is critical (never dropped on FIFO overflow) if it starts
     * a new active contact, carries any release/Tip0 block, or represents a
     * physical button press/release edge.  Ordinary movement snapshots in
     * the middle of a held touch are the only discardable items.
     */
    critical = (isRelease || newContact || rawButtonCommitted) ? TRUE : FALSE;
    if (isRelease) {
        linkId = (ULONG)InterlockedIncrement(&S->LinkCounter);
    }

    RtlZeroMemory(&item, sizeof(item));
    RtlCopyMemory(item.Report, report, sizeof(report));
    item.Kind = POGO_PTP_KIND_RAW;
    item.Critical = critical ? 1u : 0u;
    item.TipCount = (UCHAR)PogoTouchTipCount(report);
    item.RetainedTip0 = 0; /* canonical raw keeps Tip0 within Contact Count */
    item.PresentBlocks = (UCHAR)fingers;
    item.LinkId = linkId;
    item.FrameSeq = FrameNo;
    item.InputLen = Len;
    item.RawStored = diag.InputStored;
    if (diag.InputStored != 0) {
        RtlCopyMemory(item.RawInput, diag.Input, diag.InputStored);
    }
    item.QpcRecv = QpcRecv;
    item.RawArrivalQpc = QpcRecv;
    item.BatchId = BatchId;
    item.BatchSize = BatchSize;
    item.BatchIdx = BatchIdx;
    item.InputMode = diag.InputMode;
    item.FunctionSwitch = diag.FunctionSwitch;
    item.EdgeFlags = isRelease ? POGO_DIAG_EDGE_RELEASE_FRAME : 0u;
    item.EnqueuedQpc = PogoDiagQpc();
    (VOID)PogoPtpSchedEnqueue(E, &item);

    touchNo = InterlockedIncrement(&E->TouchFrames);
    ptpMode = InterlockedCompareExchange(&E->PtpInputMode, 0, 0);
    if (touchNo <= 8 || (touchNo % 500) == 0) {
        POGO_LOG("PTP raw queued #%u fingers=%u buttons=0x%X tip=%u release=%u mode=%u\n",
                 (ULONG)touchNo, fingers, buttons, (ULONG)item.TipCount,
                 isRelease ? 1u : 0u, (ULONG)ptpMode);
    }

    if (isRelease) {
        RtlZeroMemory(&removal, sizeof(removal));
        PogoTouchBuildFollowupReport(report, 0ULL, removal.Report);
        removal.Kind = POGO_PTP_KIND_REMOVAL;
        removal.Critical = 1u;
        removal.TipCount = (UCHAR)PogoTouchTipCount(removal.Report);
        /*
         * v1.0.0.18 single-variable experiment on top of v1.0.0.17:
         * suppress ONLY the all-up/empty followup removal (TipCount==0).
         * The counted Tip0 release raw is then the final report; strict FIFO
         * stops naturally at empty_idle because LastTipCount==0/buttons==0.
         * Non-empty active-only removals for a partial lift are unchanged.
         */
        if (removal.TipCount != 0) {
            /* v1.0.0.14: removal contains active blocks only (no retained Tip0). */
            removal.RetainedTip0 = 0;
            removal.PresentBlocks = removal.TipCount;
            removal.LinkId = linkId;
            removal.FrameSeq = 0;
            removal.InputLen = 0;
            removal.RawStored = 0;
            removal.QpcRecv = PogoDiagQpc();
            removal.RawArrivalQpc = QpcRecv; /* source release raw arrival */
            removal.BatchId = BatchId;
            removal.BatchSize = BatchSize;
            removal.BatchIdx = BatchIdx;
            removal.InputMode = diag.InputMode;
            removal.FunctionSwitch = diag.FunctionSwitch;
            removal.EdgeFlags = POGO_DIAG_EDGE_FOLLOWUP;
            removal.EnqueuedQpc = removal.QpcRecv;
            (VOID)PogoPtpSchedEnqueue(E, &removal);
        }
    }

    /* Remaining active contacts (same set as the immediate removal report). */
    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->TouchStateLock);
    if (E->TouchStateGen == touchSnapGen) {
        E->TouchActive = newActive;
    }
    KeReleaseSpinLock(&E->TouchStateLock, oldIrql);
}

static VOID PogoRepeatTick(PPOGO_DEV_EXT E)
{
    UCHAR action, rc[POGO_CONSUMER_REPORT_LEN];

    if (E->Repeat.Phase == POGO_REPEAT_PHASE_NONE) {
        return; /* idle fast path: don't query the clock on every 250 us poll */
    }
    action = PogoKeyRepeatPoll(&E->Repeat, &E->Keys, KeQueryInterruptTime());
    if (action == 0) {
        return;
    }
    /*
     * Windows sends one volume step per HID state change, so a synthetic
     * release (action 1) is followed ~20 ms later by a fresh press (action 2).
     * Preserve any other consumer usages that are held at the same time.
     */
    PogoKeyBuildConsumer(&E->Keys,
                         action == 1 ? E->Repeat.Usage : 0,
                         rc);
    if (action == 2 &&
        (E->Repeat.Count == 1 || (E->Repeat.Count % 20) == 0)) {
        POGO_LOG("consumer repeat: usage=0x%04X count=%u phase=held\n",
                 E->Repeat.Usage, (ULONG)E->Repeat.Count);
    }
    PogoPushReport(E, rc, sizeof(rc));
}

static ULONGLONG PogoRepeatNow(VOID)
{
    return KeQueryInterruptTime();
}

/* v1.0.0.8: delivery-batch reconstruction of the 125 Hz sample clock. */
static ULONGLONG PogoReadPtpScanLast(PPOGO_DEV_EXT E)
{
    ULONGLONG last;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&E->PtpScanLock);
    last = E->PtpScan.LastUw;
    KeReleaseSpinLock(&E->PtpScanLock, oldIrql);
    return last;
}

static VOID PogoResetTouchBatch(PPOGO_DEV_EXT E)
{
    E->TouchBatchCount = 0;
    PogoBatchClockReset(&E->TouchBatchClock);
}

static VOID PogoFlushTouchBatch(PPOGO_DEV_EXT E)
{
    ULONGLONG arrivalUw, lastAssigned, planned[POGO_SCAN_BATCH_MAX];
    ULONG rule = POGO_BATCH_RULE_NONE;
    ULONG n = E->TouchBatchCount;
    ULONG i, batchId;
    BOOLEAN hadActive;
    KIRQL oldIrql;

    if (n == 0) {
        return;
    }
    if (n > POGO_SCAN_BATCH_MAX) {
        n = POGO_SCAN_BATCH_MAX;
    }
    /* Batch arrival anchor = arrival of the last raw frame in the burst.
     * All frames of the burst already carry their original arrival QPC. */
    arrivalUw = PogoScanQpcToUw(E->TouchBatch[n - 1u].QpcRecv,
                                E->Diag.QpcFreq);
    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->TouchStateLock);
    hadActive = (E->TouchActive.Count != 0) ? TRUE : FALSE;
    KeReleaseSpinLock(&E->TouchStateLock, oldIrql);
    lastAssigned = PogoReadPtpScanLast(E);
    PogoBatchClockPlan(&E->TouchBatchClock, hadActive, arrivalUw, n,
                       lastAssigned, planned, &rule);
    batchId = ++E->TouchBatchNextId;
    E->TouchBatchCount = 0;
    for (i = 0; i < n; i++) {
        POGO_TOUCH_BATCH_ITEM *item = &E->TouchBatch[i];
        PogoTouchEvent(E, item->Payload, item->Len, item->FrameNo,
                       item->QpcRecv, planned[i], batchId, n, i);
    }
}

static VOID PogoEnqueueTouchFrame(PPOGO_DEV_EXT E, const UCHAR *Payload,
                                  ULONG Len, ULONG FrameNo,
                                  ULONGLONG QpcRecv)
{
    ULONG copyLen;
    POGO_TOUCH_BATCH_ITEM *item;

    if (E->TouchBatchCount != 0) {
        ULONGLONG prevLast = E->TouchBatch[E->TouchBatchCount - 1u].QpcRecv;
        if (QpcRecv > prevLast &&
            (QpcRecv - prevLast) > E->TouchBatchQuietTicks) {
            PogoFlushTouchBatch(E);
        }
    }
    if (E->TouchBatchCount >= POGO_TOUCH_BATCH_MAX) {
        PogoFlushTouchBatch(E);
    }
    item = &E->TouchBatch[E->TouchBatchCount];
    RtlZeroMemory(item, sizeof(*item));
    copyLen = Len < POGO_TOUCH_BATCH_PAYLOAD_MAX ?
              Len : POGO_TOUCH_BATCH_PAYLOAD_MAX;
    if (copyLen != 0) {
        RtlCopyMemory(item->Payload, Payload, copyLen);
    }
    item->Len = Len;
    item->FrameNo = FrameNo;
    item->QpcRecv = QpcRecv;
    E->TouchBatchCount++;
}

static VOID PogoPollTouchBatch(PPOGO_DEV_EXT E)
{
    ULONG n = E->TouchBatchCount;
    ULONGLONG now;
    if (n == 0) {
        return;
    }
    now = PogoDiagQpc();
    if (now >= E->TouchBatch[n - 1u].QpcRecv &&
        (now - E->TouchBatch[n - 1u].QpcRecv) >= E->TouchBatchQuietTicks) {
        PogoFlushTouchBatch(E);
    }
}

/* ------------------------------------------------------------------------- */
/* v1.0.0.10: unified PTP FIFO and 125 Hz output pacing                      */
/* ------------------------------------------------------------------------- */

static VOID PogoPtpSchedulerReset(PPOGO_DEV_EXT E, BOOLEAN ClearStats)
{
    POGO_PTP_SCHEDULER *S = &E->PtpSched;
    KIRQL oldIrql;
    ULONG purged = 0;

    oldIrql = KeAcquireSpinLockRaiseToDpc(&S->Lock);
    purged = S->Count + (S->InFlightValid ? 1u : 0u);
    S->Head = S->Tail = S->Count = 0;
    S->InFlightValid = FALSE;
    S->Running = FALSE;
    S->NextDueQpc = 0;
    S->NextScanUw = 0;
    S->NextTickIndex = 0;
    S->LastReportValid = FALSE;
    S->LastTipCount = 0;
    S->LastRetainedTip0 = 0;
    S->LastPresentBlocks = 0;
    S->LastRawButtons = 0;
    RtlZeroMemory(S->LastReport, sizeof(S->LastReport));
    if (ClearStats) {
        S->NextStreamId = 0;
        S->LinkCounter = 0;
        S->EnqueuedRaw = S->EnqueuedRemoval = S->EnqueuedRepeat = 0;
        S->DroppedMovement = S->DroppedCritical = 0;
        S->ExpiredMovement = S->CoalescedMovement = 0;
        S->MaxDepth = 0;
        S->SubmittedTotal = 0;
    }
    KeReleaseSpinLock(&S->Lock, oldIrql);
    if (purged != 0) {
        InterlockedAdd(&E->Diag.SchedPurged, (LONG)purged);
    }
}

/* Remove an arbitrary FIFO offset (0 = head) while preserving the order of
 * all remaining entries.  Caller holds S->Lock. */
static VOID PogoPtpSchedRemoveAtLocked(POGO_PTP_SCHEDULER *S, ULONG Offset)
{
    ULONG k;
    if (Offset >= S->Count) {
        return;
    }
    for (k = Offset; k + 1u < S->Count; k++) {
        ULONG dst = (S->Head + k) % POGO_PTP_FIFO_CAP;
        ULONG src = (S->Head + k + 1u) % POGO_PTP_FIFO_CAP;
        S->Items[dst] = S->Items[src];
    }
    S->Count--;
    S->Tail = (S->Head + S->Count) % POGO_PTP_FIFO_CAP;
}

static ULONGLONG PogoPtpMovementMaxAgeQpc(PPOGO_DEV_EXT E)
{
    ULONGLONG freq = E->Diag.QpcFreq != 0 ? E->Diag.QpcFreq : 10000000ULL;
    ULONGLONG maxAge = (freq / 1000000ULL) * POGO_PTP_MOVEMENT_MAX_AGE_US;
    return maxAge != 0 ? maxAge : POGO_PTP_MOVEMENT_MAX_AGE_US;
}

/*
 * v1.0.0.16 strict-FIFO bounded admission.
 *
 * The PTP FIFO is hard-capped at 256 entries.  Critical is an anti-eviction
 * class ONLY: press/counted-release/removal/button-edge reports are never
 * evicted while an ordinary movement may be.  Selection NEVER looks at
 * Critical; both kinds leave from the single head in enqueue order.
 * A non-critical movement older than 16 ms may be expired and discarded,
 * and capacity pressure may discard a non-critical movement, but a retained
 * item is never reordered or bypassed.  The old "third movement evicts a
 * still-fresh earlier movement just to keep two pending" admission is gone:
 * a fresh earlier raw report must reach the head before any later raw.
 */
static BOOLEAN PogoPtpSchedEnqueue(PPOGO_DEV_EXT E,
                                   const POGO_PTP_SCHED_ITEM *ItemIn)
{
    POGO_PTP_SCHEDULER *S = &E->PtpSched;
    POGO_PTP_SCHED_ITEM item = *ItemIn;
    KIRQL oldIrql;
    BOOLEAN appended = FALSE;
    ULONG expiredNow = 0, coalescedNow = 0, capacityNow = 0, criticalDrop = 0;
    ULONG depth = 0, off, oldestMovement = POGO_PTP_FIFO_CAP;
    ULONGLONG now, maxAgeQpc;

    now = item.EnqueuedQpc != 0 ? item.EnqueuedQpc : PogoDiagQpc();
    item.EnqueuedQpc = now;
    maxAgeQpc = PogoPtpMovementMaxAgeQpc(E);
    oldIrql = KeAcquireSpinLockRaiseToDpc(&S->Lock);

    /* Expire stale movement snapshots regardless of the incoming kind. */
    off = 0;
    while (off < S->Count) {
        POGO_PTP_SCHED_ITEM *cur = &S->Items[(S->Head + off) % POGO_PTP_FIFO_CAP];
        if (!cur->Critical && now >= cur->EnqueuedQpc &&
            (now - cur->EnqueuedQpc) > maxAgeQpc) {
            PogoPtpSchedRemoveAtLocked(S, off);
            S->DroppedMovement++;
            S->ExpiredMovement++;
            expiredNow++;
            continue;
        }
        off++;
    }

    /* Remember the oldest live movement for anti-eviction/capacity only. */
    for (off = 0; off < S->Count; off++) {
        POGO_PTP_SCHED_ITEM *cur = &S->Items[(S->Head + off) % POGO_PTP_FIFO_CAP];
        if (!cur->Critical) {
            if (oldestMovement == POGO_PTP_FIFO_CAP) oldestMovement = off;
        }
    }

    if (S->Count == POGO_PTP_FIFO_CAP) {
        /* A movement may always be dropped at capacity; for a critical item
         * evict the oldest movement if one exists.  Critical-only saturation
         * is recorded rather than silently pretending it did not happen. */
        if (oldestMovement != POGO_PTP_FIFO_CAP && oldestMovement <= S->Count) {
            PogoPtpSchedRemoveAtLocked(S, oldestMovement);
            S->DroppedMovement++;
            if (!item.Critical) { S->CoalescedMovement++; coalescedNow++; }
        } else if (!item.Critical) {
            S->DroppedMovement++;
            S->CoalescedMovement++;
            coalescedNow++;
            capacityNow = 1; /* movement dropped: do not append */
        } else {
            S->DroppedCritical++;
            criticalDrop++;
        }
    }

    if (!criticalDrop && !capacityNow) {
        S->Items[S->Tail] = item;
        S->Tail = (S->Tail + 1u) % POGO_PTP_FIFO_CAP;
        S->Count++;
        depth = S->Count;
        if (depth > S->MaxDepth) S->MaxDepth = depth;
        switch (item.Kind) {
        case POGO_PTP_KIND_RAW: S->EnqueuedRaw++; break;
        case POGO_PTP_KIND_REMOVAL: S->EnqueuedRemoval++; break;
        case POGO_PTP_KIND_REPEAT: S->EnqueuedRepeat++; break;
        default: break;
        }
        appended = TRUE;
    }
    if (depth == 0) depth = S->MaxDepth;
    KeReleaseSpinLock(&S->Lock, oldIrql);

    if (expiredNow != 0) {
        InterlockedAdd(&E->Diag.SchedExpiredMovement, (LONG)expiredNow);
    }
    if (expiredNow + coalescedNow != 0) {
        InterlockedAdd(&E->Diag.SchedDroppedMovement,
                       (LONG)(expiredNow + coalescedNow));
    }
    if (criticalDrop != 0) {
        InterlockedIncrement(&E->Diag.SchedDroppedCritical);
    }
    if (appended) {
        LONG oldMax;
        do {
            oldMax = E->Diag.SchedMaxDepth;
            if ((LONG)depth <= oldMax) break;
        } while (InterlockedCompareExchange(&E->Diag.SchedMaxDepth,
                                             (LONG)depth, oldMax) != oldMax);
    }
    return appended;
}

/*
 * Try to hand the already-dispatched in-flight PTP report to VHF.  Immediate
 * keyboard/consumer entries have priority: never submit PTP while the generic
 * immediate report queue is non-empty.  A failed PTP submit stays in-flight
 * (same diag seq, retried; never dropped).  Success releases the one-per-tick
 * gate and advances the fixed 125Hz QPC grid / ScanTime counter by 80 ticks.
 */
static VOID PogoPtpSchedulerSubmitInFlight(PPOGO_DEV_EXT E)
{
    POGO_PTP_SCHEDULER *S = &E->PtpSched;
    POGO_PTP_SCHED_ITEM item;
    UCHAR report[POGO_MAX_REPORT_LEN];
    ULONG len, slot, seq;
    KIRQL oldIrql;
    VHFHANDLE vhf;
    HID_XFER_PACKET packet;
    NTSTATUS st;
    ULONGLONG beforeCall, afterCall, readyQpc = 0;
    ULONGLONG periodQpc = (E->Diag.QpcFreq != 0) ? E->Diag.QpcFreq / 125ULL : 80000ULL;

    oldIrql = KeAcquireSpinLockRaiseToDpc(&S->Lock);
    if (!S->InFlightValid) {
        KeReleaseSpinLock(&S->Lock, oldIrql);
        return;
    }
    item = S->InFlight;
    len = sizeof(item.Report);
    RtlCopyMemory(report, item.Report, len);
    slot = S->InFlightSlot;
    seq = S->InFlightSeq;
    KeReleaseSpinLock(&S->Lock, oldIrql);

    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
    if (!E->VhfStarted || !E->VhfReady || E->Vhf == NULL || E->ReportCount != 0) {
        KeReleaseSpinLock(&E->ReportLock, oldIrql);
        return;
    }
    E->VhfReady = FALSE;
    vhf = E->Vhf;
    readyQpc = E->VhfReadyQpc;
    KeReleaseSpinLock(&E->ReportLock, oldIrql);

    RtlZeroMemory(&packet, sizeof(packet));
    packet.reportBuffer = report;
    packet.reportBufferLen = len;
    packet.reportId = report[0];
    beforeCall = PogoDiagQpc();
    st = VhfReadReportSubmit(vhf, &packet);
    afterCall = PogoDiagQpc();
    PogoDiagNoteAttempt(&E->Diag, slot, seq, st, beforeCall, afterCall,
                        S->InFlightDepth);

    if (NT_SUCCESS(st)) {
        InterlockedIncrement(&E->ReportsSubmitted);
        PogoDiagNoteSchedReady(&E->Diag, slot, seq, readyQpc);
        oldIrql = KeAcquireSpinLockRaiseToDpc(&S->Lock);
        S->SubmittedTotal++;
        S->InFlightValid = FALSE;
        RtlCopyMemory(S->LastReport, item.Report, sizeof(item.Report));
        S->LastReportValid = TRUE;
        S->LastTipCount = item.TipCount;
        S->LastRetainedTip0 = item.RetainedTip0;
        S->LastPresentBlocks = item.PresentBlocks;
        /*
         * Running is armed before first submit (in dispatch) so a retry keeps
         * the same stream/tick.  First success anchors the grid; each later
         * success advances the grid by exactly one 8ms period and the
         * allocated ScanTime by 80 ticks.  If a stall exceeds a whole period,
         * re-anchor the due grid to actual submit + period (no catch-up burst).
         */
        if (S->InFlightFirst) {
            S->NextDueQpc = afterCall + periodQpc;
            S->NextTickIndex = 1;
        } else {
            S->NextDueQpc += periodQpc;
            S->NextTickIndex = S->InFlightTick + 1u;
            if (S->NextDueQpc <= afterCall) {
                S->NextDueQpc = afterCall + periodQpc;
            }
        }
        KeReleaseSpinLock(&S->Lock, oldIrql);
    } else {
        InterlockedIncrement(&E->ReportSubmitFailures);
        /* Retry the same diag record/item later; never discard critical or
         * even movement PTP reports on a transient VHF submit failure. */
        oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
        if (E->VhfStarted) E->VhfReady = TRUE;
        KeReleaseSpinLock(&E->ReportLock, oldIrql);
    }
}

#if 0 /* v1.0.0.10/1011 worker-poll driven scheduler; superseded in v1.0.0.12 */
/*
 * Worker-thread scheduler.  Called every polling iteration (250 us sleep).
 * It pops at most ONE item from the PTP FIFO per due 8ms tick, stamps a fresh
 * monotonically increasing ScanTime, records it in diag, and attempts VHF.
 * When the FIFO is empty while a contact/button snapshot is still live, a
 * repeat snapshot is generated for this tick; once the last report has no
 * contacts and no buttons, no more empty reports are generated.
 */
static VOID PogoPtpSchedulerPoll(PPOGO_DEV_EXT E, ULONGLONG NowQpc)
{
    POGO_PTP_SCHEDULER *S = &E->PtpSched;
    KIRQL oldIrql;
    ULONG depth, tick, stream;
    ULONG expiredNow = 0, scanOff;
    BOOLEAN first;
    POGO_PTP_SCHED_ITEM item;
    ULONGLONG assignedScan, plannedDue, timerWake;
    POGO_DIAG_RECORD diag;
    ULONG slot;
    UCHAR debouncedButtons = 0;
    BOOLEAN buttonPending = FALSE, buttonCommitted = FALSE;

    if (!E->VhfStarted) {
        return;
    }
    /* If a prior VHF call failed, retry the same in-flight item whenever the
     * transport becomes ready; no new tick/item is created. */
    oldIrql = KeAcquireSpinLockRaiseToDpc(&S->Lock);
    if (S->InFlightValid) {
        KeReleaseSpinLock(&S->Lock, oldIrql);
        PogoPtpSchedulerSubmitInFlight(E);
        return;
    }
    if (S->Running && NowQpc < S->NextDueQpc) {
        KeReleaseSpinLock(&S->Lock, oldIrql);
        return;
    }

    /* Any movement snapshot that became older than the hard 16ms lifetime
     * before reaching the head is expired here and never emitted late. */
    scanOff = 0;
    {
        ULONGLONG maxAgeQpc = PogoPtpMovementMaxAgeQpc(E);
        while (scanOff < S->Count) {
            POGO_PTP_SCHED_ITEM *cur =
                &S->Items[(S->Head + scanOff) % POGO_PTP_FIFO_CAP];
            if (!cur->Critical && NowQpc >= cur->EnqueuedQpc &&
                (NowQpc - cur->EnqueuedQpc) > maxAgeQpc) {
                PogoPtpSchedRemoveAtLocked(S, scanOff);
                S->DroppedMovement++;
                S->ExpiredMovement++;
                expiredNow++;
                continue;
            }
            scanOff++;
        }
    }

    RtlZeroMemory(&item, sizeof(item));
    depth = S->Count;
    if (S->Count != 0) {
        /* Critical lifecycle/button items always jump ahead of best-effort
         * movement snapshots; relative order within critical is preserved,
         * so a counted release is still immediately followed by its removal
         * among critical items.  Movement uses FIFO order when selected. */
        ULONG pick = 0;
        if (!S->Items[S->Head].Critical) {
            ULONG off;
            for (off = 1u; off < S->Count; off++) {
                if (S->Items[(S->Head + off) % POGO_PTP_FIFO_CAP].Critical) {
                    pick = off;
                    break;
                }
            }
        }
        item = S->Items[(S->Head + pick) % POGO_PTP_FIFO_CAP];
        PogoPtpSchedRemoveAtLocked(S, pick);
    } else if (S->LastReportValid &&
               (S->LastTipCount != 0 || debouncedButtons != 0 ||
                (S->LastReport[28] & 0x3u) != (debouncedButtons & 0x3u))) {
        /* Repeat the last submitted active/button snapshot on a tick with no
         * new producer report.  New ScanTime is stamped below. */
        item.Kind = POGO_PTP_KIND_REPEAT;
        item.Critical = 0;
        item.TipCount = S->LastTipCount;
        item.RetainedTip0 = S->LastRetainedTip0;
        item.PresentBlocks = S->LastPresentBlocks;
        /*
         * LastTipCount stores the number of Tip=1 blocks; raw canonical
         * reports can also contain Tip0 blocks.  The periodic scan should be
         * the last active snapshot; LastReport is already that exact report
         * (active/removal), so preserve all its contact bytes.
         */
        RtlCopyMemory(item.Report, S->LastReport, sizeof(item.Report));
        item.EdgeFlags = POGO_DIAG_EDGE_REPEAT_SNAPSHOT;
        item.QpcRecv = NowQpc;
        item.RawArrivalQpc = 0;
        item.EnqueuedQpc = NowQpc;
        S->EnqueuedRepeat++;
    } else {
        if (S->Running) {
            /* Last emitted snapshot has no active contact and no button:
             * stop emitting entirely; next producer item starts a new stream. */
            S->Running = FALSE;
            S->NextScanUw = 0;
        }
        KeReleaseSpinLock(&S->Lock, oldIrql);
        if (expiredNow != 0) {
            InterlockedAdd(&E->Diag.SchedDroppedMovement, (LONG)expiredNow);
            InterlockedAdd(&E->Diag.SchedExpiredMovement, (LONG)expiredNow);
        }
        return;
    }

    if (!S->Running) {
        S->Running = TRUE;
        S->NextStreamId++;
        S->NextTickIndex = 0;
        first = TRUE;
    } else {
        first = FALSE;
    }
    stream = S->NextStreamId;
    tick = S->NextTickIndex;
    /* Only debounced buttons (or inherited removal snapshot state below)
     * enter PTP.  This overrides raw producer placeholder on every kind. */
    item.Report[28] = (UCHAR)(debouncedButtons & 0x3u);
    plannedDue = first ? NowQpc : S->NextDueQpc;
    timerWake = E->PollTimerWakeQpc != 0 ? E->PollTimerWakeQpc : NowQpc;
    /*
     * ScanTime is assigned now, at actual paced dispatch.  First report of a
     * new active stream re-anchors to current QPC (still clamped strictly
     * above the previous allocated value).  Within a stream every report
     * advances by exactly 80 ticks = 8ms, including repeats and removal.
     */
    assignedScan = PogoReservePtpScanUw(E,
        first ? PogoScanQpcToUw(NowQpc, E->Diag.QpcFreq) : S->NextScanUw);
    PogoScanWriteReport(item.Report, assignedScan);
    S->NextScanUw = assignedScan + 80ULL;

    RtlZeroMemory(&diag, sizeof(diag));
    diag.FrameSeq = item.FrameSeq;
    diag.QpcRecv = item.QpcRecv;
    diag.QpcBuild = PogoDiagQpc();
    diag.ScanUw = assignedScan;
    diag.RawArrivalQpc = item.RawArrivalQpc;
    diag.BatchId = item.BatchId;
    diag.BatchSize = item.BatchSize;
    diag.BatchIdx = item.BatchIdx;
    diag.InputLen = item.InputLen;
    diag.InputStored = item.RawStored;
    if (item.RawStored != 0) {
        RtlCopyMemory(diag.Input, item.RawInput, item.RawStored);
    }
    diag.InputMode = item.InputMode;
    diag.FunctionSwitch = item.FunctionSwitch;
    diag.EdgeFlags = item.EdgeFlags;
    diag.ReportValid = 1;
    RtlCopyMemory(diag.Report, item.Report, sizeof(item.Report));
    diag.SchedKind = item.Kind;
    diag.SchedDepth = depth;
    diag.SchedTickIndex = tick;
    diag.SchedStreamId = stream;
    diag.SchedLinkId = item.LinkId;
    diag.SchedCritical = item.Critical;
    diag.SchedRetainedTip0 = item.RetainedTip0;
    diag.SchedPresentBlocks = item.PresentBlocks;
    diag.SchedEnqueuedQpc = item.EnqueuedQpc;
    diag.SchedPlannedDueQpc = plannedDue;
    diag.SchedTimerWakeQpc = timerWake;
    diag.SchedVhfReadyQpc = E->VhfReady ? E->VhfReadyQpc : 0ULL;
    slot = PogoDiagAddFrame(&E->Diag, &diag);

    /* Publish in-flight state while still under the scheduler spin lock. */
    S->InFlight = item;
    S->InFlightSlot = slot;
    S->InFlightSeq = diag.Seq;
    S->InFlightDepth = depth;
    S->InFlightTick = tick;
    S->InFlightStream = stream;
    S->InFlightFirst = first;
    S->InFlightValid = TRUE;
    KeReleaseSpinLock(&S->Lock, oldIrql);

    if (expiredNow != 0) {
        InterlockedAdd(&E->Diag.SchedDroppedMovement, (LONG)expiredNow);
        InterlockedAdd(&E->Diag.SchedExpiredMovement, (LONG)expiredNow);
    }
    PogoPtpSchedulerSubmitInFlight(E);
}
#endif /* old worker-poll driven scheduler */

/* v1.0.0.12: record exactly one line per hardware 8ms PTP tick. */
static VOID PogoPtpRecordTick(PPOGO_DEV_EXT E, ULONG TickId,
                              ULONGLONG PlannedDue, ULONGLONG WakeQpc,
                              BOOLEAN Dispatched, ULONG Kind, ULONG Depth,
                              ULONG VhfReady, ULONG Reason)
{
    POGO_DIAG_RECORD rec;
    RtlZeroMemory(&rec, sizeof(rec));
    rec.Kind = POGO_DIAG_KIND_TICK;
    rec.TickId = TickId;
    rec.TickPlannedDueQpc = PlannedDue;
    rec.TickWakeQpc = WakeQpc;
    rec.TickDispatched = Dispatched ? 1u : 0u;
    rec.TickKind = Kind;
    rec.TickDepth = Depth;
    rec.TickVhfReady = VhfReady;
    rec.TickReason = Reason;
    (VOID)PogoDiagAddFrame(&E->Diag, &rec);
}

/*
 * v1.0.0.12 direct timer-driven service.  Called from the dedicated
 * EX_TIMER_HIGH_RESOLUTION 8ms callback at DISPATCH_LEVEL; it does NOT depend
 * on the worker thread's 250us wait, its event, or the 8ms next-due check.
 * Every timer callback is one opportunity to build/enqueue exactly one PTP
 * report.  The timer callback logs a TICK record even when no report can be
 * built, including the explicit reason.
 */
static VOID PogoPtpSchedulerServiceTick(PPOGO_DEV_EXT E,
                                       ULONGLONG PlannedDue,
                                       ULONGLONG WakeQpc)
{
    POGO_PTP_SCHEDULER *S = &E->PtpSched;
    KIRQL oldIrql;
    ULONG depth, tick, stream, scanOff, expiredNow = 0;
    ULONG tickId, kindOut = 0, reason;
    BOOLEAN first = FALSE, dispatched = FALSE, readyAtSelect;
    POGO_PTP_SCHED_ITEM item;
    ULONGLONG assignedScan;
    POGO_DIAG_RECORD diag;
    ULONG slot;
    UCHAR debouncedButtons = 0;
    BOOLEAN buttonPending = FALSE, buttonCommitted = FALSE;

    if (!E->VhfStarted) {
        return; /* timer exists before D0 start; not a contact tick */
    }
    tickId = (ULONG)InterlockedIncrement(&E->PtpTickSerial);
    /* v1.0.0.14: paced tick commits a stable debounce candidate even if
     * no further raw frame arrives.  All selections below use this
     * debounced Button1/2 state, never raw bounce bits. */
    debouncedButtons = PogoButtonDebounceTickDriver(E, WakeQpc,
                                                    &buttonCommitted,
                                                    &buttonPending);
    oldIrql = KeAcquireSpinLockRaiseToDpc(&S->Lock);
    depth = S->Count;
    if (S->InFlightValid) {
        /* A previous tick's PTP is still awaiting VHF acceptance.  Retry it
         * after releasing the scheduler lock, but do not build another item
         * on this tick; the TICK record makes the missed tick explicit. */
        readyAtSelect = E->VhfReady ? TRUE : FALSE;
        KeReleaseSpinLock(&S->Lock, oldIrql);
        PogoPtpSchedulerSubmitInFlight(E);
        PogoPtpRecordTick(E, tickId, PlannedDue, WakeQpc, FALSE, 0, depth,
                          readyAtSelect ? 1u : 0u,
                          POGO_DIAG_TICK_BLOCKED_INFLIGHT);
        return;
    }

    /* Expire stale movement snapshots before selection; critical untouched. */
    {
        ULONGLONG maxAgeQpc = PogoPtpMovementMaxAgeQpc(E);
        scanOff = 0;
        while (scanOff < S->Count) {
            POGO_PTP_SCHED_ITEM *cur =
                &S->Items[(S->Head + scanOff) % POGO_PTP_FIFO_CAP];
            if (!cur->Critical && WakeQpc >= cur->EnqueuedQpc &&
                (WakeQpc - cur->EnqueuedQpc) > maxAgeQpc) {
                PogoPtpSchedRemoveAtLocked(S, scanOff);
                S->DroppedMovement++;
                S->ExpiredMovement++;
                expiredNow++;
                continue;
            }
            scanOff++;
        }
    }

    RtlZeroMemory(&item, sizeof(item));
    depth = S->Count;
    if (S->Count != 0) {
        /*
         * v1.0.0.16 STRICT FIFO: the only selectable item is the head.
         * Critical protects an item from admission eviction; it grants no
         * dispatch priority.  Scanning forward for a later critical item
         * let a newer release overtake an older down/movement and re-armed
         * LastTipCount from stale active data on every repeat.  Expired
         * movement entries were already removed above, preserving order of
         * every surviving item.  Never pick by Critical here.
         */
        item = S->Items[S->Head];
        PogoPtpSchedRemoveAtLocked(S, 0);
    } else if (S->LastReportValid &&
               (S->LastTipCount != 0 || debouncedButtons != 0 ||
                (S->LastReport[28] & 0x3u) != (debouncedButtons & 0x3u))) {
        item.Kind = POGO_PTP_KIND_REPEAT;
        item.Critical = 0;
        item.TipCount = S->LastTipCount;
        item.RetainedTip0 = S->LastRetainedTip0;
        item.PresentBlocks = S->LastPresentBlocks;
        RtlCopyMemory(item.Report, S->LastReport, sizeof(item.Report));
        item.EdgeFlags = POGO_DIAG_EDGE_REPEAT_SNAPSHOT;
        item.QpcRecv = WakeQpc;
        item.RawArrivalQpc = 0;
        item.EnqueuedQpc = WakeQpc;
        S->EnqueuedRepeat++;
    } else {
        if (buttonPending) {
            /* Debounce candidate is still inside its 30ms stability window.
             * Keep the pacer/stream alive and explicit in TICK diagnostics;
             * do not emit a report with the uncommitted raw button bits. */
            readyAtSelect = E->VhfReady ? TRUE : FALSE;
            KeReleaseSpinLock(&S->Lock, oldIrql);
            if (expiredNow != 0) {
                InterlockedAdd(&E->Diag.SchedDroppedMovement, (LONG)expiredNow);
                InterlockedAdd(&E->Diag.SchedExpiredMovement, (LONG)expiredNow);
            }
            PogoPtpRecordTick(E, tickId, PlannedDue, WakeQpc, FALSE, 0, depth,
                              readyAtSelect ? 1u : 0u,
                              POGO_DIAG_TICK_BUTTON_PENDING);
            return;
        }
        if (S->Running) {
            S->Running = FALSE;
            S->NextScanUw = 0;
        }
        readyAtSelect = E->VhfReady ? TRUE : FALSE;
        KeReleaseSpinLock(&S->Lock, oldIrql);
        if (expiredNow != 0) {
            InterlockedAdd(&E->Diag.SchedDroppedMovement, (LONG)expiredNow);
            InterlockedAdd(&E->Diag.SchedExpiredMovement, (LONG)expiredNow);
        }
        PogoPtpRecordTick(E, tickId, PlannedDue, WakeQpc, FALSE, 0, depth,
                          readyAtSelect ? 1u : 0u, POGO_DIAG_TICK_EMPTY_IDLE);
        return;
    }

    if (!S->Running) {
        S->Running = TRUE;
        S->NextStreamId++;
        S->NextTickIndex = 0;
        first = TRUE;
    }
    stream = S->NextStreamId;
    tick = S->NextTickIndex;
    /* Only debounced buttons enter PTP; override raw producer placeholder. */
    item.Report[28] = (UCHAR)(debouncedButtons & 0x3u);
    assignedScan = PogoReservePtpScanUw(E,
        first ? PogoScanQpcToUw(WakeQpc, E->Diag.QpcFreq) : S->NextScanUw);
    PogoScanWriteReport(item.Report, assignedScan);
    S->NextScanUw = assignedScan + 80ULL;
    readyAtSelect = E->VhfReady ? TRUE : FALSE;

    RtlZeroMemory(&diag, sizeof(diag));
    diag.FrameSeq = item.FrameSeq;
    diag.QpcRecv = item.QpcRecv;
    diag.QpcBuild = PogoDiagQpc();
    diag.ScanUw = assignedScan;
    diag.RawArrivalQpc = item.RawArrivalQpc;
    diag.BatchId = item.BatchId;
    diag.BatchSize = item.BatchSize;
    diag.BatchIdx = item.BatchIdx;
    diag.InputLen = item.InputLen;
    diag.InputStored = item.RawStored;
    if (item.RawStored != 0) {
        RtlCopyMemory(diag.Input, item.RawInput, item.RawStored);
    }
    diag.InputMode = item.InputMode;
    diag.FunctionSwitch = item.FunctionSwitch;
    diag.EdgeFlags = item.EdgeFlags;
    diag.ReportValid = 1;
    RtlCopyMemory(diag.Report, item.Report, sizeof(item.Report));
    diag.SchedKind = item.Kind;
    diag.SchedDepth = depth;
    diag.SchedTickIndex = tick;
    diag.SchedStreamId = stream;
    diag.SchedLinkId = item.LinkId;
    diag.SchedCritical = item.Critical;
    diag.SchedRetainedTip0 = item.RetainedTip0;
    diag.SchedPresentBlocks = item.PresentBlocks;
    diag.SchedEnqueuedQpc = item.EnqueuedQpc;
    diag.SchedPlannedDueQpc = PlannedDue;
    diag.SchedTimerWakeQpc = WakeQpc;
    diag.SchedVhfReadyQpc = readyAtSelect ? E->VhfReadyQpc : 0ULL;
    slot = PogoDiagAddFrame(&E->Diag, &diag);

    S->InFlight = item;
    S->InFlightSlot = slot;
    S->InFlightSeq = diag.Seq;
    S->InFlightDepth = depth;
    S->InFlightTick = tick;
    S->InFlightStream = stream;
    S->InFlightFirst = first;
    S->InFlightValid = TRUE;
    KeReleaseSpinLock(&S->Lock, oldIrql);

    if (expiredNow != 0) {
        InterlockedAdd(&E->Diag.SchedDroppedMovement, (LONG)expiredNow);
        InterlockedAdd(&E->Diag.SchedExpiredMovement, (LONG)expiredNow);
    }
    dispatched = TRUE;
    kindOut = item.Kind;
    reason = readyAtSelect ? POGO_DIAG_TICK_DISPATCHED :
                             POGO_DIAG_TICK_DISPATCH_WAIT_READY;
    PogoPtpRecordTick(E, tickId, PlannedDue, WakeQpc, dispatched, kindOut,
                      depth, readyAtSelect ? 1u : 0u, reason);

    /* Direct VHF submit from the tick callback.  If VHF is not ready this
     * leaves the one in-flight item pending; the next tick retries it and
     * records a blocked tick rather than silently swallowing it. */
    PogoPtpSchedulerSubmitInFlight(E);
}

static VOID PogoPtpTickCallback(PEX_TIMER Timer, PVOID Context)
{
    PPOGO_DEV_EXT E = (PPOGO_DEV_EXT)Context;
    ULONGLONG freq, period, now, planned, nextDue, relTicks, rel100ns;
    EXT_SET_PARAMETERS params;
    if (E == NULL || Timer == NULL) {
        return;
    }
    freq = E->Diag.QpcFreq != 0 ? E->Diag.QpcFreq : 10000000ULL;
    period = freq / 125ULL;
    now = PogoDiagQpc();
    InterlockedIncrement(&E->Diag.PtpTickCallbacks);
    planned = E->PtpTickNextDueQpc;
    if (planned == 0) {
        planned = now + period;
    }
    /* Self-rearm immediately (fixed 8ms grid).  If this callback was delayed
     * by >= period/4, re-anchor the next deadline to now+period instead of
     * trying to catch up with a burst of short ticks. */
    nextDue = planned + period;
    if (nextDue <= now || now > planned + period / 4ULL) {
        nextDue = now + period;
    }
    E->PtpTickNextDueQpc = nextDue;
    relTicks = nextDue > now ? nextDue - now : period;
    rel100ns = (relTicks * 10000000ULL) / freq;
    if (rel100ns == 0) rel100ns = 80000ULL;
    params.Version = 0u;
    params.Reserved = 0u;
    params.NoWakeTolerance = 0LL;
    (VOID)ExSetTimer(Timer, -(LONGLONG)rel100ns, 0LL, &params);
    PogoPtpSchedulerServiceTick(E, planned, now);
}

static VOID PogoOnFrame(PVOID Context, const UCHAR *Decoded, ULONG Len)
{
    PPOGO_DEV_EXT E = (PPOGO_DEV_EXT)Context;
    UCHAR payload[POGO_PPP_DATA_MAX_LEN];
    UCHAR seed;
    ULONG plen, frameNo;
    ULONGLONG qpcRecv;
    UCHAR kb[POGO_KEYBOARD_REPORT_LEN];
    UCHAR rc[POGO_CONSUMER_REPORT_LEN];
    BOOLEAN alsoKeyboard;

    qpcRecv = PogoDiagQpc();
    if (Len < 2) {
        return;
    }
    seed = Decoded[0];
    plen = Len - 1;
    if (plen == 0 || plen > sizeof(payload)) {
        return;
    }
    PogoDisscram(payload, Decoded + 1, (USHORT)plen, seed);
    frameNo = (ULONG)InterlockedIncrement(&E->FramesReceived);

    switch (payload[0]) {
    case POGO_EVT_KEYPRESS_DATA:
        if (PogoKeyHandleKeyboard(&E->Keys, payload, plen, kb)) {
            /*
             * Payload: [0x11][x][modifiers][key1..key6].  This is the same
             * offsets as Arch keyboard.c: decrypted payload[2] is the modifier
             * byte and payload[3..8] are the six keyboard usages.  In FnMode
             * PogoKeyHandleKeyboard also merges held F1..F9 and maps 0x46 to F7.
             */
            InterlockedIncrement(&E->KeyboardFrames);
            POGO_LOG("valid frame #%u len=%u type=0x11 mod=0x%02X keys=%02X %02X %02X %02X %02X %02X fnMode=%u\n",
                     frameNo, plen, kb[1], kb[3], kb[4], kb[5], kb[6], kb[7], kb[8],
                     E->Keys.FnMode ? 1u : 0u);
            PogoPushReport(E, kb, sizeof(kb));
        } else {
            POGO_LOG("truncated keyboard frame #%u plen=%u\n", frameNo, plen);
        }
        break;

    case POGO_EVT_MMKEY_DATA:
        if (PogoKeyHandleConsumer(&E->Keys, payload, plen, rc, &alsoKeyboard, kb)) {
            /*
             * Arch core calls lenovo_kb_cuskey_report(&buf[1]), and that
             * function copies &buf[1] -> decrypted payload[2..5].  The old
             * Windows path used payload[1..4], one byte early.  The first
             * byte (payload[1]) is not a consumer usage.
             */
            InterlockedIncrement(&E->ConsumerFrames);
            POGO_LOG("valid frame #%u plen=%u type=0x12 consumer=%02X %02X %02X %02X fnMode=%u emitKb=%u\n",
                     frameNo, plen, payload[2], payload[3], payload[4], payload[5],
                     E->Keys.FnMode ? 1u : 0u, alsoKeyboard ? 1u : 0u);
            PogoPushReport(E, rc, sizeof(rc));
            if (alsoKeyboard) {
                PogoPushReport(E, kb, sizeof(kb));
            }
            PogoKeyRepeatSync(&E->Repeat, &E->Keys, PogoRepeatNow());
        } else {
            POGO_LOG("truncated consumer frame #%u plen=%u\n", frameNo, plen);
        }
        break;

    case POGO_EVT_TOUCH_DATA:
        PogoEnqueueTouchFrame(E, payload, plen, frameNo, qpcRecv);
        break;

    case POGO_EVT_KB_DISABLE_STS:
        if (plen >= 5) {
            LONG disabled = payload[4] != 0 ? 1 : 0;
            InterlockedExchange(&E->KeysDisabled, disabled);
            POGO_LOG("valid frame #%u type=0x15 keyboard forbidden=%u\n",
                     frameNo, (ULONG)disabled);
        }
        break;

    case POGO_EVT_SYNC_UPLINK:
        if (InterlockedCompareExchange(&E->Connected, 0, 0) == 0) {
            static const UCHAR powerOn[] = { 0x6A, 0x03, 0x36, 0x01, 0x00 };
            static const UCHAR touchOn[] = { 0x6A, 0x03, 0x21, 0x01, 0x01 };
            static const UCHAR autoSleepOff[] = { 0x6A, 0x04, 0x33, 0x02, 0x00, 0x00 };
            InterlockedExchange(&E->Connected, 1);
            POGO_LOG("valid frame #%u type=0x16 uplink sync: connected\n", frameNo);
            PogoQueueCommand(E, powerOn, sizeof(powerOn));
            PogoQueueCommand(E, touchOn, sizeof(touchOn));
            PogoQueueCommand(E, autoSleepOff, sizeof(autoSleepOff));
        }
        break;

    default:
        if (frameNo <= 20 || (frameNo % 500) == 0) {
            POGO_LOG("valid frame #%u type=0x%02X len=%u (not consumed)\n",
                     frameNo, payload[0], plen);
        }
        break;
    }
}

static VOID PogoResetSession(PPOGO_DEV_EXT E)
{
    KIRQL irql;

    PogoParserInit(&E->Parser);
    PogoKeyStateReset(&E->Keys);
    PogoResetPtpScan(E);
    PogoResetTouchLifecycle(E);
    PogoResetTouchBatch(E);
    PogoPtpSchedulerReset(E, TRUE);
    PogoButtonDebounceResetDriver(E);
    E->Repeat.Usage = 0;
    E->Repeat.Phase = POGO_REPEAT_PHASE_NONE;
    E->Repeat.Due = 0;
    irql = KeAcquireSpinLockRaiseToDpc(&E->TxLock);
    E->TxHead = E->TxTail = E->TxCount = 0;
    KeReleaseSpinLock(&E->TxLock, irql);
    InterlockedExchange(&E->Connected, 0);
    InterlockedExchange(&E->DisplayOn, 1);
    InterlockedExchange(&E->KeysDisabled, 0);
}

/* ------------------------------------------------------------------------- */
/* Polling worker, hotplug and D0 lifecycle                                   */
/* ------------------------------------------------------------------------- */

static VOID PogoWorkerReleaseUart(PPOGO_DEV_EXT E)
{
    PogoHwCleanup(&E->Hw);
    PogoResetSession(E);
    InterlockedIncrement(&E->DetachCount);
}

static VOID PogoWorkerThread(PVOID Context)
{
    PPOGO_DEV_EXT E = (PPOGO_DEV_EXT)Context;
    UCHAR buf[64];
    ULONG diagPoll = 0;

    POGO_LOG("worker started\n");
    while (InterlockedCompareExchange(&E->StopThread, 0, 0) == 0) {
        if (!E->Hw.ProtocolReady) {
            if (!PogoHwSenseInit(&E->Hw)) {
                PogoSleepMs(E, 250);
                continue;
            }
            if (!PogoHwPlugPresent(&E->Hw)) {
                InterlockedExchange(&E->PlugPresent, 0);
                PogoSleepMs(E, 100);
                continue;
            }
            InterlockedExchange(&E->PlugPresent, 1);
            POGO_LOG("plug present: initializing TLMM -> GCC -> QUP SE7 UART (T5 LDO rails assumed on)\n");
            if (!PogoHwInit(&E->Hw)) {
                POGO_LOG("UART init failed; retry in 1000 ms\n");
                PogoSleepMs(E, 1000);
                continue;
            }
            PogoResetSession(E);
            InterlockedIncrement(&E->InitCount);
            PogoDiagAddEvent(&E->Diag,
                             POGO_DIAG_EDGE_PLUG | POGO_DIAG_EDGE_REINIT,
                             (ULONG)E->InitCount, 0, PogoDiagQpc());
            {
                static const UCHAR wake[4] = { 0x7E, 0x7E, 0x7E, 0x7E };
                POGO_LOG("UART initialized; sending 4x0x7E wake\n");
                PogoQueueRaw(E, wake, sizeof(wake));
            }
        }

        if (!PogoHwPlugPresent(&E->Hw)) {
            /* Short debounce: a single glitched sample must not destroy UART state. */
            PogoSleepMs(E, 30);
            if (!PogoHwPlugPresent(&E->Hw)) {
                POGO_LOG("plug absent: purging reports, releasing UART/GCC/WRAP mappings, keeping TLMM sense\n");
                PogoDiagAddEvent(&E->Diag, POGO_DIAG_EDGE_UNPLUG, 0, 0,
                                 PogoDiagQpc());
                InterlockedExchange(&E->PlugPresent, 0);
                PogoPurgeReports(E);
                PogoSendEmptyReports(E);
                PogoWorkerReleaseUart(E);
                PogoDiagFlush(&E->Diag, POGO_DIAG_STOP_UNPLUG);
                PogoSleepMs(E, 50);
                continue;
            }
        }

        {
            ULONG n = PogoHwRead(&E->Hw, buf, sizeof(buf));
            if (n > 0) {
                InterlockedAdd(&E->BytesReceived, (LONG)n);
                PogoParserFeed(&E->Parser, buf, n, PogoOnFrame, E);
            }
        }
        PogoPollTouchBatch(E);
        /* v1.0.0.12: paced PTP output is driven directly by PtpTickTimer
         * callback, never by the worker's UART poll/wait phase. */
        PogoTxDrain(E);
        PogoRepeatTick(E);
        diagPoll++;
        if ((diagPoll & 0xFFFu) == 0u) {
            PogoDiagPollWindow(&E->Diag);
        }
        if (InterlockedExchange(&E->PtpLogPending, 0) != 0) {
            POGO_LOG("PTP feature state: InputMode=%u FunctionSwitch=0x%X gets=%u sets=%u\n",
                     (ULONG)InterlockedCompareExchange(&E->PtpInputMode, 0, 0),
                     (ULONG)InterlockedCompareExchange(&E->PtpFunctionSwitch, 0, 0),
                     (ULONG)InterlockedCompareExchange(&E->PtpFeatureGets, 0, 0),
                     (ULONG)InterlockedCompareExchange(&E->PtpFeatureSets, 0, 0));
        }
        PogoWorkerWaitUs(E, 250);
    }

    POGO_LOG("worker stopping\n");
    KeSetEvent(&E->ThreadStopped, IO_NO_INCREMENT, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS PogoWorkerStart(PPOGO_DEV_EXT E)
{
    NTSTATUS st;

    if (E->ThreadHandle != NULL) {
        return STATUS_SUCCESS;
    }
    InterlockedExchange(&E->StopThread, 0);
    KeClearEvent(&E->ThreadStopped);
    /*
     * Do not pass a custom OBJECT_ATTRIBUTES name here.  An unnamed
     * ObjectAttributes pointer is the documented form; a bare "tb710pogo-rx"
     * thread name makes PsCreateSystemThread return
     * STATUS_OBJECT_NAME_INVALID (0xC0000033).  That left the root device in
     * CM_PROB_FAILED_START / Code 10 on the target.
     */
    st = PsCreateSystemThread(&E->ThreadHandle, THREAD_ALL_ACCESS, NULL,
                              NULL, NULL, PogoWorkerThread, E);
    if (!NT_SUCCESS(st)) {
        POGO_LOG("PsCreateSystemThread failed 0x%08X\n", (ULONG)st);
        E->ThreadHandle = NULL;
        return st;
    }
    return STATUS_SUCCESS;
}

static VOID PogoWorkerStop(PPOGO_DEV_EXT E)
{
    if (E->ThreadHandle == NULL) {
        return;
    }
    InterlockedExchange(&E->StopThread, 1);
    KeWaitForSingleObject(&E->ThreadStopped, Executive, KernelMode, FALSE, NULL);
    (VOID)ZwClose(E->ThreadHandle);
    E->ThreadHandle = NULL;
    InterlockedExchange(&E->StopThread, 0);
}

static VOID PogoUnregisterPower(PPOGO_DEV_EXT E)
{
    if (E->PowerSettingHandle != NULL) {
        (VOID)PoUnregisterPowerSettingCallback(E->PowerSettingHandle);
        E->PowerSettingHandle = NULL;
    }
}

static NTSTATUS PogoPowerSettingCallback(LPCGUID SettingGuid, PVOID Value,
                                         ULONG ValueLength, PVOID Context)
{
    PPOGO_DEV_EXT E = (PPOGO_DEV_EXT)Context;
    ULONG state;

    if (SettingGuid == NULL || Value == NULL || ValueLength < sizeof(ULONG)) {
        return STATUS_SUCCESS;
    }
    state = *(PULONG)Value;
    if (state == 0) {
        static const UCHAR powerOff[] = { 0x6A, 0x03, 0x36, 0x01, 0x01 };
        InterlockedExchange(&E->DisplayOn, 0);
        if (InterlockedCompareExchange(&E->Connected, 0, 0) != 0) {
            PogoQueueCommand(E, powerOff, sizeof(powerOff));
        }
        PogoPurgeReports(E);
        PogoSendEmptyReports(E);
    } else {
        static const UCHAR powerOn[] = { 0x6A, 0x03, 0x36, 0x01, 0x00 };
        static const UCHAR touchOn[] = { 0x6A, 0x03, 0x21, 0x01, 0x01 };
        InterlockedExchange(&E->DisplayOn, 1);
        if (InterlockedCompareExchange(&E->Connected, 0, 0) != 0) {
            PogoQueueCommand(E, powerOn, sizeof(powerOn));
            PogoQueueCommand(E, touchOn, sizeof(touchOn));
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS PogoVhfStart(PPOGO_DEV_EXT E)
{
    KIRQL oldIrql;
    NTSTATUS st;

    if (E->Vhf == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
    if (E->VhfStarted) {
        KeReleaseSpinLock(&E->ReportLock, oldIrql);
        return STATUS_SUCCESS;
    }
    E->VhfStarted = TRUE;
    E->VhfReady = FALSE;
    E->ReportHead = E->ReportTail = E->ReportCount = 0;
    KeReleaseSpinLock(&E->ReportLock, oldIrql);

    st = VhfStart(E->Vhf);
    if (!NT_SUCCESS(st)) {
        oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
        E->VhfStarted = FALSE;
        KeReleaseSpinLock(&E->ReportLock, oldIrql);
        POGO_LOG("VhfStart failed 0x%08X\n", (ULONG)st);
        return st;
    }
    POGO_LOG("VHF started, report descriptor=%u bytes\n", (ULONG)sizeof(g_HidReportDesc));
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* VHF output / feature callbacks                                             */
/* ------------------------------------------------------------------------- */

static VOID PogoEvtVhfWriteReport(PVOID VhfClientContext,
                                  VHFOPERATIONHANDLE VhfOperationHandle,
                                  PVOID VhfOperationContext,
                                  PHID_XFER_PACKET HidTransferPacket)
{
    PPOGO_DEV_EXT E = (PPOGO_DEV_EXT)VhfClientContext;
    NTSTATUS st = STATUS_INVALID_PARAMETER;

    UNREFERENCED_PARAMETER(VhfOperationContext);

    if (E != NULL && HidTransferPacket != NULL &&
        HidTransferPacket->reportBuffer != NULL &&
        HidTransferPacket->reportBufferLen >= 1) {
        const UCHAR *data = HidTransferPacket->reportBuffer;
        ULONG len = HidTransferPacket->reportBufferLen;
        UCHAR leds;
        BOOLEAN isKeyboard = FALSE;

        if (HidTransferPacket->reportId == POGO_REPORT_ID_KEYBOARD ||
            (len >= 2 && data[0] == POGO_REPORT_ID_KEYBOARD)) {
            if (len >= 2 && data[0] == POGO_REPORT_ID_KEYBOARD) {
                data++;
                len--;
            }
            isKeyboard = TRUE;
        }
        if (isKeyboard && len >= 1) {
            UCHAR cmd[5] = { 0x6A, 0x03, 0x27, 0x01, 0x00 };
            leds = data[0];
            InterlockedExchange(&E->CapsLock, (leds & 0x02u) ? 1 : 0);
            cmd[4] = (leds & 0x02u) ? 1u : 0u;
            if (InterlockedCompareExchange(&E->Connected, 0, 0) != 0) {
                PogoQueueCommand(E, cmd, sizeof(cmd));
            }
            st = STATUS_SUCCESS;
        }
    }
    (VOID)VhfAsyncOperationComplete(VhfOperationHandle, st);
}

static VOID PogoEvtVhfGetFeature(PVOID VhfClientContext,
                                 VHFOPERATIONHANDLE VhfOperationHandle,
                                 PVOID VhfOperationContext,
                                 PHID_XFER_PACKET HidTransferPacket)
{
    PPOGO_DEV_EXT E = (PPOGO_DEV_EXT)VhfClientContext;
    UCHAR rid = 0;
    ULONG needed = 0;
    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;

    UNREFERENCED_PARAMETER(VhfOperationContext);

    if (E == NULL || HidTransferPacket == NULL ||
        HidTransferPacket->reportBuffer == NULL ||
        HidTransferPacket->reportBufferLen == 0) {
        (VOID)VhfAsyncOperationComplete(VhfOperationHandle, STATUS_INVALID_PARAMETER);
        return;
    }

    rid = HidTransferPacket->reportId;
    if (rid == 0) {
        rid = HidTransferPacket->reportBuffer[0];
    }
    InterlockedIncrement(&E->PtpFeatureGets);

    switch (rid) {
    case POGO_REPORT_ID_INPUT_MODE:
        needed = 2;
        if (HidTransferPacket->reportBufferLen >= needed) {
            HidTransferPacket->reportBuffer[0] = rid;
            HidTransferPacket->reportBuffer[1] =
                (UCHAR)InterlockedCompareExchange(&E->PtpInputMode, 0, 0);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;

    case POGO_REPORT_ID_DEVICE_CAPS:
        needed = 3;
        if (HidTransferPacket->reportBufferLen >= needed) {
            HidTransferPacket->reportBuffer[0] = rid;
            HidTransferPacket->reportBuffer[1] = POGO_TOUCH_FINGER_MAX;
            HidTransferPacket->reportBuffer[2] = POGO_PTP_BUTTON_TYPE_CLICKPAD;
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;

    case POGO_REPORT_ID_FUNCTION_SW:
        needed = 2;
        if (HidTransferPacket->reportBufferLen >= needed) {
            HidTransferPacket->reportBuffer[0] = rid;
            HidTransferPacket->reportBuffer[1] =
                (UCHAR)InterlockedCompareExchange(&E->PtpFunctionSwitch, 0, 0);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;

    case POGO_REPORT_ID_PTPHQA:
        needed = 257;
        if (HidTransferPacket->reportBufferLen >= needed) {
            HidTransferPacket->reportBuffer[0] = rid;
            memcpy(HidTransferPacket->reportBuffer + 1, g_PogoPtpThqaBlob,
                   sizeof(g_PogoPtpThqaBlob));
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;

    default:
        needed = 0;
        st = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    if (NT_SUCCESS(st)) {
        HidTransferPacket->reportBufferLen = needed;
    }
    (VOID)VhfAsyncOperationComplete(VhfOperationHandle, st);
}

static VOID PogoEvtVhfSetFeature(PVOID VhfClientContext,
                                 VHFOPERATIONHANDLE VhfOperationHandle,
                                 PVOID VhfOperationContext,
                                 PHID_XFER_PACKET HidTransferPacket)
{
    PPOGO_DEV_EXT E = (PPOGO_DEV_EXT)VhfClientContext;
    const UCHAR *data;
    ULONG dataLen;
    UCHAR rid;
    NTSTATUS st = STATUS_INVALID_PARAMETER;

    UNREFERENCED_PARAMETER(VhfOperationContext);

    if (E == NULL || HidTransferPacket == NULL ||
        HidTransferPacket->reportBuffer == NULL ||
        HidTransferPacket->reportBufferLen < 2) {
        (VOID)VhfAsyncOperationComplete(VhfOperationHandle, STATUS_INVALID_PARAMETER);
        return;
    }

    data = HidTransferPacket->reportBuffer;
    dataLen = HidTransferPacket->reportBufferLen;
    rid = HidTransferPacket->reportId;
    if (rid == 0) {
        rid = data[0];
    }
    if (dataLen >= 2 && data[0] == rid) {
        data++;
        dataLen--;
    }
    InterlockedIncrement(&E->PtpFeatureSets);

    switch (rid) {
    case POGO_REPORT_ID_INPUT_MODE:
        if (dataLen >= 1 && data[0] <= 4) {
            LONG oldMode = InterlockedCompareExchange(&E->PtpInputMode, 0, 0);
            InterlockedExchange(&E->PtpInputMode, data[0]);
            PogoDiagAddEvent(&E->Diag, POGO_DIAG_EDGE_INPUT_MODE,
                             (ULONG)oldMode, (ULONG)data[0], PogoDiagQpc());
            InterlockedExchange(&E->PtpLogPending, 1);
            POGO_LOG("PTP SetFeature: Input Mode=%u (Windows PTP collection is 3)\n",
                     (ULONG)data[0]);
            st = STATUS_SUCCESS;
        }
        break;

    case POGO_REPORT_ID_FUNCTION_SW:
        if (dataLen >= 1) {
            LONG oldSwitch = InterlockedCompareExchange(&E->PtpFunctionSwitch, 0, 0);
            InterlockedExchange(&E->PtpFunctionSwitch, data[0] & 0x3u);
            PogoDiagAddEvent(&E->Diag, POGO_DIAG_EDGE_FUNC_SWITCH,
                             (ULONG)oldSwitch, (ULONG)(data[0] & 0x3u),
                             PogoDiagQpc());
            InterlockedExchange(&E->PtpLogPending, 1);
            POGO_LOG("PTP SetFeature: Function Switch=0x%X\n", (ULONG)(data[0] & 0x3u));
            st = STATUS_SUCCESS;
        }
        break;

    case POGO_REPORT_ID_DEVICE_CAPS:
    case POGO_REPORT_ID_PTPHQA:
        st = STATUS_INVALID_DEVICE_REQUEST; /* read-only feature reports */
        break;

    default:
        break;
    }
    (VOID)VhfAsyncOperationComplete(VhfOperationHandle, st);
}

/* ------------------------------------------------------------------------- */
/* WDF plumbing                                                               */
/* ------------------------------------------------------------------------- */

static NTSTATUS PogoEvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    PPOGO_DEV_EXT E = PogoGetContext(Device);
    NTSTATUS st;

    UNREFERENCED_PARAMETER(PreviousState);
    POGO_LOG("D0Entry: starting/resuming Pogo\n");
    PogoResetPtpScan(E);
    PogoResetTouchLifecycle(E);
    PogoResetTouchBatch(E);
    PogoPtpSchedulerReset(E, TRUE);
    PogoButtonDebounceResetDriver(E);
    PogoDiagAddEvent(&E->Diag, POGO_DIAG_EDGE_REINIT, 0, 0, PogoDiagQpc());

    st = PogoVhfStart(E);
    if (!NT_SUCCESS(st)) {
        return st;
    }
    E->D0Active = TRUE;

    st = PoRegisterPowerSettingCallback(E->DeviceObject, &g_ConsoleDisplayState,
                                        PogoPowerSettingCallback, E,
                                        &E->PowerSettingHandle);
    if (!NT_SUCCESS(st)) {
        POGO_LOG("PoRegisterPowerSettingCallback failed 0x%08X\n", (ULONG)st);
        E->PowerSettingHandle = NULL;
    }

    st = PogoWorkerStart(E);
    if (!NT_SUCCESS(st)) {
        PogoUnregisterPower(E);
        E->D0Active = FALSE;
        return st;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS PogoEvtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    PPOGO_DEV_EXT E = PogoGetContext(Device);

    UNREFERENCED_PARAMETER(TargetState);
    POGO_LOG("D0Exit: stopping worker, releasing UART and TLMM; VHF stays created for resume re-init\n");
    PogoUnregisterPower(E);
    PogoWorkerStop(E);
    PogoHwCleanup(&E->Hw);
    PogoHwSenseCleanup(&E->Hw);
    PogoPurgeReports(E);
    PogoSendEmptyReports(E);
    PogoDiagFlush(&E->Diag, POGO_DIAG_STOP_CLEANUP);
    InterlockedExchange(&E->Connected, 0);
    InterlockedExchange(&E->PlugPresent, 0);
    E->D0Active = FALSE;
    POGO_LOG("D0Exit complete: frames=%u bytes=%u key=%u consumer=%u touch=%u inits=%u detaches=%u submitted=%u dropped=%u submitFail=%u\n",
             (ULONG)E->FramesReceived, (ULONG)E->BytesReceived,
             (ULONG)E->KeyboardFrames, (ULONG)E->ConsumerFrames,
             (ULONG)E->TouchFrames, (ULONG)E->InitCount,
             (ULONG)E->DetachCount, (ULONG)E->ReportsSubmitted,
             (ULONG)E->DroppedReports, (ULONG)E->ReportSubmitFailures);
    return STATUS_SUCCESS;
}

static VOID PogoEvtDeviceCleanup(WDFOBJECT DeviceObject)
{
    WDFDEVICE Device = (WDFDEVICE)DeviceObject;
    PPOGO_DEV_EXT E = PogoGetContext(Device);
    VHFHANDLE vhf;
    KIRQL oldIrql;

    POGO_LOG("device cleanup: stopping worker and deleting VHF\n");
    PogoUnregisterPower(E);
    PogoWorkerStop(E);

    oldIrql = KeAcquireSpinLockRaiseToDpc(&E->ReportLock);
    E->VhfStarted = FALSE;
    vhf = E->Vhf;
    KeReleaseSpinLock(&E->ReportLock, oldIrql);
    if (vhf != NULL) {
        VhfDelete(vhf, TRUE);
        E->Vhf = NULL;
    }
    PogoHwCleanup(&E->Hw);
    PogoHwSenseCleanup(&E->Hw);
    if (E->PtpTickTimer != NULL) {
        (VOID)ExDeleteTimer(E->PtpTickTimer, TRUE, TRUE, NULL);
        E->PtpTickTimer = NULL;
    }
    if (E->PollTimer != NULL) {
        (VOID)ExDeleteTimer(E->PollTimer, TRUE, TRUE, NULL);
        E->PollTimer = NULL;
    }
    if (E->TimerResSet) {
        (VOID)ExSetTimerResolution(10000u, FALSE);
        E->TimerResSet = FALSE;
    }
    InterlockedExchange(&E->Connected, 0);
    E->D0Active = FALSE;
    PogoDiagFlush(&E->Diag, POGO_DIAG_STOP_CLEANUP);
    PogoDiagCleanup(&E->Diag);
}

static NTSTATUS PogoEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDFDEVICE device;
    PPOGO_DEV_EXT E;
    VHF_CONFIG vcfg;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDeviceD0Entry = PogoEvtD0Entry;
    pnp.EvtDeviceD0Exit = PogoEvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);
    WdfDeviceInitSetPowerPolicyOwnership(DeviceInit, TRUE);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, POGO_DEV_EXT);
    attributes.EvtCleanupCallback = PogoEvtDeviceCleanup;
    attributes.ExecutionLevel = WdfExecutionLevelPassive;
    st = WdfDeviceCreate(&DeviceInit, &attributes, &device);
    if (!NT_SUCCESS(st)) {
        POGO_LOG("WdfDeviceCreate failed 0x%08X\n", (ULONG)st);
        return st;
    }

    E = PogoGetContext(device);
    RtlZeroMemory(E, sizeof(*E));
    E->Device = device;
    E->DeviceObject = WdfDeviceWdmGetDeviceObject(device);
    E->DisplayOn = 1;
    E->PtpFunctionSwitch = 0x3;
    KeInitializeSpinLock(&E->ReportLock);
    KeInitializeSpinLock(&E->TxLock);
    KeInitializeSpinLock(&E->PtpScanLock);
    KeInitializeSpinLock(&E->TouchStateLock);
    KeInitializeSpinLock(&E->PtpSched.Lock);
    KeInitializeSpinLock(&E->ButtonDebounceLock);
    PogoButtonDebounceInit(&E->ButtonDebounce);
    KeInitializeEvent(&E->ThreadStopped, NotificationEvent, FALSE);
    KeInitializeEvent(&E->PollTimerEvent, NotificationEvent, FALSE);
    st = PogoDiagInitialize(&E->Diag);
    if (!NT_SUCCESS(st)) {
        POGO_LOG("TOUCHDIAG initialization failed 0x%08X; continuing without ring\n",
                 (ULONG)st);
    } else {
        E->Diag.PrevInputMode = E->PtpInputMode;
        E->Diag.PrevFunctionSwitch = E->PtpFunctionSwitch;
        POGO_LOG("TOUCHDIAG v1.0.0.18 armed: ReleaseCountPolicy=CANONICAL_COUNTED_TIP0_PACED_125HZ Tip0FlagsPolicy=CONFIDENCE1_TIP0 RemovalLayout=ACTIVE_ONLY_NO_RETAINED_TIP0 EmptyFollowupPolicy=SKIP_COUNT0_REMOVAL_FULL_LIFT FifoPolicy=STRICT_ENQUEUE_FIFO_HEAD_ONLY CriticalUse=ANTI_EVICTION_ONLY ButtonDebounce=30ms PtpGeometry=CM_EXP_M2_PMAX870x490_LOGICAL3211x1879_SCAN_PMAX65535: direct high-res 8ms tick, ring capacity=%u records, window=%u ms after first 0x13, log=C:\\Windows\\tb710pogo_diag.log\n",
                 E->Diag.Capacity, POGO_DIAG_WINDOW_MS);
    }
    E->PollTimer = ExAllocateTimer(PogoPollTimerCallback, E,
                                   EX_TIMER_HIGH_RESOLUTION);
    if (E->PollTimer != NULL) {
        InterlockedExchange(&E->Diag.PollTimerHighRes, 1);
        POGO_LOG("worker wait: EX_TIMER_HIGH_RESOLUTION one-shot timer active (250us poll)\n");
    } else {
        (VOID)ExSetTimerResolution(10000u, TRUE);
        E->TimerResSet = TRUE;
        POGO_LOG("worker wait: ExAllocateTimer failed; fallback ExSetTimerResolution(1ms)\n");
    }
    /*
     * v1.0.0.12: dedicated high-resolution 8ms PTP tick timer.  Its callback
     * directly builds/dispatches one report per tick, so the paced output is
     * completely independent of the worker's 250us poll-wait/event phase.
     */
    E->PtpTickTimer = ExAllocateTimer(PogoPtpTickCallback, E,
                                      EX_TIMER_HIGH_RESOLUTION);
    if (E->PtpTickTimer != NULL) {
        EXT_SET_PARAMETERS tickParams;
        ULONGLONG nowTick = PogoDiagQpc();
        ULONGLONG tickFreq = E->Diag.QpcFreq != 0 ? E->Diag.QpcFreq : 10000000ULL;
        ULONGLONG tickPeriod = tickFreq / 125ULL;
        ULONGLONG rel100ns = (tickPeriod * 10000000ULL) / tickFreq;
        E->PtpTickNextDueQpc = nowTick + tickPeriod;
        tickParams.Version = 0u;
        tickParams.Reserved = 0u;
        tickParams.NoWakeTolerance = 0LL;
        if (rel100ns == 0) rel100ns = 80000ULL;
        if (ExSetTimer(E->PtpTickTimer, -(LONGLONG)rel100ns, 0LL,
                       &tickParams)) {
            InterlockedExchange(&E->Diag.PtpTickTimerHighRes, 1);
            POGO_LOG("PTP tick: EX_TIMER_HIGH_RESOLUTION direct 8ms callback active (period_qpc=%I64u)\n",
                     tickPeriod);
        } else {
            POGO_LOG("PTP tick: initial ExSetTimer failed\n");
        }
    } else {
        POGO_LOG("PTP tick: ExAllocateTimer(EX_TIMER_HIGH_RESOLUTION) failed\n");
    }
    /*
     * v1.0.0.8: UART bursts are closed after 1 ms without another 0x13 frame.
     * QPC frequency is always available even if the large diagnostic ring
     * allocation failed (PogoDiagInitialize fills it before allocating).
     */
    E->TouchBatchQuietTicks =
        (E->Diag.QpcFreq / 1000ULL) * POGO_TOUCH_BATCH_QUIET_MS;
    if (E->TouchBatchQuietTicks == 0) {
        E->TouchBatchQuietTicks = 1;
    }
    PogoResetTouchBatch(E);

    VHF_CONFIG_INIT(&vcfg, E->DeviceObject,
                    (USHORT)sizeof(g_HidReportDesc), (PUCHAR)g_HidReportDesc);
    vcfg.VendorID = POGO_VID;
    vcfg.ProductID = POGO_PID;
    vcfg.VersionNumber = POGO_VERSION;
    vcfg.VhfClientContext = E;
    vcfg.EvtVhfReadyForNextReadReport = PogoEvtVhfReady;
    vcfg.EvtVhfAsyncOperationWriteReport = PogoEvtVhfWriteReport;
    vcfg.EvtVhfAsyncOperationGetFeature = PogoEvtVhfGetFeature;
    vcfg.EvtVhfAsyncOperationSetFeature = PogoEvtVhfSetFeature;
    st = VhfCreate(&vcfg, &E->Vhf);
    if (!NT_SUCCESS(st)) {
        POGO_LOG("VhfCreate failed 0x%08X\n", (ULONG)st);
        return st;
    }
    POGO_LOG("AddDevice: WDF device created, VHF created, descriptor=%u bytes, VID:PID=%04X:%04X\n",
             (ULONG)sizeof(g_HidReportDesc), POGO_VID, POGO_PID);
    return STATUS_SUCCESS;
}

static VOID PogoEvtDriverCleanup(WDFOBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    PogoLogCleanup();
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    WDF_OBJECT_ATTRIBUTES attributes;

    PogoLogInitialize();
    POGO_LOG("DriverEntry: root-enumerated KMDF+VHF build; T5 boot_a owns PM8550B LDO rails\n");

    WDF_DRIVER_CONFIG_INIT(&config, PogoEvtDeviceAdd);
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.EvtCleanupCallback = PogoEvtDriverCleanup;
    return WdfDriverCreate(DriverObject, RegistryPath, &attributes, &config, WDF_NO_HANDLE);
}
