#include <string.h>
#include "pogo_button.h"

static ULONG PogoButtonPop2(UCHAR Bits)
{
    return (ULONG)((Bits & 1u) != 0) + (ULONG)((Bits & 2u) != 0);
}

static ULONGLONG PogoButtonStableTicks(ULONGLONG QpcFreq)
{
    ULONGLONG perUs, ticks;
    if (QpcFreq == 0) {
        QpcFreq = 10000000ULL;
    }
    perUs = QpcFreq / 1000000ULL;
    if (perUs == 0) {
        perUs = 1;
    }
    ticks = perUs * POGO_BUTTON_DEBOUNCE_US;
    return ticks != 0 ? ticks : 1;
}

VOID PogoButtonDebounceInit(PPOGO_BUTTON_DEBOUNCE State)
{
    if (State == NULL) {
        return;
    }
    memset(State, 0, sizeof(*State));
}

VOID PogoButtonDebounceReset(PPOGO_BUTTON_DEBOUNCE State)
{
    if (State == NULL) {
        return;
    }
    State->Debounced = 0;
    State->Candidate = 0;
    State->LastRawBits = 0;
    State->Pending = FALSE;
    State->CandidateSinceQpc = 0;
}

static VOID PogoButtonCommit(PPOGO_BUTTON_DEBOUNCE State, UCHAR NewBits)
{
    UCHAR diff = (UCHAR)((State->Debounced ^ NewBits) & 0x3u);
    UCHAR down = (UCHAR)(diff & NewBits & 0x3u);
    UCHAR up = (UCHAR)(diff & (UCHAR)(~NewBits) & 0x3u);
    ULONG nDown = PogoButtonPop2(down);
    ULONG nUp = PogoButtonPop2(up);

    State->Debounced = (UCHAR)(NewBits & 0x3u);
    State->DebouncedDownEdges += nDown;
    State->DebouncedUpEdges += nUp;
    State->DebouncedEdges += nDown + nUp;
    State->Pending = FALSE;
    State->Candidate = State->Debounced;
    State->CandidateSinceQpc = 0;
}

UCHAR PogoButtonDebounceRaw(PPOGO_BUTTON_DEBOUNCE State, UCHAR RawBits,
                            ULONGLONG QpcTicks, ULONGLONG QpcFreq,
                            BOOLEAN *Committed)
{
    UCHAR raw = (UCHAR)(RawBits & 0x3u);
    UCHAR diff, down, up;
    BOOLEAN committed = FALSE;
    ULONGLONG stable;

    if (Committed != NULL) {
        *Committed = FALSE;
    }
    if (State == NULL) {
        return 0;
    }
    diff = (UCHAR)((State->LastRawBits ^ raw) & 0x3u);
    down = (UCHAR)(diff & raw & 0x3u);
    up = (UCHAR)(diff & (UCHAR)(~raw) & 0x3u);
    State->RawDownEdges += PogoButtonPop2(down);
    State->RawUpEdges += PogoButtonPop2(up);
    State->RawEdges += PogoButtonPop2((UCHAR)(down | up));
    State->LastRawBits = raw;

    if (State->Pending) {
        if (raw == State->Debounced) {
            /* Candidate reverted before 30ms: glitch suppressed. */
            State->Pending = FALSE;
            State->Candidate = raw;
            State->CandidateSinceQpc = 0;
        } else if (raw != State->Candidate) {
            /* Bounce changed to another non-settled value: restart 30ms. */
            State->Candidate = raw;
            State->CandidateSinceQpc = QpcTicks;
        }
    } else if (raw != State->Debounced) {
        State->Candidate = raw;
        State->CandidateSinceQpc = QpcTicks;
        State->Pending = TRUE;
    }

    stable = PogoButtonStableTicks(QpcFreq);
    if (State->Pending && QpcTicks >= State->CandidateSinceQpc &&
        (QpcTicks - State->CandidateSinceQpc) >= stable &&
        State->Candidate != State->Debounced) {
        PogoButtonCommit(State, State->Candidate);
        committed = TRUE;
    }
    if (Committed != NULL) {
        *Committed = committed;
    }
    return State->Debounced;
}

BOOLEAN PogoButtonDebounceTick(PPOGO_BUTTON_DEBOUNCE State,
                               ULONGLONG QpcTicks, ULONGLONG QpcFreq,
                               UCHAR *DebouncedOut, BOOLEAN *PendingOut)
{
    BOOLEAN committed = FALSE;
    ULONGLONG stable;

    if (State == NULL) {
        if (DebouncedOut != NULL) *DebouncedOut = 0;
        if (PendingOut != NULL) *PendingOut = FALSE;
        return FALSE;
    }
    stable = PogoButtonStableTicks(QpcFreq);
    if (State->Pending && QpcTicks >= State->CandidateSinceQpc &&
        (QpcTicks - State->CandidateSinceQpc) >= stable &&
        State->Candidate != State->Debounced) {
        PogoButtonCommit(State, State->Candidate);
        committed = TRUE;
    }
    if (DebouncedOut != NULL) {
        *DebouncedOut = State->Debounced;
    }
    if (PendingOut != NULL) {
        *PendingOut = State->Pending;
    }
    return committed;
}
