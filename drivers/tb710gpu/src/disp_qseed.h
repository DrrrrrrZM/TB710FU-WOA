/*
 * disp_qseed.h - QSEED4 downscale/upscale planning helpers for the
 *                 TB710FU 1600x1000 -> 3200x2000 source-mode work.
 *
 * The QSEED4 phase/PE math and the 33-entry RGB upscale LUT are adapted from
 * SharkyWoA/Adreno740-KMD's disp_mpo.c (AGPL-3.0).  The register block on
 * SM8650 DPU 10.0 is the mainline qseed3_3_3 VIG scaler block at SSPP+0xA00.
 */
#ifndef TB710_DISP_QSEED_H
#define TB710_DISP_QSEED_H

#include <stdint.h>

#define TB710_QSEED_SRC_W       1600u
#define TB710_QSEED_SRC_H       1000u
#define TB710_QSEED_PANEL_W     3200u
#define TB710_QSEED_PANEL_H     2000u
#define TB710_QSEED_PIPE_COUNT  4u

#define TB710_QSEED_ONE         2097152LL
#define TB710_QSEED_BIAS        16384LL

/* SSPP register offsets (mainline dpu_hw_sspp.c / dpu_9_0_sm8550.h). */
#define TB710_SSPP_SRC_SIZE             0x000U
#define TB710_SSPP_SRC_XY               0x008U
#define TB710_SSPP_OUT_SIZE             0x00CU
#define TB710_SSPP_OUT_XY               0x010U
#define TB710_SSPP_SRC0_ADDR            0x014U
#define TB710_SSPP_SRC1_ADDR            0x018U
#define TB710_SSPP_SRC2_ADDR            0x01CU
#define TB710_SSPP_SRC3_ADDR            0x020U
#define TB710_SSPP_SRC_YSTRIDE1         0x028U
#define TB710_SSPP_SRC_OP_MODE          0x038U
#define TB710_SSPP_DECIMATION           0x0B4U
#define TB710_SSPP_PE_C0_LR             0x100U
#define TB710_SSPP_PE_C0_TB             0x104U
#define TB710_SSPP_PE_C0_REQ            0x108U
#define TB710_SSPP_PE_C1C2_LR           0x110U
#define TB710_SSPP_PE_C1C2_TB           0x114U
#define TB710_SSPP_PE_C1C2_REQ          0x118U
#define TB710_SSPP_PE_C3_LR             0x120U
#define TB710_SSPP_PE_C3_TB             0x124U
#define TB710_SSPP_PE_C3_REQ            0x128U
#define TB710_SSPP_MULTIRECT            0x170U

/* 8bpc, 4bpp, tight RGBX8888 (alpha channel ignored by the opaque primary). */
#define TB710_SSPP_FMT_RGBX8888         0x000236FFU

/* VIG QSEED4 block (mainline dpu_hw_sspp.c: scaler_blk.base = 0xA00). */
#define TB710_QSEED_BASE                0x0A00U
#define TB710_QSEED_HW_VERSION          0x000U
#define TB710_QSEED_OP_MODE             0x004U
#define TB710_QSEED_PHASE_STEP_YH       0x010U
#define TB710_QSEED_PHASE_STEP_YV       0x014U
#define TB710_QSEED_PHASE_STEP_UH       0x018U
#define TB710_QSEED_PHASE_STEP_UV       0x01CU
#define TB710_QSEED_PRELOAD             0x020U
#define TB710_QSEED_DE_SHARPEN          0x024U
#define TB710_QSEED_DE_SHARPEN_CTL      0x028U
#define TB710_QSEED_DE_SHAPE_CTL        0x02CU
#define TB710_QSEED_DE_THRESHOLD        0x030U
#define TB710_QSEED_DE_ADJUST_A         0x034U
#define TB710_QSEED_DE_ADJUST_B         0x038U
#define TB710_QSEED_DE_ADJUST_C         0x03CU
#define TB710_QSEED_SRC_Y_RGB           0x040U
#define TB710_QSEED_SRC_UV              0x044U
#define TB710_QSEED_DST_SIZE            0x048U
#define TB710_QSEED_COEF_LUT_CTRL       0x04CU
#define TB710_QSEED_DIR_WEIGHT          0x060U
#define TB710_QSEED_PHASE_INIT_YH       0x090U
#define TB710_QSEED_PHASE_INIT_YV       0x094U
#define TB710_QSEED_PHASE_INIT_UH       0x098U
#define TB710_QSEED_PHASE_INIT_UV       0x09CU
#define TB710_QSEED_Y_SEP_LUT           0x100U

#define TB710_QSEED_LUT_COUNT           33u

/*
 * QSEED4 0x3002 RGB upscale 1D LUT (QSEED3_V1_8_LITE), row 0.
 * This is the same table used by the SM8550 DPU9 KMD QSEED4 path.
 */
static const uint32_t kTb710Qseed4RgbUpscaleLut[TB710_QSEED_LUT_COUNT] = {
    0x00000000U, 0xFE000200U, 0xFC000400U,
    0xFAFF0700U, 0xF9FE0AFFU, 0xF8FC0DFFU,
    0xF6FB10FFU, 0xF6F913FEU, 0xF4F717FEU,
    0xF2F51BFEU, 0xF2F21FFDU, 0xF1EF23FDU,
    0xF1EC27FCU, 0xF0E92CFBU, 0xEFE630FBU,
    0xEFE235FAU, 0xEEDE3AFAU, 0xEEDA3FF9U,
    0xEED644F8U, 0xEDD249F8U, 0xEECD4EF7U,
    0xEDC953F7U, 0xEDC459F6U, 0xEEBF5EF5U,
    0xEDBB64F4U, 0xEDB56AF4U, 0xEEB06FF3U,
    0xEEAB74F3U, 0xEEA67AF2U, 0xEEA180F1U,
    0xEF9B85F1U, 0xEF968BF0U, 0xF09090F0U
};

typedef struct _TB710_QSEED_AXIS {
    uint32_t init_phase;
    uint32_t preload;
    uint32_t request;
    uint32_t fetch_before;
    uint32_t fetch_after;
} TB710_QSEED_AXIS;

/* Match ARM64 ASR for negative Q21 numerators. */
static inline int64_t Tb710QseedFloorDiv(int64_t n, int64_t d)
{
    return n / d - ((n % d) < 0);
}

/*
 * Compute one QSEED axis for a source segment.
 *
 * src_offset/dst_offset are relative to the full image/plane. src_span and
 * dst_span are the segment sizes. total_src is the full source dimension, so
 * interior segments may fetch filter pixels beyond their nominal SSPP slice.
 */
static inline int Tb710QseedAxis(TB710_QSEED_AXIS *A, int Horizontal,
                                 uint32_t Step, uint32_t SrcOffset,
                                 uint32_t DstOffset, uint32_t SrcSpan,
                                 uint32_t DstSpan, uint32_t TotalSrc)
{
    int64_t Phase, EndPhase, Radius, NeedBefore, NeedAfter, AvailAfter;
    int64_t Before, After, Request, Preload;

    if (A == NULL || SrcSpan < 2u || DstSpan < 2u || Step == 0u) {
        return 0;
    }
    Phase = Tb710QseedFloorDiv((int64_t)Step - TB710_QSEED_ONE, 2LL)
          + TB710_QSEED_BIAS
          + (int64_t)DstOffset * (int64_t)Step
          - (int64_t)SrcOffset * TB710_QSEED_ONE;
    EndPhase = Phase
             + (int64_t)(DstSpan - 1u) * (int64_t)Step
             - (int64_t)(SrcSpan - 1u) * TB710_QSEED_ONE;
    Radius = Horizontal ? 5LL : 1LL;
    NeedBefore = Radius - Tb710QseedFloorDiv(Phase, TB710_QSEED_ONE);
    NeedAfter = Radius + 1LL + Tb710QseedFloorDiv(EndPhase, TB710_QSEED_ONE);
    AvailAfter = (int64_t)TotalSrc - (int64_t)SrcOffset - (int64_t)SrcSpan;
    Before = NeedBefore < (int64_t)SrcOffset ? NeedBefore : (int64_t)SrcOffset;
    After = NeedAfter < AvailAfter ? NeedAfter : AvailAfter;
    Request = (int64_t)SrcSpan + Before + After;
    Preload = (Horizontal ? 12LL : 4LL) + Before - NeedBefore;

    if (NeedBefore < 0 || NeedAfter < 0 || Before < 0 || Before > 127 ||
        After < 0 || After > 127 || Preload < 0 || Preload > 127 ||
        Request < 2 || Request > 65535) {
        return 0;
    }

    A->init_phase = (uint32_t)Phase & 0x1FFFFFu;
    A->preload = (uint32_t)Preload;
    A->request = (uint32_t)Request;
    A->fetch_before = (uint32_t)Before;
    A->fetch_after = (uint32_t)After;
    return 1;
}

#endif /* TB710_DISP_QSEED_H */
