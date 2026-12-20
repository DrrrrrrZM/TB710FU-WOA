/*
 * F-row and consumer-key translation for the tb710pogo VHF driver.
 *
 * Mirrors the Windows-relevant part of the Arch Linux lenovo_keyboard driver:
 *   src/TB710FU-Archlinux/deploy/pogo-pen/kernel/source/lenovo_keyboard/
 *       keyboard.c
 *
 * On this keyboard the top-row media/F keys arrive through the consumer event
 * (0x12) as HID consumer usages.  Consumer usage 0x0398 ("star" key) toggles a
 * driver-side mode: in normal mode those usages are passed through as media
 * keys; in FnMode they are converted to standard HID keyboard usages F1..F9.
 * Keyboard usage 0x46 (Print Screen) remains itself in normal mode and maps to
 * F7 in FnMode.  Only F1..F9 are remapped - this matches fn_row_key() in the
 * Arch source.
 *
 * This file deliberately has no WDF dependency so the same code can be built
 * into the driver and exercised by the host tests.
 */
#ifndef POGO_KEYS_H
#define POGO_KEYS_H

#include "pogo_compat.h"

#define POGO_KEYBOARD_REPORT_LEN  9u
#define POGO_CONSUMER_REPORT_LEN  5u
#define POGO_REPORT_ID_KEYBOARD   1u
#define POGO_REPORT_ID_CONSUMER   2u

#define POGO_HID_PRINTSCREEN      0x0046u
#define POGO_HID_F7               0x0040u
#define POGO_CONSUMER_FN_TOGGLE   0x0398u
#define POGO_CONSUMER_VOLUME_UP   0x00E9u
#define POGO_CONSUMER_VOLUME_DOWN 0x00EAu

/* Kernel timer units are 100 ns; host tests pass arbitrary monotonic units. */
#define POGO_REPEAT_PHASE_NONE    0u
#define POGO_REPEAT_PHASE_HELD    1u  /* pressed state already sent */
#define POGO_REPEAT_PHASE_GAP     2u  /* synthetic release sent, repress pending */
#define POGO_REPEAT_DELAY_100NS   (500ULL * 10000ULL)
#define POGO_REPEAT_GAP_100NS     (20ULL * 10000ULL)
#define POGO_REPEAT_PERIOD_100NS  (100ULL * 10000ULL)

typedef struct _POGO_KEY_STATE {
    /* Complete raw keyboard state from the most recent valid 0x11 report. */
    UCHAR KbModifiers;
    UCHAR KbKeys[6];
    /* Last valid consumer payload bytes [2..5]: two little-endian usages. */
    UCHAR MmRaw[4];
    /* Driver-side F-row lock toggled by consumer usage 0x398. */
    BOOLEAN FnMode;
} POGO_KEY_STATE, *PPOGO_KEY_STATE;

typedef struct _POGO_REPEAT_STATE {
    USHORT   Usage;       /* currently held repeatable consumer usage, 0 = none */
    UCHAR    Phase;       /* POGO_REPEAT_PHASE_* */
    ULONGLONG Due;        /* next phase transition in the same units as Now */
    ULONG    Count;       /* synthetic repress reports sent */
} POGO_REPEAT_STATE, *PPOGO_REPEAT_STATE;

VOID PogoKeyStateReset(PPOGO_KEY_STATE State);

/* Map a top-row consumer usage to its HID keyboard usage (F1..F9), else 0. */
UCHAR PogoKeyConsumerToFn(USHORT ConsumerUsage);

/* True for the eight consumer usages belonging to the F1..F9 top row. */
BOOLEAN PogoKeyIsFnRowConsumer(USHORT ConsumerUsage);

/*
 * Translate a decrypted payload beginning with event id 0x11.
 * Returns TRUE and writes a 9-byte keyboard report when Len >= 9.
 */
BOOLEAN PogoKeyHandleKeyboard(PPOGO_KEY_STATE State, const UCHAR *Payload,
                              ULONG Len, UCHAR OutKeyboard[POGO_KEYBOARD_REPORT_LEN]);

/*
 * Translate a decrypted payload beginning with event id 0x12.
 * Always writes a 5-byte consumer report; AlsoKeyboard is set when the caller
 * should also submit the merged keyboard report (mode change or FnMode active).
 */
BOOLEAN PogoKeyHandleConsumer(PPOGO_KEY_STATE State, const UCHAR *Payload,
                              ULONG Len, UCHAR OutConsumer[POGO_CONSUMER_REPORT_LEN],
                              BOOLEAN *AlsoKeyboard,
                              UCHAR OutKeyboard[POGO_KEYBOARD_REPORT_LEN]);

/* Build the merged 9-byte keyboard report (raw keys + Fn row, F7 remap). */
VOID PogoKeyBuildKeyboard(PPOGO_KEY_STATE State,
                           UCHAR OutKeyboard[POGO_KEYBOARD_REPORT_LEN]);

/*
 * Windows HID consumer controls do not auto-repeat while held.  The Arch
 * driver reports volume keys as Linux EV_KEY and relies on the Linux input
 * core's key repeat.  These helpers implement the equivalent only for the
 * volume up/down consumer usages while in normal (non-FnMode) media mode.
 */
USHORT PogoKeyRepeatableUsage(const POGO_KEY_STATE *State);
VOID PogoKeyRepeatSync(PPOGO_REPEAT_STATE Repeat, const POGO_KEY_STATE *State,
                       ULONGLONG Now);
/* Returns 0 none, 1 send synthetic release, 2 send synthetic press. */
UCHAR PogoKeyRepeatPoll(PPOGO_REPEAT_STATE Repeat, const POGO_KEY_STATE *State,
                        ULONGLONG Now);
/* Build a raw normal-mode consumer report, optionally omitting one usage. */
VOID PogoKeyBuildConsumer(const POGO_KEY_STATE *State, USHORT OmitUsage,
                          UCHAR OutConsumer[POGO_CONSUMER_REPORT_LEN]);

#endif /* POGO_KEYS_H */
