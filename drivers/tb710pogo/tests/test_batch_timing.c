/* Host tests for v1.0.0.8 delivery-batch ScanTime reconstruction. */
#include <stdio.h>
#include <string.h>
#include "pogo_scan.h"

static unsigned failures;
#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); failures++; } \
} while (0)

int main(void)
{
    POGO_BATCH_CLOCK bc;
    ULONGLONG out[16];
    ULONG rule, i, pairs = 0, gt10 = 0, gt167 = 0, inRange = 0;
    ULONGLONG prev = 0, arrival, lastAssigned = 0, t0 = 100000ULL;
    ULONGLONG minD = ~0ULL, maxD = 0, sumD = 0;

    /* First contact batch after idle: N=2 -> nominal 8ms spacing ending at arrival. */
    PogoBatchClockReset(&bc);
    PogoBatchClockPlan(&bc, FALSE, t0, 2, lastAssigned, out, &rule);
    CHECK(rule == POGO_BATCH_RULE_NOMINAL);
    CHECK(out[0] == 99920 && out[1] == 100000);
    CHECK(out[1] - out[0] == 80);
    printf("PASS: first contact batch N=2: nominal timestamps %llu,%llu (8.0ms)\n",
           (unsigned long long)out[0], (unsigned long long)out[1]);

    /* Continuous 125Hz delivery: batches of 2 every 15.9ms (D=159 ticks).
     * Uniform split gives midpoint/arrival intervals 79,80 ticks = 7.9/8.0ms. */
    prev = out[1];
    lastAssigned = out[1];
    for (i = 0; i < 100; i++) {
        arrival = t0 + 159ULL * (ULONGLONG)(i + 1);
        PogoBatchClockPlan(&bc, TRUE, arrival, 2, lastAssigned, out, &rule);
        CHECK(rule == POGO_BATCH_RULE_ACTUAL_GAP);
        CHECK(out[0] > prev && out[1] > out[0]);
        {
            ULONGLONG d0 = out[0] - prev;
            ULONGLONG d1 = out[1] - out[0];
            pairs += 2;
            sumD += d0 + d1;
            if (d0 < minD) minD = d0;
            if (d1 < minD) minD = d1;
            if (d0 > maxD) maxD = d0;
            if (d1 > maxD) maxD = d1;
            if (d0 > 100) gt10++;
            if (d1 > 100) gt10++;
            if (d0 > 167) gt167++;
            if (d1 > 167) gt167++;
            if (d0 >= 79 && d0 <= 81) inRange++;
            if (d1 >= 79 && d1 <= 81) inRange++;
        }
        CHECK(out[1] == arrival); /* no cumulative drift vs delivery batch end */
        prev = out[1];
        lastAssigned = out[1];
    }
    CHECK(pairs == 200 && gt10 == 0 && gt167 == 0 && inRange == 200);
    CHECK(minD == 79 && maxD == 80 && sumD == 15900);
    printf("PASS: continuous batches N=2 D=159uw: pairs=%u delta_min=%llu00us delta_max=%llu00us in_7.9_8.1=%u gt10ms=%u gt16.7ms=%u mean=%lluus\n",
           pairs, (unsigned long long)minD, (unsigned long long)maxD,
           inRange, gt10, gt167, (unsigned long long)(sumD * 100 / pairs));

    /* Active single-sample batch N=1 at the expected +79 ticks: actual D used. */
    PogoBatchClockReset(&bc);
    PogoBatchClockPlan(&bc, FALSE, t0, 1, 0, out, &rule);
    CHECK(rule == POGO_BATCH_RULE_NOMINAL && out[0] == t0);
    PogoBatchClockPlan(&bc, TRUE, t0 + 79, 1, t0, out, &rule);
    CHECK(rule == POGO_BATCH_RULE_ACTUAL_GAP && out[0] == t0 + 79);
    printf("PASS: active N=1 batch at +79 ticks keeps 7.9ms actual-gap spacing\n");

    /* New gesture after idle (Continue=false) re-anchors at current arrival. */
    PogoBatchClockPlan(&bc, FALSE, 300000ULL, 2, 100000ULL, out, &rule);
    CHECK(rule == POGO_BATCH_RULE_NOMINAL);
    CHECK(out[0] == 299920ULL && out[1] == 300000ULL);
    printf("PASS: new gesture after idle re-anchors nominal 8ms timestamps at QPC arrival\n");

    /* D=161 ticks/N=2: virtual split gives steps 80 and 81 ticks (8.0, 8.1ms),
     * both inside the required 7.9..8.1ms window. */
    bc.PrevArrivalUw = 100000ULL;
    bc.LastVirtualUw = 100000ULL;
    bc.HasPrev = TRUE;
    PogoBatchClockPlan(&bc, TRUE, 100161ULL, 2, 100000ULL, out, &rule);
    CHECK(rule == POGO_BATCH_RULE_ACTUAL_GAP);
    CHECK(out[0] == 100080ULL && out[1] == 100161ULL);
    CHECK(out[0] - 100000ULL == 80 && out[1] - out[0] == 81);
    printf("PASS: virtual 125Hz split D=161uw: steps 80,81 ticks (8.0,8.1ms)\n");

    /* Jittered long gap D=201 ticks > N*81: both steps saturate at 81 ticks
     * (8.1ms, never >10ms); phase error is absorbed over following batches. */
    bc.PrevArrivalUw = 100000ULL;
    bc.LastVirtualUw = 100000ULL;
    bc.HasPrev = TRUE;
    PogoBatchClockPlan(&bc, TRUE, 100201ULL, 2, 100000ULL, out, &rule);
    CHECK(rule == POGO_BATCH_RULE_VIRTUAL_SAT);
    CHECK(out[0] == 100081ULL && out[1] == 100162ULL);
    CHECK(out[0] - 100000ULL == 81 && out[1] - out[0] == 81);
    printf("PASS: long-gap jitter saturates at 81 ticks (8.1ms); virtual last=%llu lags arrival by %llu ticks\n",
           (unsigned long long)out[1], (unsigned long long)(100201ULL - out[1]));

    /* A synthetic candidate / previous ScanUw ahead of the next planned time
     * is still forced strictly upward by the common allocator. */
    bc.PrevArrivalUw = 100000ULL;
    bc.LastVirtualUw = 100000ULL;
    bc.HasPrev = TRUE;
    PogoBatchClockPlan(&bc, TRUE, 100159ULL, 2, 100100ULL, out, &rule);
    CHECK(rule == POGO_BATCH_RULE_ACTUAL_GAP);
    CHECK(out[0] == 100101ULL && out[1] == 100159ULL);
    printf("PASS: planned time below last assigned is clamped strictly upward\n");

    /* Synthetic QPC candidate must still be clamped to > last assigned. */
    {
        POGO_SCAN_COUNTER sc;
        sc.LastUw = 500;
        CHECK(PogoScanNextAt(&sc, 498) == 501 && sc.LastUw == 501);
        CHECK(PogoScanNextAt(&sc, 501) == 502 && sc.LastUw == 502);
        CHECK(PogoScanNextAt(&sc, 510) == 510 && sc.LastUw == 510);
    }
    printf("PASS: explicit ScanUw candidates remain strictly increasing (follow-up release+1 and synthetic reports)\n");

    if (failures) {
        fprintf(stderr, "BATCH TIMING TESTS FAILED: %u\n", failures);
        return 1;
    }
    printf("PASS: v1.0.0.8 batch ScanTime reconstruction (125Hz, uniform split, no accumulation drift)\n");
    return 0;
}
