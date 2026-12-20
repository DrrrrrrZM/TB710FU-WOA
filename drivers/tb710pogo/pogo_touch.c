#include "pogo_touch.h"

VOID PogoTouchBuildReport(const UCHAR *Payload, ULONG Fingers,
                          UCHAR Report[POGO_TOUCH_REPORT_LEN])
{
    ULONG i;

    if (Report == NULL) {
        return;
    }
    /* Clear every contact block (positions 1..24) but preserve Scan Time,
     * Contact Count and Button bytes so callers control them separately. */
    memset(Report + 1, 0, 24u);
    Report[0] = 3u; /* PTP input report ID */
    if (Payload == NULL || Fingers > POGO_TOUCH_FINGER_MAX) {
        Report[27] = 0;
        PogoTouchAssignUnusedContactIds(Report, 0);
        return;
    }

    /*
     * v1.0.0.10 canonical lifecycle (restored from v1.0.0.8): one block per
     * RAWPT entry in raw frame order, and Contact Count includes Tip=0
     * release entries.  Tip=0 blocks retain their raw Contact ID and last X/Y.
     * Output scheduling (next 125Hz tick removal) is handled by the driver's
     * paced PTP FIFO, not by altering report packing here.
     */
    for (i = 0; i < Fingers; i++) {
        ULONG src = 3u + 5u * i;
        ULONG dst = 1u + 6u * i;
        UCHAR raw = Payload[src];
        USHORT x = (USHORT)(Payload[src + 1u] | (Payload[src + 2u] << 8));
        USHORT y = (USHORT)(Payload[src + 3u] | (Payload[src + 4u] << 8));
        /*
         * v1.0.0.14: active Tip=1 keeps Confidence=1|Tip=1 (0x03); Tip=0
         * released contacts keep Confidence=1 with Tip=0 ("clean lift",
         * flags=0x01), never Confidence=0.  ID/X/Y remain the raw entry's.
         */
        Report[dst] = (raw & 0x01u) ? 0x03u : 0x01u;
        Report[dst + 1u] = (UCHAR)((raw >> 4) & 0xFFu);
        Report[dst + 2u] = (UCHAR)(x & 0xFFu);
        Report[dst + 3u] = (UCHAR)(x >> 8);
        Report[dst + 4u] = (UCHAR)(y & 0xFFu);
        Report[dst + 5u] = (UCHAR)(y >> 8);
    }
    Report[27] = (UCHAR)Fingers;
    PogoTouchAssignUnusedContactIds(Report, Fingers);
}

ULONG PogoTouchTipCount(const UCHAR Report[POGO_TOUCH_REPORT_LEN])
{
    ULONG i, count = 0;
    if (Report == NULL) {
        return 0;
    }
    for (i = 0; i < 4u; i++) {
        if ((Report[1u + 6u * i] >> 1) & 1u) {
            count++;
        }
    }
    return count;
}

VOID PogoTouchActiveClear(PPOGO_TOUCH_ACTIVE Active)
{
    ULONG i;
    if (Active == NULL) {
        return;
    }
    for (i = 0; i < POGO_TOUCH_ACTIVE_WORDS; i++) {
        Active->Bits[i] = 0;
    }
    Active->Count = 0;
}

VOID PogoTouchActiveFromReport(const UCHAR Report[POGO_TOUCH_REPORT_LEN],
                               PPOGO_TOUCH_ACTIVE Active)
{
    ULONG i, count;
    if (Active == NULL) {
        return;
    }
    PogoTouchActiveClear(Active);
    if (Report == NULL) {
        return;
    }
    count = Report[27];
    if (count > POGO_TOUCH_FINGER_MAX) {
        count = POGO_TOUCH_FINGER_MAX;
    }
    for (i = 0; i < count; i++) {
        UCHAR flags = Report[1u + 6u * i];
        UCHAR id = Report[2u + 6u * i];
        if ((flags & 0x02u) == 0) {
            continue;
        }
        Active->Bits[id >> 6] |= 1ULL << (id & 63u);
        Active->Count++;
    }
}

BOOLEAN PogoTouchActiveLost(const POGO_TOUCH_ACTIVE *Previous,
                            const POGO_TOUCH_ACTIVE *Current)
{
    ULONG i;
    if (Previous == NULL || Current == NULL) {
        return FALSE;
    }
    for (i = 0; i < POGO_TOUCH_ACTIVE_WORDS; i++) {
        if ((Previous->Bits[i] & ~Current->Bits[i]) != 0) {
            return TRUE;
        }
    }
    return FALSE;
}

BOOLEAN PogoTouchRawHasRelease(const UCHAR *Payload, ULONG Fingers)
{
    ULONG i;
    if (Payload == NULL) {
        return FALSE;
    }
    for (i = 0; i < Fingers; i++) {
        if ((Payload[3u + 5u * i] & 0x01u) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

VOID PogoTouchBuildFollowupReport(const UCHAR ReleaseReport[POGO_TOUCH_REPORT_LEN],
                                  ULONGLONG ScanUw,
                                  UCHAR OutReport[POGO_TOUCH_REPORT_LEN])
{
    ULONG i, activeCount = 0, releaseBlocks;
    if (OutReport == NULL) {
        return;
    }
    memset(OutReport, 0, POGO_TOUCH_REPORT_LEN);
    OutReport[0] = 3u;
    if (ReleaseReport != NULL) {
        releaseBlocks = ReleaseReport[27];
        if (releaseBlocks > POGO_TOUCH_FINGER_MAX) {
            releaseBlocks = POGO_TOUCH_FINGER_MAX;
        }
        /*
         * v1.0.0.14 synthetic removal restores v1.0.0.12 active-only layout:
         * keep ONLY remaining Tip=1 blocks in original relative order, copy
         * each whole 6-byte block (flags=0x03/ID/X/Y).  Released Tip0 blocks
         * are NOT retained here; they live only in the canonical release raw
         * report with flags=0x01.  count=remaining active, 0 = empty contact
         * area; Contact IDs for truly unused tail are assigned free unique.
         */
        for (i = 0; i < releaseBlocks; i++) {
            ULONG src = 1u + 6u * i;
            UCHAR flags = ReleaseReport[src];
            if ((flags & 0x02u) == 0) {
                continue; /* released contact is removed in this next-tick frame */
            }
            if (activeCount < POGO_TOUCH_FINGER_MAX) {
                ULONG dst = 1u + 6u * activeCount;
                memcpy(OutReport + dst, ReleaseReport + src, 6u);
                activeCount++;
            }
        }
        OutReport[28] = (UCHAR)(ReleaseReport[28] & 0x03u); /* buttons same */
    }
    OutReport[27] = (UCHAR)activeCount;
    PogoScanWriteReport(OutReport, ScanUw);
    /* Only remaining active blocks are present; unused tail gets free IDs. */
    PogoTouchAssignUnusedContactIds(OutReport, activeCount);
}

VOID PogoTouchAssignUnusedContactIds(UCHAR Report[POGO_TOUCH_REPORT_LEN],
                                     ULONG PresentBlocks)
{
    BOOLEAN used[256];
    ULONG i, count, next = 0;

    if (Report == NULL) {
        return;
    }
    memset(used, 0, sizeof(used));
    count = PresentBlocks;
    if (count > POGO_TOUCH_FINGER_MAX) {
        count = POGO_TOUCH_FINGER_MAX;
    }
    for (i = 0; i < count; i++) {
        used[Report[1u + 6u * i + 1u]] = TRUE;
    }
    for (i = count; i < POGO_TOUCH_FINGER_MAX; i++) {
        while (next < 256u && used[next]) {
            next++;
        }
        if (next >= 256u) {
            break; /* impossible: 4 contacts max/256 IDs */
        }
        Report[1u + 6u * i + 1u] = (UCHAR)next;
        used[next] = TRUE;
        next++;
    }
}
