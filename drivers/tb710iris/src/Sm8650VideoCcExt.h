/* SPDX-License-Identifier: GPL-2.0-only */
/* SM8650 (VPU 3.3) extensions shared between Sm8650VideoCc.c, IrisVpu33.c, and QcomIris.c. */
#ifndef SM8650_VIDEO_CC_EXT_H
#define SM8650_VIDEO_CC_EXT_H
#include <stdbool.h>
#include "Sm8550VideoCc.h"
#include "QcomIrisVpu.h"

#ifdef __cplusplus
extern "C" {
#endif

/* SM8650 sm8650_clk_reset_table = { "bus" (GCC_VIDEO_AXI0_CLK_ARES), "core" (VIDEO_CC_MVS0C_CLK_ARES) }. */
void sm8650_video_cc_reset_bus_core(const struct sm8550_video_cc_io *io);

/* SM8650 sm8650_controller_reset_table = { "xo" (VIDEO_CC_XO_CLK_ARES, 0x8124 bit 2, udelay 100). */
void sm8650_video_cc_xo_reset(const struct sm8550_video_cc_io *io, bool assert_reset);

/* Second half of Linux iris_vpu33_power_off_controller (iris_vpu3x.c:166-207):
 * bus+core resets, AON MVP NoC core clk halt / sw reset / spare handshake + XO reset. */
void qcom_iris_vpu33_power_off_ctrl_post(const struct qcom_iris_vpu_io *vpu,
                                         const struct sm8550_video_cc_io *cc);

#ifdef __cplusplus
}
#endif
#endif
