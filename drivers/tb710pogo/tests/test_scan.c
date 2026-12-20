/* Host tests for the v1.0.0.5 strict PTP ScanTime allocator. */
#include <stdio.h>
#include <string.h>
#include "pogo_scan.h"

static unsigned failures;

#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); failures++; } \
} while (0)

static USHORT ReportScan(const UCHAR report[29])
{
    return (USHORT)(report[25] | ((USHORT)report[26] << 8));
}

/* One report state transition; every call in a scenario uses the same ticks. */
static ULONGLONG Emit(UCHAR report[29], POGO_SCAN_COUNTER *sc,
                      ULONGLONG ticks, ULONGLONG freq, UCHAR contactCount)
{
    ULONGLONG uw;
    memset(report, 0, 29);
    report[0] = 3;
    if (contactCount >= 1) report[1] = 0x03; /* confidence + tip */
    if (contactCount >= 2) report[7] = 0x03; /* second slot */
    report[2] = 0;
    report[8] = 1;
    uw = PogoScanNext(sc, ticks, freq);
    PogoScanWriteReport(report, uw);
    report[27] = contactCount;
    return uw;
}

int main(void)
{
    const ULONGLONG freq = 10000000ULL; /* 10 MHz QPC => 1000 ticks per 100us */
    const ULONGLONG sameTick = 1000ULL * 42ULL; /* bucket 42 */
    POGO_SCAN_COUNTER sc;
    UCHAR report[29];
    ULONGLONG uw0, uw1, uw2;
    USHORT prev, cur;
    int i;

    /* Single-finger up shares the 100 us tick with the previous down state. */
    PogoScanReset(&sc);
    uw0 = Emit(report, &sc, sameTick, freq, 1); /* Tip 1, count 1 */
    prev = ReportScan(report);
    uw1 = Emit(report, &sc, sameTick, freq, 0); /* Tip 0, count 0: same tick */
    cur = ReportScan(report);
    CHECK(uw0 == 42 && uw1 == 43);
    CHECK(uw1 > uw0 && cur == 43 && cur != prev);
    CHECK(report[1] == 0 && report[27] == 0);
    printf("PASS: single-finger up shares tick with previous frame: tick=%llu scan0=%u scan_up=%u\n",
           (unsigned long long)sameTick, prev, cur);

    /* Two fingers released as 2 -> 1 -> 0 all inside one QPC bucket. */
    PogoScanReset(&sc);
    uw0 = Emit(report, &sc, sameTick, freq, 2);
    CHECK(ReportScan(report) == 42);
    CHECK(report[27] == 2 && report[1] == 3 && report[7] == 3);
    uw1 = Emit(report, &sc, sameTick, freq, 1);
    CHECK(ReportScan(report) == 43);
    CHECK(report[27] == 1 && report[1] == 3 && report[7] == 0);
    uw2 = Emit(report, &sc, sameTick, freq, 0);
    CHECK(ReportScan(report) == 44);
    CHECK(report[27] == 0 && report[1] == 0 && report[7] == 0);
    CHECK(uw1 > uw0 && uw2 > uw1);
    CHECK(uw0 == 42 && uw1 == 43 && uw2 == 44);
    printf("PASS: two-finger release 2->1->0 in one tick: scan=%u,%u,%u\n",
           ReportScan(report) - 2, ReportScan(report) - 1, ReportScan(report));

    /* Normal 16-bit wrap: unwrapped increases while low 16 bits wrap to 0. */
    PogoScanReset(&sc);
    sc.LastUw = 0xFFFFULL - 1ULL;
    uw0 = Emit(report, &sc, sameTick, freq, 1); /* forced 0xFFFF */
    prev = ReportScan(report);
    uw1 = Emit(report, &sc, sameTick, freq, 0); /* 0x10000 -> report 0x0000 */
    cur = ReportScan(report);
    uw2 = Emit(report, &sc, sameTick, freq, 0);
    CHECK(uw0 == 0xFFFFULL && uw1 == 0x10000ULL && uw2 == 0x10001ULL);
    CHECK(prev == 0xFFFF && cur == 0 && ReportScan(report) == 1);
    CHECK(uw2 > uw1 && uw1 > uw0);
    printf("PASS: 16-bit wrap preserves strict 64-bit order: scan=%04X->%04X->%04X uw=%llu->%llu->%llu\n",
           prev, cur, ReportScan(report),
           (unsigned long long)uw0, (unsigned long long)uw1,
           (unsigned long long)uw2);

    /* Reset (D0Entry/reinit) starts a fresh sequence at the current QPC tick. */
    PogoScanReset(&sc);
    uw0 = Emit(report, &sc, sameTick, freq, 1);
    CHECK(uw0 == 42 && sc.LastUw == 42);
    PogoScanReset(&sc);
    CHECK(sc.LastUw == 0);
    uw1 = Emit(report, &sc, sameTick + 1000ULL, freq, 1);
    CHECK(uw1 == 43);
    printf("PASS: reset reinitializes last_scan_uw and resumes strictly increasing\n");

    /* A long same-tick burst stays strictly increasing for every report. */
    PogoScanReset(&sc);
    prev = 0;
    uw1 = 0;
    for (i = 0; i < 32; i++) {
        uw0 = Emit(report, &sc, sameTick, freq, (UCHAR)(i & 1));
        cur = ReportScan(report);
        if (i != 0) {
            CHECK(uw0 > uw1);
            CHECK(cur != prev);
        }
        prev = cur;
        uw1 = uw0;
    }
    printf("PASS: 32-report same-tick burst remains strictly increasing\n");

    if (failures) {
        fprintf(stderr, "SCAN TIME TESTS FAILED: %u\n", failures);
        return 1;
    }
    printf("PASS: strict PTP ScanTime allocator (single-finger up, 2->1->0, wrap, reset)\n");
    return 0;
}
