/*
 * Strictly increasing PTP Scan Time allocator (v1.0.0.5).
 *
 * Microsoft's Windows Precision Touchpad requirements specify Scan Time in
 * 100 us units and reject a duplicated Scan Time in two sequential frames.
 * The keyboard MCU sends complete contact state frames in bulk, so two or
 * three state transitions can be consumed by this driver inside one 100 us
 * QPC bucket.  Allocate the Scan Time once per generated PTP report and force
 * the unwrapped 64-bit value strictly upward before writing its low 16 bits.
 *
 * Pure arithmetic (no WDK calls) so the host tests exercise the exact code.
 */
#ifndef POGO_SCAN_H
#define POGO_SCAN_H

#include "pogo_compat.h"

#define POGO_SCAN_TICKS_PER_UNIT 10000ULL /* 100 us in 100 ns units */
#define POGO_SCAN_REPORT_OFFSET   25u
#define POGO_SCAN_BATCH_MAX       16u
#define POGO_SCAN_NOMINAL_SAMPLE_UW 80ULL  /* 8.0 ms = 125 Hz */
#define POGO_SCAN_MIN_STEP_UW       79ULL  /* 7.9 ms lower bound for active steps */
#define POGO_SCAN_MAX_STEP_UW       81ULL  /* 8.1 ms upper bound for active steps */

typedef struct _POGO_SCAN_COUNTER {
    ULONGLONG LastUw; /* last allocated unwrapped Scan Time, in 100 us units */
} POGO_SCAN_COUNTER, *PPOGO_SCAN_COUNTER;

VOID PogoScanReset(PPOGO_SCAN_COUNTER Counter);

/*
 * candidate = QpcTicks / (QpcFreq / 10000);
 * if (candidate <= LastUw) candidate = LastUw + 1;
 * LastUw = candidate; return candidate;
 *
 * The returned value is intentionally wider than the 16-bit HID field; only
 * its low 16 bits are stored in the report and normal 16-bit wrap is expected.
 */
ULONGLONG PogoScanNext(PPOGO_SCAN_COUNTER Counter, ULONGLONG QpcTicks,
                       ULONGLONG QpcFreq);

/* report[25..26] = little-endian low 16 bits of ScanUw. */
VOID PogoScanWriteReport(UCHAR *Report, ULONGLONG ScanUw);

/* v1.0.0.8: QPC-batch timing helpers. */
ULONGLONG PogoScanQpcToUw(ULONGLONG QpcTicks, ULONGLONG QpcFreq);
/* Allocate an explicit candidate time (still enforces strict > LastUw). */
ULONGLONG PogoScanNextAt(PPOGO_SCAN_COUNTER Counter, ULONGLONG CandidateUw);

typedef struct _POGO_BATCH_CLOCK {
    ULONGLONG PrevArrivalUw;
    ULONGLONG LastVirtualUw;
    BOOLEAN   HasPrev;
} POGO_BATCH_CLOCK, *PPOGO_BATCH_CLOCK;

#define POGO_BATCH_RULE_NONE       0u
#define POGO_BATCH_RULE_NOMINAL    1u /* contact start/idle or implausible gap */
#define POGO_BATCH_RULE_ACTUAL_GAP 2u /* gap/N inside [7.9ms,8.1ms] -> split */
#define POGO_BATCH_RULE_VIRTUAL_SAT 3u /* gap/N clamped to [79,81] ticks */

VOID PogoBatchClockReset(PPOGO_BATCH_CLOCK Clock);
/*
 * Plan N sample timestamps for a delivery batch ending at ArrivalUw (100 us
 * units from QPC).  New contact/idle uses nominal 8 ms spacing ending at
 * arrival.  While contact continues, the virtual 125 Hz clock advances from
 * LastVirtualUw by G/N per sample, with every step clamped to 7.9..8.1 ms:
 * gap G=ArrivalUw-LastVirtualUw is distributed uniformly when G/N is in
 * [79,81] ticks; otherwise all steps saturate at 79 or 81 ticks while the
 * phase error is absorbed over following batches.  This bounds every active
 * raw step to 7.9..8.1 ms without cumulative clock drift against QPC.
 * Every result is then forced strictly greater than LastAssignedUw and the
 * preceding value.  *RuleOut receives POGO_BATCH_RULE_*.
 */
VOID PogoBatchClockPlan(PPOGO_BATCH_CLOCK Clock, BOOLEAN ContinueContact,
                        ULONGLONG ArrivalUw, ULONG Count,
                        ULONGLONG LastAssignedUw,
                        ULONGLONG OutUw[POGO_SCAN_BATCH_MAX],
                        ULONG *RuleOut);

#endif /* POGO_SCAN_H */
