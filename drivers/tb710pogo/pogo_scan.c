#include "pogo_scan.h"

VOID PogoScanReset(PPOGO_SCAN_COUNTER Counter)
{
    if (Counter != NULL) {
        Counter->LastUw = 0;
    }
}

ULONGLONG PogoScanNext(PPOGO_SCAN_COUNTER Counter, ULONGLONG QpcTicks,
                       ULONGLONG QpcFreq)
{
    return PogoScanNextAt(Counter, PogoScanQpcToUw(QpcTicks, QpcFreq));
}

VOID PogoScanWriteReport(UCHAR *Report, ULONGLONG ScanUw)
{
    if (Report == NULL) {
        return;
    }
    Report[POGO_SCAN_REPORT_OFFSET] = (UCHAR)(ScanUw & 0xFFULL);
    Report[POGO_SCAN_REPORT_OFFSET + 1u] =
        (UCHAR)((ScanUw >> 8) & 0xFFULL);
}

ULONGLONG PogoScanQpcToUw(ULONGLONG QpcTicks, ULONGLONG QpcFreq)
{
    ULONGLONG divisor = QpcFreq / POGO_SCAN_TICKS_PER_UNIT;
    if (divisor == 0) {
        divisor = 1;
    }
    return QpcTicks / divisor;
}

ULONGLONG PogoScanNextAt(PPOGO_SCAN_COUNTER Counter, ULONGLONG CandidateUw)
{
    if (Counter == NULL) {
        return 0;
    }
    if (CandidateUw <= Counter->LastUw) {
        CandidateUw = Counter->LastUw + 1ULL;
    }
    Counter->LastUw = CandidateUw;
    return CandidateUw;
}

VOID PogoBatchClockReset(PPOGO_BATCH_CLOCK Clock)
{
    if (Clock != NULL) {
        Clock->PrevArrivalUw = 0;
        Clock->LastVirtualUw = 0;
        Clock->HasPrev = FALSE;
    }
}

VOID PogoBatchClockPlan(PPOGO_BATCH_CLOCK Clock, BOOLEAN ContinueContact,
                        ULONGLONG ArrivalUw, ULONG Count,
                        ULONGLONG LastAssignedUw,
                        ULONGLONG OutUw[POGO_SCAN_BATCH_MAX],
                        ULONG *RuleOut)
{
    ULONG i, rule = POGO_BATCH_RULE_NONE;
    ULONGLONG prev;

    if (RuleOut != NULL) {
        *RuleOut = POGO_BATCH_RULE_NONE;
    }
    if (Clock == NULL || OutUw == NULL || Count == 0) {
        return;
    }
    if (Count > POGO_SCAN_BATCH_MAX) {
        Count = POGO_SCAN_BATCH_MAX;
    }

    if (ContinueContact && Clock->HasPrev) {
        ULONGLONG gap;
        ULONGLONG total;
        ULONGLONG v = Clock->LastVirtualUw;
        if (ArrivalUw > v) {
            gap = ArrivalUw - v;
        } else {
            gap = 0;
        }
        if (gap < (ULONGLONG)Count * POGO_SCAN_MIN_STEP_UW) {
            total = (ULONGLONG)Count * POGO_SCAN_MIN_STEP_UW;
            rule = POGO_BATCH_RULE_VIRTUAL_SAT;
        } else if (gap > (ULONGLONG)Count * POGO_SCAN_MAX_STEP_UW) {
            total = (ULONGLONG)Count * POGO_SCAN_MAX_STEP_UW;
            rule = POGO_BATCH_RULE_VIRTUAL_SAT;
        } else {
            total = gap;
            rule = POGO_BATCH_RULE_ACTUAL_GAP;
        }
        for (i = 0; i < Count; i++) {
            /* uniform integer split of total; each step is 79..81 ticks */
            OutUw[i] = v + (total * (ULONGLONG)(i + 1u)) /
                           (ULONGLONG)Count;
        }
    } else {
        /* Fresh contact/idle anchor or implausible gap: nominal 125 Hz samples
         * placed backward from arrival, keeping the last at arrival QPC. */
        ULONGLONG back = (ULONGLONG)(Count - 1u) * POGO_SCAN_NOMINAL_SAMPLE_UW;
        ULONGLONG start = (ArrivalUw >= back) ? (ArrivalUw - back) : 0;
        for (i = 0; i < Count; i++) {
            OutUw[i] = start + (ULONGLONG)i * POGO_SCAN_NOMINAL_SAMPLE_UW;
        }
        rule = POGO_BATCH_RULE_NOMINAL;
    }

    /* Never go backward relative to the previous emitted report (which may
     * include a +1 tick follow-up or a concurrent synthetic report). */
    prev = LastAssignedUw;
    for (i = 0; i < Count; i++) {
        if (OutUw[i] <= prev) {
            OutUw[i] = prev + 1ULL;
        }
        prev = OutUw[i];
    }

    Clock->PrevArrivalUw = ArrivalUw;
    Clock->LastVirtualUw = OutUw[Count - 1u];
    Clock->HasPrev = TRUE;
    if (RuleOut != NULL) {
        *RuleOut = rule;
    }
}
