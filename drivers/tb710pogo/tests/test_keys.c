/* Host regression tests for the Arch-derived F-row translation. */
#include <stdio.h>
#include <string.h>
#include "pogo_keys.h"

static unsigned failures;

#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); failures++; } \
} while (0)

static void MakeKeyboard(UCHAR payload[9], UCHAR mods, const UCHAR keys[6])
{
    memset(payload, 0, 9);
    payload[0] = 0x11;
    payload[1] = 0x5A;              /* leading byte ignored by Arch mapping */
    payload[2] = mods;
    memcpy(payload + 3, keys, 6);
}

static void MakeConsumer(UCHAR payload[6], USHORT u0, USHORT u1)
{
    memset(payload, 0, 6);
    payload[0] = 0x12;
    payload[1] = 0xB7;              /* ignored: usages start at payload[2] */
    payload[2] = (UCHAR)(u0 & 0xFF);
    payload[3] = (UCHAR)(u0 >> 8);
    payload[4] = (UCHAR)(u1 & 0xFF);
    payload[5] = (UCHAR)(u1 >> 8);
}

static int KbHas(const UCHAR kb[9], UCHAR usage)
{
    int i;
    for (i = 3; i < 9; i++) if (kb[i] == usage) return 1;
    return 0;
}

static int ConsumerHas(const UCHAR rc[5], USHORT usage)
{
    USHORT a = (USHORT)(rc[1] | ((USHORT)rc[2] << 8));
    USHORT b = (USHORT)(rc[3] | ((USHORT)rc[4] << 8));
    return a == usage || b == usage;
}

static void DoKeyboard(POGO_KEY_STATE *st, UCHAR mods, const UCHAR keys[6], UCHAR kb[9])
{
    UCHAR payload[9];
    MakeKeyboard(payload, mods, keys);
    CHECK(PogoKeyHandleKeyboard(st, payload, sizeof(payload), kb));
}

static void DoConsumer(POGO_KEY_STATE *st, USHORT u0, USHORT u1,
                       UCHAR rc[5], BOOLEAN *alsoKb, UCHAR kb[9])
{
    UCHAR payload[6];
    MakeConsumer(payload, u0, u1);
    CHECK(PogoKeyHandleConsumer(st, payload, sizeof(payload), rc, alsoKb, kb));
}

int main(void)
{
    POGO_KEY_STATE st;
    UCHAR kb[9], rc[5];
    BOOLEAN alsoKb;
    UCHAR keys[6] = { 0x04, POGO_HID_PRINTSCREEN, 0, 0, 0, 0 };
    UCHAR akey[6] = { 0x04, 0, 0, 0, 0, 0 };
    static const struct { USHORT consumer; UCHAR hid; } fmap[] = {
        { 0x00E2, 0x3A }, { 0x00EA, 0x3B }, { 0x00E9, 0x3C }, { 0x0391, 0x3D },
        { 0x0070, 0x3E }, { 0x006F, 0x3F }, { 0x0394, 0x41 }, { 0x0395, 0x42 },
    };
    size_t i;

    memset(&st, 0, sizeof(st));

    /* Normal keyboard mode: exact HID usages pass through, including Print Screen. */
    DoKeyboard(&st, 0x02, keys, kb);
    CHECK(kb[0] == POGO_REPORT_ID_KEYBOARD && kb[1] == 0x02 && kb[2] == 0);
    CHECK(KbHas(kb, 0x04) && KbHas(kb, 0x46) && !st.FnMode);

    /* Consumer usages live at payload[2..5].  Old off-by-one read would not yield E2. */
    DoKeyboard(&st, 0, (const UCHAR[6]){0}, kb);
    DoConsumer(&st, 0x00E2, 0, rc, &alsoKb, kb);
    CHECK(rc[0] == POGO_REPORT_ID_CONSUMER && !alsoKb && !st.FnMode);
    CHECK(ConsumerHas(rc, 0x00E2));
    CHECK(rc[1] == 0xE2 && rc[2] == 0x00 && rc[3] == 0 && rc[4] == 0);

    /* Non-top-row consumer keys stay on the consumer page in FnMode. */
    DoConsumer(&st, 0, 0, rc, &alsoKb, kb);

    /* Star/0x398 down toggles exactly once; its release and repeats do nothing. */
    DoConsumer(&st, POGO_CONSUMER_FN_TOGGLE, 0, rc, &alsoKb, kb);
    CHECK(st.FnMode && alsoKb);
    CHECK(rc[0] == POGO_REPORT_ID_CONSUMER && rc[1] == 0 && rc[2] == 0 && rc[3] == 0 && rc[4] == 0);
    DoConsumer(&st, POGO_CONSUMER_FN_TOGGLE, 0, rc, &alsoKb, kb);
    CHECK(st.FnMode);
    DoConsumer(&st, 0, 0, rc, &alsoKb, kb);
    CHECK(st.FnMode && alsoKb);

    /* In FnMode the eight top-row consumer codes become F1..F6,F8,F9. */
    for (i = 0; i < sizeof(fmap) / sizeof(fmap[0]); i++) {
        CHECK(PogoKeyIsFnRowConsumer(fmap[i].consumer));
        CHECK(PogoKeyConsumerToFn(fmap[i].consumer) == fmap[i].hid);
        DoConsumer(&st, fmap[i].consumer, 0, rc, &alsoKb, kb);
        CHECK(st.FnMode && alsoKb);
        CHECK(KbHas(kb, fmap[i].hid));
        CHECK(rc[1] == 0 && rc[2] == 0 && rc[3] == 0 && rc[4] == 0);
        DoConsumer(&st, 0, 0, rc, &alsoKb, kb);
        CHECK(!KbHas(kb, fmap[i].hid));
    }
    CHECK(!PogoKeyIsFnRowConsumer(POGO_CONSUMER_FN_TOGGLE));
    CHECK(PogoKeyConsumerToFn(0x00E1) == 0);

    /* F7 is a keyboard-page usage 0x46 in FnMode, not a consumer code. */
    DoConsumer(&st, 0, 0, rc, &alsoKb, kb);
    DoKeyboard(&st, 0, (const UCHAR[6]){ POGO_HID_PRINTSCREEN, 0, 0, 0, 0, 0 }, kb);
    CHECK(KbHas(kb, POGO_HID_F7) && !KbHas(kb, POGO_HID_PRINTSCREEN));
    DoKeyboard(&st, 0, (const UCHAR[6]){0}, kb);
    CHECK(!KbHas(kb, POGO_HID_F7));

    /* Merge: F1 held via consumer + A held via keyboard => both in one boot report. */
    DoConsumer(&st, 0x00E2, 0, rc, &alsoKb, kb);
    CHECK(alsoKb && KbHas(kb, 0x3A));
    DoKeyboard(&st, 0x01, akey, kb);
    CHECK(kb[1] == 0x01 && KbHas(kb, 0x04) && KbHas(kb, 0x3A));
    DoConsumer(&st, 0, 0, rc, &alsoKb, kb);
    CHECK(KbHas(kb, 0x04) && !KbHas(kb, 0x3A));

    /* Two top-row keys at once. */
    DoConsumer(&st, 0x00E2, 0x00EA, rc, &alsoKb, kb);
    CHECK(KbHas(kb, 0x3A) && KbHas(kb, 0x3B));
    CHECK(rc[1] == 0 && rc[2] == 0 && rc[3] == 0 && rc[4] == 0);
    DoConsumer(&st, 0, 0, rc, &alsoKb, kb);

    /* fn_row_busy: star cannot toggle while an F-row key or usage 0x46 is held. */
    DoConsumer(&st, 0x00E2, 0, rc, &alsoKb, kb);
    DoConsumer(&st, POGO_CONSUMER_FN_TOGGLE, 0, rc, &alsoKb, kb);
    CHECK(st.FnMode);                         /* blocked: F1 was held in old state */
    DoConsumer(&st, 0, 0, rc, &alsoKb, kb);
    DoKeyboard(&st, 0, (const UCHAR[6]){ POGO_HID_PRINTSCREEN, 0, 0, 0, 0, 0 }, kb);
    DoConsumer(&st, POGO_CONSUMER_FN_TOGGLE, 0, rc, &alsoKb, kb);
    CHECK(st.FnMode);                         /* blocked: 0x46 was held in raw keyboard */
    DoConsumer(&st, 0, 0, rc, &alsoKb, kb);
    DoKeyboard(&st, 0, (const UCHAR[6]){0}, kb);

    /* Star toggles back to media mode; E2 again passes as consumer Mute. */
    DoConsumer(&st, POGO_CONSUMER_FN_TOGGLE, 0, rc, &alsoKb, kb);
    CHECK(!st.FnMode && alsoKb);
    DoConsumer(&st, 0, 0, rc, &alsoKb, kb);
    DoConsumer(&st, 0x00E2, 0, rc, &alsoKb, kb);
    CHECK(!st.FnMode && !alsoKb && ConsumerHas(rc, 0x00E2));

    /* Reset clears stale keys but preserves the user-selected mode, as fn_mode is global. */
    DoConsumer(&st, 0, 0, rc, &alsoKb, kb);
    DoConsumer(&st, POGO_CONSUMER_FN_TOGGLE, 0, rc, &alsoKb, kb);
    CHECK(st.FnMode);
    PogoKeyStateReset(&st);
    CHECK(st.FnMode && st.KbModifiers == 0 && st.KbKeys[0] == 0 && st.MmRaw[0] == 0);

    /* Windows HID consumer keys don't auto-repeat: emulate Arch/Linux repeat
     * for volume down/up only, with release -> 20 ms gap -> press cycles. */
    {
        POGO_KEY_STATE rs;
        POGO_REPEAT_STATE rr;
        ULONGLONG now = 100000000ULL; /* arbitrary 100 ns clock */
        UCHAR action;

        memset(&rs, 0, sizeof(rs));
        memset(&rr, 0, sizeof(rr));
        DoConsumer(&rs, POGO_CONSUMER_VOLUME_DOWN, 0, rc, &alsoKb, kb);
        CHECK(!rs.FnMode && !alsoKb && ConsumerHas(rc, POGO_CONSUMER_VOLUME_DOWN));
        PogoKeyRepeatSync(&rr, &rs, now);
        CHECK(rr.Usage == POGO_CONSUMER_VOLUME_DOWN);
        CHECK(rr.Phase == POGO_REPEAT_PHASE_HELD);
        CHECK(rr.Due == now + POGO_REPEAT_DELAY_100NS);
        CHECK(PogoKeyRepeatPoll(&rr, &rs, now + POGO_REPEAT_DELAY_100NS - 1) == 0);
        CHECK(PogoKeyRepeatPoll(&rr, &rs, now + POGO_REPEAT_DELAY_100NS) == 1);
        CHECK(rr.Phase == POGO_REPEAT_PHASE_GAP);
        PogoKeyBuildConsumer(&rs, rr.Usage, rc);
        CHECK(rc[0] == POGO_REPORT_ID_CONSUMER);
        CHECK(rc[1] == 0 && rc[2] == 0 && rc[3] == 0 && rc[4] == 0);
        CHECK(PogoKeyRepeatPoll(&rr, &rs, rr.Due - 1) == 0);
        action = PogoKeyRepeatPoll(&rr, &rs, rr.Due);
        CHECK(action == 2 && rr.Phase == POGO_REPEAT_PHASE_HELD && rr.Count == 1);
        CHECK(rr.Due == now + POGO_REPEAT_DELAY_100NS +
                         POGO_REPEAT_GAP_100NS + POGO_REPEAT_PERIOD_100NS);
        PogoKeyBuildConsumer(&rs, 0, rc);
        CHECK(ConsumerHas(rc, POGO_CONSUMER_VOLUME_DOWN));

        /* A real held-state frame during our gap re-presses early and arms a new period. */
        action = PogoKeyRepeatPoll(&rr, &rs, rr.Due);
        CHECK(action == 1 && rr.Phase == POGO_REPEAT_PHASE_GAP);
        now = rr.Due + 1;
        DoConsumer(&rs, POGO_CONSUMER_VOLUME_DOWN, 0, rc, &alsoKb, kb);
        PogoKeyRepeatSync(&rr, &rs, now);
        CHECK(rr.Phase == POGO_REPEAT_PHASE_HELD);
        CHECK(rr.Due == now + POGO_REPEAT_PERIOD_100NS);

        /* Release of the raw key cancels repeat immediately. */
        DoConsumer(&rs, 0, 0, rc, &alsoKb, kb);
        PogoKeyRepeatSync(&rr, &rs, now + 10);
        CHECK(rr.Usage == 0 && rr.Phase == POGO_REPEAT_PHASE_NONE);
        CHECK(PogoKeyRepeatPoll(&rr, &rs, now + 20) == 0);

        /* Volume up also repeats; mute never does. */
        DoConsumer(&rs, POGO_CONSUMER_VOLUME_UP, 0, rc, &alsoKb, kb);
        PogoKeyRepeatSync(&rr, &rs, now = 200000000ULL);
        CHECK(rr.Usage == POGO_CONSUMER_VOLUME_UP && rr.Phase == POGO_REPEAT_PHASE_HELD);
        DoConsumer(&rs, 0, 0, rc, &alsoKb, kb);
        PogoKeyRepeatSync(&rr, &rs, now + 10);
        CHECK(rr.Usage == 0);
        DoConsumer(&rs, 0x00E2, 0, rc, &alsoKb, kb);
        PogoKeyRepeatSync(&rr, &rs, now + 20);
        CHECK(rr.Usage == 0 && rr.Phase == POGO_REPEAT_PHASE_NONE);
        DoConsumer(&rs, 0, 0, rc, &alsoKb, kb);
        PogoKeyRepeatSync(&rr, &rs, now + 30);

        /* FnMode top-row F2 relies on Windows keyboard typematic, not consumer repeat. */
        DoConsumer(&rs, POGO_CONSUMER_FN_TOGGLE, 0, rc, &alsoKb, kb);
        PogoKeyRepeatSync(&rr, &rs, now + 40);
        DoConsumer(&rs, POGO_CONSUMER_VOLUME_DOWN, 0, rc, &alsoKb, kb);
        CHECK(rs.FnMode && KbHas(kb, 0x3B) && PogoKeyRepeatableUsage(&rs) == 0);
        PogoKeyRepeatSync(&rr, &rs, now + 50);
        CHECK(rr.Usage == 0 && rr.Phase == POGO_REPEAT_PHASE_NONE);
        CHECK(PogoKeyRepeatPoll(&rr, &rs, now + POGO_REPEAT_DELAY_100NS) == 0);
    }

    /* Truncated events must be rejected without changing state. */
    {
        BOOLEAN was = st.FnMode;
        CHECK(!PogoKeyHandleKeyboard(&st, (const UCHAR[5]){0x11}, 5, kb));
        CHECK(!PogoKeyHandleConsumer(&st, (const UCHAR[5]){0x12}, 5, rc, &alsoKb, kb));
        CHECK(st.FnMode == was);
    }

    if (failures) {
        fprintf(stderr, "F-ROW TESTS FAILED: %u\n", failures);
        return 1;
    }
    printf("PASS: F-row/consumer translation (%u mappings, star toggle, F7 0x46, merge, busy, volume repeat)\n",
           (unsigned)(sizeof(fmap) / sizeof(fmap[0])));
    return 0;
}
