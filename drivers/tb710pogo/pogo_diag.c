/*
 * Buffered touchpad diagnostic ring for v1.0.0.18: v1.0.0.16 strict FIFO and
 * v1.0.0.17 physical geometry; full-lift count0 removal is suppressed.
 *
 * No per-frame file I/O: records are copied into a preallocated nonpaged ring.
 * PogoDiagFlush() is called at the end of the window and writes the complete
 * chronological ring to C:\Windows\tb710pogo_diag.log.
 */
#include "pogo_diag.h"
#include "pogo_proto.h"
#include "pogo_touch.h"
#include <ntstrsafe.h>
#include "pogo_log.h"

/*
 * This driver intentionally targets the pinned NTDDI_VERSION used by the
 * project (older than the WDK header's ExAllocatePool2 guard).  The target is
 * Windows 11 ARM64 and ntoskrnl exports ExAllocatePool2; declare the prototype
 * explicitly just as the project's other older-NTDDI drivers do.
 */
NTKERNELAPI PVOID NTAPI ExAllocatePool2(POOL_FLAGS Flags, SIZE_T NumberOfBytes,
                                        ULONG Tag);

#define POGO_DIAG_TAG             'iGDT'
#define POGO_DIAG_WRITE_BUF       32768u
#define POGO_DIAG_LINE            1536u

typedef struct _POGO_DIAG_WRITER {
    HANDLE File;
    UCHAR *Buf;
    ULONG Cap;
    ULONG Used;
    NTSTATUS Status;
} POGO_DIAG_WRITER, *PPOGO_DIAG_WRITER;

ULONGLONG PogoDiagQpc(VOID)
{
    return (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;
}

static ULONGLONG PogoDiagUs(ULONGLONG Qpc, ULONGLONG Freq)
{
    if (Freq == 0) {
        return 0;
    }
    /* Split to avoid overflowing Qpc*1000000 on long uptimes. */
    return (Qpc / Freq) * 1000000ULL +
           ((Qpc % Freq) * 1000000ULL) / Freq;
}

static ULONGLONG PogoDiagDeltaUs(ULONGLONG Later, ULONGLONG Earlier,
                                 ULONGLONG Freq)
{
    if (Later < Earlier) {
        return 0;
    }
    return PogoDiagUs(Later - Earlier, Freq);
}

static VOID PogoDiagHex(char *Out, ULONG OutChars, const UCHAR *Data, ULONG Len)
{
    static const char digits[] = "0123456789ABCDEF";
    ULONG i, n = 0;
    if (Out == NULL || OutChars == 0) {
        return;
    }
    if (Data == NULL) {
        Len = 0;
    }
    for (i = 0; i < Len && n + 2 < OutChars; i++) {
        Out[n++] = digits[Data[i] >> 4];
        Out[n++] = digits[Data[i] & 0x0Fu];
    }
    Out[n] = 0;
}

static ULONG PogoDiagAppendFmt(char *Buf, ULONG Cap, ULONG Used,
                               _In_z_ _Printf_format_string_ PCSTR Format, ...)
{
    va_list args;
    size_t len = 0;
    if (Used >= Cap) {
        return Used;
    }
    va_start(args, Format);
    (VOID)RtlStringCbVPrintfA(Buf + Used, Cap - Used, Format, args);
    va_end(args);
    (VOID)RtlStringCbLengthA(Buf + Used, Cap - Used, &len);
    return Used + (ULONG)len;
}

static VOID PogoDiagAppendWord(char *Out, ULONG Cap, ULONG *Used, PCSTR Word)
{
    if (*Used >= Cap) {
        return;
    }
    if (*Used != 0 && *Used + 1 < Cap) {
        Out[(*Used)++] = ',';
    }
    *Used = PogoDiagAppendFmt(Out, Cap, *Used, "%s", Word);
}

static VOID PogoDiagEdgeNames(ULONG Flags, char *Out, ULONG Cap)
{
    ULONG used = 0, i;
    Out[0] = 0;
    for (i = 0; i < 4; i++) {
        char word[24];
        if (Flags & POGO_DIAG_EDGE_TIP_DOWN(i)) {
            (VOID)RtlStringCbPrintfA(word, sizeof(word), "tip_down%u", i);
            PogoDiagAppendWord(Out, Cap, &used, word);
        }
        if (Flags & POGO_DIAG_EDGE_TIP_UP(i)) {
            (VOID)RtlStringCbPrintfA(word, sizeof(word), "tip_up%u", i);
            PogoDiagAppendWord(Out, Cap, &used, word);
        }
        if (Flags & POGO_DIAG_EDGE_ID_CHG(i)) {
            (VOID)RtlStringCbPrintfA(word, sizeof(word), "id_chg%u", i);
            PogoDiagAppendWord(Out, Cap, &used, word);
        }
    }
    if (Flags & POGO_DIAG_EDGE_COUNT_CHG) PogoDiagAppendWord(Out, Cap, &used, "count_chg");
    if (Flags & POGO_DIAG_EDGE_BUTTON1_DOWN) PogoDiagAppendWord(Out, Cap, &used, "btn1_down");
    if (Flags & POGO_DIAG_EDGE_BUTTON1_UP) PogoDiagAppendWord(Out, Cap, &used, "btn1_up");
    if (Flags & POGO_DIAG_EDGE_BUTTON2_DOWN) PogoDiagAppendWord(Out, Cap, &used, "btn2_down");
    if (Flags & POGO_DIAG_EDGE_BUTTON2_UP) PogoDiagAppendWord(Out, Cap, &used, "btn2_up");
    if (Flags & POGO_DIAG_EDGE_INPUT_MODE) PogoDiagAppendWord(Out, Cap, &used, "input_mode");
    if (Flags & POGO_DIAG_EDGE_FUNC_SWITCH) PogoDiagAppendWord(Out, Cap, &used, "func_switch");
    if (Flags & POGO_DIAG_EDGE_PLUG) PogoDiagAppendWord(Out, Cap, &used, "plug");
    if (Flags & POGO_DIAG_EDGE_UNPLUG) PogoDiagAppendWord(Out, Cap, &used, "unplug");
    if (Flags & POGO_DIAG_EDGE_REINIT) PogoDiagAppendWord(Out, Cap, &used, "reinit");
    if (Flags & POGO_DIAG_EDGE_FIRST_REPORT) PogoDiagAppendWord(Out, Cap, &used, "first_report");
    if (Flags & POGO_DIAG_EDGE_REJECT) PogoDiagAppendWord(Out, Cap, &used, "reject");
    if (Flags & POGO_DIAG_EDGE_PURGED) PogoDiagAppendWord(Out, Cap, &used, "purged");
    if (Flags & POGO_DIAG_EDGE_QUEUE_FULL) PogoDiagAppendWord(Out, Cap, &used, "queue_full");
    if (Flags & POGO_DIAG_EDGE_SCAN_STALE) PogoDiagAppendWord(Out, Cap, &used, "scan_stale");
    if (Flags & POGO_DIAG_EDGE_SCAN_STALE_CONTACT)
        PogoDiagAppendWord(Out, Cap, &used, "scan_stale_contact");
    if (Flags & POGO_DIAG_EDGE_RELEASE_FRAME)
        PogoDiagAppendWord(Out, Cap, &used, "release_frame");
    if (Flags & POGO_DIAG_EDGE_FOLLOWUP)
        PogoDiagAppendWord(Out, Cap, &used, "followup_frame");
    if (Flags & POGO_DIAG_EDGE_REPEAT_SNAPSHOT)
        PogoDiagAppendWord(Out, Cap, &used, "repeat_snapshot");
    if (used == 0) {
        (VOID)RtlStringCbPrintfA(Out, Cap, "none");
    }
}

static PCSTR PogoDiagStopName(ULONG Reason)
{
    switch (Reason) {
    case POGO_DIAG_STOP_DURATION: return "duration_60s";
    case POGO_DIAG_STOP_UNPLUG: return "unplug";
    case POGO_DIAG_STOP_CLEANUP: return "cleanup";
    case POGO_DIAG_STOP_NO_WINDOW: return "no_window";
    default: return "unknown";
    }
}

static PCSTR PogoDiagTickReasonName(ULONG Reason)
{
    switch (Reason) {
    case POGO_DIAG_TICK_DISPATCHED: return "dispatched";
    case POGO_DIAG_TICK_DISPATCH_WAIT_READY: return "dispatched_wait_vhf_ready";
    case POGO_DIAG_TICK_EMPTY_IDLE: return "empty_idle";
    case POGO_DIAG_TICK_BLOCKED_INFLIGHT: return "blocked_prev_inflight";
    case POGO_DIAG_TICK_VHF_NOT_STARTED: return "vhf_not_started";
    case POGO_DIAG_TICK_BUTTON_PENDING: return "button_pending_wait";
    default: return "unknown";
    }
}

static PCSTR PogoDiagTickKindName(ULONG Kind)
{
    switch (Kind) {
    case 1u: return "raw";
    case 2u: return "removal";
    case 3u: return "repeat";
    default: return "none";
    }
}

static PCSTR PogoDiagSubmitName(ULONG State)
{
    switch (State) {
    case POGO_DIAG_SUBMIT_PENDING: return "PENDING";
    case POGO_DIAG_SUBMIT_OK: return "OK";
    case POGO_DIAG_SUBMIT_RETRY_WAIT: return "RETRY_WAIT";
    case POGO_DIAG_SUBMIT_PURGED: return "PURGED";
    case POGO_DIAG_SUBMIT_QUEUE_DROPPED: return "QUEUE_DROPPED";
    default: return "UNKNOWN";
    }
}

static PCSTR PogoDiagRejectName(ULONG Reason)
{
    switch (Reason) {
    case POGO_DIAG_REJECT_NONE: return "none";
    case POGO_DIAG_REJECT_SHORT_HDR: return "short_or_zero_hdr";
    case POGO_DIAG_REJECT_FINGERS_HIGH: return "fingers_gt_4";
    case POGO_DIAG_REJECT_LEN_SHORT: return "len_lt_3_plus_5_fingers";
    default: return "unknown";
    }
}

NTSTATUS PogoDiagInitialize(PPOGO_DIAG_STATE Diag)
{
    SIZE_T bytes;
    LARGE_INTEGER freq;

    RtlZeroMemory(Diag, sizeof(*Diag));
    /* Passing &freq asks Windows for the QPC frequency; the return value is the
     * current QPC tick count.  Keep the frequency separately for every dump. */
    (VOID)KeQueryPerformanceCounter(&freq);
    Diag->QpcFreq = (freq.QuadPart > 0) ? (ULONGLONG)freq.QuadPart : 1ULL;
    KeInitializeSpinLock(&Diag->Lock);
    Diag->Capacity = POGO_DIAG_RECORD_CAP;
    bytes = sizeof(POGO_DIAG_RECORD) * (SIZE_T)Diag->Capacity;
    Diag->Records = (PPOGO_DIAG_RECORD)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                       bytes, POGO_DIAG_TAG);
    if (Diag->Records == NULL) {
        Diag->Capacity = 0;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(Diag->Records, bytes);
    Diag->Initialized = TRUE;
    return STATUS_SUCCESS;
}

VOID PogoDiagCleanup(PPOGO_DIAG_STATE Diag)
{
    if (Diag->Records != NULL) {
        ExFreePoolWithTag(Diag->Records, POGO_DIAG_TAG);
        Diag->Records = NULL;
    }
    Diag->Capacity = 0;
    Diag->Initialized = FALSE;
}

static ULONG PogoDiagPutLocked(PPOGO_DIAG_STATE Diag, const POGO_DIAG_RECORD *Rec)
{
    ULONG slot;
    if (!Diag->Initialized || Diag->Records == NULL || Diag->Capacity == 0 ||
        Diag->Done) {
        return POGO_DIAG_NO_SLOT;
    }
    if (Diag->Count == Diag->Capacity) {
        Diag->Head = (Diag->Head + 1u) % Diag->Capacity;
        Diag->Count--;
        Diag->RingDrops++;
    }
    slot = Diag->Head;
    Diag->Records[slot] = *Rec;
    Diag->Head = (Diag->Head + 1u) % Diag->Capacity;
    Diag->Count++;
    return slot;
}

ULONG PogoDiagAddFrame(PPOGO_DIAG_STATE Diag, POGO_DIAG_RECORD *Rec)
{
    KIRQL oldIrql;
    ULONG slot, edge = 0, i;
    UCHAR oldTipMask = 0, newTipMask = 0;
    UCHAR oldCount = 0, newCount = 0, oldButtons = 0, newButtons = 0;

    if (Diag == NULL || Rec == NULL) {
        return POGO_DIAG_NO_SLOT;
    }
    oldIrql = KeAcquireSpinLockRaiseToDpc(&Diag->Lock);
    if (!Diag->Initialized || Diag->Records == NULL || Diag->Done ||
        Diag->Capacity == 0) {
        KeReleaseSpinLock(&Diag->Lock, oldIrql);
        return POGO_DIAG_NO_SLOT;
    }
    if (Rec->Kind == POGO_DIAG_KIND_TICK) {
        /* Tick records are diagnostics only: never start the touch window,
         * never alter PrevReport/ReportSeq/contact-edge state.  They are
         * recorded only after the first real raw report opened the window. */
        if (!Diag->WindowStarted) {
            KeReleaseSpinLock(&Diag->Lock, oldIrql);
            return POGO_DIAG_NO_SLOT;
        }
        Rec->Seq = ++Diag->NextSeq;
        slot = PogoDiagPutLocked(Diag, Rec);
        KeReleaseSpinLock(&Diag->Lock, oldIrql);
        return slot;
    }
    if (!Diag->WindowStarted && Rec->FrameSeq != 0) {
        Diag->WindowStarted = TRUE;
        Diag->WindowStartQpc = Rec->QpcRecv;
        Diag->SubmittedPtpSeen = FALSE;
        Diag->SubmittedLastScanUw = 0;
        RtlZeroMemory(Diag->SubmittedLastReport,
                      sizeof(Diag->SubmittedLastReport));
        Diag->SubmittedPtpCount = 0;
        Diag->SubmitScanEqualCount = 0;
        Diag->SubmitScanBackwardCount = 0;
        Diag->SubmitScanStaleContactChangeCount = 0;
        Diag->SubmitScanEqualContactChangeCount = 0;
        Diag->SubmitScanBackwardContactChangeCount = 0;
        Diag->SubmitContactStateChanges = 0;
    }
    Rec->Kind = POGO_DIAG_KIND_FRAME;
    if (Rec->ReportValid) {
        Rec->ReportSeq = ++Diag->NextReportSeq;
        for (i = 0; i < 4; i++) {
            /*
             * v1.0.0.6 report blocks are in RAWPT order; the contact identity
             * is the Contact ID field, not the positional block index.  Key
             * the diagnostic tip masks by Contact ID so a legitimate parallel
             * slot shift (e.g. id1 remains but moves to block 0 after id0
             * lifts) is not logged as a false tip up/down pair.
             */
            UCHAR nf = Rec->Report[1u + 6u * i];
            UCHAR nid = Rec->Report[2u + 6u * i];
            UCHAR of = Diag->PrevReport[1u + 6u * i];
            UCHAR oid = Diag->PrevReport[2u + 6u * i];
            if ((nf & 0x02u) && nid < POGO_TOUCH_FINGER_MAX)
                newTipMask |= (UCHAR)(1u << nid);
            if (Diag->PrevReportValid && (of & 0x02u) &&
                oid < POGO_TOUCH_FINGER_MAX)
                oldTipMask |= (UCHAR)(1u << oid);
        }
        newCount = Rec->Report[27];
        oldCount = Diag->PrevReportValid ? Diag->PrevReport[27] : 0;
        newButtons = (UCHAR)(Rec->Report[28] & 0x3u);
        oldButtons = Diag->PrevReportValid ?
                     (UCHAR)(Diag->PrevReport[28] & 0x3u) : 0;
        if (!Diag->PrevReportValid) edge |= POGO_DIAG_EDGE_FIRST_REPORT;
        for (i = 0; i < 4; i++) {
            UCHAR bit = (UCHAR)(1u << i);
            if ((newTipMask & bit) && !(oldTipMask & bit))
                edge |= POGO_DIAG_EDGE_TIP_DOWN(i);
            if (!(newTipMask & bit) && (oldTipMask & bit))
                edge |= POGO_DIAG_EDGE_TIP_UP(i);
        }
        if (newCount != oldCount) edge |= POGO_DIAG_EDGE_COUNT_CHG;
        if ((newButtons & 1u) && !(oldButtons & 1u)) edge |= POGO_DIAG_EDGE_BUTTON1_DOWN;
        if (!(newButtons & 1u) && (oldButtons & 1u)) edge |= POGO_DIAG_EDGE_BUTTON1_UP;
        if ((newButtons & 2u) && !(oldButtons & 2u)) edge |= POGO_DIAG_EDGE_BUTTON2_DOWN;
        if (!(newButtons & 2u) && (oldButtons & 2u)) edge |= POGO_DIAG_EDGE_BUTTON2_UP;
        RtlCopyMemory(Diag->PrevReport, Rec->Report, POGO_DIAG_REPORT_BYTES);
        Diag->PrevReportValid = TRUE;
    } else {
        Rec->ReportSeq = 0;
        if (Rec->Reject != POGO_DIAG_REJECT_NONE) edge |= POGO_DIAG_EDGE_REJECT;
    }
    Rec->EdgeFlags |= edge;
    Rec->Seq = ++Diag->NextSeq;
    slot = PogoDiagPutLocked(Diag, Rec);
    KeReleaseSpinLock(&Diag->Lock, oldIrql);
    return slot;
}

/*
 * "Contact state" for the submission audit excludes ScanTime (25..26) and
 * report-level buttons (28).  Bytes 0..24 contain every slot's flags
 * (Confidence/Tip), Contact ID, X and Y; byte 27 is Contact Count.
 */
static BOOLEAN PogoDiagContactStateEqual(const UCHAR *A, const UCHAR *B)
{
    ULONG i;
    for (i = 0; i <= 24u; i++) {
        if (A[i] != B[i]) {
            return FALSE;
        }
    }
    return A[27] == B[27] ? TRUE : FALSE;
}

VOID PogoDiagAddEvent(PPOGO_DIAG_STATE Diag, ULONG EdgeFlags, ULONG Arg1,
                      ULONG Arg2, ULONGLONG QpcRecv)
{
    KIRQL oldIrql;
    POGO_DIAG_RECORD rec;

    if (Diag == NULL) {
        return;
    }
    RtlZeroMemory(&rec, sizeof(rec));
    rec.Kind = POGO_DIAG_KIND_EVENT;
    rec.QpcRecv = QpcRecv;
    rec.EdgeFlags = EdgeFlags;
    rec.Arg1 = Arg1;
    rec.Arg2 = Arg2;

    oldIrql = KeAcquireSpinLockRaiseToDpc(&Diag->Lock);
    if (!Diag->Initialized || Diag->Records == NULL || Diag->Done ||
        Diag->Capacity == 0) {
        KeReleaseSpinLock(&Diag->Lock, oldIrql);
        return;
    }
    rec.InputMode = Diag->PrevInputMode;
    rec.FunctionSwitch = Diag->PrevFunctionSwitch;
    if (EdgeFlags & POGO_DIAG_EDGE_INPUT_MODE) {
        Diag->PrevInputMode = (LONG)Arg2;
    }
    if (EdgeFlags & POGO_DIAG_EDGE_FUNC_SWITCH) {
        Diag->PrevFunctionSwitch = (LONG)Arg2;
    }
    /* A re-enumeration starts a fresh report history.  UNPLUG deliberately keeps
     * the previous report so the final synthetic all-zero report shows Tip 1->0. */
    if (EdgeFlags & (POGO_DIAG_EDGE_REINIT | POGO_DIAG_EDGE_PLUG)) {
        Diag->PrevReportValid = FALSE;
        RtlZeroMemory(Diag->PrevReport, sizeof(Diag->PrevReport));
    }
    rec.Seq = ++Diag->NextSeq;
    (VOID)PogoDiagPutLocked(Diag, &rec);
    KeReleaseSpinLock(&Diag->Lock, oldIrql);
}

static POGO_DIAG_RECORD *PogoDiagFindLocked(PPOGO_DIAG_STATE Diag, ULONG Slot,
                                            ULONG Seq)
{
    if (Diag == NULL || Diag->Records == NULL || Diag->Capacity == 0 ||
        Slot >= Diag->Capacity || Seq == 0) {
        return NULL;
    }
    if (Diag->Records[Slot].Seq != Seq) {
        return NULL;
    }
    return &Diag->Records[Slot];
}

VOID PogoDiagSetQueue(PPOGO_DIAG_STATE Diag, ULONG Slot, ULONG Seq,
                      ULONG QueueBefore, ULONG QueueAfter)
{
    KIRQL oldIrql;
    POGO_DIAG_RECORD *rec;
    oldIrql = KeAcquireSpinLockRaiseToDpc(&Diag->Lock);
    if (Diag->Done) {
        KeReleaseSpinLock(&Diag->Lock, oldIrql);
        return;
    }
    rec = PogoDiagFindLocked(Diag, Slot, Seq);
    if (rec != NULL) {
        rec->QueueBefore = QueueBefore;
        rec->QueueAfter = QueueAfter;
    }
    KeReleaseSpinLock(&Diag->Lock, oldIrql);
}

VOID PogoDiagNoteAttempt(PPOGO_DIAG_STATE Diag, ULONG Slot, ULONG Seq,
                         NTSTATUS Status, ULONGLONG QpcBeforeCall,
                         ULONGLONG QpcAfterCall, ULONG QueueDepthBeforeDequeue)
{
    KIRQL oldIrql;
    POGO_DIAG_RECORD *rec;
    oldIrql = KeAcquireSpinLockRaiseToDpc(&Diag->Lock);
    if (Diag->Done) {
        KeReleaseSpinLock(&Diag->Lock, oldIrql);
        return;
    }
    rec = PogoDiagFindLocked(Diag, Slot, Seq);
    if (rec != NULL) {
        rec->QpcAttempt = QpcBeforeCall;
        rec->QueueDepthSubmit = QueueDepthBeforeDequeue;
        rec->Arg2 = (ULONG)Status; /* last VHF submit NTSTATUS, for frame records */
        rec->SubmitAttempts++;
        if (NT_SUCCESS(Status)) {
            rec->QpcSubmit = QpcAfterCall;
            rec->SubmitState = POGO_DIAG_SUBMIT_OK;
            if (rec->ReportValid) {
                if (Diag->SubmittedPtpSeen) {
                    BOOLEAN contactSame =
                        PogoDiagContactStateEqual(Diag->SubmittedLastReport,
                                                 rec->Report);
                    if (!contactSame) {
                        Diag->SubmitContactStateChanges++;
                    }
                    if (rec->ScanUw == Diag->SubmittedLastScanUw) {
                        Diag->SubmitScanEqualCount++;
                        rec->EdgeFlags |= POGO_DIAG_EDGE_SCAN_STALE;
                        if (!contactSame) {
                            Diag->SubmitScanEqualContactChangeCount++;
                            Diag->SubmitScanStaleContactChangeCount++;
                            rec->EdgeFlags |= POGO_DIAG_EDGE_SCAN_STALE_CONTACT;
                        }
                    } else if (rec->ScanUw < Diag->SubmittedLastScanUw) {
                        Diag->SubmitScanBackwardCount++;
                        rec->EdgeFlags |= POGO_DIAG_EDGE_SCAN_STALE;
                        if (!contactSame) {
                            Diag->SubmitScanBackwardContactChangeCount++;
                            Diag->SubmitScanStaleContactChangeCount++;
                            rec->EdgeFlags |= POGO_DIAG_EDGE_SCAN_STALE_CONTACT;
                        }
                    }
                }
                Diag->SubmittedPtpSeen = TRUE;
                Diag->SubmittedLastScanUw = rec->ScanUw;
                RtlCopyMemory(Diag->SubmittedLastReport, rec->Report,
                              POGO_DIAG_REPORT_BYTES);
                Diag->SubmittedPtpCount++;
            }
        } else {
            rec->SubmitFailures++;
            if (rec->SubmitState != POGO_DIAG_SUBMIT_OK)
                rec->SubmitState = POGO_DIAG_SUBMIT_RETRY_WAIT;
        }
    }
    KeReleaseSpinLock(&Diag->Lock, oldIrql);
}

VOID PogoDiagMarkReportOutcome(PPOGO_DIAG_STATE Diag, ULONG Slot, ULONG Seq,
                               ULONG FinalState, ULONG Arg1, ULONGLONG Qpc)
{
    KIRQL oldIrql;
    POGO_DIAG_RECORD *rec;
    UNREFERENCED_PARAMETER(Arg1);
    oldIrql = KeAcquireSpinLockRaiseToDpc(&Diag->Lock);
    if (Diag->Done) {
        KeReleaseSpinLock(&Diag->Lock, oldIrql);
        return;
    }
    rec = PogoDiagFindLocked(Diag, Slot, Seq);
    if (rec != NULL && rec->SubmitState != POGO_DIAG_SUBMIT_OK) {
        rec->SubmitState = FinalState;
        rec->QpcAttempt = Qpc;
    }
    KeReleaseSpinLock(&Diag->Lock, oldIrql);
}

VOID PogoDiagNoteSchedReady(PPOGO_DIAG_STATE Diag, ULONG Slot, ULONG Seq,
                            ULONGLONG ReadyQpc)
{
    KIRQL oldIrql;
    POGO_DIAG_RECORD *rec;
    if (Diag == NULL) {
        return;
    }
    oldIrql = KeAcquireSpinLockRaiseToDpc(&Diag->Lock);
    if (!Diag->Done) {
        rec = PogoDiagFindLocked(Diag, Slot, Seq);
        if (rec != NULL) {
            rec->SchedVhfReadyQpc = ReadyQpc;
        }
    }
    KeReleaseSpinLock(&Diag->Lock, oldIrql);
}

/* ------------------------------------------------------------------------- */
/* Buffered text writer                                                       */
/* ------------------------------------------------------------------------- */

static VOID PogoDiagWriterFlush(PPOGO_DIAG_WRITER Writer)
{
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;
    if (!NT_SUCCESS(Writer->Status) || Writer->Used == 0) {
        Writer->Used = 0;
        return;
    }
    RtlZeroMemory(&iosb, sizeof(iosb));
    st = ZwWriteFile(Writer->File, NULL, NULL, NULL, &iosb,
                     Writer->Buf, Writer->Used, NULL, NULL);
    if (!NT_SUCCESS(st)) {
        Writer->Status = st;
    }
    Writer->Used = 0;
}

static VOID PogoDiagWrite(PPOGO_DIAG_WRITER Writer, const char *Text, ULONG Len)
{
    while (Len > 0 && NT_SUCCESS(Writer->Status)) {
        ULONG take;
        if (Writer->Used == Writer->Cap) {
            PogoDiagWriterFlush(Writer);
            if (!NT_SUCCESS(Writer->Status)) break;
        }
        take = Writer->Cap - Writer->Used;
        if (take > Len) take = Len;
        RtlCopyMemory(Writer->Buf + Writer->Used, Text, take);
        Writer->Used += take;
        Text += take;
        Len -= take;
    }
}

static VOID PogoDiagPrint(PPOGO_DIAG_WRITER Writer,
                          _In_z_ _Printf_format_string_ PCSTR Format, ...)
{
    char line[POGO_DIAG_LINE];
    va_list args;
    size_t len = 0;

    va_start(args, Format);
    (VOID)RtlStringCbVPrintfA(line, sizeof(line), Format, args);
    va_end(args);
    (VOID)RtlStringCbLengthA(line, sizeof(line), &len);
    PogoDiagWrite(Writer, line, (ULONG)len);
}

VOID PogoDiagPollWindow(PPOGO_DIAG_STATE Diag)
{
    KIRQL oldIrql;
    ULONGLONG start, freq;

    if (Diag == NULL || !Diag->Initialized) {
        return;
    }
    oldIrql = KeAcquireSpinLockRaiseToDpc(&Diag->Lock);
    if (Diag->Done || !Diag->WindowStarted) {
        KeReleaseSpinLock(&Diag->Lock, oldIrql);
        return;
    }
    start = Diag->WindowStartQpc;
    freq = Diag->QpcFreq;
    KeReleaseSpinLock(&Diag->Lock, oldIrql);

    if (PogoDiagQpc() >= start + (freq * POGO_DIAG_WINDOW_MS) / 1000ULL) {
        PogoDiagFlush(Diag, POGO_DIAG_STOP_DURATION);
    }
}

VOID PogoDiagFlush(PPOGO_DIAG_STATE Diag, ULONG Reason)
{
    KIRQL oldIrql;
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;
    HANDLE file = NULL;
    POGO_DIAG_WRITER writer;
    ULONG i, count, head, cap, seq, startIdx;
    ULONGLONG freq, startQpc, stopQpc;
    ULONG ringDrops, queueFullDrops, stopReason;
    ULONG submitted = 0, pending = 0, purged = 0, queueDropped = 0, retry = 0;
    ULONG validReports = 0, rejectRecords = 0, eventRecords = 0;
    BOOLEAN scanHave = FALSE;
    ULONG prevScanLow = 0, scanWraps = 0, scanBackwards = 0;
    ULONGLONG prevScanUw = 0;
    ULONG submitPtpCount, submitScanEqual, submitScanBackward;
    ULONG submitScanStaleContact, submitScanEqualContact;
    ULONG submitScanBackwardContact, submitContactChanges;
    ULONG releaseFrames = 0, followupReports = 0, followupCountZero = 0;
    ULONG followupSubmitted = 0;
    /* v1.0.0.8 batch timing / QPC drift / ContactID uniqueness metrics. */
    ULONG rawReports = 0, rawBatches = 0, lastBatchId = 0;
    ULONG rawActiveReports = 0, rawActivePairs = 0;
    ULONG rawDeltaGt10 = 0, rawDeltaGt167 = 0, rawDeltaIn79to81 = 0;
    ULONG rawDeltaMinTicks = 0, rawDeltaMaxTicks = 0;
    ULONGLONG rawDeltaSumTicks = 0, rawPrevActiveScanUw = 0;
    BOOLEAN rawPrevActive = FALSE;
    BOOLEAN rawSpanHave = FALSE;
    ULONGLONG rawFirstArrivalQpc = 0, rawLastArrivalQpc = 0;
    ULONGLONG rawFirstScanUw = 0, rawLastScanUw = 0;
    ULONG duplicateContactIdFrames = 0;
    /* v1.0.0.10 canonical counted-release audit. */
    ULONG canonicalCountAllEntriesFrames = 0;
    ULONG canonicalReleaseCountedFrames = 0;
    ULONG canonicalCountMismatchFrames = 0;
    /* v1.0.0.14 confidence-release + active-only empty removal audit. */
    ULONG countedReleaseFrames = 0, countedTip0Blocks = 0;
    ULONG countedTip0Conf1Blocks = 0, countedTip0Conf0Blocks = 0;
    ULONG removalFrames = 0, removalCountZeroFrames = 0;
    ULONG removalCountMismatchFrames = 0, removalLayoutMismatchFrames = 0;
    ULONG removalTailBlocks = 0, removalIdsUniqueFrames = 0;
    /* v1.0.0.16 strict-FIFO submitted-raw order and stale-active audit. */
    ULONG rawOrderChecked = 0, rawReverseDispatch = 0;
    ULONG rawReverseFrameSeq = 0, rawReverseArrival = 0, rawReverseEnqueue = 0;
    ULONG orderLastRawFrameSeq = 0;
    ULONGLONG orderLastRawArrivalQpc = 0, orderLastRawEnqueueQpc = 0;
    BOOLEAN rawOrderHave = FALSE;
    BOOLEAN releaseOrderLive = FALSE;
    ULONG releaseOrderFrameSeq = 0;
    ULONGLONG releaseOrderArrivalQpc = 0;
    ULONG releaseThenStaleActive = 0, releaseThenNewActive = 0;
    /* v1.0.0.18: full-lift counted releases whose count0 removal is skipped. */
    ULONG suppressedEmptyRemovalFrames = 0;
    ULONG ticksButtonPending = 0;
    ULONG rawButtonEdges = 0, rawButtonDown = 0, rawButtonUp = 0;
    ULONG debButtonEdges = 0, debButtonDown = 0, debButtonUp = 0;
    ULONG ptpButtonEdges = 0, ptpButtonDown = 0, ptpButtonUp = 0;
    /* v1.0.0.10 actual paced submission audit (all scheduled PTP reports). */
    ULONG schedRaw = 0, schedRemoval = 0, schedRepeat = 0;
    ULONG schedGenerated = 0, schedSubmitted = 0;
    ULONG schedRawSubmitted = 0, schedRemovalSubmitted = 0, schedRepeatSubmitted = 0;
    ULONG schedIntervalPairs = 0, schedGt10 = 0, schedGt167 = 0, schedBurst = 0;
    ULONG schedMinUs = 0, schedMaxUs = 0, schedSumUs = 0;
    ULONG schedScanMinTicks = 0, schedScanMaxTicks = 0, schedScanGt10Ticks = 0;
    ULONG schedTicksWithSubmit = 0, schedMaxTickSubmits = 0, schedMultiTickCount = 0;
    ULONG schedTickCurCount = 0, schedTickCurIndex = 0, schedTickCurStream = 0;
    BOOLEAN schedTickHave = FALSE;
    BOOLEAN schedPrevValid = FALSE;
    ULONG schedPrevStream = 0;
    ULONGLONG schedPrevSubmitQpc = 0;
    ULONGLONG schedPrevSubmitScanUw = 0;
    ULONG relRemovePairs = 0, relRemoveMinUs = 0, relRemoveMaxUs = 0;
    ULONGLONG relRemoveSumUs = 0;
    BOOLEAN relReleaseLive = FALSE;
    ULONG relReleaseLink = 0, relReleaseStream = 0;
    ULONGLONG relReleaseQpc = 0;
    ULONG schedDropMovement, schedDropCritical, schedPurged, schedMaxDepth;
    ULONG schedExpiredMovement, pollTimerWakes, vhfReadyCallbacks, pollTimerHighRes;
    ULONG ptpTickCallbacks, ptpTickTimerHighRes;
    /* v1.0.0.11 tick wake / dispatch / VHF-ready / movement-latency audit. */
    ULONG wakePairs = 0, wakeMaxUs = 0, wakeGt2ms = 0;
    ULONG dueBuildMaxUs = 0, dueBuildGt2ms = 0;
    ULONG readyDelayMaxUs = 0, readyDelayGt2ms = 0;
    ULONGLONG wakeSumUs = 0, dueBuildSumUs = 0, readyDelaySumUs = 0;
    ULONG moveSamples = 0, moveMaxUs = 0, moveGt24ms = 0;
    ULONGLONG moveSumUs = 0;
    /* v1.0.0.12 hardware 8ms tick audit (one TICK record per timer callback). */
    ULONG tickRecords = 0, ticksDispatched = 0, ticksRaw = 0, ticksRemoval = 0;
    ULONG ticksRepeat = 0, ticksEmpty = 0, ticksBlocked = 0;
    ULONG ticksWaitReady = 0, ticksSkippedSerial = 0;
    ULONG tickPeriodPairs = 0, tickPeriodGt10ms = 0, tickPeriodGt167ms = 0;
    ULONG tickPeriodMinUs = 0, tickPeriodMaxUs = 0;
    ULONGLONG tickPeriodSumUs = 0;
    ULONG tickWakeDelayMaxUs = 0, tickWakeDelayGt2ms = 0;
    ULONGLONG tickWakeDelaySumUs = 0;
    BOOLEAN tickPrevValid = FALSE;
    ULONGLONG tickPrevWakeQpc = 0;
    ULONG tickPrevId = 0;

    if (Diag == NULL || !Diag->Initialized) {
        return;
    }
    oldIrql = KeAcquireSpinLockRaiseToDpc(&Diag->Lock);
    if (Diag->Done) {
        KeReleaseSpinLock(&Diag->Lock, oldIrql);
        return;
    }
    Diag->Done = TRUE;
    stopQpc = PogoDiagQpc();
    Diag->StopQpc = stopQpc;
    Diag->StopReason = Reason;
    if (!Diag->WindowStarted) {
        Diag->StopReason = POGO_DIAG_STOP_NO_WINDOW;
        Diag->StopCode = STATUS_SUCCESS;
        KeReleaseSpinLock(&Diag->Lock, oldIrql);
        return;
    }
    count = Diag->Count;
    head = Diag->Head;
    cap = Diag->Capacity;
    seq = Diag->NextSeq;
    freq = Diag->QpcFreq;
    startQpc = Diag->WindowStartQpc;
    ringDrops = Diag->RingDrops;
    queueFullDrops = Diag->QueueFullDrops;
    stopReason = Diag->StopReason;
    submitPtpCount = Diag->SubmittedPtpCount;
    submitScanEqual = Diag->SubmitScanEqualCount;
    submitScanBackward = Diag->SubmitScanBackwardCount;
    submitScanStaleContact = Diag->SubmitScanStaleContactChangeCount;
    submitScanEqualContact = Diag->SubmitScanEqualContactChangeCount;
    submitScanBackwardContact = Diag->SubmitScanBackwardContactChangeCount;
    submitContactChanges = Diag->SubmitContactStateChanges;
    schedDropMovement = (ULONG)InterlockedCompareExchange(&Diag->SchedDroppedMovement, 0, 0);
    schedDropCritical = (ULONG)InterlockedCompareExchange(&Diag->SchedDroppedCritical, 0, 0);
    schedPurged = (ULONG)InterlockedCompareExchange(&Diag->SchedPurged, 0, 0);
    schedMaxDepth = (ULONG)InterlockedCompareExchange(&Diag->SchedMaxDepth, 0, 0);
    schedExpiredMovement = (ULONG)InterlockedCompareExchange(&Diag->SchedExpiredMovement, 0, 0);
    pollTimerWakes = (ULONG)InterlockedCompareExchange(&Diag->PollTimerWakes, 0, 0);
    vhfReadyCallbacks = (ULONG)InterlockedCompareExchange(&Diag->VhfReadyCallbacks, 0, 0);
    pollTimerHighRes = (ULONG)InterlockedCompareExchange(&Diag->PollTimerHighRes, 0, 0);
    ptpTickCallbacks = (ULONG)InterlockedCompareExchange(&Diag->PtpTickCallbacks, 0, 0);
    ptpTickTimerHighRes = (ULONG)InterlockedCompareExchange(&Diag->PtpTickTimerHighRes, 0, 0);
    rawButtonEdges = (ULONG)InterlockedCompareExchange(&Diag->ButtonRawEdges, 0, 0);
    rawButtonDown = (ULONG)InterlockedCompareExchange(&Diag->ButtonRawDownEdges, 0, 0);
    rawButtonUp = (ULONG)InterlockedCompareExchange(&Diag->ButtonRawUpEdges, 0, 0);
    debButtonEdges = (ULONG)InterlockedCompareExchange(&Diag->ButtonDebouncedEdges, 0, 0);
    debButtonDown = (ULONG)InterlockedCompareExchange(&Diag->ButtonDebouncedDownEdges, 0, 0);
    debButtonUp = (ULONG)InterlockedCompareExchange(&Diag->ButtonDebouncedUpEdges, 0, 0);
    KeReleaseSpinLock(&Diag->Lock, oldIrql);

    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\tb710pogo_diag.log");
    InitializeObjectAttributes(&oa, &path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    RtlZeroMemory(&iosb, sizeof(iosb));
    st = ZwCreateFile(&file, GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL,
                      FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                      FILE_OVERWRITE_IF,
                      FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                      NULL, 0);
    if (!NT_SUCCESS(st)) {
        Diag->StopCode = st;
        POGO_LOG("TOUCHDIAG flush: ZwCreateFile failed 0x%08X\n", (ULONG)st);
        return;
    }

    RtlZeroMemory(&writer, sizeof(writer));
    writer.File = file;
    writer.Cap = POGO_DIAG_WRITE_BUF;
    writer.Status = STATUS_SUCCESS;
    writer.Buf = (UCHAR *)ExAllocatePool2(POOL_FLAG_NON_PAGED, writer.Cap,
                                           POGO_DIAG_TAG);
    if (writer.Buf == NULL) {
        writer.Cap = 0;
        writer.Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    PogoDiagPrint(&writer, "TB710FU Pogo touchpad diagnostic trace\r\n");
    PogoDiagPrint(&writer, "build=diag-v1.0.0.18 ring_schema=13 sizeof_record=%u ReleaseCountPolicy=CANONICAL_COUNTED_TIP0_PACED_125HZ Tip0FlagsPolicy=CONFIDENCE1_TIP0 RemovalLayout=ACTIVE_ONLY_NO_RETAINED_TIP0 followup_enabled=1 followup_paced=1 EmptyFollowupPolicy=SKIP_COUNT0_REMOVAL_FULL_LIFT FifoPolicy=STRICT_ENQUEUE_FIFO_HEAD_ONLY CriticalUse=ANTI_EVICTION_ONLY movement_fresh_coalescing=0 movement_max_age_us=16000 PtpPhysicalGeometry=CM_EXP2_PMAX870x490_LOGICAL3211x1879_SCAN_PMAX65535 timer=EX_TIMER_HIGH_RESOLUTION ptp_tick_source=DIRECT_TIMER_CALLBACK fifo_cap=256 button_debounce_us=30000 button_source=raw_payload2_mask0x3\r\n",
                  (ULONG)sizeof(POGO_DIAG_RECORD));
    PogoDiagPrint(&writer, "qpc_freq_hz=%I64u qpc_raw=ticks; qpc_us=(qpc_ticks*1000000)/qpc_freq floor; ms=us/1000\r\n",
                  freq);
    PogoDiagPrint(&writer, "window_start_qpc=%I64u window_start_us=%I64u stop_qpc=%I64u stop_us=%I64u stop_reason=%s\r\n",
                  startQpc, PogoDiagUs(startQpc, freq), stopQpc,
                  PogoDiagUs(stopQpc, freq), PogoDiagStopName(stopReason));
    PogoDiagPrint(&writer, "records_ring=%u last_diag_seq=%u ring_capacity=%u ring_drops=%u queue_full_drops=%u\r\n",
                  count, seq ? seq - 1u : 0u, cap, ringDrops, queueFullDrops);
    PogoDiagPrint(&writer, "SUPPRESSION: no raw dedupe; every accepted 0x13 frame enqueues one canonical raw PTP report into the paced FIFO, including unchanged/no-movement and fingers=0/all-Tip0. Invalid frames rejected before report (report_valid=0 with reject_reason). Overflow may evict/drop ONLY oldest/ordinary non-critical movement snapshots; press/release/Tip0, removal, button-edge frames are critical and must never be dropped.\r\n");
    PogoDiagPrint(&writer, "BUTTONS: raw source = decrypted input payload[2]&0x3 (bit0=button1/left, bit1=button2/right). Physical button snapshots travel in the paced PTP FIFO and are delivered with a tick (<= about 8ms); keyboard/Consumer reports remain immediate and do not enter this FIFO. No button edge is dropped on FIFO overflow.\r\n");
    PogoDiagPrint(&writer, "SCANTIME v1.0.0.11: unit=100us; report[25..26]=low16 little-endian. ScanUw is assigned at ACTUAL paced PTP dispatch via PogoReservePtpScanUw (strictly > last). Within one active stream every tick report advances exactly 80 ticks (8.0ms), including removal/repeat snapshots; new active stream/idle re-anchors first ScanUw to dispatch QPC. Low16 wrap is normal. PogoSendEmptyReports still uses the common monotonic allocator. D0Entry/PogoResetSession reset the counter.\r\n");
    PogoDiagPrint(&writer, "PACING v1.0.0.11: ACTUAL_125HZ_PTP_SCHEDULER with EX_TIMER_HIGH_RESOLUTION worker wakes (250us wait). Default paced period = QPC_freq/125 (8ms). All raw PTP reports and synthetic removals enter ONE PTP FIFO. At most one PTP report is handed to VHF per due tick; release/repeat use new ScanTime. A removal follows its release in FIFO and is eligible only at the next 8ms tick (never immediate). If the FIFO is empty while the last submitted snapshot has Tip=1 contacts or nonzero buttons, the last snapshot is repeated on the tick with new ScanTime; when last TipCount=0 and buttons=0, repeats stop. Keyboard/Consumer bypass this FIFO and stay immediate. ScanTime is no longer taken from the old batch planner at generation; batch metadata is retained for audit only.\r\n");
    PogoDiagPrint(&writer, "DIRECT TICK v1.0.0.12: dedicated EX_TIMER_HIGH_RESOLUTION PtpTickTimer callback at DISPATCH_LEVEL drives the PTP scheduler directly at an 8ms self-rearmed grid. It does not use the worker's 250us poll wait/event, does not test a cached NextDue gate and never dispatches from the worker. Every callback records one TICK line (tick id, planned due, wake QPC, dispatched/kind/depth/VHF-ready/reason); if the callback is late >=2ms the next deadline re-anchors to now+period. If VHF-ready/previous in-flight blocks, the tick is recorded blocked/missed; it is not silently skipped.\r\n");
    PogoDiagPrint(&writer, "TIMER/WAKE AUDIT v1.0.0.11: worker waits with EX_ALLOCATE_TIMER(EX_TIMER_HIGH_RESOLUTION) one-shot ExSetTimer(250us)+event, not KeDelayExecutionThread for the 250us poll. SCHED records planned_due_qpc, timer_wake_qpc, vhf_ready_qpc plus QpcBuild/QpcAttempt/QpcSubmit. SUMMARY sched_wake_audit gives planned-to-wake (timer issue), planned-to-build, planned-to-VHF-ready (transport issue), and individual attempts remain in SCHED/TIME/STATE. A late ready callback is recorded; PTP submit requires VhfReady and generic immediate ReportCount==0 so keyboard/consumer priority is preserved.\r\n");
    PogoDiagPrint(&writer, "BOUNDED FIFO v1.0.0.16: total hard cap=256. Critical press/release/Tip0/removal/button-edge are anti-eviction class ONLY and are never evicted while a non-critical movement may be. Selection always pops the FIFO head: Critical never bypasses an older raw. Fresh non-critical movement is not coalesced away (movement_max_pending removed); a movement older than 16ms may be expired+dropped at enqueue or dispatch, and hard-capacity pressure may discard a non-critical movement, but a retained item is never reordered. max_fifo_depth is strict; SUMMARY sched_sources dropped_movement/expired_movement and SUMMARY sched_wake_audit movement_latency_samples/max_us/gt24ms report drops/latency. If VHFReady stalls, PTP stays at most one InFlight; critical backlog is visible in SCHED depth.\r\n");
    PogoDiagPrint(&writer, "STRICT FIFO v1.0.0.16: enqueue order is raw sample order; a partial-lift release appends its non-empty active-only removal immediately after that release, while v1.0.0.18 suppresses the count0 removal after a full lift. PogoPtpSchedulerServiceTick selects S->Items[S->Head] only after pruning expired movement; there is no forward scan or critical pick. Therefore a later release can never overtake an earlier down/movement, and an old active sample can never be emitted after a newer release. SUMMARY strict_fifo_order reports raw_reverse_dispatch_frames=0 (by FrameSeq, arrival QPC, and enqueue QPC) and release_then_stale_active_frames=0; release_then_new_active_frames may be non-zero only for a genuinely newer sample/new gesture.\r\n");
    PogoDiagPrint(&writer, "QUEUE: paced PTP FIFO depth is SchedDepth (incl. dispatched item); SchedEnqueuedQpc/SchedCritical/SchedKind are per scheduled report. Generic immediate VHF queue is separate: count==%u drops oldest (evicted queued record state QUEUE_DROPPED, event queue_full); immediate keyboard/consumer reports are not paced or delayed by PTP ticks. VhfReadReportSubmit failure on a PTP item keeps it in-flight and retries the same diag seq; it is not dropped. lat_* fields are QPC deltas in us.\r\n", 128u);
    PogoDiagPrint(&writer, "SUBMIT SCAN AUDIT: counters advance only on successful VhfReadReportSubmit of a PTP report. Compare allocated unwrapped ScanUw against previous successfully submitted PTP report; contact_state_change compares report bytes[0..24] (slot flags/ID/X/Y) and [27] contact count, excluding ScanTime and report buttons. stale=ScanUw equal or lower; scan_stale_contact adds contact_state_change.\r\n");
    PogoDiagPrint(&writer, "ReleaseCountPolicy=CANONICAL_COUNTED_TIP0_PACED_125HZ\r\n");
    PogoDiagPrint(&writer, "PTP PHYSICAL GEOMETRY v1.0.0.17: each of four finger blocks Unit Exponent=-2 (55 0E), Unit=cm 0x11 (65 11), Physical Minimum=0 (35 00), Physical Maximum X=870 (46 66 03)=87.0mm Y=490 (46 EA 01)=49.0mm, Logical Maximum unchanged X=3211 (26 8B 0C) Y=1879 (26 57 07). ScanTime keeps UnitExponent=-4/Unit=0x1001/LogicalMax65535 and adds Physical Minimum=0 (35 00), Physical Maximum=65535 (47 FF FF 00 00). Logical/runtimes unchanged.\r\n");
    PogoDiagPrint(&writer, "PTP LAYOUT v1.0.0.16 (physical geometry added in v1.0.0.17): raw counted-release frames: one block per RAWPT entry in raw frame order; Contact Count = all entries INCLUDING Tip=0. Active Tip=1 blocks flags=0x03 (Confidence=1,Tip=1). Released Tip0 blocks keep original Contact ID and final X/Y with flags=0x01 (Confidence=1,Tip=0, clean lift; NEVER Confidence=0). SLOT lines print each block flags/ID/XY; SUMMARY confidence_release counts frames/blocks and tip0_conf0 must be 0.\r\n");
    PogoDiagPrint(&writer, "REMOVAL LAYOUT v1.0.0.18: emitted synthetic removals are active-only content (no retained Tip0) and exist only for partial lifts with remaining Tip1. The next tick after such a release keeps ONLY remaining active blocks in original relative order (whole flags=0x03/ID/X/Y). v1.0.0.18 SKIPS the count0 removal after a full lift: the counted Tip0 release raw is final and produces no REMOVAL/followup record. Contact Count=remaining active; emitted removal count0 frames should be zero. Audit SUMMARY removal_layout and SUMMARY empty_followup_policy.\r\n");
    PogoDiagPrint(&writer, "FOLLOW-UP v1.0.0.18: a partial-lift release raw appends its active-only removal (role=followup) immediately behind that release in the same FIFO; it is submitted on tick T+1 (~8ms later). A full-lift release whose computed removal contact count is zero does NOT enqueue that removal: the canonical counted Tip0 release raw is the final report; with LastTipCount=0 and buttons=0 the next tick is empty_idle/stop. While active contacts remain, existing raw/repeat behavior keeps the stream alive; there is no extra cleanup frame. PogoSendEmptyReports remains separate power/unplug only.\r\n");
    PogoDiagPrint(&writer, "EDGES: tip_downID0..3, tip_upID0..3 keyed by Contact ID, count_chg, btn1_down/up, btn2_down/up, input_mode, func_switch, plug, unplug, reinit, first_report, reject, purged, queue_full, scan_stale, scan_stale_contact, release_frame, followup_frame, repeat_snapshot. id_chg is not emitted. FRAME role=normal|release|followup|repeat|reject. EVENT lines carry arg1/arg2 old/new or detail.\r\n");
    PogoDiagPrint(&writer, "CONTACT IDS v1.0.0.16: raw present blocks [0..rawEntries-1] (including Tip0 flags=0x01) keep raw Contact ID. Removal present blocks = remaining active Tip1 only; only truly unused tail blocks receive free unique IDs. Removal/PogoSendEmptyReports assign unique unused IDs. All four Contact ID bytes remain unique in every emitted report.\r\n");
    PogoDiagPrint(&writer, "BUTTON DEBOUNCE v1.0.0.14: only raw payload[2]&0x3 feeds Button1(bit0)/Button2(bit1) 30ms stable candidate. Raw samples update candidates/counters; direct pacer ticks commit a stable candidate even with no further raw sample. Only committed Debounced bits are written to PTP report[28]/button edges. Pending keeps pacer alive with TICK reason=button_pending_wait (not idle-stop/missed). Edge counts: raw_button_edges, debounced_button_edges, ptp_button_edges (down/up totals), glitches_suppressed=raw-debounced extra raw transitions.\r\n");
    PogoDiagPrint(&writer, "FIELDS: FRAME raw_len/inputhex=complete stored decrypted 0x13 payload (stored<=%u; real<=23); FRAME prints batch/size/idx/raw_arrival_qpc. PTP fields decoded from final report; reporthex=complete29. SCHED lines show PTP FIFO kind/depth/tick/stream/link/critical/enqueue-to-build wait. SUMMARY sched_* uses actual QPC submit timestamps. RECORD_AREA BEGIN\r\n", POGO_DIAG_INPUT_BYTES);

    if (NT_SUCCESS(writer.Status) && cap > 0) {
        startIdx = (head + cap - count) % cap;
        for (i = 0; i < count && NT_SUCCESS(writer.Status); i++) {
            POGO_DIAG_RECORD *rec = &Diag->Records[(startIdx + i) % cap];
            char rawhex[POGO_DIAG_INPUT_BYTES * 2u + 1u];
            char rephex[POGO_DIAG_REPORT_BYTES * 2u + 1u];
            char edges[256];

            PogoDiagHex(rawhex, sizeof(rawhex), rec->Input, rec->InputStored);
            PogoDiagHex(rephex, sizeof(rephex), rec->Report, POGO_DIAG_REPORT_BYTES);
            PogoDiagEdgeNames(rec->EdgeFlags, edges, sizeof(edges));

            if (rec->Kind == POGO_DIAG_KIND_TICK) {
                ULONG tickGapUs = 0, tickDelayUs = 0;
                tickRecords++;
                if (rec->TickWakeQpc >= rec->TickPlannedDueQpc) {
                    tickDelayUs = (ULONG)PogoDiagUs(rec->TickWakeQpc -
                                                    rec->TickPlannedDueQpc, freq);
                }
                tickWakeDelaySumUs += tickDelayUs;
                if (tickDelayUs > tickWakeDelayMaxUs) tickWakeDelayMaxUs = tickDelayUs;
                if (tickDelayUs > 2000u) tickWakeDelayGt2ms++;
                if (tickPrevValid) {
                    if (rec->TickWakeQpc >= tickPrevWakeQpc) {
                        tickGapUs = (ULONG)PogoDiagUs(rec->TickWakeQpc - tickPrevWakeQpc, freq);
                        tickPeriodPairs++;
                        tickPeriodSumUs += tickGapUs;
                        if (tickPeriodMinUs == 0 || tickGapUs < tickPeriodMinUs)
                            tickPeriodMinUs = tickGapUs;
                        if (tickGapUs > tickPeriodMaxUs) tickPeriodMaxUs = tickGapUs;
                        if (tickGapUs > 10000u) tickPeriodGt10ms++;
                        if (tickGapUs > 16700u) tickPeriodGt167ms++;
                    }
                    if (rec->TickId > tickPrevId + 1u)
                        ticksSkippedSerial += rec->TickId - tickPrevId - 1u;
                }
                tickPrevValid = TRUE;
                tickPrevWakeQpc = rec->TickWakeQpc;
                tickPrevId = rec->TickId;
                if (rec->TickDispatched) {
                    ticksDispatched++;
                    if (rec->TickKind == 1u) ticksRaw++;
                    else if (rec->TickKind == 2u) ticksRemoval++;
                    else if (rec->TickKind == 3u) ticksRepeat++;
                    if (rec->TickReason == POGO_DIAG_TICK_DISPATCH_WAIT_READY)
                        ticksWaitReady++;
                } else if (rec->TickReason == POGO_DIAG_TICK_EMPTY_IDLE) {
                    ticksEmpty++;
                } else if (rec->TickReason == POGO_DIAG_TICK_BLOCKED_INFLIGHT) {
                    ticksBlocked++;
                } else if (rec->TickReason == POGO_DIAG_TICK_BUTTON_PENDING) {
                    ticksButtonPending++;
                }
                PogoDiagPrint(&writer, "TICK seq=%u tick=%u planned_due_qpc=%I64u wake_qpc=%I64u planned_to_wake_us=%u dispatched=%u kind=%s depth=%u vhf_ready=%u reason=%s\r\n",
                              rec->Seq, rec->TickId, rec->TickPlannedDueQpc,
                              rec->TickWakeQpc, tickDelayUs,
                              rec->TickDispatched,
                              PogoDiagTickKindName(rec->TickKind),
                              rec->TickDepth, rec->TickVhfReady,
                              PogoDiagTickReasonName(rec->TickReason));
                continue;
            }
            if (rec->Kind == POGO_DIAG_KIND_EVENT) {
                eventRecords++;
                PogoDiagPrint(&writer, "EVENT seq=%u qpc=%I64u us=%I64u edges=%s arg1=%u arg2=%u\r\n",
                              rec->Seq, rec->QpcRecv, PogoDiagUs(rec->QpcRecv, freq),
                              edges, rec->Arg1, rec->Arg2);
                continue;
            }

            {
                PCSTR role = (rec->EdgeFlags & POGO_DIAG_EDGE_REPEAT_SNAPSHOT) ? "repeat" :
                             (rec->EdgeFlags & POGO_DIAG_EDGE_FOLLOWUP) ? "followup" :
                             (rec->EdgeFlags & POGO_DIAG_EDGE_RELEASE_FRAME) ? "release" :
                             rec->ReportValid ? "normal" : "reject";
                if (rec->EdgeFlags & POGO_DIAG_EDGE_RELEASE_FRAME) releaseFrames++;
                if (rec->EdgeFlags & POGO_DIAG_EDGE_FOLLOWUP) {
                    followupReports++;
                    if (rec->ReportValid && rec->Report[27] == 0) followupCountZero++;
                    if (rec->SubmitState == POGO_DIAG_SUBMIT_OK) followupSubmitted++;
                }
                PogoDiagPrint(&writer, "FRAME seq=%u role=%s frame=%u report_seq=%u batch=%u bsize=%u bidx=%u raw_arrival_qpc=%I64u raw_arrival_us=%I64u raw_len=%u raw_stored=%u raw=%s\r\n",
                          rec->Seq, role, rec->FrameSeq, rec->ReportSeq,
                          rec->BatchId, rec->BatchSize, rec->BatchIdx,
                          rec->RawArrivalQpc,
                          PogoDiagUs(rec->RawArrivalQpc, freq),
                          rec->InputLen, (ULONG)rec->InputStored, rawhex);
                if (rec->SchedKind != 0) {
                    PCSTR sk = rec->SchedKind == 1u ? "raw" :
                               rec->SchedKind == 2u ? "removal" :
                               rec->SchedKind == 3u ? "repeat" : "unknown";
                    ULONGLONG waitUs = (rec->SchedEnqueuedQpc != 0 &&
                                        rec->QpcBuild >= rec->SchedEnqueuedQpc) ?
                                       PogoDiagUs(rec->QpcBuild - rec->SchedEnqueuedQpc, freq) : 0;
                    PogoDiagPrint(&writer, "SCHED seq=%u kind=%s critical=%u depth=%u stream=%u tick=%u link=%u enqueued_qpc=%I64u wait_to_build_us=%I64u planned_due_qpc=%I64u timer_wake_qpc=%I64u vhf_ready_qpc=%I64u\r\n",
                                  rec->Seq, sk, rec->SchedCritical,
                                  rec->SchedDepth, rec->SchedStreamId,
                                  rec->SchedTickIndex, rec->SchedLinkId,
                                  rec->SchedEnqueuedQpc, waitUs,
                                  rec->SchedPlannedDueQpc, rec->SchedTimerWakeQpc,
                                  rec->SchedVhfReadyQpc);
                }
            }
            if (rec->ReportValid) {
                ULONG slot, count8 = rec->Report[27], presentBlocks = 0;
                ULONG scan = (ULONG)(rec->Report[25] | (rec->Report[26] << 8));
                ULONG buttons = rec->Report[28] & 0x3u;
                BOOLEAN scanOk = TRUE;
                if (rec->FrameSeq != 0 && rec->InputLen >= 3 &&
                    rec->Input[1] != 0) {
                    presentBlocks = (ULONG)(rec->Input[1] - 1u) / 5u;
                    if (presentBlocks > POGO_TOUCH_FINGER_MAX) {
                        presentBlocks = POGO_TOUCH_FINGER_MAX;
                    }
                }
                validReports++;
                if (!scanHave || (rec->EdgeFlags & POGO_DIAG_EDGE_FIRST_REPORT)) {
                    prevScanUw = rec->ScanUw;
                    prevScanLow = scan;
                    scanHave = TRUE;
                } else {
                    if (rec->ScanUw <= prevScanUw) {
                        scanBackwards++;
                        scanOk = FALSE;
                    } else if (scan < prevScanLow) {
                        scanWraps++;
                    }
                    prevScanUw = rec->ScanUw;
                    prevScanLow = scan;
                }
                {
                    ULONG a, b, tips = PogoTouchTipCount(rec->Report);
                    BOOLEAN dupId = FALSE;
                    for (a = 0; a < 4u; a++) {
                        for (b = a + 1u; b < 4u; b++) {
                            if (rec->Report[2u + 6u * a] ==
                                rec->Report[2u + 6u * b]) {
                                dupId = TRUE;
                            }
                        }
                    }
                    if (dupId) duplicateContactIdFrames++;
                    /* Canonical 1008/1010 lifecycle audit: raw reports count
                     * every RAWPT entry; removals/repeats count remaining
                     * Tip1 blocks; the immediate PogoSendEmptyReports has0. */
                    if (rec->FrameSeq != 0) {
                        if (count8 == presentBlocks) canonicalCountAllEntriesFrames++;
                        else canonicalCountMismatchFrames++;
                        if (count8 > tips) canonicalReleaseCountedFrames++;
                    } else if (rec->SchedKind == 2u || rec->SchedKind == 3u) {
                        if (count8 != tips) canonicalCountMismatchFrames++;
                    } else if (count8 != 0 || tips != 0) {
                        canonicalCountMismatchFrames++;
                    }
                    /* v1.0.0.14 tap experiment: raw counted-release frames
                     * carry Tip0 blocks with flags=0x01 (Confidence=1,Tip=0,
                     * never Confidence=0).  Count their flags/IDs/XY (SLOT
                     * lines print details); only raw FrameSeq!=0 are counted. */
                    if (rec->FrameSeq != 0 && count8 > 0) {
                        ULONG tip0Here = 0;
                        for (a = 0; a < 4u; a++) {
                            UCHAR rf;
                            if (a >= count8) break;
                            rf = rec->Report[1u + 6u * a];
                            if ((rf & 0x02u) == 0) {
                                tip0Here++;
                                if ((rf & 0x01u) != 0) countedTip0Conf1Blocks++;
                                else countedTip0Conf0Blocks++;
                            }
                        }
                        if (tip0Here != 0) {
                            countedReleaseFrames++;
                            countedTip0Blocks += tip0Here;
                        }
                    }
                    /* v1.0.0.14 synthetic removal: active Tip1 blocks only,
                     * count==tips==present; no retained Tip0, unused tail
                     * flags=0 with unique IDs.  count0 removal area empty. */
                    if (rec->SchedKind == 2u) {
                        ULONG present = rec->SchedPresentBlocks;
                        BOOLEAN layoutOk = TRUE;
                        removalFrames++;
                        if (present > 4u) { present = 4u; layoutOk = FALSE; }
                        if (present != count8 || rec->SchedRetainedTip0 != 0)
                            layoutOk = FALSE;
                        for (a = 0; a < 4u; a++) {
                            UCHAR rf = rec->Report[1u + 6u * a];
                            if (a < count8) {
                                if (rf != 0x03u) layoutOk = FALSE;
                            } else {
                                if (rf != 0u) layoutOk = FALSE;
                            }
                        }
                        if (count8 != tips) {
                            removalCountMismatchFrames++;
                            layoutOk = FALSE;
                        }
                        if (count8 == 0) removalCountZeroFrames++;
                        removalTailBlocks += 4u - (count8 <= 4u ? count8 : 4u);
                        if (!layoutOk) removalLayoutMismatchFrames++;
                        if (!dupId) removalIdsUniqueFrames++;
                    }

                    /* Raw samples only: follow-up and PogoSendEmptyReports are
                     * synthetic lifecycle/control reports, not 125 Hz samples. */
                    if (rec->FrameSeq != 0) {
                        rawReports++;
                        if (rec->BatchId != lastBatchId) {
                            rawBatches++;
                            lastBatchId = rec->BatchId;
                        }
                        if (!rawSpanHave) {
                            rawSpanHave = TRUE;
                            rawFirstArrivalQpc = rec->RawArrivalQpc;
                            rawFirstScanUw = rec->ScanUw;
                        }
                        rawLastArrivalQpc = rec->RawArrivalQpc;
                        rawLastScanUw = rec->ScanUw;
                        if (tips != 0) {
                            rawActiveReports++;
                            if (rawPrevActive) {
                                ULONGLONG d = (rec->ScanUw > rawPrevActiveScanUw) ?
                                              (rec->ScanUw - rawPrevActiveScanUw) : 0;
                                rawActivePairs++;
                                rawDeltaSumTicks += d;
                                if (d > 100ULL) rawDeltaGt10++;
                                if (d > 167ULL) rawDeltaGt167++;
                                if (d >= 79ULL && d <= 81ULL) rawDeltaIn79to81++;
                                if (rawDeltaMaxTicks == 0 || d > rawDeltaMaxTicks)
                                    rawDeltaMaxTicks = (ULONG)d;
                                if (rawDeltaMinTicks == 0 || d < rawDeltaMinTicks)
                                    rawDeltaMinTicks = (ULONG)d;
                            }
                            rawPrevActive = TRUE;
                            rawPrevActiveScanUw = rec->ScanUw;
                        } else {
                            rawPrevActive = FALSE;
                        }
                    }
                    if (rec->SchedKind != 0) {
                        schedGenerated++;
                        if (rec->SchedKind == 1u) schedRaw++;
                        else if (rec->SchedKind == 2u) schedRemoval++;
                        else if (rec->SchedKind == 3u) schedRepeat++;
                        if (rec->SubmitState == POGO_DIAG_SUBMIT_OK &&
                            rec->QpcSubmit != 0) {
                            schedSubmitted++;
                            /* v1.0.0.16: audit successful raw PTP submissions
                             * in actual dispatch-record order.  A raw that
                             * overtakes an older raw is a reverse dispatch;
                             * a raw active sample older than a previously
                             * submitted release is a stale release follower. */
                            if (rec->SchedKind == 1u) {
                                BOOLEAN revFrame = FALSE, revArrival = FALSE;
                                BOOLEAN revEnqueue = FALSE;
                                rawOrderChecked++;
                                if (rawOrderHave) {
                                    revFrame = rec->FrameSeq < orderLastRawFrameSeq;
                                    revArrival = rec->RawArrivalQpc <
                                                 orderLastRawArrivalQpc;
                                    revEnqueue = orderLastRawEnqueueQpc != 0 &&
                                                 rec->SchedEnqueuedQpc != 0 &&
                                                 rec->SchedEnqueuedQpc <
                                                 orderLastRawEnqueueQpc;
                                    if (revFrame) rawReverseFrameSeq++;
                                    if (revArrival) rawReverseArrival++;
                                    if (revEnqueue) rawReverseEnqueue++;
                                    if (revFrame || revArrival || revEnqueue)
                                        rawReverseDispatch++;
                                }
                                rawOrderHave = TRUE;
                                orderLastRawFrameSeq = rec->FrameSeq;
                                orderLastRawArrivalQpc = rec->RawArrivalQpc;
                                orderLastRawEnqueueQpc = rec->SchedEnqueuedQpc;
                                if (rec->EdgeFlags &
                                    POGO_DIAG_EDGE_RELEASE_FRAME) {
                                    releaseOrderLive = TRUE;
                                    releaseOrderFrameSeq = rec->FrameSeq;
                                    releaseOrderArrivalQpc = rec->RawArrivalQpc;
                                    if (tips == 0)
                                        suppressedEmptyRemovalFrames++;
                                } else if (tips != 0 && releaseOrderLive) {
                                    if (rec->FrameSeq < releaseOrderFrameSeq ||
                                        rec->RawArrivalQpc <
                                        releaseOrderArrivalQpc) {
                                        releaseThenStaleActive++;
                                    } else {
                                        /* A newer sample is a legitimate
                                         * continuation/new gesture after a
                                         * partial release; not a failure. */
                                        releaseThenNewActive++;
                                        releaseOrderLive = FALSE;
                                    }
                                }
                            }
                            if (rec->EdgeFlags & POGO_DIAG_EDGE_BUTTON1_DOWN) {
                                ptpButtonDown++; ptpButtonEdges++;
                            }
                            if (rec->EdgeFlags & POGO_DIAG_EDGE_BUTTON2_DOWN) {
                                ptpButtonDown++; ptpButtonEdges++;
                            }
                            if (rec->EdgeFlags & POGO_DIAG_EDGE_BUTTON1_UP) {
                                ptpButtonUp++; ptpButtonEdges++;
                            }
                            if (rec->EdgeFlags & POGO_DIAG_EDGE_BUTTON2_UP) {
                                ptpButtonUp++; ptpButtonEdges++;
                            }
                            if (rec->SchedKind == 1u) schedRawSubmitted++;
                            else if (rec->SchedKind == 2u) schedRemovalSubmitted++;
                            else if (rec->SchedKind == 3u) schedRepeatSubmitted++;
                            if (schedTickHave &&
                                schedTickCurStream == rec->SchedStreamId &&
                                schedTickCurIndex == rec->SchedTickIndex) {
                                schedTickCurCount++;
                                if (schedTickCurCount == 2u) schedMultiTickCount++;
                            } else {
                                schedTickHave = TRUE;
                                schedTickCurStream = rec->SchedStreamId;
                                schedTickCurIndex = rec->SchedTickIndex;
                                schedTickCurCount = 1u;
                                schedTicksWithSubmit++;
                            }
                            if (schedTickCurCount > schedMaxTickSubmits)
                                schedMaxTickSubmits = schedTickCurCount;
                            if (rec->SchedPlannedDueQpc != 0 &&
                                rec->SchedTimerWakeQpc != 0) {
                                ULONG wd = PogoDiagUs(rec->SchedTimerWakeQpc >=
                                                      rec->SchedPlannedDueQpc ?
                                                      rec->SchedTimerWakeQpc -
                                                      rec->SchedPlannedDueQpc : 0,
                                                      freq);
                                ULONG bd = PogoDiagUs(rec->QpcBuild >=
                                                      rec->SchedPlannedDueQpc ?
                                                      rec->QpcBuild -
                                                      rec->SchedPlannedDueQpc : 0,
                                                      freq);
                                ULONG rd = PogoDiagUs(rec->SchedVhfReadyQpc >=
                                                      rec->SchedPlannedDueQpc ?
                                                      rec->SchedVhfReadyQpc -
                                                      rec->SchedPlannedDueQpc : 0,
                                                      freq);
                                wakePairs++;
                                wakeSumUs += wd;
                                dueBuildSumUs += bd;
                                readyDelaySumUs += rd;
                                if (wd > wakeMaxUs) wakeMaxUs = wd;
                                if (wd > 2000u) wakeGt2ms++;
                                if (bd > dueBuildMaxUs) dueBuildMaxUs = bd;
                                if (bd > 2000u) dueBuildGt2ms++;
                                if (rd > readyDelayMaxUs) readyDelayMaxUs = rd;
                                if (rd > 2000u) readyDelayGt2ms++;
                            }
                            if (rec->SchedKind == 1u && rec->SchedCritical == 0 &&
                                rec->QpcBuild >= rec->SchedEnqueuedQpc) {
                                ULONG md = (ULONG)PogoDiagUs(rec->QpcBuild -
                                                            rec->SchedEnqueuedQpc,
                                                            freq);
                                moveSamples++;
                                moveSumUs += md;
                                if (md > moveMaxUs) moveMaxUs = md;
                                if (md > 24000u) moveGt24ms++;
                            }
                            if (schedPrevValid &&
                                schedPrevStream == rec->SchedStreamId &&
                                rec->QpcSubmit >= schedPrevSubmitQpc) {
                                ULONG gapUs = (ULONG)PogoDiagUs(rec->QpcSubmit -
                                                               schedPrevSubmitQpc, freq);
                                schedIntervalPairs++;
                                schedSumUs += gapUs;
                                if (schedMinUs == 0 || gapUs < schedMinUs) schedMinUs = gapUs;
                                if (gapUs > schedMaxUs) schedMaxUs = gapUs;
                                if (gapUs > 10000u) schedGt10++;
                                if (gapUs > 16700u) schedGt167++;
                                if (gapUs < 2000u) schedBurst++;
                                if (rec->ScanUw >= schedPrevSubmitScanUw) {
                                    ULONG sd = (ULONG)(rec->ScanUw - schedPrevSubmitScanUw);
                                    if (schedScanMinTicks == 0 || sd < schedScanMinTicks)
                                        schedScanMinTicks = sd;
                                    if (sd > schedScanMaxTicks) schedScanMaxTicks = sd;
                                    if (sd > 100u) schedScanGt10Ticks++;
                                }
                            }
                            schedPrevValid = TRUE;
                            schedPrevStream = rec->SchedStreamId;
                            schedPrevSubmitQpc = rec->QpcSubmit;
                            schedPrevSubmitScanUw = rec->ScanUw;
                            if (rec->SchedKind == 1u && rec->SchedLinkId != 0) {
                                relReleaseLive = TRUE;
                                relReleaseLink = rec->SchedLinkId;
                                relReleaseStream = rec->SchedStreamId;
                                relReleaseQpc = rec->QpcSubmit;
                            } else if (rec->SchedKind == 2u) {
                                if (relReleaseLive &&
                                    relReleaseLink == rec->SchedLinkId &&
                                    relReleaseStream == rec->SchedStreamId &&
                                    rec->QpcSubmit >= relReleaseQpc) {
                                    ULONG gapUs = (ULONG)PogoDiagUs(rec->QpcSubmit -
                                                                   relReleaseQpc, freq);
                                    relRemovePairs++;
                                    relRemoveSumUs += gapUs;
                                    if (relRemoveMinUs == 0 || gapUs < relRemoveMinUs)
                                        relRemoveMinUs = gapUs;
                                    if (gapUs > relRemoveMaxUs) relRemoveMaxUs = gapUs;
                                }
                                relReleaseLive = FALSE;
                            }
                        }
                    }
                }
                PogoDiagPrint(&writer, "PTP seq=%u frame=%u report_seq=%u count=%u buttons=0x%X input_mode=%d function_switch=0x%X scan=0x%04X scan_us=%I64u scan_uw=%I64u scan_uw_us=%I64u scan_wraps=%u scan_ok=%u\r\n",
                              rec->Seq, rec->FrameSeq, rec->ReportSeq, count8,
                              buttons, rec->InputMode, rec->FunctionSwitch,
                              scan, (ULONGLONG)scan * 100ULL, rec->ScanUw,
                              rec->ScanUw * 100ULL,
                              scanWraps, scanOk ? 1u : 0u);
                for (slot = 0; slot < 4; slot++) {
                    ULONG o = 1u + 6u * slot;
                    UCHAR flags = rec->Report[o];
                    PogoDiagPrint(&writer, "SLOT seq=%u s=%u flags=0x%02X confidence=%u tip=%u contact_id=%u x=%u y=%u\r\n",
                                  rec->Seq, slot, (ULONG)flags,
                                  (ULONG)(flags & 1u),
                                  (ULONG)((flags >> 1) & 1u),
                                  (ULONG)rec->Report[o + 1u],
                                  (ULONG)(rec->Report[o + 2u] | (rec->Report[o + 3u] << 8)),
                                  (ULONG)(rec->Report[o + 4u] | (rec->Report[o + 5u] << 8)));
                }
                if (rec->EdgeFlags & POGO_DIAG_EDGE_RELEASE_FRAME) {
                    PogoDiagPrint(&writer, "RELEASE seq=%u ReleaseCountPolicy=CANONICAL_COUNTED_TIP0_PACED_125HZ count=%u raw_present=%u order=[s0:tip%u,id%u|s1:tip%u,id%u|s2:tip%u,id%u|s3:tip%u,id%u]\r\n",
                                  rec->Seq, count8, presentBlocks,
                                  (ULONG)((rec->Report[1] >> 1) & 1u), (ULONG)rec->Report[2],
                                  (ULONG)((rec->Report[7] >> 1) & 1u), (ULONG)rec->Report[8],
                                  (ULONG)((rec->Report[13] >> 1) & 1u), (ULONG)rec->Report[14],
                                  (ULONG)((rec->Report[19] >> 1) & 1u), (ULONG)rec->Report[20]);
                }
                if (rec->SchedKind == 2u) {
                    PogoDiagPrint(&writer, "REMOVAL seq=%u RemovalLayout=ACTIVE_ONLY_NO_RETAINED_TIP0 count=%u active_tip_blocks=%u present_blocks=%u tail_blocks=%u retained_tip0_blocks=0\r\n",
                                  rec->Seq, count8, count8,
                                  rec->SchedPresentBlocks, 4u - (count8 <= 4u ? count8 : 4u));
                }
                PogoDiagPrint(&writer, "REPORTHEX seq=%u report=%s\r\n", rec->Seq, rephex);
            } else {
                rejectRecords++;
                PogoDiagPrint(&writer, "REJECT seq=%u frame=%u raw_len=%u reason=%s\r\n",
                              rec->Seq, rec->FrameSeq, rec->InputLen,
                              PogoDiagRejectName(rec->Reject));
            }
            if (rec->InputLen >= 2 && rec->Input[1] != 0) {
                ULONG hdr = rec->Input[1], nf = (hdr - 1u) / 5u, ci;
                UCHAR rb = (rec->InputLen > 2) ? rec->Input[2] : 0;
                PogoDiagPrint(&writer, "RAW seq=%u hdr=0x%02X hdr_rem=%u fingers=%u raw_buttons=0x%02X\r\n",
                              rec->Seq, hdr, (hdr - 1u) % 5u, nf, (ULONG)rb);
                for (ci = 0; ci < nf && ci < 4; ci++) {
                    ULONG o = 3u + 5u * ci;
                    if (o + 4u < rec->InputLen) {
                        UCHAR b = rec->Input[o];
                        USHORT rx = (USHORT)(rec->Input[o + 1] | (rec->Input[o + 2] << 8));
                        USHORT ry = (USHORT)(rec->Input[o + 3] | (rec->Input[o + 4] << 8));
                        PogoDiagPrint(&writer, "RAWPT seq=%u idx=%u rawflags=0x%02X raw_id=%u down=%u x=%u y=%u\r\n",
                                      rec->Seq, ci, (ULONG)b, (ULONG)(b >> 4),
                                      (ULONG)(b & 1u), rx, ry);
                    } else {
                        PogoDiagPrint(&writer, "RAWPT seq=%u idx=%u TRUNCATED_INPUT len=%u need=%u\r\n",
                                      rec->Seq, ci, rec->InputLen, o + 5u);
                    }
                }
            }
            PogoDiagPrint(&writer, "TIME seq=%u recv_qpc=%I64u recv_us=%I64u build_qpc=%I64u build_us=%I64u attempt_qpc=%I64u attempt_us=%I64u submit_qpc=%I64u submit_us=%I64u lat_build_us=%I64u lat_attempt_us=%I64u lat_submit_us=%I64u\r\n",
                          rec->Seq, rec->QpcRecv, PogoDiagUs(rec->QpcRecv, freq),
                          rec->QpcBuild, PogoDiagUs(rec->QpcBuild, freq),
                          rec->QpcAttempt, PogoDiagUs(rec->QpcAttempt, freq),
                          rec->QpcSubmit, PogoDiagUs(rec->QpcSubmit, freq),
                          PogoDiagDeltaUs(rec->QpcBuild, rec->QpcRecv, freq),
                          PogoDiagDeltaUs(rec->QpcAttempt, rec->QpcRecv, freq),
                          PogoDiagDeltaUs(rec->QpcSubmit, rec->QpcRecv, freq));
            PogoDiagPrint(&writer, "STATE seq=%u edges=%s edge_flags=0x%08X queue_before=%u queue_after=%u queue_depth_submit=%u submit_state=%s submit_status=0x%08X attempts=%u failures=%u\r\n",
                          rec->Seq, edges, rec->EdgeFlags, rec->QueueBefore,
                          rec->QueueAfter, rec->QueueDepthSubmit,
                          PogoDiagSubmitName(rec->SubmitState), rec->Arg2,
                          rec->SubmitAttempts, rec->SubmitFailures);
            switch (rec->SubmitState) {
            case POGO_DIAG_SUBMIT_OK: submitted++; break;
            case POGO_DIAG_SUBMIT_RETRY_WAIT: retry++; break;
            case POGO_DIAG_SUBMIT_PURGED: purged++; break;
            case POGO_DIAG_SUBMIT_QUEUE_DROPPED: queueDropped++; break;
            default: pending++; break;
            }
        }
    }

    PogoDiagPrint(&writer, "RECORD_AREA END\r\n");
    PogoDiagPrint(&writer, "SUMMARY valid_reports=%u rejected=%u events=%u submit_ok=%u submit_retry_wait=%u submit_purged=%u submit_queue_dropped=%u submit_pending_other=%u\r\n",
                  validReports, rejectRecords, eventRecords, submitted, retry,
                  purged, queueDropped, pending);
    PogoDiagPrint(&writer, "SUMMARY qpc_freq_hz=%I64u scan_wraps=%u scan_backwards=%u scan_unwrapped_last=%I64u scan_hid_no_unwrap=1\r\n",
                  freq, scanWraps, scanBackwards, prevScanUw);
    PogoDiagPrint(&writer, "SUMMARY submitted_ptp_reports=%u submit_scan_equal_count=%u submit_scan_backward_count=%u submit_scan_stale_any=%u submit_contact_state_changes=%u submit_scan_equal_contact_change_count=%u submit_scan_backward_contact_change_count=%u submit_scan_stale_contact_change_count=%u submit_scan_equal_or_backward_contact_change=%u\r\n",
                  submitPtpCount, submitScanEqual, submitScanBackward,
                  submitScanEqual + submitScanBackward, submitContactChanges,
                  submitScanEqualContact, submitScanBackwardContact,
                  submitScanStaleContact, submitScanStaleContact);
    PogoDiagPrint(&writer, "SUMMARY touch_lifecycle release_frames=%u followup_reports=%u followup_count_zero=%u followup_reports_submitted=%u\r\n",
                  releaseFrames, followupReports, followupCountZero, followupSubmitted);
    PogoDiagPrint(&writer, "SUMMARY counted_release ReleaseCountPolicy=CANONICAL_COUNTED_TIP0_PACED_125HZ reports_checked=%u raw_count_all_entries_frames=%u counted_release_frames=%u count_mismatch_frames=%u\r\n",
                  validReports, canonicalCountAllEntriesFrames,
                  canonicalReleaseCountedFrames, canonicalCountMismatchFrames);
    PogoDiagPrint(&writer, "SUMMARY confidence_release ReleaseCountPolicy=CANONICAL_COUNTED_TIP0_PACED_125HZ counted_release_frames=%u counted_release_tip0_blocks=%u tip0_flags_0x01_conf1_count=%u tip0_flags_0x00_conf0_count=%u\r\n",
                  countedReleaseFrames, countedTip0Blocks,
                  countedTip0Conf1Blocks, countedTip0Conf0Blocks);
    PogoDiagPrint(&writer, "SUMMARY removal_layout RemovalLayout=ACTIVE_ONLY_NO_RETAINED_TIP0 count_policy=ACTIVE_TIP1_ONLY removal_frames=%u removal_count_zero_frames=%u removal_count_mismatch_frames=%u removal_layout_mismatch_frames=%u removal_tail_blocks=%u removal_ids_unique_frames=%u\r\n",
                  removalFrames, removalCountZeroFrames,
                  removalCountMismatchFrames, removalLayoutMismatchFrames,
                  removalTailBlocks, removalIdsUniqueFrames);
    PogoDiagPrint(&writer, "SUMMARY empty_followup_policy Policy=SKIP_COUNT0_REMOVAL_FULL_LIFT counted_tip0_release_is_final_on_full_lift=1 empty_removals_suppressed=%u emitted_zero_removal_frames=%u emitted_nonempty_active_only_removals=%u\r\n",
                  suppressedEmptyRemovalFrames, removalCountZeroFrames,
                  removalFrames >= removalCountZeroFrames ?
                  removalFrames - removalCountZeroFrames : 0u);
    PogoDiagPrint(&writer, "SUMMARY strict_fifo_order OrderPolicy=STRICT_ENQUEUE_FIFO_HEAD_ONLY CriticalUse=ANTI_EVICTION_ONLY raw_order_checked_frames=%u raw_reverse_dispatch_frames=%u raw_reverse_by_frame_seq=%u raw_reverse_by_arrival_qpc=%u raw_reverse_by_enqueue_qpc=%u release_then_stale_active_frames=%u release_then_newer_active_frames=%u\r\n",
                  rawOrderChecked, rawReverseDispatch, rawReverseFrameSeq,
                  rawReverseArrival, rawReverseEnqueue,
                  releaseThenStaleActive, releaseThenNewActive);
    {
        ULONG gt10PctX100 = 0, meanIntervalUs = 0, rateHzX100 = 0;
        ULONG schedMeanUs = 0, schedGt10PctX100 = 0, schedMeanRateHzX100 = 0;
        ULONG relMeanUs = 0;
        ULONGLONG scanSpanUs = 0, qpcSpanUs = 0, absDriftUs = 0;
        ULONG driftPctX100 = 0;

        if (rawActivePairs != 0) {
            gt10PctX100 = (rawDeltaGt10 * 10000u) / rawActivePairs;
            meanIntervalUs = (ULONG)((rawDeltaSumTicks * 100ULL) / rawActivePairs);
            if (rawDeltaSumTicks != 0) {
                rateHzX100 = (ULONG)(((ULONGLONG)rawActivePairs * 1000000ULL) /
                                     rawDeltaSumTicks);
            }
        }
        if (rawSpanHave && rawLastArrivalQpc >= rawFirstArrivalQpc) {
            scanSpanUs = (rawLastScanUw >= rawFirstScanUw) ?
                         (rawLastScanUw - rawFirstScanUw) * 100ULL : 0;
            qpcSpanUs = PogoDiagUs(rawLastArrivalQpc - rawFirstArrivalQpc, freq);
            absDriftUs = (scanSpanUs >= qpcSpanUs) ?
                         (scanSpanUs - qpcSpanUs) : (qpcSpanUs - scanSpanUs);
            if (qpcSpanUs != 0) {
                driftPctX100 = (ULONG)((absDriftUs * 10000ULL) / qpcSpanUs);
            }
        }
        if (schedIntervalPairs != 0) {
            schedMeanUs = schedSumUs / schedIntervalPairs;
            schedGt10PctX100 = (schedGt10 * 10000u) / schedIntervalPairs;
            if (schedMeanUs != 0) schedMeanRateHzX100 = 100000000u / schedMeanUs;
        }
        if (relRemovePairs != 0) {
            relMeanUs = relRemoveSumUs / relRemovePairs;
        }
        PogoDiagPrint(&writer, "SUMMARY raw_timing raw_batches=%u raw_reports=%u raw_active_reports=%u raw_active_adjacent_pairs=%u raw_active_delta_gt10ms_count=%u raw_active_delta_gt10ms_pct_x100=%u raw_active_delta_gt16_7ms_count=%u raw_active_delta_min_us=%u raw_active_delta_mean_us=%u raw_active_delta_max_us=%u raw_active_delta_in_7_9_to_8_1ms_count=%u raw_active_mean_rate_hz_x100=%u\r\n",
                      rawBatches, rawReports, rawActiveReports, rawActivePairs,
                      rawDeltaGt10, gt10PctX100, rawDeltaGt167,
                      rawDeltaMinTicks * 100u, meanIntervalUs,
                      rawDeltaMaxTicks * 100u, rawDeltaIn79to81, rateHzX100);
        PogoDiagPrint(&writer, "SUMMARY raw_qpc_drift raw_first_arrival_qpc=%I64u raw_last_arrival_qpc=%I64u raw_scan_span_us=%I64u raw_qpc_span_us=%I64u raw_abs_drift_us=%I64u raw_drift_pct_x100=%u (raw samples only; followup excluded; pct_x100/100=percent)\r\n",
                      rawFirstArrivalQpc, rawLastArrivalQpc, scanSpanUs,
                      qpcSpanUs, absDriftUs, driftPctX100);
        PogoDiagPrint(&writer, "SUMMARY contact_id_uniqueness reports_checked=%u duplicate_contact_id_frames=%u\r\n",
                      validReports, duplicateContactIdFrames);
        PogoDiagPrint(&writer, "SUMMARY sched_125hz scheduled_reports=%u scheduled_submitted=%u scheduled_not_submitted=%u raw=%u removal=%u repeat=%u raw_submitted=%u removal_submitted=%u repeat_submitted=%u\r\n",
                      schedGenerated, schedSubmitted, schedGenerated - schedSubmitted,
                      schedRaw, schedRemoval, schedRepeat,
                      schedRawSubmitted, schedRemovalSubmitted, schedRepeatSubmitted);
        PogoDiagPrint(&writer, "SUMMARY sched_timing actual_interval_pairs=%u actual_interval_min_us=%u actual_interval_mean_us=%u actual_interval_max_us=%u actual_interval_gt10ms_count=%u actual_interval_gt10ms_pct_x100=%u actual_interval_gt16_7ms_count=%u burst_lt2ms_count=%u ticks_with_submit=%u max_submits_per_tick=%u multi_submit_ticks=%u actual_mean_rate_hz_x100=%u scan_step_min_ticks=%u scan_step_max_ticks=%u scan_step_gt100ticks_count=%u\r\n",
                      schedIntervalPairs, schedMinUs, schedMeanUs, schedMaxUs,
                      schedGt10, schedGt10PctX100, schedGt167, schedBurst,
                      schedTicksWithSubmit, schedMaxTickSubmits,
                      schedMultiTickCount, schedMeanRateHzX100,
                      schedScanMinTicks, schedScanMaxTicks, schedScanGt10Ticks);
        PogoDiagPrint(&writer, "SUMMARY sched_release_to_removal release_removal_pairs=%u actual_gap_min_us=%u actual_gap_mean_us=%u actual_gap_max_us=%u\r\n",
                      relRemovePairs, relRemoveMinUs, relMeanUs, relRemoveMaxUs);
        PogoDiagPrint(&writer, "SUMMARY sched_sources dropped_movement=%u expired_movement=%u dropped_critical=%u purged=%u max_fifo_depth=%u\r\n",
                      schedDropMovement, schedExpiredMovement, schedDropCritical,
                      schedPurged, schedMaxDepth);
        PogoDiagPrint(&writer, "SUMMARY sched_ticks total_ticks=%u ticks_dispatched=%u ticks_raw=%u ticks_removal=%u ticks_repeat=%u ticks_empty=%u ticks_blocked_inflight=%u ticks_button_pending=%u ticks_skipped_serial=%u ticks_missed=%u ticks_wait_vhf_not_ready=%u tick_period_pairs=%u tick_period_min_us=%u tick_period_mean_us=%u tick_period_max_us=%u tick_period_gt10ms_count=%u tick_period_gt16_7ms_count=%u tick_planned_to_wake_mean_us=%u tick_planned_to_wake_max_us=%u tick_planned_to_wake_gt2ms=%u ptp_tick_callbacks=%u ptp_tick_timer_high_res=%u\r\n",
                      tickRecords, ticksDispatched, ticksRaw, ticksRemoval,
                      ticksRepeat, ticksEmpty, ticksBlocked, ticksButtonPending,
                      ticksSkippedSerial,
                      ticksBlocked + ticksSkippedSerial, ticksWaitReady,
                      tickPeriodPairs, tickPeriodMinUs,
                      tickPeriodPairs ? (ULONG)(tickPeriodSumUs / tickPeriodPairs) : 0u,
                      tickPeriodMaxUs, tickPeriodGt10ms, tickPeriodGt167ms,
                      tickRecords ? (ULONG)(tickWakeDelaySumUs / tickRecords) : 0u,
                      tickWakeDelayMaxUs, tickWakeDelayGt2ms,
                      ptpTickCallbacks, ptpTickTimerHighRes);
        PogoDiagPrint(&writer, "SUMMARY sched_wake_audit timer_mode=%s timer_high_res=%u timer_wakes=%u vhf_ready_callbacks=%u planned_to_timer_wake_pairs=%u mean_us=%u max_us=%u gt2ms=%u planned_to_build_mean_us=%u max_us=%u gt2ms=%u planned_to_vhf_ready_mean_us=%u max_us=%u gt2ms=%u movement_latency_samples=%u mean_us=%u max_us=%u gt24ms=%u\r\n",
                      pollTimerHighRes ? "EX_TIMER_HIGH_RESOLUTION" : "FALLBACK_LOW_RES",
                      pollTimerHighRes, pollTimerWakes, vhfReadyCallbacks,
                      wakePairs,
                      wakePairs ? (ULONG)(wakeSumUs / wakePairs) : 0u,
                      wakeMaxUs, wakeGt2ms,
                      wakePairs ? (ULONG)(dueBuildSumUs / wakePairs) : 0u,
                      dueBuildMaxUs, dueBuildGt2ms,
                      wakePairs ? (ULONG)(readyDelaySumUs / wakePairs) : 0u,
                      readyDelayMaxUs, readyDelayGt2ms,
                      moveSamples,
                      moveSamples ? (ULONG)(moveSumUs / moveSamples) : 0u,
                      moveMaxUs, moveGt24ms);
        PogoDiagPrint(&writer, "SUMMARY button_debounce stable_us=30000 button_source=raw_payload2_mask0x3 raw_button_edges=%u raw_button_down_edges=%u raw_button_up_edges=%u debounced_button_edges=%u debounced_button_down_edges=%u debounced_button_up_edges=%u ptp_button_edges=%u ptp_button_down_edges=%u ptp_button_up_edges=%u glitches_suppressed=%u\r\n",
                      rawButtonEdges, rawButtonDown, rawButtonUp,
                      debButtonEdges, debButtonDown, debButtonUp,
                      ptpButtonEdges, ptpButtonDown, ptpButtonUp,
                      rawButtonEdges >= debButtonEdges ?
                      rawButtonEdges - debButtonEdges : 0u);
        PogoDiagPrint(&writer, "SUMMARY delivery_pacing DELIVERY_PACING_ACTUAL_PACED_125HZ ptp_tick_us=8000 second_sample_delayed_by_scheduler=1 scan_time_assigned_at_dispatch=1\r\n");
    }
    PogoDiagPrint(&writer, "NOTES: every emitted report record has unique report_seq at actual paced dispatch. ReleaseCountPolicy=CANONICAL_COUNTED_TIP0_PACED_125HZ: raw canonical count includes Tip0; release is tick N; a partial-lift release is followed by its active-only removal on tick N+1, whereas v1.0.0.18 suppresses the count0 removal after a full lift. Use SUMMARY empty_followup_policy empty_removals_suppressed and emitted_zero_removal_frames=0. v1.0.0.16 restores the active-only removal behind its release and dispatches STRICTLY from FIFO head in enqueue/sample order; Critical is anti-eviction only. Use SUMMARY strict_fifo_order raw_reverse_dispatch_frames=0 and release_then_stale_active_frames=0. Scheduled PTP intervals use actual QpcSubmit timestamps in the same SchedStreamId (idle gaps between gestures excluded); use sched_timing for pacing acceptance. raw_timing remains a raw-producer ScanTime audit and may include repeat snapshots between raw samples. Delivered removal reports are marked role=followup/followup_frame; idle repeats are role=repeat/repeat_snapshot.\r\n");
    PogoDiagWriterFlush(&writer);
    st = writer.Status;
    Diag->StopCode = st;
    if (writer.Buf != NULL) {
        ExFreePoolWithTag(writer.Buf, POGO_DIAG_TAG);
    }
    (VOID)ZwClose(file);
    if (!NT_SUCCESS(st)) {
        POGO_LOG("TOUCHDIAG flush failed status=0x%08X\n", (ULONG)st);
    } else {
        POGO_LOG("TOUCHDIAG flushed records=%u reason=%u to C:\\Windows\\tb710pogo_diag.log\n",
                 count, stopReason);
    }
}
