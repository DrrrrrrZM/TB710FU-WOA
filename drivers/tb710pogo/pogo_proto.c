/*
 * tb710pogo protocol helpers: scrambler, PPP encode/decode, RX frame parser.
 *
 * Ported from the Linux lenovo_keyboard driver:
 *   owb_ppp.c:10-15   keyDict[64]
 *   owb_ppp.c:25-43   lenovo_scram / lenovo_disscram
 *   owb_ppp.c:58-153  PPPFrameEncode
 *   owb_ppp.c:168-275 PPPFrameDecode
 *   lenovo_keyboard_core.c:236-324 lenovo_kb_analyze (RX state machine)
 */
#include "pogo_proto.h"

static const UCHAR g_KeyDict[64] = {
    0xB8,0x02,0xD9,0x57,0xC6,0x48,0xC2,0x13, 0xD7,0xA6,0x30,0xBF,0x40,0xD3,0x07,0xCE,
    0xC3,0xAB,0xFA,0x51,0x62,0x18,0xBD,0x84, 0x7D,0xCA,0xE0,0xCF,0xF2,0xAC,0xBC,0x12,
    0xF5,0x14,0xD0,0x72,0xDC,0x1A,0x50,0x00, 0x00,0x32,0xD1,0x7B,0x33,0xB6,0x10,0xDD,
    0x6A,0x21,0xEB,0x7E,0x52,0x5B,0x3D,0x9F, 0x85,0xCB,0x1F,0x66,0x73,0x96,0xA1,0x60,
};

UCHAR PogoScram(UCHAR *Dst, const UCHAR *Src, USHORT Len, UCHAR Seed)
{
    USHORT i;
    UCHAR offset = (UCHAR)(Seed & 0x7F);
    for (i = 0; i < Len; i++) {
        Dst[i] = (UCHAR)(Src[i] ^ g_KeyDict[(offset + i) % 64]);
    }
    return offset;
}

VOID PogoDisscram(UCHAR *Dst, const UCHAR *Src, USHORT Len, UCHAR Seed)
{
    USHORT i;
    /* Linux lenovo_disscram() uses the seed byte as-is (owb_ppp.c:36-43). */
    UCHAR offset = Seed;
    for (i = 0; i < Len; i++) {
        Dst[i] = (UCHAR)(Src[i] ^ g_KeyDict[(offset + i) % 64]);
    }
}

NTSTATUS PogoPppEncode(const UCHAR *Src, ULONG SrcLen, UCHAR Seed,
                       UCHAR *Out, USHORT *OutLen)
{
    ULONG i;
    USHORT n = 0;
    UCHAR sum = 0;

    if (Src == NULL || Out == NULL || OutLen == NULL ||
        SrcLen > POGO_PPP_DATA_MAX_LEN) {
        return STATUS_INVALID_PARAMETER;
    }

    Out[n++] = POGO_PPP_FLAG1;
    Out[n++] = POGO_PPP_FLAG1;
    Out[n++] = POGO_PPP_FLAG2;

    /* Scrambler seed travels as the "head" byte (owb_ppp.c:58-101 + core.c:189-202). */
#define POGO_EMIT(b)                                                        \
    do {                                                                    \
        UCHAR _b = (UCHAR)(b);                                              \
        if (_b == POGO_PPP_FLAG1) {                                         \
            Out[n++] = POGO_PPP_ESC; Out[n++] = POGO_PPP_FLAG1_ESC;         \
            sum = (UCHAR)(sum + POGO_PPP_ESC + POGO_PPP_FLAG1_ESC);         \
        } else if (_b == POGO_PPP_ESC) {                                    \
            Out[n++] = POGO_PPP_ESC; Out[n++] = POGO_PPP_ESC_ESC;           \
            sum = (UCHAR)(sum + POGO_PPP_ESC + POGO_PPP_ESC_ESC);           \
        } else {                                                            \
            Out[n++] = _b; sum = (UCHAR)(sum + _b);                         \
        }                                                                   \
    } while (0)

    POGO_EMIT(Seed & 0x7F);
    for (i = 0; i < SrcLen; i++) {
        POGO_EMIT(Src[i]);
    }
#undef POGO_EMIT

    /* Checksum is escaped too, but is not itself part of the sum. */
    if (sum == POGO_PPP_FLAG1) {
        Out[n++] = POGO_PPP_ESC; Out[n++] = POGO_PPP_FLAG1_ESC;
    } else if (sum == POGO_PPP_ESC) {
        Out[n++] = POGO_PPP_ESC; Out[n++] = POGO_PPP_ESC_ESC;
    } else {
        Out[n++] = sum;
    }
    Out[n++] = POGO_PPP_FLAG1;

    *OutLen = n;
    return STATUS_SUCCESS;
}

NTSTATUS PogoPppDecode(const UCHAR *Frame, USHORT FrameLen,
                       UCHAR *Out, UCHAR *OutLen)
{
    USHORT encCnt;
    ULONG srcHead, srcTail = 0, srcCnt = 0;
    UCHAR crcSum = 0, crcCal = 0;
    BOOLEAN foundTail = FALSE;

    if (Frame == NULL || Out == NULL || OutLen == NULL ||
        FrameLen <= 4) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Find "7E FF" sync (owb_ppp.c:183-190). */
    for (encCnt = 0; encCnt < (USHORT)(FrameLen - 4); encCnt++) {
        if (Frame[encCnt] == POGO_PPP_FLAG1 &&
            Frame[encCnt + 1] == POGO_PPP_FLAG2) {
            break;
        }
    }
    if (encCnt >= (USHORT)(FrameLen - 4)) {
        return STATUS_INVALID_BUFFER_SIZE;
    }

    encCnt = (USHORT)(encCnt + 2);
    srcHead = encCnt;

    /* Walk to the trailing 7E and remember where the checksum starts. */
    for (; encCnt < FrameLen; encCnt++) {
        if (Frame[encCnt] == POGO_PPP_FLAG1) {
            if (Frame[encCnt - 1] == POGO_PPP_ESC) {
                return STATUS_INVALID_BUFFER_SIZE;
            } else if (Frame[encCnt - 2] == POGO_PPP_ESC) {
                if (Frame[encCnt - 1] == POGO_PPP_FLAG1_ESC) {
                    crcCal = POGO_PPP_FLAG1;
                    srcTail = (ULONG)(encCnt - 2);
                } else if (Frame[encCnt - 1] == POGO_PPP_ESC_ESC) {
                    crcCal = POGO_PPP_ESC;
                    srcTail = (ULONG)(encCnt - 2);
                } else {
                    return STATUS_INVALID_BUFFER_SIZE;
                }
            } else {
                crcCal = Frame[encCnt - 1];
                srcTail = (ULONG)(encCnt - 1);
            }
            foundTail = TRUE;
            break;
        }
    }
    if (!foundTail || encCnt >= FrameLen || srcTail <= srcHead) {
        return STATUS_INVALID_BUFFER_SIZE;
    }

    /* Un-escape and accumulate the checksum (owb_ppp.c:232-270). */
    {
        ULONG pos = srcHead;
        while (pos < srcTail) {
            UCHAR b = Frame[pos];
            if (b == POGO_PPP_ESC) {
                if (pos + 1 >= FrameLen) {
                    return STATUS_INVALID_BUFFER_SIZE;
                }
                if (Frame[pos + 1] == POGO_PPP_FLAG1_ESC) {
                    if (srcCnt >= POGO_PPP_DATA_MAX_LEN) {
                        return STATUS_BUFFER_TOO_SMALL;
                    }
                    Out[srcCnt++] = POGO_PPP_FLAG1;
                    crcSum = (UCHAR)(crcSum + POGO_PPP_ESC + POGO_PPP_FLAG1_ESC);
                    pos += 2;
                } else if (Frame[pos + 1] == POGO_PPP_ESC_ESC) {
                    if (srcCnt >= POGO_PPP_DATA_MAX_LEN) {
                        return STATUS_BUFFER_TOO_SMALL;
                    }
                    Out[srcCnt++] = POGO_PPP_ESC;
                    crcSum = (UCHAR)(crcSum + POGO_PPP_ESC + POGO_PPP_ESC_ESC);
                    pos += 2;
                } else {
                    return STATUS_INVALID_BUFFER_SIZE;
                }
            } else {
                if (srcCnt >= POGO_PPP_DATA_MAX_LEN) {
                    return STATUS_BUFFER_TOO_SMALL;
                }
                Out[srcCnt++] = b;
                crcSum = (UCHAR)(crcSum + b);
                pos++;
            }
        }
        if (pos > srcTail) {
            return STATUS_INVALID_BUFFER_SIZE;
        }
    }

    if (crcSum != crcCal) {
        return STATUS_INVALID_BUFFER_SIZE;
    }
    if (srcCnt > 255) {
        /* The Linux API carries SrcLen as unsigned char. */
        return STATUS_BUFFER_TOO_SMALL;
    }

    *OutLen = (UCHAR)srcCnt;
    return STATUS_SUCCESS;
}

#define POGO_RX_WAIT_FLAG1 0
#define POGO_RX_WAIT_FLAG2 1
#define POGO_RX_WAIT_END   2

VOID PogoParserInit(PPOGO_FRAME_PARSER Parser)
{
    Parser->State = POGO_RX_WAIT_FLAG1;
    Parser->Len = 0;
}

VOID PogoParserFeed(PPOGO_FRAME_PARSER Parser, const UCHAR *Data, ULONG Len,
                    POGO_FRAME_CB Callback, PVOID Context)
{
    ULONG i;
    for (i = 0; i < Len; i++) {
        UCHAR data = Data[i];

        switch (Parser->State) {
        case POGO_RX_WAIT_FLAG1:
            if (data == POGO_PPP_FLAG1) {
                Parser->State = POGO_RX_WAIT_FLAG2;
                Parser->Len = 0;
                Parser->Buf[Parser->Len++] = data;
            }
            break;

        case POGO_RX_WAIT_FLAG2:
            if (data == POGO_PPP_FLAG2) {
                Parser->State = POGO_RX_WAIT_END;
                if (Parser->Len < sizeof(Parser->Buf)) {
                    Parser->Buf[Parser->Len++] = data;
                }
            } else if (data == POGO_PPP_FLAG1) {
                /* Second 7E of "7E 7E FF": Linux consumes it silently. */
            } else {
                Parser->State = POGO_RX_WAIT_FLAG1;
            }
            break;

        case POGO_RX_WAIT_END:
            if (data == POGO_PPP_FLAG1) {
                if (Parser->Len < 4) {
                    Parser->State = POGO_RX_WAIT_FLAG2;
                    Parser->Len = 1;
                } else {
                    UCHAR decoded[POGO_PPP_DATA_MAX_LEN];
                    UCHAR decodedLen = 0;
                    if (Parser->Len < sizeof(Parser->Buf)) {
                        Parser->Buf[Parser->Len++] = data;
                    }
                    if (NT_SUCCESS(PogoPppDecode(Parser->Buf, Parser->Len,
                                                 decoded, &decodedLen))) {
                        Callback(Context, decoded, decodedLen);
                    }
                    Parser->State = POGO_RX_WAIT_FLAG1;
                    Parser->Len = 0;
                }
            } else {
                if (Parser->Len < sizeof(Parser->Buf)) {
                    Parser->Buf[Parser->Len++] = data;
                }
                if (Parser->Len >= sizeof(Parser->Buf)) {
                    Parser->State = POGO_RX_WAIT_FLAG1;
                    Parser->Len = 0;
                }
            }
            break;

        default:
            Parser->State = POGO_RX_WAIT_FLAG1;
            Parser->Len = 0;
            break;
        }
    }
}
