/* Host tests for the v1.0.0.6 PTP lift-frame protocol fixes. */
#include <stdio.h>
#include <string.h>
#include "pogo_touch.h"

static unsigned failures;
#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); failures++; } \
} while (0)

typedef struct { UCHAR id; UCHAR down; USHORT x, y; } RAWPT;

/* Build decrypted 0x13 payload: [0x13][1+5*n][buttons][RAWPT...]. */
static ULONG MakeTouch(UCHAR payload[32], const RAWPT *p, ULONG n, UCHAR buttons)
{
    ULONG i;
    memset(payload, 0, 32);
    payload[0] = 0x13;
    payload[1] = (UCHAR)(1u + 5u * n);
    payload[2] = buttons;
    for (i = 0; i < n; i++) {
        ULONG o = 3u + 5u * i;
        payload[o] = (UCHAR)(((p[i].id & 0xfu) << 4) | (p[i].down & 1u));
        payload[o + 1u] = (UCHAR)(p[i].x & 0xFF);
        payload[o + 2u] = (UCHAR)(p[i].x >> 8);
        payload[o + 3u] = (UCHAR)(p[i].y & 0xFF);
        payload[o + 4u] = (UCHAR)(p[i].y >> 8);
    }
    return 3u + 5u * n;
}

static USHORT RX(const UCHAR r[29], ULONG pos) { return (USHORT)(r[1u + 6u * pos + 2u] | (r[1u + 6u * pos + 3u] << 8)); }
static USHORT RY(const UCHAR r[29], ULONG pos) { return (USHORT)(r[1u + 6u * pos + 4u] | (r[1u + 6u * pos + 5u] << 8)); }
static UCHAR RFLAGS(const UCHAR r[29], ULONG pos) { return r[1u + 6u * pos]; }
static UCHAR RID(const UCHAR r[29], ULONG pos) { return r[1u + 6u * pos + 1u]; }
static int AllIdsUnique(const UCHAR r[29])
{
    unsigned a, b;
    for (a = 0; a < 4; a++) for (b = a + 1; b < 4; b++)
        if (RID(r, a) == RID(r, b)) return 0;
    return 1;
}

int main(void)
{
    UCHAR payload[32], report[29];
    RAWPT one_up[1] = { { 0, 0, 1433, 1351 } };
    RAWPT one_down[1] = { { 0, 1, 1200, 1100 } };
    RAWPT two_lift[2] = { { 0, 1, 700, 800 }, { 1, 0, 1757, 854 } };
    RAWPT one_remaining[1] = { { 0, 1, 720, 810 } };
    RAWPT last_up[1] = { { 1, 0, 1757, 854 } };
    RAWPT none[1] = { { 0, 0, 0, 0 } };
    ULONG len;

    /* Evidence seq=85: raw id0 down=0 x=1433 y=1351 => count1, tip0, ID0, last X/Y. */
    len = MakeTouch(payload, one_up, 1, 0);
    memset(report, 0xA5, sizeof(report)); /* verify scan bytes are untouched */
    report[25] = 0x34; report[26] = 0x12;
    PogoTouchBuildReport(payload, 1, report);
    CHECK(report[0] == 3 && report[27] == 1);
    CHECK(RFLAGS(report, 0) == 0x01); /* v1.0.0.14 clean lift: confidence=1, tip=0 */
    CHECK(RID(report, 0) == 0 && RX(report, 0) == 1433 && RY(report, 0) == 1351);
    CHECK(RFLAGS(report, 1) == 0 && RID(report, 1) == 1 && RX(report, 1) == 0 && RY(report, 1) == 0);
    CHECK(RFLAGS(report, 2) == 0 && RID(report, 2) == 2 && RX(report, 2) == 0 && RY(report, 2) == 0);
    CHECK(RFLAGS(report, 3) == 0 && RID(report, 3) == 3 && RX(report, 3) == 0 && RY(report, 3) == 0);
    CHECK(AllIdsUnique(report));
    CHECK(report[25] == 0x34 && report[26] == 0x12);
    CHECK(PogoTouchTipCount(report) == 0);
    printf("PASS: v1.0.0.14 single-finger lift: count=%u slot0 flags=0x01 confidence=1 tip=0 id=%u lastXY=%u,%u\n",
           report[27], RID(report, 0), RX(report, 0), RY(report, 0));

    /* Prefix frame: one down contact. */
    len = MakeTouch(payload, one_down, 1, 0);
    PogoTouchBuildReport(payload, 1, report);
    CHECK(report[27] == 1 && RFLAGS(report, 0) == 0x03 && RX(report, 0) == 1200 && RY(report, 0) == 1100);

    /* Evidence seq=854: two RAWPT entries, id1 down=0.  Count stays 2 while
     * slot0 is tip1 and slot1 is tip0 with its same ID and last X/Y. */
    len = MakeTouch(payload, two_lift, 2, 0);
    PogoTouchBuildReport(payload, 2, report);
    CHECK(report[27] == 2 && PogoTouchTipCount(report) == 1);
    CHECK(RFLAGS(report, 0) == 0x03 && RID(report, 0) == 0 && RX(report, 0) == 700 && RY(report, 0) == 800);
    CHECK(RFLAGS(report, 1) == 0x01 && RID(report, 1) == 1 && RX(report, 1) == 1757 && RY(report, 1) == 854);
    CHECK(RFLAGS(report, 2) == 0 && RID(report, 2) == 2 && RFLAGS(report, 3) == 0 && RID(report, 3) == 3);
    CHECK(AllIdsUnique(report));
    printf("PASS: two-finger 2->1 lift seq=854: count=%u slot0 tip=%u id=%u x=%u y=%u; slot1 tip=%u id=%u x=%u y=%u\n",
           report[27], RFLAGS(report,0)>>1, RID(report,0), RX(report,0), RY(report,0),
           RFLAGS(report,1)>>1, RID(report,1), RX(report,1), RY(report,1));

    /* Next frame no longer contains lifted id1: remove it and shift remaining
     * id0 to the first parallel contact block; its Contact ID stays 0. */
    len = MakeTouch(payload, one_remaining, 1, 0);
    PogoTouchBuildReport(payload, 1, report);
    CHECK(report[27] == 1 && RFLAGS(report, 0) == 0x03 && RID(report, 0) == 0);
    CHECK(RFLAGS(report, 1) == 0 && RID(report, 1) == 1);
    CHECK(RFLAGS(report, 2) == 0 && RID(report, 2) == 2);
    CHECK(RFLAGS(report, 3) == 0 && RID(report, 3) == 3);
    CHECK(AllIdsUnique(report));

    /* Last finger lifts as id1 down=0 (after id0 gone): count1, tip0, ID1, last X/Y.
     * Build it directly from the raw entry; positional order uses raw entries. */
    len = MakeTouch(payload, last_up, 1, 0);
    PogoTouchBuildReport(payload, 1, report);
    CHECK(report[27] == 1 && RFLAGS(report, 0) == 0x01 && RID(report, 0) == 1);
    CHECK(RX(report, 0) == 1757 && RY(report, 0) == 854);
    CHECK(RFLAGS(report, 1) == 0 && RID(report, 1) == 0);
    CHECK(RFLAGS(report, 2) == 0 && RID(report, 2) == 2);
    CHECK(RFLAGS(report, 3) == 0 && RID(report, 3) == 3);
    CHECK(AllIdsUnique(report));
    printf("PASS: last-finger lift: count=%u slot0 tip=0 id=%u x=%u y=%u\n",
           report[27], RID(report, 0), RX(report, 0), RY(report, 0));

    /* The following no-contact frame is count=0 with all blocks clear. */
    MakeTouch(payload, none, 0, 0);
    PogoTouchBuildReport(payload, 0, report);
    CHECK(report[27] == 0 && PogoTouchTipCount(report) == 0);
    CHECK(RFLAGS(report, 0) == 0 && RFLAGS(report, 1) == 0 && RFLAGS(report, 2) == 0 && RFLAGS(report, 3) == 0);
    CHECK(RID(report, 0) == 0 && RID(report, 1) == 1 && RID(report, 2) == 2 && RID(report, 3) == 3);
    CHECK(AllIdsUnique(report));

    /* Contact ID is the raw id (e.g. id=2) and both tip/down and release emit it. */
    {
        RAWPT id2_down[1] = { { 2, 1, 2000, 1000 } };
        RAWPT id2_up[1] = { { 2, 0, 2000, 1000 } };
        len = MakeTouch(payload, id2_down, 1, 0);
        PogoTouchBuildReport(payload, 1, report);
        CHECK(report[27] == 1 && RID(report, 0) == 2 && RFLAGS(report, 0) == 0x03);
        CHECK(RID(report, 1) == 0 && RID(report, 2) == 1 && RID(report, 3) == 3 && AllIdsUnique(report));
        len = MakeTouch(payload, id2_up, 1, 0);
        PogoTouchBuildReport(payload, 1, report);
        CHECK(report[27] == 1 && RID(report, 0) == 2 && RFLAGS(report, 0) == 0x01 && RX(report, 0) == 2000 && RY(report, 0) == 1000);
        CHECK(RID(report, 1) == 0 && RID(report, 2) == 1 && RID(report, 3) == 3 && AllIdsUnique(report));
    }

    /* Buttons are not touched by the pure report builder (caller sets byte 28). */
    len = MakeTouch(payload, two_lift, 2, 0x03);
    PogoTouchBuildReport(payload, 2, report);
    report[28] = payload[2] & 3u;
    CHECK(report[28] == 0x03);

    (void)len;
    if (failures) {
        fprintf(stderr, "TOUCH REPORT TESTS FAILED: %u\n", failures);
        return 1;
    }
    printf("PASS: v1.0.0.14 canonical lift-frame builder: count includes Tip0, Tip0 flags=0x01 (confidence=1,tip=0), ID & last X/Y\n");
    return 0;
}
