/* Host tests for pure PTP Button1/2 debounce (v1.0.0.14). */
#include <stdio.h>
#include <string.h>
#include "pogo_button.h"

static unsigned failures;
#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); failures++; } \
} while (0)

#define TICKS_PER_US 10ULL /* 10MHz QPC */
#define MS(x) ((ULONGLONG)(x) * 1000ULL * TICKS_PER_US)
#define FREQ 10000000ULL

int main(void)
{
    POGO_BUTTON_DEBOUNCE d;
    BOOLEAN committed = FALSE, pending = FALSE;
    UCHAR deb = 0, r;
    ULONGLONG t, start;

    /* Clean Button1 press/release: exactly one down + one up debounced edge. */
    PogoButtonDebounceInit(&d);
    start = MS(100);
    r = PogoButtonDebounceRaw(&d, 1, start, FREQ, &committed);
    CHECK(r == 0 && !committed && d.Pending && d.Candidate == 1);
    CHECK(d.RawEdges == 1 && d.RawDownEdges == 1 && d.RawUpEdges == 0);
    t = start + MS(8);
    r = PogoButtonDebounceRaw(&d, 1, t, FREQ, &committed);
    CHECK(r == 0 && !committed && d.RawEdges == 1);
    t = start + MS(29) + 9999ULL;
    r = PogoButtonDebounceRaw(&d, 1, t, FREQ, &committed);
    CHECK(r == 0 && !committed && d.Pending);
    t = start + MS(30);
    r = PogoButtonDebounceRaw(&d, 1, t, FREQ, &committed);
    CHECK(r == 1 && committed && !d.Pending);
    CHECK(d.RawEdges == 1 && d.DebouncedEdges == 1 && d.DebouncedDownEdges == 1);
    /* No repeated down edge while held / repeated reports. */
    for (t += MS(8); t < start + MS(78); t += MS(8)) {
        r = PogoButtonDebounceRaw(&d, 1, t, FREQ, &committed);
        CHECK(r == 1 && !committed);
    }
    CHECK(d.DebouncedEdges == 1 && d.RawEdges == 1);

    /* Release begins a new 30ms stability period. */
    t = start + MS(100);
    r = PogoButtonDebounceRaw(&d, 0, t, FREQ, &committed);
    CHECK(r == 1 && !committed && d.Pending && d.Candidate == 0);
    CHECK(PogoButtonDebounceTick(&d, t + MS(16), FREQ, &deb, &pending) == FALSE);
    CHECK(deb == 1 && pending);
    CHECK(PogoButtonDebounceTick(&d, t + MS(30), FREQ, &deb, &pending) == TRUE);
    CHECK(deb == 0 && !pending);
    CHECK(d.RawEdges == 2 && d.RawDownEdges == 1 && d.RawUpEdges == 1);
    CHECK(d.DebouncedEdges == 2 && d.DebouncedDownEdges == 1 && d.DebouncedUpEdges == 1);
    CHECK(!PogoButtonDebounceTick(&d, t + MS(32), FREQ, &deb, &pending));
    printf("PASS: clean Button1 press: raw down1/up1; debounced down1/up1; held frames add no edge; release commits on tick\n");

    /* Short 0->1->0 jitter 10ms: both raw edges suppressed, no debounced edge. */
    PogoButtonDebounceInit(&d);
    r = PogoButtonDebounceRaw(&d, 1, MS(0), FREQ, &committed);
    CHECK(r == 0 && d.Pending && !committed);
    r = PogoButtonDebounceRaw(&d, 0, MS(10), FREQ, &committed);
    CHECK(r == 0 && !d.Pending && !committed);
    CHECK(PogoButtonDebounceTick(&d, MS(20), FREQ, &deb, &pending) == FALSE);
    CHECK(deb == 0 && !pending);
    CHECK(d.RawEdges == 2 && d.DebouncedEdges == 0);
    printf("PASS: 10ms button glitch: raw edges=2, debounced edges=0, pacer ticks keep state released\n");

    /* Pending candidate with NO further raw frame commits on paced tick. */
    PogoButtonDebounceInit(&d);
    r = PogoButtonDebounceRaw(&d, 3, MS(200), FREQ, &committed); /* Button1+2 */
    CHECK(r == 0 && d.Pending && d.RawEdges == 2 && d.RawDownEdges == 2);
    CHECK(!PogoButtonDebounceTick(&d, MS(215), FREQ, &deb, &pending));
    CHECK(deb == 0 && pending);
    CHECK(PogoButtonDebounceTick(&d, MS(230), FREQ, &deb, &pending));
    CHECK(deb == 3 && !pending && d.DebouncedEdges == 2 && d.DebouncedDownEdges == 2);
    /* Both released later, again with tick commit and no further raw. */
    r = PogoButtonDebounceRaw(&d, 0, MS(1200), FREQ, &committed);
    CHECK(r == 3 && !committed);
    CHECK(PogoButtonDebounceTick(&d, MS(1230), FREQ, &deb, &pending));
    CHECK(deb == 0 && !pending);
    CHECK(d.DebouncedEdges == 4 && d.DebouncedUpEdges == 2);
    printf("PASS: pending Button1+2 commit on tick with no new raw: flags=3, debounced down2 then up2\n");

    /* Bouncy physical press: raw 0->1->0->1->0->1 within16ms restarts the
     * 30ms window at last candidate; only final stable state creates one down.
     * Later release bounces and settles -> only one debounced up. */
    PogoButtonDebounceInit(&d);
    PogoButtonDebounceRaw(&d, 1, MS(0), FREQ, &committed); CHECK(!committed);
    PogoButtonDebounceRaw(&d, 0, MS(4), FREQ, &committed); CHECK(!committed);
    PogoButtonDebounceRaw(&d, 1, MS(8), FREQ, &committed); CHECK(!committed);
    PogoButtonDebounceRaw(&d, 0, MS(12), FREQ, &committed); CHECK(!committed);
    r = PogoButtonDebounceRaw(&d, 1, MS(16), FREQ, &committed); CHECK(r == 0 && !committed);
    CHECK(d.RawEdges == 5 && d.RawDownEdges == 3 && d.RawUpEdges == 2);
    /* 29ms after final 0->1 sample still uncommitted. */
    CHECK(!PogoButtonDebounceTick(&d, MS(45), FREQ, &deb, &pending));
    CHECK(deb == 0 && pending);
    CHECK(PogoButtonDebounceTick(&d, MS(46), FREQ, &deb, &pending));
    CHECK(deb == 1 && !pending);
    CHECK(d.DebouncedEdges == 1 && d.DebouncedDownEdges == 1 && d.DebouncedUpEdges == 0);
    /* Release clean after >=78ms held: raw edge then tick commit at +30ms. */
    r = PogoButtonDebounceRaw(&d, 0, MS(100), FREQ, &committed);
    CHECK(r == 1 && !committed && d.Pending);
    CHECK(PogoButtonDebounceTick(&d, MS(130), FREQ, &deb, &pending));
    CHECK(deb == 0 && !pending);
    CHECK(d.RawEdges == 6 && d.RawDownEdges == 3 && d.RawUpEdges == 3);
    CHECK(d.DebouncedEdges == 2 && d.DebouncedDownEdges == 1 && d.DebouncedUpEdges == 1);
    CHECK(d.RawEdges - d.DebouncedEdges == 4); /* bounce transitions suppressed */
    printf("PASS: bouncy press/release: raw edges down3/up3 (6), debounced down1/up1 (2), suppressed extras=4\n");

    /* Reset dynamic state to released preserving counters for window audit. */
    PogoButtonDebounceReset(&d);
    CHECK(d.Debounced == 0 && !d.Pending && d.RawEdges == 6 && d.DebouncedEdges == 2);
    printf("PASS: v1.0.0.14 pure Button1/Button2 30ms debounce state machine\n");
    if (failures) {
        fprintf(stderr, "BUTTON DEBOUNCE TESTS FAILED: %u\n", failures);
        return 1;
    }
    return 0;
}
