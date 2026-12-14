/* SPDX-License-Identifier: GPL-2.0-only */
/* Host ASan+UBSan self-check for SM8650 (TB710FU) VPU 3.3 deltas:
 *   1. Sm8650VideoCc: 0x8150 sleep CBCR, SM8650 MVS0 OPP table (588..1600 MHz, 1440 MHz),
 *      PLL1=840 MHz, bus+core ARES pulse on controller_on, xo ARES assert/deassert.
 *   2. IrisVpu33: AON MVP NoC LPI retry handshake on power_off_hardware, and
 *      bus+core+AON MVP NoC+SPARE+XO reset sequence on power_off_controller.
 *   3. IrisBuffers33: iris_vpu33_buf_size for decode/encode.
 *   4. QcomMdt: parses real TB710FU vpu33_4v.mbn if path passed as argv[1]. */
#include "Sm8650VideoCcExt.h"
#include "QcomIrisBuffers.h"
#include "QcomMdt.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t g_gcc[0x40000 / 4];
static uint32_t g_vcc[0x10000 / 4];
static uint32_t g_vpu[0xf0000 / 4];
static unsigned g_lpi_polls;
static unsigned g_spare_polls;
static unsigned g_bus_ares_pulses, g_core_ares_pulses, g_xo_ares_asserts, g_xo_ares_deasserts;

static uint32_t cc_rd(void *c, enum sm8550_video_cc_window w, uint32_t off) {
    (void)c;
    if (w == Sm8550VideoGcc) return g_gcc[off / 4];
    if (off == 0x0000) return g_vcc[off / 4] | ((g_vcc[0x0004 / 4] & 1u) ? (1u << 31) : 0u);
    if (off == 0x8050 || off == 0x80a8) {
        uint32_t gdscr = g_vcc[(off - 4) / 4];
        return (gdscr & 1u) ? (1u << 15) : (1u << 16);
    }
    if (off == 0x8000) return g_vcc[off / 4] & ~((1u << 0) | (1u << 31));
    if (off == 0x8064) return (g_vcc[off / 4] & ~(1u << 31)) | ((g_vcc[off / 4] & 1u) ? 0u : (1u << 31));
    if (off == 0x80c4) return 2u; /* div-by-3 */
    if (off == 0x8070) return 1u; /* div-by-2 */
    return g_vcc[off / 4];
}

static void cc_wr(void *c, enum sm8550_video_cc_window w, uint32_t off, uint32_t val) {
    (void)c;
    if (w == Sm8550VideoGcc) {
        if (off == 0x32018 && (val & 4u) && !(g_gcc[off / 4] & 4u)) g_bus_ares_pulses++;
        g_gcc[off / 4] = val;
        return;
    }
    if (off == 0x8064 && (val & 4u) && !(g_vcc[off / 4] & 4u)) g_core_ares_pulses++;
    if (off == 0x8124) {
        if ((val & 4u) && !(g_vcc[off / 4] & 4u)) g_xo_ares_asserts++;
        if (!(val & 4u) && (g_vcc[off / 4] & 4u)) g_xo_ares_deasserts++;
    }
    g_vcc[off / 4] = val;
}

static uint32_t vpu_rd(void *c, uint32_t off) {
    (void)c;
    if (off >= 0x70 && off < 0x80) return 0x400000u;
    if (off == 0xe0004) {
        /* First 2 polls return DENY|ACTIVE to exercise retry loop, 3rd returns DONE. */
        g_lpi_polls++;
        return (g_lpi_polls <= 2u) ? (2u | 4u) : 1u;
    }
    if (off == 0xb0060) return 1u;
    if (off == 0xe0028) {
        if (g_vpu[0xe0018 / 4] & 1u) {
            g_spare_polls++;
            return (g_spare_polls == 1u) ? 1u : 0u; /* busy once, then 0 */
        }
    }
    return g_vpu[off / 4];
}
static void vpu_wr(void *c, uint32_t off, uint32_t val) { (void)c; g_vpu[off / 4] = val; }
static void delay_us(void *c, unsigned us) { (void)c; (void)us; }

static int file_read(void *ctx, uint64_t off, void *to, size_t len) {
    FILE *f = (FILE *)ctx;
    if (fseek(f, (long)off, SEEK_SET) != 0) return -1;
    return fread(to, 1, len, f) == len ? 0 : -1;
}

int main(int argc, char **argv) {
    /* 1. SM8650 VideoCC */
    assert(sm8550_video_cc_mvs0_rate_supported(588000000u));
    assert(sm8550_video_cc_mvs0_rate_supported(1440000000u));
    assert(sm8550_video_cc_mvs0_rate_supported(1600000000u));
    assert(!sm8550_video_cc_mvs0_rate_supported(720000000u)); /* SM8550-only rate rejected */

    struct sm8550_video_cc_io cc_io = {NULL, cc_rd, cc_wr, delay_us};
    struct sm8550_video_cc_state cc_st = {0};
    assert(sm8550_video_cc_configure(&cc_io, &cc_st, 1440000000u));
    assert((g_vcc[0x8150 / 4] & 1u) == 1u);   /* SM8650 SLEEP_CLK at 0x8150 */
    assert((g_vcc[0x8140 / 4] & 1u) == 0u);   /* SM8550 0x8140 untouched */
    assert((g_vcc[0x0010 / 4] & 0xffu) == 75u); /* PLL0 L = 1440/19.2 = 75 */
    assert((g_vcc[0x1010 / 4] & 0xffu) == 0x2bu); /* PLL1 L = 0x2b (840 MHz) */
    assert(g_vcc[0x1014 / 4] == 0xc000u);         /* PLL1 alpha = 0xc000 */
    assert(cc_st.mvs0_div == 3u && cc_st.mvs0c_div == 2u);

    assert(sm8550_video_cc_controller_on(&cc_io, &cc_st));
    assert(g_bus_ares_pulses == 1u && g_core_ares_pulses == 1u); /* SM8650 bus + core reset */
    assert(sm8550_video_cc_hardware_on(&cc_io, &cc_st));
    assert(sm8550_video_cc_hardware_mode(&cc_io, &cc_st, true));

    /* 2. SM8650 VPU3.3 power-off sequences */
    struct qcom_iris_vpu_io vpu_io = {NULL, vpu_rd, vpu_wr, delay_us};
    g_vpu[0xb0080 / 4] = 2u; /* HW powered */
    g_vpu[0xb0088 / 4] = 1u;
    qcom_iris_vpu3_power_off_hardware(&vpu_io, 4u);
    assert(g_lpi_polls >= 3u);
    assert(g_vpu[0xe0000 / 4] == 0u);  /* LPI_CONTROL cleared */
    assert(g_vpu[0xa0160 / 4] == 0u);  /* AHB bridge sync reset released */

    sm8550_video_cc_hardware_off(&cc_io, &cc_st);
    qcom_iris_vpu_power_off_controller(&vpu_io);
    qcom_iris_vpu33_power_off_ctrl_post(&vpu_io, &cc_io);
    sm8550_video_cc_controller_off(&cc_io, &cc_st);

    assert(g_bus_ares_pulses == 2u && g_core_ares_pulses == 2u);
    assert(g_xo_ares_asserts == 1u && g_xo_ares_deasserts == 1u);
    assert(g_spare_polls >= 2u);
    assert(g_vpu[0xe0028 / 4] == 0u);  /* AON_WRAPPER_SPARE reset to 0 */
    assert((g_vpu[0xe0018 / 4] & 1u) == 0u); /* SW_RESET cleared */
    assert((g_vpu[0xe0020 / 4] & 1u) == 0u); /* NOC_HALT cleared */
    assert(!cc_st.controller_on && !cc_st.hardware_on);

    /* 3. VPU3.3 buffer sizing */
    struct qcom_iris_buffer_query q = {0};
    q.codec = QcomIrisCodecH264; q.num_vpp_pipe = 4; q.max_mbpf = 34560;
    q.src_width = 1920; q.src_height = 1080; q.dst_width = 1920; q.dst_height = 1080;
    q.crop_width = 1920; q.crop_height = 1080; q.stage = 2; q.output_min_count = 4;
    assert(qcom_iris_buffer_size(&q, QcomIrisBufBin) > 0);
    assert(qcom_iris_buffer_size(&q, QcomIrisBufLine) > 0);
    assert(qcom_iris_buffer_size(&q, QcomIrisBufPersist) > 0);
    q.encoder = true;
    assert(qcom_iris_buffer_size(&q, QcomIrisBufLine) > 0);

    /* 4. Real TB710FU vpu33_4v.mbn MDT verification */
    if (argc > 1) {
        FILE *f = fopen(argv[1], "rb");
        assert(f != NULL);
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        assert(sz > 0);
        QcomMdtImage img;
        assert(qcom_mdt_parse(&img, (uint64_t)sz, file_read, f) == QcomMdtOk);
        assert(img.relocatable == 1);
        uint64_t span = qcom_mdt_span(&img);
        assert(span <= 0x00800000ULL);
        uint64_t msz = qcom_mdt_metadata_size(&img);
        uint8_t *mbuf = (uint8_t *)malloc((size_t)msz);
        assert(mbuf && qcom_mdt_metadata(&img, file_read, f, mbuf, msz) == QcomMdtOk);
        free(mbuf);
        for (unsigned i = 0; i < img.count; i++) {
            if (!img.segment[i].load) continue;
            uint64_t at = 0;
            assert(qcom_mdt_place(&img, i, 0x9BB00000ULL, 0x00800000ULL, &at) == QcomMdtOk);
        }
        fclose(f);
        printf("sm8650_vpu33_host: vpu33_4v.mbn span=0x%llx meta=%llu segs=%u OK\n",
               (unsigned long long)span, (unsigned long long)msz, img.count);
    }

    printf("sm8650_vpu33_host: VideoCC(0x8150/1440MHz) + VPU33 power_off + VPU33 buffers: ALL OK\n");
    return 0;
}
