/*
 * Pure PTP parallel-mode contact block construction and lifecycle helpers.
 *
 * v1.0.0.10 canonical lifecycle: one contact block per RAWPT entry in raw
 * order, including Tip=0 release entries (count = all entries <= 4).  Tip=0
 * blocks retain raw Contact ID and final X/Y.  The v1.0.0.9A active-only
 * packing is removed; actual 125Hz paced output is the scheduler's job.
 */
#ifndef POGO_TOUCH_H
#define POGO_TOUCH_H

#include "pogo_proto.h"
#include "pogo_scan.h"

#define POGO_TOUCH_REPORT_LEN 29u
#define POGO_TOUCH_ACTIVE_WORDS 4u /* 4 * 64 bits for Contact ID 0..255 */

/*
 * Payload is the decrypted 0x13 payload beginning with event id 3.
 * Fingers is the validated RAWPT entry count (<= 4), which is also Contact
 * Count.
 * Report is 29 bytes already zeroed by the caller.  This function writes:
 *   report[0] = report id 3,
 *   report[1..24] = one block per RAWPT entry in raw order, then unused
 *                   blocks with unique free Contact IDs,
 *   report[27] = Contact Count (all RAWPT entries including Tip=0).
 * It deliberately leaves Scan Time [25..26], and Buttons [28], untouched.
 */
VOID PogoTouchBuildReport(const UCHAR *Payload, ULONG Fingers,
                          UCHAR Report[POGO_TOUCH_REPORT_LEN]);

/* Number of entries with Tip Switch=1 in a built report (diagnostic only). */
ULONG PogoTouchTipCount(const UCHAR Report[POGO_TOUCH_REPORT_LEN]);

/* v1.0.0.7: contact lifecycle tracking used to append a follow-up report. */
typedef struct _POGO_TOUCH_ACTIVE {
    ULONGLONG Bits[POGO_TOUCH_ACTIVE_WORDS];
    ULONG     Count; /* number of Tip=1 contact blocks in the report */
} POGO_TOUCH_ACTIVE, *PPOGO_TOUCH_ACTIVE;

VOID PogoTouchActiveClear(PPOGO_TOUCH_ACTIVE Active);
VOID PogoTouchActiveFromReport(const UCHAR Report[POGO_TOUCH_REPORT_LEN],
                               PPOGO_TOUCH_ACTIVE Active);
/* TRUE if any previous active Contact ID is absent from the new active set. */
BOOLEAN PogoTouchActiveLost(const POGO_TOUCH_ACTIVE *Previous,
                            const POGO_TOUCH_ACTIVE *Current);
/* TRUE if a raw frame's first Fingers RAWPT entries contain down=0. */
BOOLEAN PogoTouchRawHasRelease(const UCHAR *Payload, ULONG Fingers);

/*
 * Build the synthetic post-release/report removal from a canonical release
 * report (v1.0.0.13):
 *   - remaining active Tip=1 blocks first, original relative order and whole
 *     6-byte flags/Contact ID/X/Y preserved;
 *   - released Tip=0 blocks retained next, original relative order, flags=0,
 *     original Contact ID and final X/Y preserved, OUTSIDE Contact Count;
 *   - truly unused tail blocks after those present blocks get free unique IDs;
 *   - Contact Count = number of remaining active Tip=1 blocks (0 allowed even
 *     though retained released blocks remain in the report);
 *   - Buttons copied from release; Scan Time written from ScanUw argument.
 * This pure single-shot builder never schedules another follow-up.
 */
VOID PogoTouchBuildFollowupReport(const UCHAR ReleaseReport[POGO_TOUCH_REPORT_LEN],
                                  ULONGLONG ScanUw,
                                  UCHAR OutReport[POGO_TOUCH_REPORT_LEN]);

/*
 * Make Contact ID unique across all four blocks in a report.  Present blocks
 * [0..PresentBlocks-1] (for raw reports all RAWPT entries including Tip=0)
 * keep their raw IDs.  Truly unused tail blocks receive the lowest unused
 * IDs; their flags/X/Y remain zero and they are outside Contact Count.
 */
VOID PogoTouchAssignUnusedContactIds(UCHAR Report[POGO_TOUCH_REPORT_LEN],
                                     ULONG PresentBlocks);

#endif /* POGO_TOUCH_H */
