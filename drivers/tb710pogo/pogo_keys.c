/* F-row/consumer mapping; see pogo_keys.h for the Arch source correspondence. */
#include "pogo_keys.h"

typedef struct _POGO_FN_ROW_MAP {
    USHORT Consumer;
    UCHAR  HidFn;
} POGO_FN_ROW_MAP;

/* keyboard.c: fn_row_key() + HID keyboard usage IDs for F1..F9. */
static const POGO_FN_ROW_MAP g_PogoFnRowMap[] = {
    { 0x00E2u, 0x3Au }, /* Mute          -> F1 */
    { 0x00EAu, 0x3Bu }, /* Volume down   -> F2 */
    { 0x00E9u, 0x3Cu }, /* Volume up     -> F3 */
    { 0x0391u, 0x3Du }, /* Mic mute      -> F4 */
    { 0x0070u, 0x3Eu }, /* Brightness -  -> F5 */
    { 0x006Fu, 0x3Fu }, /* Brightness +  -> F6 */
    { 0x0394u, 0x41u }, /* Full screen   -> F8 */
    { 0x0395u, 0x42u }, /* Aspect ratio  -> F9 */
};

static BOOLEAN PogoKeyInU16(const USHORT *Values, ULONG Count, USHORT Value)
{
    ULONG i;
    for (i = 0; i < Count; i++) {
        if (Values[i] == Value) {
            return TRUE;
        }
    }
    return FALSE;
}

static BOOLEAN PogoKeyInU8(const UCHAR *Values, ULONG Count, UCHAR Value)
{
    ULONG i;
    for (i = 0; i < Count; i++) {
        if (Values[i] == Value) {
            return TRUE;
        }
    }
    return FALSE;
}

VOID PogoKeyStateReset(PPOGO_KEY_STATE State)
{
    BOOLEAN fnMode;
    if (State == NULL) {
        return;
    }
    /* The Arch driver's fn_mode is a global and is not cleared by key-state
     * release; keep the user-selected mode, clear only held-key history. */
    fnMode = State->FnMode;
    *State = (POGO_KEY_STATE){ 0 };
    State->FnMode = fnMode;
}

UCHAR PogoKeyConsumerToFn(USHORT ConsumerUsage)
{
    ULONG i;
    for (i = 0; i < sizeof(g_PogoFnRowMap) / sizeof(g_PogoFnRowMap[0]); i++) {
        if (g_PogoFnRowMap[i].Consumer == ConsumerUsage) {
            return g_PogoFnRowMap[i].HidFn;
        }
    }
    return 0;
}

BOOLEAN PogoKeyIsFnRowConsumer(USHORT ConsumerUsage)
{
    return PogoKeyConsumerToFn(ConsumerUsage) != 0;
}

USHORT PogoKeyRepeatableUsage(const POGO_KEY_STATE *State)
{
    ULONG i;
    if (State == NULL || State->FnMode) {
        return 0;
    }
    for (i = 0; i < 2; i++) {
        USHORT u = (USHORT)(State->MmRaw[2 * i] |
                            ((USHORT)State->MmRaw[2 * i + 1] << 8));
        if (u == POGO_CONSUMER_VOLUME_UP || u == POGO_CONSUMER_VOLUME_DOWN) {
            return u;
        }
    }
    return 0;
}

VOID PogoKeyRepeatSync(PPOGO_REPEAT_STATE Repeat, const POGO_KEY_STATE *State,
                       ULONGLONG Now)
{
    USHORT u;
    if (Repeat == NULL || State == NULL) {
        return;
    }
    u = PogoKeyRepeatableUsage(State);
    if (u == 0) {
        Repeat->Usage = 0;
        Repeat->Phase = POGO_REPEAT_PHASE_NONE;
        Repeat->Due = 0;
        return;
    }
    if (Repeat->Usage != u || Repeat->Phase == POGO_REPEAT_PHASE_NONE) {
        /* Fresh press: the real consumer report has already been queued. */
        Repeat->Usage = u;
        Repeat->Phase = POGO_REPEAT_PHASE_HELD;
        Repeat->Due = Now + POGO_REPEAT_DELAY_100NS;
        return;
    }
    if (Repeat->Phase == POGO_REPEAT_PHASE_GAP) {
        /*
         * A real held-state frame arrived during our short synthetic gap and
         * has already queued a fresh press.  Continue from that press instead
         * of sending another release at the old gap deadline.
         */
        Repeat->Phase = POGO_REPEAT_PHASE_HELD;
        Repeat->Due = Now + POGO_REPEAT_PERIOD_100NS;
    }
}

UCHAR PogoKeyRepeatPoll(PPOGO_REPEAT_STATE Repeat, const POGO_KEY_STATE *State,
                        ULONGLONG Now)
{
    USHORT u;
    if (Repeat == NULL || State == NULL || Repeat->Phase == POGO_REPEAT_PHASE_NONE) {
        return 0;
    }
    u = PogoKeyRepeatableUsage(State);
    if (u == 0 || u != Repeat->Usage) {
        /* Defensive: Sync should normally have cancelled this when state changed. */
        Repeat->Usage = 0;
        Repeat->Phase = POGO_REPEAT_PHASE_NONE;
        Repeat->Due = 0;
        return 0;
    }
    if (Now < Repeat->Due) {
        return 0;
    }
    if (Repeat->Phase == POGO_REPEAT_PHASE_HELD) {
        Repeat->Phase = POGO_REPEAT_PHASE_GAP;
        Repeat->Due = Now + POGO_REPEAT_GAP_100NS;
        return 1;
    }
    if (Repeat->Phase == POGO_REPEAT_PHASE_GAP) {
        Repeat->Phase = POGO_REPEAT_PHASE_HELD;
        Repeat->Due = Now + POGO_REPEAT_PERIOD_100NS;
        Repeat->Count++;
        return 2;
    }
    return 0;
}

VOID PogoKeyBuildConsumer(const POGO_KEY_STATE *State, USHORT OmitUsage,
                          UCHAR OutConsumer[POGO_CONSUMER_REPORT_LEN])
{
    ULONG i, n = 0;
    if (OutConsumer == NULL) {
        return;
    }
    memset(OutConsumer, 0, POGO_CONSUMER_REPORT_LEN);
    OutConsumer[0] = POGO_REPORT_ID_CONSUMER;
    if (State == NULL) {
        return;
    }
    for (i = 0; i < 2; i++) {
        USHORT u = (USHORT)(State->MmRaw[2 * i] |
                            ((USHORT)State->MmRaw[2 * i + 1] << 8));
        if (u == 0 || u == OmitUsage) {
            continue;
        }
        if (n < 2) {
            OutConsumer[1 + 2 * n] = (UCHAR)(u & 0xFF);
            OutConsumer[2 + 2 * n] = (UCHAR)(u >> 8);
            n++;
        }
    }
}

static BOOLEAN PogoKeyFnRowBusy(PPOGO_KEY_STATE State,
                                const USHORT OldUsage[2],
                                const USHORT NewUsage[2])
{
    ULONG i;

    /* keyboard.c fn_row_busy(): memchr(kbd->old + 2, 0x46, 6). */
    for (i = 0; i < 6; i++) {
        if (State->KbKeys[i] == POGO_HID_PRINTSCREEN) {
            return TRUE;
        }
    }
    for (i = 0; i < 2; i++) {
        if (PogoKeyIsFnRowConsumer(OldUsage[i]) ||
            PogoKeyIsFnRowConsumer(NewUsage[i])) {
            return TRUE;
        }
    }
    return FALSE;
}

VOID PogoKeyBuildKeyboard(PPOGO_KEY_STATE State,
                          UCHAR OutKeyboard[POGO_KEYBOARD_REPORT_LEN])
{
    ULONG i, n = 0;
    USHORT usage[2];

    if (OutKeyboard == NULL) {
        return;
    }
    memset(OutKeyboard, 0, POGO_KEYBOARD_REPORT_LEN);
    OutKeyboard[0] = POGO_REPORT_ID_KEYBOARD;
    if (State == NULL) {
        return;
    }
    OutKeyboard[1] = State->KbModifiers;

    for (i = 0; i < 6; i++) {
        UCHAR key = State->KbKeys[i];
        if (key == 0) {
            continue;
        }
        if (State->FnMode && key == POGO_HID_PRINTSCREEN) {
            key = POGO_HID_F7;
        }
        if (n < 6 && !PogoKeyInU8(OutKeyboard + 3, n, key)) {
            OutKeyboard[3 + n++] = key;
        }
    }

    if (State->FnMode) {
        for (i = 0; i < 2; i++) {
            UCHAR fn;
            usage[i] = (USHORT)(State->MmRaw[2 * i] |
                                ((USHORT)State->MmRaw[2 * i + 1] << 8));
            fn = PogoKeyConsumerToFn(usage[i]);
            if (fn != 0 && n < 6 && !PogoKeyInU8(OutKeyboard + 3, n, fn)) {
                OutKeyboard[3 + n++] = fn;
            }
        }
    }
}

BOOLEAN PogoKeyHandleKeyboard(PPOGO_KEY_STATE State, const UCHAR *Payload,
                              ULONG Len, UCHAR OutKeyboard[POGO_KEYBOARD_REPORT_LEN])
{
    if (State == NULL || Payload == NULL || OutKeyboard == NULL || Len < 9) {
        return FALSE;
    }
    /* Arch core passes &buf[1] to lenovo_kb_keyboard_report(): new[1] is the
     * modifier byte (decrypted payload[2]), new[2..7] are keys (payload[3..8]). */
    State->KbModifiers = Payload[2];
    memcpy(State->KbKeys, Payload + 3, 6);
    PogoKeyBuildKeyboard(State, OutKeyboard);
    return TRUE;
}

BOOLEAN PogoKeyHandleConsumer(PPOGO_KEY_STATE State, const UCHAR *Payload,
                              ULONG Len, UCHAR OutConsumer[POGO_CONSUMER_REPORT_LEN],
                              BOOLEAN *AlsoKeyboard,
                              UCHAR OutKeyboard[POGO_KEYBOARD_REPORT_LEN])
{
    USHORT oldUsage[2], newUsage[2];
    BOOLEAN wasFn;
    ULONG i, n = 0;

    if (State == NULL || Payload == NULL || Len < 6 ||
        OutConsumer == NULL || AlsoKeyboard == NULL || OutKeyboard == NULL) {
        return FALSE;
    }

    /* lenovo_kb_cuskey_report(&buf[1]) copies &buf[1] -> decrypted payload[2..5]. */
    for (i = 0; i < 2; i++) {
        oldUsage[i] = (USHORT)(State->MmRaw[2 * i] |
                               ((USHORT)State->MmRaw[2 * i + 1] << 8));
        newUsage[i] = (USHORT)(Payload[2 + 2 * i] |
                               ((USHORT)Payload[3 + 2 * i] << 8));
    }

    wasFn = State->FnMode;
    for (i = 0; i < 2; i++) {
        USHORT u = newUsage[i];
        if (u == 0 || PogoKeyInU16(oldUsage, 2, u)) {
            continue;
        }
        if (u == POGO_CONSUMER_FN_TOGGLE &&
            !PogoKeyFnRowBusy(State, oldUsage, newUsage)) {
            State->FnMode = !State->FnMode;
        }
    }
    memcpy(State->MmRaw, Payload + 2, 4);

    memset(OutConsumer, 0, POGO_CONSUMER_REPORT_LEN);
    OutConsumer[0] = POGO_REPORT_ID_CONSUMER;
    for (i = 0; i < 2; i++) {
        USHORT u = newUsage[i];
        if (u == 0) {
            continue;
        }
        if (u == POGO_CONSUMER_FN_TOGGLE) {
            continue; /* consumed as the mode-toggle key, never sent to Windows */
        }
        if (State->FnMode && PogoKeyConsumerToFn(u) != 0) {
            continue; /* emitted as a keyboard-page F1..F9 usage instead */
        }
        if (n < 2) {
            OutConsumer[1 + 2 * n] = (UCHAR)(u & 0xFF);
            OutConsumer[2 + 2 * n] = (UCHAR)(u >> 8);
            n++;
        }
    }

    *AlsoKeyboard = (State->FnMode || wasFn);
    if (*AlsoKeyboard) {
        PogoKeyBuildKeyboard(State, OutKeyboard);
    } else {
        memset(OutKeyboard, 0, POGO_KEYBOARD_REPORT_LEN);
        OutKeyboard[0] = POGO_REPORT_ID_KEYBOARD;
    }
    return TRUE;
}
