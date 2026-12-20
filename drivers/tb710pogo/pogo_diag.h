/*
 * Low-overhead diagnostic trace for v1.0.0.16 strict-FIFO lifecycle build.
 *
 * Every record is a fixed-size struct in one preallocated nonpaged ring.  No
 * file I/O happens per frame.  The window starts at the first received 0x13
 * frame, ends after POGO_DIAG_WINDOW_MS or on unplug, and is then written once
 * to C:\Windows\tb710pogo_diag.log by PogoDiagFlush().
 */
#ifndef POGO_DIAG_H
#define POGO_DIAG_H

#include "pogo_compat.h"

#define POGO_DIAG_RECORD_CAP       65536u
#define POGO_DIAG_INPUT_BYTES      64u
#define POGO_DIAG_REPORT_BYTES     29u
#define POGO_DIAG_WINDOW_MS        60000u
#define POGO_DIAG_NO_SLOT          0xFFFFFFFFu

#define POGO_DIAG_KIND_FRAME       1u
#define POGO_DIAG_KIND_EVENT       2u
#define POGO_DIAG_KIND_TICK        3u

/* EdgeFlags: one bit per reported transition, or an event category. */
#define POGO_DIAG_EDGE_TIP_DOWN(s)   (1u << (s))       /* slot 0..3: 0 -> 1 */
#define POGO_DIAG_EDGE_TIP_UP(s)     (1u << (4u + (s))) /* slot 0..3: 1 -> 0 */
#define POGO_DIAG_EDGE_COUNT_CHG     (1u << 8)
#define POGO_DIAG_EDGE_BUTTON1_DOWN  (1u << 9)
#define POGO_DIAG_EDGE_BUTTON1_UP    (1u << 10)
#define POGO_DIAG_EDGE_BUTTON2_DOWN  (1u << 11)
#define POGO_DIAG_EDGE_BUTTON2_UP    (1u << 12)
#define POGO_DIAG_EDGE_ID_CHG(s)     (1u << (13u + (s))) /* ID changed while tip stays */
#define POGO_DIAG_EDGE_INPUT_MODE    (1u << 17)
#define POGO_DIAG_EDGE_FUNC_SWITCH   (1u << 18)
#define POGO_DIAG_EDGE_PLUG          (1u << 19)
#define POGO_DIAG_EDGE_UNPLUG        (1u << 20)
#define POGO_DIAG_EDGE_REINIT        (1u << 21)
#define POGO_DIAG_EDGE_FIRST_REPORT  (1u << 22)
#define POGO_DIAG_EDGE_REJECT        (1u << 23)
#define POGO_DIAG_EDGE_PURGED        (1u << 24)
#define POGO_DIAG_EDGE_QUEUE_FULL    (1u << 25)
#define POGO_DIAG_EDGE_SCAN_STALE    (1u << 26) /* submitted scan <= prev submitted scan */
#define POGO_DIAG_EDGE_SCAN_STALE_CONTACT (1u << 27) /* ...and contact state changed */
#define POGO_DIAG_EDGE_RELEASE_FRAME (1u << 28) /* raw frame contained a contact release */
#define POGO_DIAG_EDGE_FOLLOWUP      (1u << 29) /* synthetic post-release follow-up report */
#define POGO_DIAG_EDGE_REPEAT_SNAPSHOT (1u << 30) /* v1.0.0.10 idle tick repeats active snapshot */

#define POGO_DIAG_REJECT_NONE          0u
#define POGO_DIAG_REJECT_SHORT_HDR     1u
#define POGO_DIAG_REJECT_FINGERS_HIGH  2u
#define POGO_DIAG_REJECT_LEN_SHORT     3u

#define POGO_DIAG_SUBMIT_PENDING       0u
#define POGO_DIAG_SUBMIT_OK            1u
#define POGO_DIAG_SUBMIT_RETRY_WAIT    2u
#define POGO_DIAG_SUBMIT_PURGED        3u
#define POGO_DIAG_SUBMIT_QUEUE_DROPPED 4u

/* v1.0.0.12 per-tick reason in TickReason. */
#define POGO_DIAG_TICK_DISPATCHED        0u /* one PTP built/enqueued, VHF ready at selection */
#define POGO_DIAG_TICK_DISPATCH_WAIT_READY 1u /* built/enqueued but VHF not ready yet */
#define POGO_DIAG_TICK_EMPTY_IDLE        2u /* FIFO empty + last snapshot no contacts/no buttons */
#define POGO_DIAG_TICK_BLOCKED_INFLIGHT  3u /* previous in-flight still not accepted */
#define POGO_DIAG_TICK_VHF_NOT_STARTED   4u /* VHF not started yet (not a missed contact tick) */
#define POGO_DIAG_TICK_BUTTON_PENDING    5u /* debounce candidate waiting; pacer kept alive */

#define POGO_DIAG_STOP_DURATION        1u
#define POGO_DIAG_STOP_UNPLUG          2u
#define POGO_DIAG_STOP_CLEANUP         3u
#define POGO_DIAG_STOP_NO_WINDOW       4u

typedef struct _POGO_DIAG_RECORD {
    ULONG     Kind;              /* FRAME or EVENT */
    ULONG     Seq;               /* diag record sequence, 1-based */
    ULONG     FrameSeq;          /* PogoOnFrame frameNo; 0 for non-frame events */
    ULONG     ReportSeq;         /* PTP input-report sequence, 0 if no report */
    ULONGLONG QpcRecv;           /* original 0x13 frame receipt (QPC ticks) */
    ULONGLONG QpcBuild;          /* report fully constructed (QPC ticks) */
    ULONGLONG QpcAttempt;        /* latest VHF submit attempt (QPC ticks) */
    ULONGLONG QpcSubmit;         /* successful submit, 0 if not submitted */
    ULONGLONG ScanUw;            /* v1.0.0.5 allocated unwrapped 100 us Scan Time */
    ULONGLONG RawArrivalQpc;     /* v1.0.0.8 original raw frame arrival QPC tick */
    ULONG     BatchId;           /* 1-based delivery batch id; 0 = non-raw synthetic */
    ULONG     BatchSize;         /* raw frames grouped in that delivery batch */
    ULONG     BatchIdx;          /* 0-based index inside that delivery batch */
    /* v1.0.0.10 125Hz-report scheduler audit. */
    ULONG     SchedKind;         /* 0 direct, 1 raw, 2 removal, 3 repeat snapshot */
    ULONG     SchedDepth;        /* PTP FIFO depth incl. this item at dispatch */
    ULONG     SchedTickIndex;    /* 0-based tick inside its active stream */
    ULONG     SchedStreamId;     /* contiguous scheduled stream id */
    ULONG     SchedLinkId;       /* shared release/removal link id, 0 otherwise */
    ULONG     SchedCritical;
    ULONG     SchedRetainedTip0; /* v1.0.0.14 removal always 0 (active-only empty removal) */
    ULONG     SchedPresentBlocks;/* raw entries / active removal present blocks */
    ULONGLONG SchedEnqueuedQpc;  /* when producer/handoff placed it in PTP FIFO */
    /* v1.0.0.11 timer/wake/VHF-ready diagnosis (per paced tick). */
    ULONGLONG SchedPlannedDueQpc;/* planned due grid QPC for this tick (first=dispatch) */
    ULONGLONG SchedTimerWakeQpc; /* actual high-resolution timer callback QPC */
    ULONGLONG SchedVhfReadyQpc;  /* VHF ready callback QPC that allowed this submit */
    /* v1.0.0.12 per-8ms-tick audit record (Kind=POGO_DIAG_KIND_TICK). */
    ULONGLONG TickPlannedDueQpc; /* timer callback expected deadline QPC */
    ULONGLONG TickWakeQpc;       /* timer callback actual entry QPC */
    ULONG     TickId;            /* 1-based global hardware PTP tick id */
    ULONG     TickDispatched;    /* 1 if this tick built/enqueued an in-flight PTP */
    ULONG     TickKind;          /* 0 none, 1 raw, 2 removal, 3 repeat */
    ULONG     TickDepth;         /* PTP FIFO depth observed at tick entry */
    ULONG     TickVhfReady;      /* E->VhfReady observed at tick entry/selection */
    ULONG     TickReason;        /* POGO_DIAG_TICK_REASON_* */
    ULONG     InputLen;          /* decrypted 0x13 payload length */
    ULONG     Reject;            /* POGO_DIAG_REJECT_* */
    ULONG     EdgeFlags;         /* POGO_DIAG_EDGE_* */
    ULONG     Arg1;              /* event argument / dropped report seq / count */
    ULONG     Arg2;              /* event argument */
    LONG      InputMode;         /* snapshot at construction */
    LONG      FunctionSwitch;    /* snapshot at construction */
    ULONG     QueueBefore;       /* ReportCount immediately before enqueue */
    ULONG     QueueAfter;        /* ReportCount immediately after enqueue */
    ULONG     QueueDepthSubmit;  /* ReportCount before dequeuing for an attempt */
    ULONG     SubmitState;       /* POGO_DIAG_SUBMIT_* */
    ULONG     SubmitAttempts;    /* VhfReadReportSubmit calls for this report */
    ULONG     SubmitFailures;    /* non-NT_SUCCESS calls */
    UCHAR     ReportValid;       /* 1 if bytes[29] is a generated PTP report */
    UCHAR     InputStored;       /* bytes valid in Input[] (<= POGO_DIAG_INPUT_BYTES) */
    UCHAR     Reserve[2];
    UCHAR     Report[POGO_DIAG_REPORT_BYTES];
    UCHAR     Input[POGO_DIAG_INPUT_BYTES];
} POGO_DIAG_RECORD, *PPOGO_DIAG_RECORD;

typedef struct _POGO_DIAG_STATE {
    KSPIN_LOCK          Lock;
    PPOGO_DIAG_RECORD   Records;       /* nonpaged ring, Capacity elements */
    ULONG               Capacity;
    ULONG               Head;           /* next write index */
    ULONG               Count;          /* valid records, capped at Capacity */
    ULONG               NextSeq;        /* next diag record sequence */
    ULONG               NextReportSeq;  /* next PTP input-report sequence */
    ULONG               RingDrops;      /* records overwritten after ring fill */
    volatile LONG       QueueFullDrops; /* queued reports evicted on full queue */
    ULONG               StopReason;
    ULONG               StopCode;       /* status of log file write */
    ULONGLONG           QpcFreq;
    ULONGLONG           WindowStartQpc;
    ULONGLONG           StopQpc;
    BOOLEAN             Initialized;
    BOOLEAN             WindowStarted;
    BOOLEAN             Done;
    BOOLEAN             PrevReportValid;
    LONG                PrevInputMode;
    LONG                PrevFunctionSwitch;
    UCHAR               PrevReport[POGO_DIAG_REPORT_BYTES];
    /* v1.0.0.5 submission-time ScanTime/contact-state audit (successful submits). */
    BOOLEAN             SubmittedPtpSeen;
    ULONGLONG           SubmittedLastScanUw;
    UCHAR               SubmittedLastReport[POGO_DIAG_REPORT_BYTES];
    ULONG               SubmittedPtpCount;
    ULONG               SubmitScanEqualCount;
    ULONG               SubmitScanBackwardCount;
    ULONG               SubmitScanStaleContactChangeCount;
    ULONG               SubmitScanEqualContactChangeCount;
    ULONG               SubmitScanBackwardContactChangeCount;
    ULONG               SubmitContactStateChanges;
    /* v1.0.0.10 scheduler bookkeeping (ring records carry per-report detail). */
    volatile LONG       SchedDroppedMovement;
    volatile LONG       SchedDroppedCritical;
    volatile LONG       SchedExpiredMovement;
    volatile LONG       SchedPurged;
    volatile LONG       SchedMaxDepth;
    volatile LONG       PollTimerWakes;
    volatile LONG       VhfReadyCallbacks;
    volatile LONG       PollTimerHighRes; /* 1 = EX_TIMER_HIGH_RESOLUTION allocated */
    volatile LONG       PtpTickCallbacks;
    volatile LONG       PtpTickTimerHighRes;
    /* v1.0.0.14 Button1/2 debounce audit (copied from pure state under lock). */
    volatile LONG       ButtonRawEdges;
    volatile LONG       ButtonRawDownEdges;
    volatile LONG       ButtonRawUpEdges;
    volatile LONG       ButtonDebouncedEdges;
    volatile LONG       ButtonDebouncedDownEdges;
    volatile LONG       ButtonDebouncedUpEdges;
} POGO_DIAG_STATE, *PPOGO_DIAG_STATE;

NTSTATUS PogoDiagInitialize(PPOGO_DIAG_STATE Diag);
VOID PogoDiagCleanup(PPOGO_DIAG_STATE Diag);

/* Insert a frame/input record and return its ring slot (or POGO_DIAG_NO_SLOT).
 * On success Rec->Seq and Rec->ReportSeq (when ReportValid) are filled. */
ULONG PogoDiagAddFrame(PPOGO_DIAG_STATE Diag, POGO_DIAG_RECORD *Rec);

/* Insert an event-only record (plug/unplug/reinit/feature changes/purge). */
VOID PogoDiagAddEvent(PPOGO_DIAG_STATE Diag, ULONG EdgeFlags, ULONG Arg1,
                      ULONG Arg2, ULONGLONG QpcRecv);

VOID PogoDiagSetQueue(PPOGO_DIAG_STATE Diag, ULONG Slot, ULONG Seq,
                      ULONG QueueBefore, ULONG QueueAfter);
VOID PogoDiagNoteAttempt(PPOGO_DIAG_STATE Diag, ULONG Slot, ULONG Seq,
                         NTSTATUS Status, ULONGLONG QpcBeforeCall,
                         ULONGLONG QpcAfterCall, ULONG QueueDepthBeforeDequeue);
VOID PogoDiagMarkReportOutcome(PPOGO_DIAG_STATE Diag, ULONG Slot, ULONG Seq,
                               ULONG FinalState, ULONG Arg1, ULONGLONG Qpc);
/* v1.0.0.11: record the VHF-ready callback QPC actually used for a paced report. */
VOID PogoDiagNoteSchedReady(PPOGO_DIAG_STATE Diag, ULONG Slot, ULONG Seq,
                            ULONGLONG ReadyQpc);

/* Worker-thread timer: flush once the fixed diagnostic window has elapsed. */
VOID PogoDiagPollWindow(PPOGO_DIAG_STATE Diag);
/* PASSIVE_LEVEL: stop recording and write the whole ring once. Idempotent. */
VOID PogoDiagFlush(PPOGO_DIAG_STATE Diag, ULONG Reason);

ULONGLONG PogoDiagQpc(VOID);

#endif /* POGO_DIAG_H */
