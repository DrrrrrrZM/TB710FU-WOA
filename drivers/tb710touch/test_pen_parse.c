#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "tb710touch_sync.h"

/* Fixed SPI frame: pt[0]=0x00 command byte, pt[66..79]=pen payload. */
static void make_frame(uint8_t pt[109], uint8_t fmt) {
    memset(pt, 0, 109);
    pt[66] = fmt;
}

int main(void) {
    uint8_t pt[109];
    TB_PEN_SAMPLE s;
    uint8_t rpt[TBT_PEN_REPORT_LEN];

    assert(TBT_PEN_REPORT_LEN == 10u);
    assert(TBT_PEN_REPORT_ID == 4u);
    assert(NVT_CMD_SUPPORT_PEN == 0x7Bu);

    /* Valid coordinate payload (Linux nt36xxx.c 66..79 layout). */
    make_frame(pt, NVT_PEN_FORMAT_COORD);
    pt[67] = 0x75; pt[68] = 0x30;   /* X = 30000 */
    pt[69] = 0x27; pt[70] = 0x10;   /* Y = 10000 */
    pt[71] = 0x0F; pt[72] = 0xA0;   /* pressure = 4000 */
    pt[73] = (uint8_t)(int8_t)-12;  /* tilt X */
    pt[74] = 0x07;                  /* tilt Y */
    pt[75] = 0x00; pt[76] = 0x01;   /* distance = 1 (hover) */
    pt[77] = 0x03;                  /* barrel + eraser */
    pt[78] = 0x55;                  /* battery */
    assert(TbTouchPenParse(pt, &s) == 1u);
    assert(s.present == 1u && s.format_id == 0x01u);
    assert(s.x == 30000u && s.y == 10000u && s.pressure == 4000u);
    assert(s.tilt_x == -12 && s.tilt_y == 7);
    assert(s.distance == 1u && s.buttons == 0x03u && s.battery == 0x55u);
    assert(TbTouchPenInRange(&s) == 1u);

    /* Report byte layout: id, flags, X, Y, pressure, scan time. */
    TbTouchBuildPenReport(&s, 0x1234u, rpt);
    assert(rpt[0] == 0x04u);
    assert(rpt[1] == (TBT_PEN_FLAG_TIP | TBT_PEN_FLAG_INRANGE |
                      TBT_PEN_FLAG_BARREL | TBT_PEN_FLAG_ERASER));
    assert(rpt[2] == 0x30u && rpt[3] == 0x75u);
    assert(rpt[4] == 0x10u && rpt[5] == 0x27u);
    assert(rpt[6] == 0xA0u && rpt[7] == 0x0Fu);
    assert(rpt[8] == 0x34u && rpt[9] == 0x12u);

    /* Hover only (pressure 0, distance 1) -> In Range, no Tip Switch. */
    make_frame(pt, NVT_PEN_FORMAT_COORD);
    pt[67] = 0x00; pt[68] = 0x01;   /* X = 1 */
    pt[75] = 0x00; pt[76] = 0x01;   /* distance = 1 */
    assert(TbTouchPenParse(pt, &s) == 1u);
    assert(TbTouchPenInRange(&s) == 1u);
    TbTouchBuildPenReport(&s, 1u, rpt);
    assert(rpt[1] == TBT_PEN_FLAG_INRANGE);

    /* Contact without distance -> Tip Switch + In Range. */
    make_frame(pt, NVT_PEN_FORMAT_COORD);
    pt[71] = 0x00; pt[72] = 0x10;   /* pressure = 16 */
    assert(TbTouchPenParse(pt, &s) == 1u);
    assert(TbTouchPenInRange(&s) == 1u);
    TbTouchBuildPenReport(&s, 2u, rpt);
    assert(rpt[1] == (TBT_PEN_FLAG_TIP | TBT_PEN_FLAG_INRANGE));

    /* 0xFF (no pen), 0xF0 (MAC), 0xF1 (id): no coordinate sample. */
    make_frame(pt, NVT_PEN_FORMAT_NONE);
    assert(TbTouchPenParse(pt, &s) == 0u && s.present == 0u);
    assert(s.format_id == 0xFFu);
    assert(TbTouchPenInRange(&s) == 0u);
    make_frame(pt, NVT_PEN_FORMAT_MAC);
    assert(TbTouchPenParse(pt, &s) == 0u && s.format_id == 0xF0u);
    make_frame(pt, NVT_PEN_FORMAT_ID);
    assert(TbTouchPenParse(pt, &s) == 0u && s.format_id == 0xF1u);

    /* Out-of-range X/Y rejected (same bounds as Linux PEN_MAX_WIDTH/HEIGHT). */
    make_frame(pt, NVT_PEN_FORMAT_COORD);
    pt[67] = 0x7D; pt[68] = 0x01;   /* 32001 */
    assert(TbTouchPenParse(pt, &s) == 0u && s.present == 0u);
    make_frame(pt, NVT_PEN_FORMAT_COORD);
    pt[69] = 0x4E; pt[70] = 0x21;   /* 20001 */
    assert(TbTouchPenParse(pt, &s) == 0u && s.present == 0u);

    /* Pressure clamp to 0..4095 (Windows logical maximum). */
    make_frame(pt, NVT_PEN_FORMAT_COORD);
    pt[71] = 0xFF; pt[72] = 0xFF;
    assert(TbTouchPenParse(pt, &s) == 1u && s.pressure == 4095u);

    /* Button mask keeps only bit0 (barrel) and bit1 (eraser). */
    make_frame(pt, NVT_PEN_FORMAT_COORD);
    pt[77] = 0xFF;
    assert(TbTouchPenParse(pt, &s) == 1u && s.buttons == 0x03u);

    /* Release report: NULL sample -> all fields zero, report id 4. */
    TbTouchBuildPenReport((const TB_PEN_SAMPLE *)0, 0u, rpt);
    assert(rpt[0] == 0x04u);
    for (unsigned i = 1; i < TBT_PEN_REPORT_LEN; i++) assert(rpt[i] == 0u);

    puts("test_pen_parse: ALL PASSED");
    return 0;
}
