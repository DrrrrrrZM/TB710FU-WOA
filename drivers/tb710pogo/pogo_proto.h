/*
 * tb710pogo - Lenovo Pogo keyboard transport protocol (QUP1 SE7 UART)
 *
 * Wire format reverse-engineered from the GPL Linux driver
 *   src/TB710FU-Archlinux/deploy/pogo-pen/kernel/source/lenovo_keyboard/owb_ppp.{c,h}
 * The encode/decode and scrambler are byte-for-byte ports of that driver
 * (functions PPPFrameEncode/PPPFrameDecode/lenovo_scram/lenovo_disscram).
 * The receive state machine mirrors lenovo_kb_analyze() in lenovo_keyboard_core.c.
 */
#ifndef POGO_PROTO_H
#define POGO_PROTO_H

#include "pogo_compat.h"

/* PPP-like framing, owb_ppp.h:14-23 */
#define POGO_PPP_FLAG1        0x7E
#define POGO_PPP_FLAG2        0xFF
#define POGO_PPP_ESC          0x7D
#define POGO_PPP_FLAG1_ESC    0x5E
#define POGO_PPP_ESC_ESC      0x5D

#define POGO_PPP_DATA_MAX_LEN 256
/* worst case: 3 sync + 2*(1 seed + 256 data) + 2 checksum + 1 end = 520 */
#define POGO_FRAME_MAX        (2 * POGO_PPP_DATA_MAX_LEN + 8)

/* Event / command IDs, owb_ppp.h:25-54 */
#define POGO_EVT_MOUSE_DATA        0x10
#define POGO_EVT_KEYPRESS_DATA     0x11
#define POGO_EVT_MMKEY_DATA        0x12
#define POGO_EVT_TOUCH_DATA        0x13
#define POGO_EVT_KB_DISABLE_STS    0x15
#define POGO_EVT_SYNC_UPLINK       0x16

#define POGO_CMD_SET_PARAM         0x6A
#define POGO_RESP_SET_PARAM        0x6B
#define POGO_CMD_GET_PARAM         0x6C
#define POGO_RESP_GET_PARAM        0x6D
#define POGO_CMD_START_FWUP        0x70
#define POGO_RESP_START_FWUP       0x71
#define POGO_CMD_TXDATA_FWUP       0x72
#define POGO_RESP_TXDATA_FWUP      0x73
#define POGO_CMD_END_FWUP          0x74
#define POGO_RESP_END_FWUP         0x75
#define POGO_CMD_SOFT_RESET        0x76
#define POGO_RESP_SOFT_RESET       0x77
#define POGO_CMD_PRODUCTION        0x7C
#define POGO_RESP_PRODUCTION       0x7D
#define POGO_CMD_I2C_WR            0x80
#define POGO_RESP_I2C_WR           0x81
#define POGO_CMD_I2C_RD            0x82
#define POGO_RESP_I2C_RD           0x83
#define POGO_CMD_TP_VERSION        0x84
#define POGO_RESP_TP_VERSION       0x85

/* POGO_EVT_TOUCH_DATA limits, lenovo_keyboard.h:29-31 */
#define POGO_TOUCH_X_MAX       3211
#define POGO_TOUCH_Y_MAX       1879
#define POGO_TOUCH_FINGER_MAX  4

typedef VOID (*POGO_FRAME_CB)(PVOID Context, const UCHAR *Decoded, ULONG Len);

typedef struct _POGO_FRAME_PARSER {
    UCHAR  State;
    USHORT Len;
    UCHAR  Buf[POGO_FRAME_MAX];
} POGO_FRAME_PARSER, *PPOGO_FRAME_PARSER;

/* (De)scrambler, lenovo_scram()/lenovo_disscram() owb_ppp.c:25-43 */
UCHAR PogoScram(UCHAR *Dst, const UCHAR *Src, USHORT Len, UCHAR Seed);
VOID  PogoDisscram(UCHAR *Dst, const UCHAR *Src, USHORT Len, UCHAR Seed);

/*
 * Encode seed+payload as one PPP frame. Out must have POGO_FRAME_MAX bytes.
 * Mirrors PPPFrameEncode() with a one-byte "head" (the scrambler seed).
 */
NTSTATUS PogoPppEncode(const UCHAR *Src, ULONG SrcLen, UCHAR Seed,
                       UCHAR *Out, USHORT *OutLen);

/*
 * Decode one PPP frame. Out receives [seed][payload]; *OutLen counts both.
 * Mirrors PPPFrameDecode() exactly (checksum is the 8-bit sum of the
 * escaped wire bytes between the 7E FF header and the trailing 7E).
 */
NTSTATUS PogoPppDecode(const UCHAR *Frame, USHORT FrameLen,
                       UCHAR *Out, UCHAR *OutLen);

VOID PogoParserInit(PPOGO_FRAME_PARSER Parser);
VOID PogoParserFeed(PPOGO_FRAME_PARSER Parser, const UCHAR *Data, ULONG Len,
                    POGO_FRAME_CB Callback, PVOID Context);

#endif /* POGO_PROTO_H */
