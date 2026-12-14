/*
 * camss_raw10_isp.h - Software ISP for TB710FU MIPI RAW10 (SGRBG10/SRGGB10) -> NV12
 * Features:
 *   - Black level subtraction (64/1024 = 16/256)
 *   - Gray-world Auto White Balance (AWB) with EMA smoothing
 *   - Vendor Chromatix 3x3 Color Correction Matrix (Q8 fixed-point, D50 calibrated)
 *     from com.qti.tuned.topaz_{qtech_ov13b10_main,lce_gc13a2_front,kc_gc02m1_macro}.bin
 *   - sRGB 2.2 Gamma LUT + BT.601 NV12 conversion
 *   - Frame mean luma readout (AE/AGC) + center ROI contrast sharpness score (AF)
 */
#ifndef CAMSS_RAW10_ISP_H
#define CAMSS_RAW10_ISP_H

#include <stdint.h>

typedef struct _CAM_ISP_STATE {
    uint32_t cam_idx;          /* 0 = Rear OV13B10, 1 = Front GC13A2, 2 = Macro GC02M1 */
    uint32_t bayer_rggb;       /* 0 = SGRBG10 (OV13B10/GC13A2), 1 = SRGGB10 (GC02M1) */
    uint32_t awb_r;            /* Q8 gain, default 360 */
    uint32_t awb_g;            /* Q8 gain, fixed 256 (1.0x) */
    uint32_t awb_b;            /* Q8 gain, default 420 */
    uint32_t last_luma;        /* 0..255 linear mean luma for AE */
    uint32_t last_focus_score; /* Center ROI gradient sharpness metric for AF */
    int32_t  ccm[9];           /* Q8 3x3 matrix */
} CAM_ISP_STATE;

static const uint8_t g_CamGammaLut[256] = {
      0,  21,  28,  34,  39,  43,  47,  50,  53,  56,  59,  62,  64,  67,  69,  71,
     73,  75,  77,  79,  81,  83,  85,  87,  88,  90,  92,  93,  95,  96,  98,  99,
    101, 102, 104, 105, 106, 108, 109, 110, 112, 113, 114, 115, 117, 118, 119, 120,
    121, 122, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134, 135, 136, 137,
    138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148, 148, 149, 150, 151, 152,
    153, 154, 155, 155, 156, 157, 158, 159, 160, 160, 161, 162, 163, 164, 164, 165,
    166, 167, 167, 168, 169, 170, 170, 171, 172, 173, 173, 174, 175, 176, 176, 177,
    178, 178, 179, 180, 180, 181, 182, 182, 183, 184, 184, 185, 186, 186, 187, 188,
    188, 189, 190, 190, 191, 192, 192, 193, 193, 194, 195, 195, 196, 196, 197, 198,
    198, 199, 199, 200, 201, 201, 202, 202, 203, 203, 204, 205, 205, 206, 206, 207,
    207, 208, 209, 209, 210, 210, 211, 211, 212, 212, 213, 213, 214, 214, 215, 215,
    216, 217, 217, 218, 218, 219, 219, 220, 220, 221, 221, 222, 222, 223, 223, 224,
    224, 225, 225, 226, 226, 227, 227, 228, 228, 228, 229, 229, 230, 230, 231, 231,
    232, 232, 233, 233, 234, 234, 235, 235, 236, 236, 236, 237, 237, 238, 238, 239,
    239, 240, 240, 241, 241, 241, 242, 242, 243, 243, 244, 244, 244, 245, 245, 246,
    246, 247, 247, 247, 248, 248, 249, 249, 250, 250, 250, 251, 251, 252, 252, 255
};

static __inline void cam_isp_init(CAM_ISP_STATE *isp, uint32_t cam_idx) {
    isp->cam_idx          = cam_idx;
    isp->bayer_rggb       = (cam_idx == 2U) ? 1U : 0U;
    isp->awb_r            = 360U;
    isp->awb_g            = 256U;
    isp->awb_b            = 420U;
    isp->last_luma        = 0U;
    isp->last_focus_score = 0U;
    if (cam_idx == 0U) {
        /* OV13B10 D50 CCM from work/camera/ipa-simple/ov13b10.yaml (Q8) */
        static const int32_t kOvCcm[9] = {
             463, -230,   23,
             -54,  362,  -52,
             -24, -179,  458
        };
        for (int i = 0; i < 9; i++) isp->ccm[i] = kOvCcm[i];
    } else if (cam_idx == 2U) {
        /* GC02M1 D50 CCM from work/camera/ipa-simple/gc02m1.yaml (Q8) */
        static const int32_t kMacroCcm[9] = {
             487, -239,    8,
             -71,  340,  -13,
             -39, -222,  517
        };
        for (int i = 0; i < 9; i++) isp->ccm[i] = kMacroCcm[i];
    } else {
        /* GC13A2 4000K-5000K CCM from work/camera/ipa-simple/gc13a2.yaml (Q8) */
        static const int32_t kGcCcm[9] = {
             391, -116,  -19,
             -56,  312,    0,
              11, -178,  423
        };
        for (int i = 0; i < 9; i++) isp->ccm[i] = kGcCcm[i];
    }
}

static __inline uint8_t cam_raw10_px8(const uint8_t *row, uint32_t x) {
    return row[(x >> 2) * 5U + (x & 3U)];
}

static __inline uint8_t cam_clamp_u8(int32_t v) {
    return (v < 0) ? 0U : ((v > 255) ? 255U : (uint8_t)v);
}

static __inline void cam_raw10_quad(const uint8_t *r0, const uint8_t *r1, uint32_t sx,
                                    uint32_t bayer_rggb, int32_t blk,
                                    int32_t *out_r, int32_t *out_g, int32_t *out_b) {
    int32_t p00 = (int32_t)cam_raw10_px8(r0, sx)      - blk;
    int32_t p01 = (int32_t)cam_raw10_px8(r0, sx + 1U) - blk;
    int32_t p10 = (int32_t)cam_raw10_px8(r1, sx)      - blk;
    int32_t p11 = (int32_t)cam_raw10_px8(r1, sx + 1U) - blk;
    if (p00 < 0) p00 = 0;
    if (p01 < 0) p01 = 0;
    if (p10 < 0) p10 = 0;
    if (p11 < 0) p11 = 0;
    if (bayer_rggb) {
        /* SRGGB10: r0=[R, G], r1=[G, B] */
        *out_r = p00;
        *out_g = (p01 + p10) >> 1;
        *out_b = p11;
    } else {
        /* SGRBG10: r0=[G, R], r1=[B, G] */
        *out_r = p01;
        *out_g = (p00 + p11) >> 1;
        *out_b = p10;
    }
}

/* Center-crop to match dst aspect ratio and scale to dst_w x dst_h NV12 */
static void cam_raw10_isp_to_nv12(const uint8_t *raw, uint32_t raw_w, uint32_t raw_h,
                                  uint32_t raw_stride, CAM_ISP_STATE *isp,
                                  uint8_t *nv12, uint32_t dst_w, uint32_t dst_h) {
    if (!raw || !nv12 || !isp || raw_w < 64U || raw_h < 64U || dst_w < 64U || dst_h < 64U) return;
    const int32_t blk = 16; /* 64 in 10-bit = 16 in 8-bit MSBs */
    const uint32_t rggb = isp->bayer_rggb;

    /* Center crop keeping even Bayer alignment */
    uint32_t crop_h = (raw_w * dst_h / dst_w) & ~1U;
    if (crop_h > raw_h) crop_h = raw_h & ~1U;
    uint32_t y_off = ((raw_h - crop_h) >> 1) & ~1U;

    /* Pass 1: Fast 32x32 grid stats for Gray-World AWB, AE luma, and center-ROI AF contrast */
    uint64_t sum_r = 1ULL, sum_g = 1ULL, sum_b = 1ULL;
    uint64_t focus_sum = 0ULL;
    uint32_t samples = 0U, focus_cnt = 0U;
    uint32_t step_x = ((raw_w / 32U) & ~1U);
    uint32_t step_y = ((crop_h / 32U) & ~1U);
    if (step_x < 2U) step_x = 2U;
    if (step_y < 2U) step_y = 2U;
    uint32_t roi_x0 = (raw_w * 3U) / 10U, roi_x1 = (raw_w * 7U) / 10U;
    uint32_t roi_y0 = y_off + (crop_h * 3U) / 10U, roi_y1 = y_off + (crop_h * 7U) / 10U;

    for (uint32_t sy = y_off; sy + 3U < y_off + crop_h; sy += step_y) {
        const uint8_t *r0 = raw + (size_t)sy * raw_stride;
        const uint8_t *r1 = r0 + raw_stride;
        const uint8_t *r2 = r1 + raw_stride;
        for (uint32_t sx = 0U; sx + 3U < raw_w; sx += step_x) {
            int32_t r, g, b;
            cam_raw10_quad(r0, r1, sx, rggb, blk, &r, &g, &b);
            sum_g += (uint64_t)g;
            sum_r += (uint64_t)r;
            sum_b += (uint64_t)b;
            samples++;
            if (sx >= roi_x0 && sx <= roi_x1 && sy >= roi_y0 && sy <= roi_y1) {
                uint32_t gx_off = rggb ? 1U : 0U;
                int32_t gc = (int32_t)cam_raw10_px8(r0, sx + gx_off);
                int32_t gr = (int32_t)cam_raw10_px8(r0, sx + 2U + gx_off);
                int32_t gd = (int32_t)cam_raw10_px8(r2, sx + gx_off);
                int32_t dx = gc - gr; if (dx < 0) dx = -dx;
                int32_t dy = gc - gd; if (dy < 0) dy = -dy;
                focus_sum += (uint64_t)(dx * dx + dy * dy);
                focus_cnt++;
            }
        }
    }

    if (focus_cnt > 0U) {
        isp->last_focus_score = (uint32_t)(focus_sum / focus_cnt);
    }

    if (samples > 0U) {
        uint32_t mean_g = (uint32_t)(sum_g / samples);
        isp->last_luma = mean_g;
        if (sum_g > (uint64_t)samples * 8ULL) {
            uint32_t tgt_r = (uint32_t)((sum_g * 256ULL) / sum_r);
            uint32_t tgt_b = (uint32_t)((sum_g * 256ULL) / sum_b);
            if (tgt_r < 200U) tgt_r = 200U;
            if (tgt_r > 768U) tgt_r = 768U;
            if (tgt_b < 200U) tgt_b = 200U;
            if (tgt_b > 896U) tgt_b = 896U;
            /* Smooth AWB EMA (7/8 old + 1/8 new) */
            isp->awb_r = (isp->awb_r * 7U + tgt_r) >> 3;
            isp->awb_b = (isp->awb_b * 7U + tgt_b) >> 3;
        }
    }

    /* Pass 2: Debayer + AWB + CCM + Gamma + NV12 */
    const uint32_t gr = isp->awb_r;
    const uint32_t gb = isp->awb_b;
    const int32_t c00 = isp->ccm[0], c01 = isp->ccm[1], c02 = isp->ccm[2];
    const int32_t c10 = isp->ccm[3], c11 = isp->ccm[4], c12 = isp->ccm[5];
    const int32_t c20 = isp->ccm[6], c21 = isp->ccm[7], c22 = isp->ccm[8];

    uint8_t *y_plane  = nv12;
    uint8_t *uv_plane = nv12 + (size_t)dst_w * dst_h;

    for (uint32_t dy = 0U; dy < dst_h; dy++) {
        uint32_t sy = (y_off + ((dy * (crop_h - 2U)) / dst_h)) & ~1U;
        const uint8_t *r0 = raw + (size_t)sy * raw_stride;
        const uint8_t *r1 = r0 + raw_stride;
        uint8_t *y_row  = y_plane + (size_t)dy * dst_w;
        uint8_t *uv_row = ((dy & 1U) == 0U) ? (uv_plane + (size_t)(dy >> 1) * dst_w) : NULL;

        for (uint32_t dx = 0U; dx < dst_w; dx++) {
            uint32_t sx = ((dx * (raw_w - 2U)) / dst_w) & ~1U;
            int32_t r, g_lin, b;
            cam_raw10_quad(r0, r1, sx, rggb, blk, &r, &g_lin, &b);

            /* AWB */
            int32_t rw = (int32_t)(((uint32_t)r * gr) >> 8);
            int32_t gw = g_lin;
            int32_t bw = (int32_t)(((uint32_t)b * gb) >> 8);

            /* 3x3 Vendor CCM (Q8) */
            int32_t rc = (c00 * rw + c01 * gw + c02 * bw + 128) >> 8;
            int32_t gc = (c10 * rw + c11 * gw + c12 * bw + 128) >> 8;
            int32_t bc = (c20 * rw + c21 * gw + c22 * bw + 128) >> 8;

            /* Gamma 2.2 LUT */
            uint8_t r8 = g_CamGammaLut[cam_clamp_u8(rc)];
            uint8_t g8 = g_CamGammaLut[cam_clamp_u8(gc)];
            uint8_t b8 = g_CamGammaLut[cam_clamp_u8(bc)];

            /* BT.601 NV12 */
            int32_t yv = ((66 * r8 + 129 * g8 + 25 * b8 + 128) >> 8) + 16;
            y_row[dx] = cam_clamp_u8(yv);

            if (uv_row && ((dx & 1U) == 0U)) {
                int32_t uv = ((-38 * r8 - 74 * g8 + 112 * b8 + 128) >> 8) + 128;
                int32_t vv = ((112 * r8 - 94 * g8 - 18 * b8 + 128) >> 8) + 128;
                uv_row[dx]      = cam_clamp_u8(uv);
                uv_row[dx + 1U] = cam_clamp_u8(vv);
            }
        }
    }
}

#endif /* CAMSS_RAW10_ISP_H */
