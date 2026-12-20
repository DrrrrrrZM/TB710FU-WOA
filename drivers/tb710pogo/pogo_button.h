/*
 * Pure PTP Button1/Button2 debounce state machine (v1.0.0.14).
 *
 * Input is only the raw touch payload[2]&0x3 bits (bit0 Button1, bit1
 * Button2).  A change becomes committed only after the raw value has stayed
 * equal to the candidate for POGO_BUTTON_DEBOUNCE_US (30ms).  Raw samples
 * advance candidates/counters; paced PTP ticks also call Tick so a stable
 * pending state is committed even when no further raw sample arrives.
 * No OS types are used here; the driver protects the state with its spinlock.
 */
#ifndef POGO_BUTTON_H
#define POGO_BUTTON_H

#include "pogo_compat.h"

#define POGO_BUTTON_DEBOUNCE_US 30000ULL /* 30 ms: >0..16ms jitter, <<78ms real press */

typedef struct _POGO_BUTTON_DEBOUNCE {
    UCHAR     Debounced;          /* committed button bits written into PTP */
    UCHAR     Candidate;          /* raw bits waiting for stability */
    UCHAR     LastRawBits;        /* previous raw sample, for raw edge counters */
    BOOLEAN   Pending;            /* Candidate differs from Debounced */
    ULONGLONG CandidateSinceQpc;  /* QPC tick when this candidate first seen */
    ULONG     RawEdges;           /* total raw bit transitions (down+up) */
    ULONG     RawDownEdges;       /* raw bit 0->1 transitions */
    ULONG     RawUpEdges;         /* raw bit 1->0 transitions */
    ULONG     DebouncedEdges;     /* committed transitions (down+up) */
    ULONG     DebouncedDownEdges;
    ULONG     DebouncedUpEdges;
} POGO_BUTTON_DEBOUNCE, *PPOGO_BUTTON_DEBOUNCE;

/* Zero everything including counters (device creation). */
VOID PogoButtonDebounceInit(PPOGO_BUTTON_DEBOUNCE State);
/* Clear dynamic debounce state to released/zero but preserve counters for
 * the diagnostic window (D0Entry/session/power-off reset). */
VOID PogoButtonDebounceReset(PPOGO_BUTTON_DEBOUNCE State);

/*
 * Feed one raw sample at its QPC arrival.  Updates raw edge counters and
 * pending candidate/stability timer, commits immediately if this sample is
 * itself >=30ms after CandidateSince.  Returns the debounced bits; *Committed
 * is TRUE iff this call committed a debounced state change.
 */
UCHAR PogoButtonDebounceRaw(PPOGO_BUTTON_DEBOUNCE State, UCHAR RawBits,
                            ULONGLONG QpcTicks, ULONGLONG QpcFreq,
                            BOOLEAN *Committed);

/*
 * Paced-tick service at QpcTicks: commits a pending stable candidate even if
 * no new raw samples arrive.  Returns TRUE iff committed this call.
 * *DebouncedOut gets committed bits, *PendingOut remains candidate waiting.
 */
BOOLEAN PogoButtonDebounceTick(PPOGO_BUTTON_DEBOUNCE State,
                               ULONGLONG QpcTicks, ULONGLONG QpcFreq,
                               UCHAR *DebouncedOut, BOOLEAN *PendingOut);

#endif /* POGO_BUTTON_H */
