/* Host tests for v1.0.0.14 canonical counted Tip0 confidence=1 release and
 * next-tick active-only removal (reverted 1013 retention). */
#include <stdio.h>
#include <string.h>
#include "pogo_touch.h"
#include "pogo_scan.h"

static unsigned failures;
#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); failures++; } \
} while (0)

typedef struct { UCHAR id; UCHAR down; USHORT x, y; } RAWPT;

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

static USHORT RX(const UCHAR r[29], ULONG pos)
{
    return (USHORT)(r[1u + 6u * pos + 2u] | (r[1u + 6u * pos + 3u] << 8));
}
static USHORT RY(const UCHAR r[29], ULONG pos)
{
    return (USHORT)(r[1u + 6u * pos + 4u] | (r[1u + 6u * pos + 5u] << 8));
}
static UCHAR RFLAGS(const UCHAR r[29], ULONG pos) { return r[1u + 6u * pos]; }
static UCHAR RID(const UCHAR r[29], ULONG pos) { return r[1u + 6u * pos + 1u]; }
static USHORT RSCAN(const UCHAR r[29]) { return (USHORT)(r[25] | (r[26] << 8)); }
static int AllIdsUnique(const UCHAR r[29])
{
    unsigned a, b;
    for (a = 0; a < 4; a++) for (b = a + 1; b < 4; b++)
        if (RID(r, a) == RID(r, b)) return 0;
    return 1;
}
static void PutButtons(UCHAR report[29], UCHAR payload[32])
{
    report[28] = (UCHAR)(payload[2] & 3u);
}
static void CheckRemovalEmpty(const UCHAR r[29], UCHAR buttons, int line)
{
    unsigned j;
    if (r[27] != 0 || PogoTouchTipCount(r) != 0 || r[28] != buttons) {
        fprintf(stderr, "FAIL %s:%d empty removal count/buttons\n", __FILE__, line);
        failures++;
    }
    for (j = 0; j < 4; j++) {
        if (RFLAGS(r, j) != 0 || RID(r, j) != j || RX(r, j) != 0 || RY(r, j) != 0) {
            fprintf(stderr, "FAIL %s:%d empty removal tail block %u\n", __FILE__, line, j);
            failures++;
        }
    }
    if (!AllIdsUnique(r)) {
        fprintf(stderr, "FAIL %s:%d empty removal IDs not unique\n", __FILE__, line);
        failures++;
    }
}

int main(void)
{
    UCHAR payload[32], release[29], follow[29];
    POGO_SCAN_COUNTER scan;
    ULONG len;
    const ULONGLONG ticks = 42000ULL, freq = 10000000ULL;
    ULONGLONG scanRel, scanFollow;

    /* Single tap: raw down active 0x03 -> canonical release count1 Tip0
     * flags0x01 ID0 lastXY -> next-tick removal count0 empty blocks IDs0..3. */
    {
        RAWPT down[1] = { { 0, 1, 1200, 1100 } };
        RAWPT up[1] = { { 0, 0, 1433, 1351 } };
        PogoScanReset(&scan);
        len = MakeTouch(payload, down, 1, 0x01);
        PogoTouchBuildReport(payload, 1, release);
        CHECK(release[27] == 1 && RFLAGS(release,0) == 0x03);
        len = MakeTouch(payload, up, 1, 0x01);
        PogoTouchBuildReport(payload, 1, release);
        scanRel = PogoScanNext(&scan, ticks, freq);
        PogoScanWriteReport(release, scanRel);
        PutButtons(release, payload);
        CHECK(release[27] == 1 && PogoTouchTipCount(release) == 0);
        CHECK(RFLAGS(release,0) == 0x01 && RID(release,0) == 0 &&
              RX(release,0) == 1433 && RY(release,0) == 1351);
        CHECK(AllIdsUnique(release));
        scanFollow = PogoScanNext(&scan, ticks, freq);
        PogoTouchBuildFollowupReport(release, scanFollow, follow);
        CHECK(scanFollow > scanRel);
        CHECK(RSCAN(follow) == (USHORT)(scanFollow & 0xffff));
        CheckRemovalEmpty(follow, 0x01, __LINE__);
        printf("PASS: single tap: down count=1[flags03] -> release count=1 Tip0 flags=0x01 id0(1433,1351) -> removal count=0 empty tail IDs0..3\n");
    }

    /* Sequential two-finger: canonical release order follows RAWPT. */
    {
        RAWPT down2[2] = { { 0, 1, 100, 100 }, { 1, 1, 200, 200 } };
        RAWPT a_up[2] = { { 0, 0, 100, 100 }, { 1, 1, 210, 210 } };
        RAWPT b_up[1] = { { 1, 0, 210, 210 } };
        PogoScanReset(&scan);
        len = MakeTouch(payload, down2, 2, 0);
        PogoTouchBuildReport(payload, 2, release);
        CHECK(release[27] == 2 && RFLAGS(release,0)==0x03 && RFLAGS(release,1)==0x03);
        len = MakeTouch(payload, a_up, 2, 0x02);
        PogoTouchBuildReport(payload, 2, release);
        PutButtons(release, payload);
        CHECK(release[27] == 2 && PogoTouchTipCount(release) == 1);
        CHECK(RFLAGS(release,0) == 0x01 && RID(release,0) == 0 && RX(release,0)==100 && RY(release,0)==100);
        CHECK(RFLAGS(release,1) == 0x03 && RID(release,1) == 1 && RX(release,1)==210 && RY(release,1)==210);
        scanFollow = PogoScanNext(&scan, ticks, freq);
        PogoTouchBuildFollowupReport(release, scanFollow, follow);
        CHECK(follow[27] == 1 && PogoTouchTipCount(follow) == 1 && follow[28] == 0x02);
        CHECK(RFLAGS(follow,0) == 0x03 && RID(follow,0) == 1 && RX(follow,0)==210 && RY(follow,0)==210);
        CHECK(RFLAGS(follow,1)==0 && RID(follow,1)==0 && RX(follow,1)==0 && RY(follow,1)==0);
        CHECK(RFLAGS(follow,2)==0 && RID(follow,2)==2 && RFLAGS(follow,3)==0 && RID(follow,3)==3);
        CHECK(AllIdsUnique(follow));
        printf("PASS: sequential A lift: canonical release count=2 [A Tip0 flags01,B Tip1 flags03] -> removal count=1 only B active flags03, no retained A\n");

        len = MakeTouch(payload, b_up, 1, 0x02);
        PogoTouchBuildReport(payload, 1, release);
        PutButtons(release, payload);
        CHECK(release[27] == 1 && RFLAGS(release,0)==0x01 && RID(release,0)==1 && RX(release,0)==210 && RY(release,0)==210);
        scanRel = PogoScanNext(&scan, ticks, freq);
        scanFollow = PogoScanNext(&scan, ticks, freq);
        PogoTouchBuildFollowupReport(release, scanFollow, follow);
        CheckRemovalEmpty(follow, 0x02, __LINE__);
        printf("PASS: sequential B lift: release count=1 [B Tip0 flags01 id1 lastXY] -> removal count=0 empty (no retained B)\n");
    }

    /* Both lift together: release count2 both Tip0 flags01 IDs/XY retained. */
    {
        RAWPT up2[2] = { { 0, 0, 300, 400 }, { 1, 0, 500, 600 } };
        PogoScanReset(&scan);
        len = MakeTouch(payload, up2, 2, 0x01);
        PogoTouchBuildReport(payload, 2, release);
        PutButtons(release, payload);
        CHECK(release[27] == 2 && PogoTouchTipCount(release) == 0);
        CHECK(RFLAGS(release,0)==0x01 && RID(release,0)==0 && RX(release,0)==300 && RY(release,0)==400);
        CHECK(RFLAGS(release,1)==0x01 && RID(release,1)==1 && RX(release,1)==500 && RY(release,1)==600);
        scanFollow = PogoScanNext(&scan, ticks, freq);
        PogoTouchBuildFollowupReport(release, scanFollow, follow);
        CheckRemovalEmpty(follow, 0x01, __LINE__);
        printf("PASS: simultaneous two-finger up: canonical release count=2 flags01/01 keeps A/B ID+XY -> next-tick removal count=0 empty\n");
    }

    /* Interleaved raw release A0,B1,C0,D1: canonical raw order retained in
     * release (Tip0 flags01, active flags03); removal only active B,D first
     * (relative order), count2, tail unused no A/C retention. */
    {
        RAWPT mixed[4] = {
            { 0, 0, 10, 11 }, { 1, 1, 20, 21 }, { 2, 0, 30, 31 }, { 3, 1, 40, 41 }
        };
        len = MakeTouch(payload, mixed, 4, 0x03);
        PogoTouchBuildReport(payload, 4, release);
        PutButtons(release, payload);
        CHECK(release[27] == 4 && PogoTouchTipCount(release) == 2);
        CHECK(RFLAGS(release,0)==0x01 && RID(release,0)==0 && RX(release,0)==10 && RY(release,0)==11);
        CHECK(RFLAGS(release,1)==0x03 && RID(release,1)==1 && RX(release,1)==20 && RY(release,1)==21);
        CHECK(RFLAGS(release,2)==0x01 && RID(release,2)==2 && RX(release,2)==30 && RY(release,2)==31);
        CHECK(RFLAGS(release,3)==0x03 && RID(release,3)==3 && RX(release,3)==40 && RY(release,3)==41);
        CHECK(AllIdsUnique(release));
        PogoTouchBuildFollowupReport(release, 0x123456ULL, follow);
        CHECK(follow[27] == 2 && PogoTouchTipCount(follow) == 2 && follow[28] == 0x03);
        CHECK(RFLAGS(follow,0)==0x03 && RID(follow,0)==1 && RX(follow,0)==20 && RY(follow,0)==21);
        CHECK(RFLAGS(follow,1)==0x03 && RID(follow,1)==3 && RX(follow,1)==40 && RY(follow,1)==41);
        /* Present active IDs {1,3}; unused tail gets lowest free IDs {0,2}. */
        CHECK(RFLAGS(follow,2)==0 && RID(follow,2)==0 && RX(follow,2)==0 && RY(follow,2)==0);
        CHECK(RFLAGS(follow,3)==0 && RID(follow,3)==2 && RX(follow,3)==0 && RY(follow,3)==0);
        CHECK(AllIdsUnique(follow));
        printf("PASS: interleaved release [A0 flags01,B1 flags03,C0 flags01,D1 flags03] -> removal count=2 active [B id1,D id3] only, unused tail IDs0,2\n");
    }

    /* Implicit release (active id1 only in source, no Tip0): no Tip0 exists;
     * removal is active-only count1. */
    {
        RAWPT id1only[1] = { { 1, 1, 31, 41 } };
        len = MakeTouch(payload, id1only, 1, 0);
        PogoTouchBuildReport(payload, 1, release);
        PutButtons(release, payload);
        CHECK(release[27] == 1 && RFLAGS(release,0)==0x03 && RID(release,0)==1 && RX(release,0)==31 && RY(release,0)==41);
        PogoTouchBuildFollowupReport(release, 0x200000ULL, follow);
        CHECK(follow[27] == 1 && RFLAGS(follow,0)==0x03 && RID(follow,0)==1 && RX(follow,0)==31 && RY(follow,0)==41);
        CHECK(RFLAGS(follow,1)==0 && RID(follow,1)==0);
        CHECK(RFLAGS(follow,2)==0 && RID(follow,2)==2 && RFLAGS(follow,3)==0 && RID(follow,3)==3);
        CHECK(AllIdsUnique(follow));
        printf("PASS: implicit release source has no Tip0: release active flags03; removal count=1 active only\n");
    }

    (void)len;
    if (failures) {
        fprintf(stderr, "CONFIDENCE-RELEASE TESTS FAILED: %u\n", failures);
        return 1;
    }
    printf("PASS: v1.0.0.14 canonical counted Tip0 flags=0x01 (Confidence=1,Tip=0) + next-tick removal active-only/empty\n");
    return 0;
}
