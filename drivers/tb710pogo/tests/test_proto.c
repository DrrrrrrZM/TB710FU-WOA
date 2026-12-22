/* Host unit test for the tb710pogo PPP/scrambler/parser port. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "pogo_proto.h"

static void dump(const char *tag, const unsigned char *p, unsigned n)
{
    unsigned i;
    printf("%s[%u]:", tag, n);
    for (i = 0; i < n; i++) printf(" %02X", p[i]);
    printf("\n");
}

static unsigned g_frames;
static unsigned char g_last[POGO_PPP_DATA_MAX_LEN];
static unsigned char g_last_len;
static void on_frame(void *ctx, const unsigned char *decoded, unsigned len)
{
    (void)ctx;
    g_frames++;
    g_last_len = (unsigned char)len;
    if (len <= sizeof(g_last)) memcpy(g_last, decoded, len);
}

int main(void)
{
    int fail = 0;
    unsigned len, seed;

    /* 1. round-trip all lengths through scramble + encode + decode + descramble */
    for (len = 0; len <= 254; len++) {
        unsigned char payload[256], scrambled[256], frame[POGO_FRAME_MAX];
        unsigned char decoded[POGO_PPP_DATA_MAX_LEN], out[256], back[256];
        unsigned char decodedLen = 0, gotSeed;
        unsigned short frameLen = 0;
        unsigned i;
        NTSTATUS st;

        seed = (len * 37u + 11u) & 0x7Fu;
        for (i = 0; i < len; i++) payload[i] = (unsigned char)(i * 13u + len);
        PogoScram(scrambled, payload, (unsigned short)len, (unsigned char)seed);
        st = PogoPppEncode(scrambled, len, (unsigned char)seed, frame, &frameLen);
        if (!NT_SUCCESS(st)) { printf("FAIL encode len=%u st=0x%x\n", len, (unsigned)st); fail++; continue; }
        st = PogoPppDecode(frame, frameLen, decoded, &decodedLen);
        if (!NT_SUCCESS(st) || decodedLen != len + 1u) {
            printf("FAIL decode len=%u st=0x%x decodedLen=%u\n", len, (unsigned)st, decodedLen);
            fail++; continue;
        }
        gotSeed = decoded[0];
        PogoDisscram(out, decoded + 1, (unsigned short)(decodedLen - 1), gotSeed);
        if (gotSeed != seed || memcmp(out, payload, len) != 0) {
            printf("FAIL roundtrip len=%u seed=%u/%u\n", len, seed, gotSeed);
            fail++;
        }
        if (len == 255) dump("frame255", frame, frameLen);

        /* 2. corrupt the checksum byte and require rejection */
        if (frameLen > 5) {
            unsigned char bad[POGO_FRAME_MAX];
            memcpy(bad, frame, frameLen);
            bad[frameLen - 2] ^= 0x01; /* likely checksum or last data byte */
            {
                unsigned char dl = 0;
                NTSTATUS bst = PogoPppDecode(bad, frameLen, back, &dl);
                if (NT_SUCCESS(bst)) {
                    printf("FAIL corrupted frame accepted len=%u\n", len);
                    fail++;
                }
            }
        }
    }

    /* 3. fixed vector used by the T2d report (seed 0x5A, keyboard packet) */
    {
        unsigned char payload[9] = { 0x11, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00 };
        unsigned char scrambled[9], frame[POGO_FRAME_MAX];
        unsigned char decoded[POGO_PPP_DATA_MAX_LEN], out[9];
        unsigned char decodedLen = 0;
        unsigned short frameLen = 0;
        PogoScram(scrambled, payload, 9, 0x5A);
        PogoPppEncode(scrambled, 9, 0x5A, frame, &frameLen);
        dump("fixed_frame", frame, frameLen);
        if (NT_SUCCESS(PogoPppDecode(frame, frameLen, decoded, &decodedLen))) {
            PogoDisscram(out, decoded + 1, (unsigned short)(decodedLen - 1), decoded[0]);
            if (memcmp(out, payload, 9) != 0) { printf("FAIL fixed vector\n"); fail++; }
        } else { printf("FAIL fixed vector decode\n"); fail++; }
    }

    /* 4. RX parser: feed a real frame split into 1-byte chunks plus noise */
    {
        unsigned char payload[5] = { 0x16, 0x00, 0x00, 0x00, 0x00 };
        unsigned char scrambled[5], frame[POGO_FRAME_MAX], buf[1024];
        unsigned char decoded[POGO_PPP_DATA_MAX_LEN], out[5];
        unsigned char decodedLen = 0;
        unsigned short frameLen = 0;
        POGO_FRAME_PARSER parser;
        unsigned n = 0, i;

        /* noise that mimics Linux's "7E 7E FF" with an extra 7E */
        buf[n++] = 0x55; buf[n++] = 0x7E; buf[n++] = 0x7E; buf[n++] = 0x7E;
        PogoScram(scrambled, payload, 5, 0x23);
        PogoPppEncode(scrambled, 5, 0x23, frame, &frameLen);
        memcpy(buf + n, frame, frameLen);
        n += frameLen;
        PogoParserInit(&parser);
        g_frames = 0;
        {
            /* feed byte-by-byte; the callback must see the descrambled payload */
            for (i = 0; i < n; i++) PogoParserFeed(&parser, &buf[i], 1, on_frame, 0);
        }
        if (parser.State != 0) { printf("FAIL parser state %u\n", parser.State); fail++; }
        if (g_frames != 1 || g_last_len != 6) {
            printf("FAIL parser frames=%u len=%u\n", g_frames, g_last_len);
            fail++;
        } else {
            PogoDisscram(out, g_last + 1, (unsigned short)(g_last_len - 1), g_last[0]);
            if (g_last[0] != 0x23 || memcmp(out, payload, 5) != 0) {
                printf("FAIL parser payload\n"); fail++;
            }
        }
        (void)decoded; (void)decodedLen;
        printf("parser_state_after=%u frames=%u\n", parser.State, g_frames);
    }

    printf(fail ? "RESULT: FAIL (%d)\n" : "RESULT: PASS\n", fail);
    return fail ? 1 : 0;
}
