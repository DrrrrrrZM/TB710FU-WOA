/*
 * tb710mic_hw.h - Lenovo TB710FU (SM8650 + WCD9395) Microphone Hardware Engine.
 *
 * Adapted from SharkyWoA/QcomAudio (qcom_mic_hw.h) for SM8650 + WCD9395:
 *   1. SM8650 LPASS LPI TLMM (0x06E80000): LPI_FLAG_SLEW_RATE_SAME_REG (slew at bit 11 in
 *      LPI_GPIO_CFG_REG; no separate 0x07250000 slew region) for swr_tx_clk/data (GPIO 0,1,2,14)
 *   2. WCD9395 reset GPIO: TLMM GPIO 107 (0x6B, active-low, EGPIO_EN claimed for APPS)
 *   3. LPASS VA Macro (0x06D44000) fsgen + TX Macro (0x06AE0000) MCLK/SWR/DEC0 & DEC1
 *   4. SM8650 SoundWire TX Master v2.0.0 (0x06D30000): Master DIN Port 2 (si=1, lane=1)
 *   5. WCD9395 (mfr=0x0217, part=0x010E): Slave Port 1 (WCD939X_ADC_1_4_PORT, ch_mask=0x03),
 *      MICBIAS1 & MICBIAS3 = 1.80 V, AMIC1 -> ADC1 -> DEC0 (L) and AMIC3 -> ADC2 -> DEC1 (R)
 *
 * Freestanding C11 with injected IO callbacks so kernel driver and host unit tests share 100% logic.
 */
#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* SM8650 Physical Addresses (verified against sm8650.dtsi + android-tb710fu-stock.dts) */
#define TB710_MIC_PA_TLMM           0x0F100000ULL
#define TB710_MIC_PA_TX_MACRO       0x06AE0000ULL
#define TB710_MIC_SZ_TX_MACRO       0x1000U
#define TB710_MIC_PA_SWR_TX         0x06D30000ULL
#define TB710_MIC_SZ_SWR_TX         0x10000U
#define TB710_MIC_PA_VA_MACRO       0x06D44000ULL
#define TB710_MIC_SZ_VA_MACRO       0x1000U
#define TB710_MIC_PA_LPI_TLMM       0x06E80000ULL
#define TB710_MIC_SZ_LPI_TLMM       0x20000U

/* Stock DTS: reset-gpios = <&tlmm 0x6b GPIO_ACTIVE_LOW> */
#define TB710_WCD9395_RST_GPIO      107U
#define TB710_WCD9395_MFR_ID        0x0217U
#define TB710_WCD9395_PART_ID       0x010EU

/* Q6PRM wire protocol IDs (q6prm.h + q6prm-clocks.c) */
#define TB710_MIC_PRM_CLK_TX_MCLK   0x30CU
#define TB710_MIC_PRM_CLK_MACRO     0x66U   /* PARAM_ID_RSC_HW_CORE hw_core_id=1 (LPASS) */
#define TB710_MIC_PRM_CLK_DCODEC    0x67U   /* PARAM_ID_RSC_HW_CORE hw_core_id=2 (DCODEC) */
#define TB710_MIC_MCLK_FREQ_HZ      19200000U

/* SoundWire v2.0.0 Master Register Map (drivers/soundwire/qcom.c) */
#define SWRM_COMP_HW_VERSION                0x0000U
#define SWRM_COMP_CFG_ADDR                  0x0004U
#define SWRM_LINK_MANAGER_EE                0x0018U
#define SWRM_COMP_PARAMS                    0x0100U
#define SWRM_CMD_FIFO_CMD                   0x0308U
#define SWRM_CMD_FIFO_CFG_ADDR              0x0314U
#define SWRM_ENUMERATOR_CFG_ADDR            0x0500U
#define SWRM_ENUMERATOR_SLAVE_DEV_ID_1(m)   (0x0530U + 0x08U * (m))
#define SWRM_ENUMERATOR_SLAVE_DEV_ID_2(m)   (0x0534U + 0x08U * (m))
#define SWRM_MCP_FRAME_CTRL_BANK_ADDR(b)    (0x101CU + 0x40U * (b))
#define SWRM_MCP_CFG_ADDR                   0x1048U
#define SWRM_MCP_STATUS                     0x104CU
#define SWRM_MCP_SLV_STATUS                 0x1090U
#define SWRM_DPn_PORT_CTRL_BANK(n, b)       (0x1124U + 0x100U * ((n) - 1U) + 0x40U * (b))
#define SWRM_DPn_PORT_CTRL_2_BANK(n, b)     (0x1128U + 0x100U * ((n) - 1U) + 0x40U * (b))
#define SWRM_DPn_BLOCK_CTRL_1(n)            (0x112CU + 0x100U * ((n) - 1U))
#define SWRM_DPn_BLOCK_CTRL2_BANK(n, b)     (0x1130U + 0x100U * ((n) - 1U) + 0x40U * (b))
#define SWRM_DPn_PORT_HCTRL_BANK(n, b)      (0x1134U + 0x100U * ((n) - 1U) + 0x40U * (b))
#define SWRM_DPn_BLOCK_CTRL3_BANK(n, b)     (0x1138U + 0x100U * ((n) - 1U) + 0x40U * (b))
#define SWRM_DPn_SAMPLECTRL2_BANK(n, b)     (0x113CU + 0x100U * ((n) - 1U) + 0x40U * (b))
#define SWRM_V2_0_INTERRUPT_STATUS          0x5000U
#define SWRM_V2_0_INTERRUPT_CPU_EN          0x5004U
#define SWRM_V2_0_INTERRUPT_CLEAR           0x5008U
#define SWRM_V2_0_CMD_FIFO_WR_CMD           0x5020U
#define SWRM_V2_0_CMD_FIFO_RD_CMD           0x5024U
#define SWRM_V2_0_CMD_FIFO_RD_FIFO_ADDR     0x5040U
#define SWRM_V2_0_CMD_FIFO_STATUS           0x5050U
#define SWRM_V2_0_CLK_CTRL                  0x5060U
#define SWRM_V2_0_LINK_STATUS               0x5064U

#define SWRM_EE_CPU1                        1U
#define SWRM_BROADCAST_DEV_NUM              0x0FU
#define SWRM_BROADCAST_CMD_ID               0x0FU
#define SWRM_FRAME_50X16                    ((1U << 3) | 7U)

/* Standard MIPI SoundWire 1.2 Slave Registers */
#define SDW_SCP_CTRL                        0x0044U
#define SDW_SCP_FRAMECTRL_B0                0x0060U
#define SDW_SCP_FRAMECTRL_B1                0x0070U
#define SDW_DPN_PORTCTRL(n)                 (0x0002U + 0x0100U * (n))
#define SDW_DPN_BLOCKCTRL1(n)               (0x0003U + 0x0100U * (n))
#define SDW_DPN_CHANNELEN(n, b)             (((b) ? 0x0030U : 0x0020U) + 0x0100U * (n))
#define SDW_DPN_SAMPLECTRL1(n, b)           (((b) ? 0x0032U : 0x0022U) + 0x0100U * (n))
#define SDW_DPN_SAMPLECTRL2(n, b)           (((b) ? 0x0033U : 0x0023U) + 0x0100U * (n))
#define SDW_DPN_OFFSETCTRL1(n, b)           (((b) ? 0x0034U : 0x0024U) + 0x0100U * (n))
#define SDW_DPN_OFFSETCTRL2(n, b)           (((b) ? 0x0035U : 0x0025U) + 0x0100U * (n))
#define SDW_DPN_HCTRL(n, b)                 (((b) ? 0x0036U : 0x0026U) + 0x0100U * (n))
#define SDW_DPN_LANECTRL(n, b)              (((b) ? 0x0038U : 0x0028U) + 0x0100U * (n))

/* WCD9395 Register Map (sound/soc/codecs/wcd939x.h) */
#define WCD939X_ANA_BIAS                            0x3001U
#define WCD939X_ANA_TX_CH1                          0x300EU
#define WCD939X_ANA_TX_CH2                          0x300FU
#define WCD939X_ANA_MICB1                           0x3022U
#define WCD939X_ANA_MICB2                           0x3023U
#define WCD939X_ANA_MICB3                           0x3025U
#define WCD939X_ANA_MICB4                           0x3026U
#define WCD939X_MICB1_TEST_CTL_1                    0x306BU
#define WCD939X_MICB1_TEST_CTL_2                    0x306CU
#define WCD939X_MICB2_TEST_CTL_1                    0x306EU
#define WCD939X_MICB2_TEST_CTL_2                    0x306FU
#define WCD939X_MICB3_TEST_CTL_1                    0x3071U
#define WCD939X_MICB3_TEST_CTL_2                    0x3072U
#define WCD939X_MICB4_TEST_CTL_1                    0x3074U
#define WCD939X_MICB4_TEST_CTL_2                    0x3075U
#define WCD939X_TX_3_4_TEST_BLK_EN2                 0x308FU
#define WCD939X_TX_NEW_CH12_MUX                     0x3127U
#define WCD939X_HPH_NEW_INT_RDAC_HD2_CTL_L          0x3140U
#define WCD939X_HPH_NEW_INT_RDAC_HD2_CTL_R          0x3141U
#define WCD939X_TX_COM_NEW_INT_FE_ICTRL_STG2MAIN_ULP 0x31DFU
#define WCD939X_TX_COM_NEW_INT_FE_ICTRL_STG2CASC_ULP 0x31E1U
#define WCD939X_DIGITAL_CHIP_ID0                    0x3401U
#define WCD939X_DIGITAL_CHIP_ID1                    0x3402U
#define WCD939X_DIGITAL_CHIP_ID2                    0x3403U
#define WCD939X_DIGITAL_CHIP_ID3                    0x3404U
#define WCD939X_DIGITAL_SWR_TX_CLK_RATE             0x3405U
#define WCD939X_DIGITAL_CDC_ANA_CLK_CTL             0x3408U
#define WCD939X_DIGITAL_CDC_DIG_CLK_CTL             0x3409U
#define WCD939X_DIGITAL_CDC_TX_ANA_MODE_0_1         0x3410U
#define WCD939X_DIGITAL_CDC_TX_ANA_MODE_2_3         0x3411U
#define WCD939X_DIGITAL_CDC_ANA_TX_CLK_CTL          0x3417U
#define WCD939X_DIGITAL_CDC_REQ_CTL                 0x3457U
#define WCD939X_DIGITAL_CDC_DMIC_CTL                0x345BU
#define WCD939X_DIGITAL_EFUSE_REG_0                 0x34B0U

#define WCD939X_ADC_1_4_PORT                        1U
#define WCD939X_ADC_MODE_NORMAL                     0x03U   /* 9.6 MHz SWR TX clk */
#define WCD939X_ADC_MODE_LP                         0x05U   /* 4.8 MHz SWR TX clk */
#define WCD939X_TX_CH12_MUX_AMIC1_AMIC3             0x19U   /* CH1=AMIC1(1) | CH2=AMIC3(3<<3) */

/* LPASS VA Macro (0x06D44000) & TX Macro (0x06AE0000) Registers */
#define CDC_VA_CLK_RST_CTRL_MCLK_CONTROL            0x0000U
#define CDC_VA_CLK_RST_CTRL_FS_CNT_CONTROL          0x0004U
#define CDC_VA_CLK_RST_CTRL_SWR_CONTROL             0x0008U
#define CDC_VA_TOP_CSR_TOP_CFG0                     0x0080U
#define CDC_VA_TOP_CSR_SWR_MIC_CTL0                 0x00D0U
#define CDC_VA_TOP_CSR_SWR_MIC_CTL1                 0x00D4U
#define CDC_VA_TOP_CSR_SWR_MIC_CTL2                 0x00D8U

#define CDC_TX_CLK_RST_CTRL_MCLK_CONTROL            0x0000U
#define CDC_TX_CLK_RST_CTRL_FS_CNT_CONTROL          0x0004U
#define CDC_TX_CLK_RST_CTRL_SWR_CONTROL             0x0008U
#define CDC_TX_TOP_CSR_FREQ_MCLK                    0x0090U
#define CDC_TX_TOP_CSR_SWR_AMIC0_CTL                0x00D0U
#define CDC_TX_TOP_CSR_SWR_AMIC1_CTL                0x00D4U
#define CDC_TX_INP_MUX_ADC_MUXn_CFG0(n)             (0x0100U + 0x08U * (n))
#define CDC_TX_INP_MUX_ADC_MUXn_CFG1(n)             (0x0104U + 0x08U * (n))
#define CDC_TXn_TX_PATH_CTL(n)                      (0x0400U + 0x80U * (n))
#define CDC_TXn_TX_PATH_CFG0(n)                     (0x0404U + 0x80U * (n))
#define CDC_TXn_TX_VOL_CTL(n)                       (0x040CU + 0x80U * (n))
#define CDC_TX0_TX_PATH_SEC7                        0x042CU

/* SM8650 LPASS LPI TLMM (pinctrl-sm8650-lpass-lpi.c: LPI_FLAG_SLEW_RATE_SAME_REG) */
#define LPI_TLMM_REG_OFFSET                         0x1000U
#define LPI_GPIO_CFG_REG                            0x0000U
#define LPI_GPIO_SLEW_SHIFT                         11U
#define LPI_GPIO_SLEW_MASK                          (0x3U << LPI_GPIO_SLEW_SHIFT)

/* AudioReach Capture Module & Parameter IDs (audioreach.h) */
#define AR_MODULE_ID_PCM_ENC                        0x07001004U
#define AR_MODULE_ID_SH_MEM_PUSH_MODE               0x07001007U
#define AR_MODULE_ID_CODEC_DMA_SOURCE               0x07001024U
#define AR_PARAM_ID_CODEC_DMA_INTF_CFG              0x08001063U
#define AR_PARAM_ID_HW_EP_POWER_MODE_CFG            0x08001176U
#define AR_LPAIF_INTF_TYPE_RXTX                     1U
#define AR_CODEC_DMA_TX_3_INDEX                     4U  /* TX0=1..TX3=4 */

enum {
    TB710_MIC_REG_TLMM     = 0,
    TB710_MIC_REG_LPI_TLMM = 1,
    TB710_MIC_REG_VA_MACRO = 2,
    TB710_MIC_REG_TX_MACRO = 3,
    TB710_MIC_REG_SWR_TX   = 4,
};

typedef struct _TB710_MIC_IO {
    void     *ctx;
    uint32_t (*rd32)(void *ctx, int region, uint32_t off);
    void     (*wr32)(void *ctx, int region, uint32_t off, uint32_t val);
    void     (*delay_us)(void *ctx, uint32_t us);
    void     (*delay_ms)(void *ctx, uint32_t ms);
    int      (*prm_clk)(void *ctx, uint32_t clk_id, uint32_t freq_hz, int enable);
    void     (*log_fn)(void *ctx, const char *msg);
} TB710_MIC_IO;

typedef struct _TB710_MIC_CTX {
    TB710_MIC_IO io;
    uint8_t  initialized;
    uint8_t  streaming;
    uint8_t  clocks_on;
    uint8_t  wcd_dev_num;     /* SoundWire enumerated device number (1..11) */
    uint8_t  wcd_efuse_id;    /* WCD939X_DIGITAL_EFUSE_REG_0 (bits [4:1]==5 -> WCD9395) */
    uint32_t wcd_chip_id;     /* CHIP_ID0..3 little-endian */
    uint32_t swrm_version;    /* Expected 0x02000000 */
    uint32_t last_slv_status;
    uint32_t last_link_status;
    uint8_t  cur_bank;
    uint8_t  wcmd_id;
    uint8_t  rcmd_id;
    int8_t   gain_db[2];      /* TX Macro DEC0/DEC1 digital gain (-84..+40 dB) */
    uint8_t  muted[2];

    /* Tunable capture parameters (defaults verified from TB710FU Linux + stock DTS) */
    uint32_t micbias_mv;      /* Default 1800 mV (stock DTS 0x1b7740 uV) */
    uint8_t  adc_gain;        /* WCD9395 ANA_TX_CH1/2 PGA gain 0..20 (default 12) */
    uint8_t  adc_mode;        /* 0 = ADC_LP (4.8MHz), 1 = ADC_NORMAL (9.6MHz) */
    uint8_t  hpf_mode;        /* TX Macro HPF: 0=4Hz, 1=75Hz, 2=150Hz (default 2) */
    uint8_t  swr_lane;        /* SWR2 DIN Port 2 lane_control (SM8650 default 1) */
} TB710_MIC_CTX;

/* Pack a SoundWire v2.0 FIFO command word (SWRM_REG_VAL_PACK) */
static inline uint32_t tb710_swrm_pack_cmd(uint8_t data, uint8_t dev, uint8_t id, uint16_t reg) {
    return ((uint32_t)reg & 0xFFFFU) |
           (((uint32_t)id & 0x0FU) << 16) |
           (((uint32_t)dev & 0x0FU) << 20) |
           (((uint32_t)data & 0xFFU) << 24);
}

/* Convert millivolts (1000..2850) to WCD9395 MICB_VOUT field (wcd-common.c) */
static inline uint8_t tb710_wcd_micb_vout(uint32_t mv) {
    if (mv < 1000U) mv = 1000U;
    if (mv > 2850U) mv = 2850U;
    return (uint8_t)((mv - 1000U) / 50U);
}

/* Convert dB (-84..+40) to LPASS TX Macro CDC_TXn_TX_VOL_CTL byte (signed int8, 1 dB/step) */
static inline uint8_t tb710_tx_macro_vol_reg(int8_t db) {
    if (db < -84) db = -84;
    if (db > 40)  db = 40;
    return (uint8_t)db;
}

void tb710_mic_init_ctx(TB710_MIC_CTX *m, const TB710_MIC_IO *io);
int  tb710_mic_swr_write(TB710_MIC_CTX *m, uint8_t dev, uint16_t reg, uint8_t val);
int  tb710_mic_swr_read(TB710_MIC_CTX *m, uint8_t dev, uint16_t reg, uint8_t *out_val);
int  tb710_mic_swr_update(TB710_MIC_CTX *m, uint8_t dev, uint16_t reg, uint8_t mask, uint8_t val);
int  tb710_mic_hw_bringup(TB710_MIC_CTX *m);
int  tb710_mic_hw_start(TB710_MIC_CTX *m);
void tb710_mic_hw_stop(TB710_MIC_CTX *m);
void tb710_mic_hw_shutdown(TB710_MIC_CTX *m);
void tb710_mic_set_gain(TB710_MIC_CTX *m, int ch, int8_t db);
void tb710_mic_set_mute(TB710_MIC_CTX *m, int ch, uint8_t muted);

#ifdef __cplusplus
}
#endif
