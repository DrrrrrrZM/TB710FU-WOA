/*
 * tb710mic_hw.c - Lenovo TB710FU (SM8650 + WCD9395) Microphone Hardware Engine.
 *
 * Adapted from SharkyWoA/QcomAudio (qcom_mic_hw.c) to match Linux 7.2.6 TB710FU:
 *   - drivers/pinctrl/qcom/pinctrl-sm8650-lpass-lpi.c (LPI_FLAG_SLEW_RATE_SAME_REG)
 *   - sound/soc/codecs/lpass-va-macro.c + lpass-tx-macro.c (DEC0/DEC1 -> TX_AIF1_CAP)
 *   - drivers/soundwire/qcom.c (SoundWire v2.0.0 TX Master @ 0x06D30000, DIN Port 2 lane 1)
 *   - sound/soc/codecs/wcd939x.c + wcd939x-sdw.c (AMIC1->ADC1->DEC0, AMIC3->ADC2->DEC1)
 */
#include "tb710mic_hw.h"

static inline uint32_t mic_rd32(TB710_MIC_CTX *m, int reg_id, uint32_t off) {
    return (m && m->io.rd32) ? m->io.rd32(m->io.ctx, reg_id, off) : 0U;
}

static inline void mic_wr32(TB710_MIC_CTX *m, int reg_id, uint32_t off, uint32_t val) {
    if (m && m->io.wr32) m->io.wr32(m->io.ctx, reg_id, off, val);
}

static inline void mic_upd32(TB710_MIC_CTX *m, int reg_id, uint32_t off, uint32_t mask, uint32_t val) {
    uint32_t cur = mic_rd32(m, reg_id, off);
    mic_wr32(m, reg_id, off, (cur & ~mask) | (val & mask));
}

static inline void mic_delay_us(TB710_MIC_CTX *m, uint32_t us) {
    if (m && m->io.delay_us) m->io.delay_us(m->io.ctx, us);
}

static inline void mic_delay_ms(TB710_MIC_CTX *m, uint32_t ms) {
    if (m && m->io.delay_ms) m->io.delay_ms(m->io.ctx, ms);
}

static inline void mic_log(TB710_MIC_CTX *m, const char *msg) {
    if (m && m->io.log_fn && msg) m->io.log_fn(m->io.ctx, msg);
}

void tb710_mic_init_ctx(TB710_MIC_CTX *m, const TB710_MIC_IO *io) {
    if (!m) return;
    uint8_t *p = (uint8_t *)m;
    for (size_t i = 0; i < sizeof(*m); i++) p[i] = 0;
    if (io) m->io = *io;
    /* Defaults verified against TB710FU Linux tb-mic-route.sh + stock DTS */
    m->gain_db[0]  = 12;    /* +12 dB (ALSA TX_DEC0 = 96) */
    m->gain_db[1]  = 12;    /* +12 dB (ALSA TX_DEC1 = 96) */
    m->muted[0]    = 0U;
    m->muted[1]    = 0U;
    m->micbias_mv  = 1800U; /* stock DTS 0x1b7740 uV */
    m->adc_gain    = 12U;   /* WCD9395 ADC1/2 PGA = 12 (0..20) */
    m->adc_mode    = 0U;    /* 0 = ADC_LP (4.8 MHz), 1 = ADC_NORMAL (9.6 MHz) */
    m->hpf_mode    = 2U;    /* 150 Hz HPF */
    m->swr_lane    = 1U;    /* sm8650.dtsi swr2 pconfig[2] lane_control = 1 */
}

/* ---- SoundWire v2.0.0 SCP FIFO Command Transport (drivers/soundwire/qcom.c) ---- */

static int swrm_wait_wr_fifo_avail(TB710_MIC_CTX *m) {
    for (uint32_t t = 0; t < 500U; t++) {
        uint32_t st = mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_CMD_FIFO_STATUS);
        uint32_t wr_cnt = (st >> 8) & 0x1FU;
        if (wr_cnt < 12U) return 0;
        mic_delay_us(m, 50U);
    }
    return -1;
}

static int swrm_wait_wr_fifo_done(TB710_MIC_CTX *m) {
    for (uint32_t t = 0; t < 500U; t++) {
        uint32_t st = mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_CMD_FIFO_STATUS);
        uint32_t wr_cnt = (st >> 8) & 0x1FU;
        if (wr_cnt == 0U) return 0;
        mic_delay_us(m, 50U);
    }
    return -1;
}

static int swrm_wait_rd_fifo_avail(TB710_MIC_CTX *m) {
    for (uint32_t t = 0; t < 500U; t++) {
        uint32_t st = mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_CMD_FIFO_STATUS);
        uint32_t rd_cnt = (st >> 16) & 0x1FU;
        if (rd_cnt > 0U) return 0;
        mic_delay_us(m, 50U);
    }
    return -1;
}

static uint8_t swrm_next_cmd_id(uint8_t *counter) {
    uint8_t id = *counter;
    *counter = (uint8_t)((id >= 14U) ? 0U : (id + 1U));
    return id;
}

int tb710_mic_swr_write(TB710_MIC_CTX *m, uint8_t dev, uint16_t reg, uint8_t val) {
    if (!m) return -1;
    uint8_t cid = (dev == SWRM_BROADCAST_DEV_NUM) ? SWRM_BROADCAST_CMD_ID : swrm_next_cmd_id(&m->wcmd_id);
    if (swrm_wait_wr_fifo_avail(m) != 0) return -2;

    uint32_t packed = tb710_swrm_pack_cmd(val, dev, cid, reg);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_CMD_FIFO_WR_CMD, packed);

    if (dev == SWRM_BROADCAST_DEV_NUM) {
        (void)swrm_wait_wr_fifo_done(m);
        /* Wait for SPECIAL_CMD_ID_FINISHED (BIT 10) */
        for (uint32_t t = 0; t < 100U; t++) {
            uint32_t ist = mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_INTERRUPT_STATUS);
            if (ist & (1U << 10)) {
                mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_INTERRUPT_CLEAR, (1U << 10));
                break;
            }
            mic_delay_us(m, 100U);
        }
    } else {
        mic_delay_us(m, 50U);
    }
    return 0;
}

int tb710_mic_swr_read(TB710_MIC_CTX *m, uint8_t dev, uint16_t reg, uint8_t *out_val) {
    if (!m || !out_val) return -1;
    uint8_t cid = swrm_next_cmd_id(&m->rcmd_id);
    uint32_t packed = tb710_swrm_pack_cmd(1U /* len=1 */, dev, cid, reg);

    if (swrm_wait_wr_fifo_avail(m) != 0) return -2;
    mic_delay_us(m, 100U);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_CMD_FIFO_RD_CMD, packed);
    mic_delay_us(m, 250U);

    if (swrm_wait_rd_fifo_avail(m) != 0) return -3;

    for (uint32_t attempt = 0; attempt < 3U; attempt++) {
        uint32_t rdata = mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_CMD_FIFO_RD_FIFO_ADDR);
        uint8_t got_cid = (uint8_t)((rdata >> 8) & 0x0FU);
        if (got_cid == cid) {
            *out_val = (uint8_t)(rdata & 0xFFU);
            return 0;
        }
        if (attempt < 2U) {
            mic_delay_us(m, 500U);
            mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_CMD_FIFO_CMD, 1U /* FLUSH */);
            mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_CMD_FIFO_RD_CMD, packed);
            (void)swrm_wait_rd_fifo_avail(m);
        }
    }
    return -4;
}

int tb710_mic_swr_update(TB710_MIC_CTX *m, uint8_t dev, uint16_t reg, uint8_t mask, uint8_t val) {
    uint8_t cur = 0;
    int rc = tb710_mic_swr_read(m, dev, reg, &cur);
    if (rc != 0) return rc;
    uint8_t nv = (uint8_t)((cur & ~mask) | (val & mask));
    return tb710_mic_swr_write(m, dev, reg, nv);
}

/* ---- Step 1: SM8650 LPASS LPI Pinmux (tx_swr_active, LPI_FLAG_SLEW_RATE_SAME_REG) ---- */
static void mic_configure_lpi_pins(TB710_MIC_CTX *m) {
    /*
     * pinctrl-sm8650-lpass-lpi.c + sm8650.dtsi:
     *   gpio0  : swr_tx_clk  (func=1, drive=2mA->0, bias-disable=0, slew=1 @ bit 11)
     *   gpio1  : swr_tx_data (func=1, drive=2mA->0, bias-bus-hold=2, slew=1 @ bit 11)
     *   gpio2  : swr_tx_data (func=1, drive=2mA->0, bias-bus-hold=2, slew=1 @ bit 11)
     *   gpio14 : swr_tx_data (func=1, drive=2mA->0, bias-bus-hold=2, slew=1 @ bit 11)
     */
    static const struct { uint32_t pin; uint32_t pull; } kPins[4] = {
        {  0U, 0U /* BIAS_DISABLE */ },
        {  1U, 2U /* KEEPER */       },
        {  2U, 2U /* KEEPER */       },
        { 14U, 2U /* KEEPER */       },
    };
    for (uint32_t i = 0; i < 4U; i++) {
        uint32_t off = kPins[i].pin * LPI_TLMM_REG_OFFSET + LPI_GPIO_CFG_REG;
        uint32_t cfg = (1U << 2) | (0U << 6) | (kPins[i].pull & 3U) | (1U << LPI_GPIO_SLEW_SHIFT);
        mic_upd32(m, TB710_MIC_REG_LPI_TLMM, off, 0x1FFU | LPI_GPIO_SLEW_MASK, cfg);
    }
}

/* ---- Step 2: WCD9395 Hardware Reset (TLMM GPIO 107 / 0x6B, GPIO_ACTIVE_LOW) ---- */
static void mic_reset_wcd9395(TB710_MIC_CTX *m) {
    uint32_t cfgOff = TB710_WCD9395_RST_GPIO * 0x1000U;
    uint32_t ioOff  = cfgOff + 0x04U;
    uint32_t cfg = mic_rd32(m, TB710_MIC_REG_TLMM, cfgOff);
    cfg &= ~0x3FFU; /* func=0 (GPIO), drive=2mA, no pull */
    if (cfg & (1U << 11)) cfg |= (1U << 12); /* EGPIO_PRESENT -> claim for APPS */
    cfg |= (1U << 9); /* OE=1 */
    mic_wr32(m, TB710_MIC_REG_TLMM, cfgOff, cfg);
    /* Assert active-low reset (>= 20 us), then release and wait 10 ms for WCD9395 boot */
    mic_wr32(m, TB710_MIC_REG_TLMM, ioOff, 0U);
    mic_delay_us(m, 50U);
    mic_wr32(m, TB710_MIC_REG_TLMM, ioOff, (1U << 1));
    mic_delay_ms(m, 10U);
}

/* ---- Step 3: PRM Clocks + VA Macro fsgen + TX Macro MCLK & SWR Clock ---- */
static int mic_enable_clocks(TB710_MIC_CTX *m) {
    if (m->clocks_on) return 0;
    if (m->io.prm_clk) {
        if (m->io.prm_clk(m->io.ctx, TB710_MIC_PRM_CLK_MACRO, 0U, 1) != 0) {
            mic_log(m, "PRM HW_CORE LPASS (macro) vote FAILED");
            return -5;
        }
        if (m->io.prm_clk(m->io.ctx, TB710_MIC_PRM_CLK_DCODEC, 0U, 1) != 0) {
            mic_log(m, "PRM HW_CORE DCODEC vote FAILED");
            (void)m->io.prm_clk(m->io.ctx, TB710_MIC_PRM_CLK_MACRO, 0U, 0);
            return -6;
        }
        if (m->io.prm_clk(m->io.ctx, TB710_MIC_PRM_CLK_TX_MCLK, TB710_MIC_MCLK_FREQ_HZ, 1) != 0) {
            mic_log(m, "PRM TX_CORE_MCLK (0x30C 19.2MHz) FAILED");
            (void)m->io.prm_clk(m->io.ctx, TB710_MIC_PRM_CLK_DCODEC, 0U, 0);
            (void)m->io.prm_clk(m->io.ctx, TB710_MIC_PRM_CLK_MACRO, 0U, 0);
            return -7;
        }
    }
    mic_log(m, "PRM LPASS+DCODEC+TX_CORE_MCLK ON -> configuring SM8650 LPI pins");

    mic_configure_lpi_pins(m);

    /* VA Macro (0x06D44000) fsgen + SWR master clock/reset (lpass-va-macro.c) */
    mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_CLK_RST_CTRL_MCLK_CONTROL, 1U, 1U);
    mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_CLK_RST_CTRL_FS_CNT_CONTROL, 3U, 3U);
    mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_CLK_RST_CTRL_FS_CNT_CONTROL, 3U, 1U);
    mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_TOP_CSR_TOP_CFG0, (1U << 1), (1U << 1));
    mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_TOP_CSR_SWR_MIC_CTL0, 0xEEU, 0xCCU);
    mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_TOP_CSR_SWR_MIC_CTL1, 0xEEU, 0xCCU);
    mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_TOP_CSR_SWR_MIC_CTL2, 0xEEU, 0xCCU);
    mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_CLK_RST_CTRL_SWR_CONTROL, (1U << 1), (1U << 1));
    mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_CLK_RST_CTRL_SWR_CONTROL, 1U, 1U);
    mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_CLK_RST_CTRL_SWR_CONTROL, (1U << 1), 0U);

    /* TX Macro (0x06AE0000): 9.6 MHz MCLK + FS_CNT + SWR Reset/Clock + AMIC0/1 clk */
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_TOP_CSR_FREQ_MCLK, 1U, 1U);
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_CLK_RST_CTRL_MCLK_CONTROL, 1U, 1U);
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_CLK_RST_CTRL_FS_CNT_CONTROL, 1U, 1U);
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_CLK_RST_CTRL_SWR_CONTROL, (1U << 1), (1U << 1));
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_CLK_RST_CTRL_SWR_CONTROL, 1U, 1U);
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_CLK_RST_CTRL_SWR_CONTROL, (1U << 1), 0U);
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX0_TX_PATH_SEC7, 0x3FU, 0x0AU);
    mic_wr32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_TOP_CSR_SWR_AMIC0_CTL, 0U);
    mic_wr32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_TOP_CSR_SWR_AMIC1_CTL, 0U);
    mic_delay_ms(m, 1U);

    m->clocks_on = 1U;
    return 0;
}

/* ---- Step 4: SoundWire TX Master v2.0.0 Init & WCD9395 Auto-Enumeration ---- */
static int mic_swrm_init_and_enum(TB710_MIC_CTX *m) {
    m->swrm_version = mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_COMP_HW_VERSION);
    if (m->swrm_version == 0U || m->swrm_version == 0xFFFFFFFFU) {
        return -10;
    }

    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_MCP_FRAME_CTRL_BANK_ADDR(0U), SWRM_FRAME_50X16);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_ENUMERATOR_CFG_ADDR, 1U);
    mic_upd32(m, TB710_MIC_REG_SWR_TX, SWRM_MCP_CFG_ADDR, (0x1FU << 17), (0x1FU << 17));
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_LINK_MANAGER_EE, SWRM_EE_CPU1);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_CLK_CTRL, 1U);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_CMD_FIFO_CFG_ADDR, 0x80000007U);

    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_COMP_CFG_ADDR, 1U);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_COMP_CFG_ADDR, 2U);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_INTERRUPT_CLEAR, 0xFFFFFFFFU);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_INTERRUPT_CPU_EN, 0x0001FFFFU);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_COMP_CFG_ADDR, 3U);

    int link_up = 0;
    for (uint32_t t = 0; t < 100U; t++) {
        m->last_link_status = mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_V2_0_LINK_STATUS);
        if (m->last_link_status & 1U) {
            link_up = 1;
            break;
        }
        mic_delay_ms(m, 1U);
    }
    if (!link_up) return -11;

    /* Reset WCD9395 (GPIO 107) so it attaches cleanly onto the active SoundWire TX bus */
    mic_reset_wcd9395(m);

    /* Poll SWRM_MCP_SLV_STATUS for WCD9395 TX slave (mfr=0x0217, part=0x010E) */
    m->wcd_dev_num = 0U;
    for (uint32_t wait = 0; wait < 100U; wait++) {
        uint32_t slv_st = mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_MCP_SLV_STATUS);
        m->last_slv_status = slv_st;
        for (uint8_t d = 1U; d <= 11U; d++) {
            uint32_t st = (slv_st >> (d * 2U)) & 3U;
            if (st != 1U) continue; /* SDW_SLAVE_ATTACHED */
            uint32_t id1 = mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_ENUMERATOR_SLAVE_DEV_ID_1(d));
            uint32_t id2 = mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_ENUMERATOR_SLAVE_DEV_ID_2(d));
            if (id1 == 0U && id2 == 0U) continue;
            uint16_t mfr  = (uint16_t)((((id1 >> 8) & 0xFFU) << 8) | ((id1 >> 16) & 0xFFU));
            uint16_t part = (uint16_t)((((id1 >> 24) & 0xFFU) << 8) | (id2 & 0xFFU));
            if (mfr == TB710_WCD9395_MFR_ID && part == TB710_WCD9395_PART_ID) {
                m->wcd_dev_num = d;
                break;
            }
            if (m->wcd_dev_num == 0U) m->wcd_dev_num = d;
        }
        if (m->wcd_dev_num != 0U) break;
        mic_delay_ms(m, 5U);
    }
    if (m->wcd_dev_num == 0U) return -12;

    m->cur_bank = (uint8_t)(mic_rd32(m, TB710_MIC_REG_SWR_TX, SWRM_MCP_STATUS) & 1U);
    uint8_t efuse = 0xFFU;
    if (tb710_mic_swr_read(m, m->wcd_dev_num, WCD939X_DIGITAL_EFUSE_REG_0, &efuse) != 0) {
        return -13;
    }
    m->wcd_efuse_id = efuse;

    uint8_t cid[4] = { 0, 0, 0, 0 };
    for (uint32_t i = 0; i < 4U; i++) {
        (void)tb710_mic_swr_read(m, m->wcd_dev_num, (uint16_t)(WCD939X_DIGITAL_CHIP_ID0 + i), &cid[i]);
    }
    m->wcd_chip_id = (uint32_t)cid[0] | ((uint32_t)cid[1] << 8) |
                     ((uint32_t)cid[2] << 16) | ((uint32_t)cid[3] << 24);
    return 0;
}

/* ---- Step 5: WCD9395 io_init + MICBIAS1..4 voltage (wcd939x.c:365-419) ---- */
static int mic_wcd9395_io_init(TB710_MIC_CTX *m) {
    uint8_t dev = m->wcd_dev_num;
    int rc = 0;

    rc |= tb710_mic_swr_update(m, dev, WCD939X_ANA_BIAS, 0x80U, 0x80U);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_ANA_BIAS, 0x40U, 0x40U);
    mic_delay_ms(m, 10U);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_ANA_BIAS, 0x40U, 0x00U);

    rc |= tb710_mic_swr_update(m, dev, WCD939X_HPH_NEW_INT_RDAC_HD2_CTL_L, 0x3FU, 0x15U);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_HPH_NEW_INT_RDAC_HD2_CTL_R, 0x3FU, 0x15U);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_DIGITAL_CDC_DMIC_CTL, 0x02U, 0x02U);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_TX_COM_NEW_INT_FE_ICTRL_STG2CASC_ULP, 0xFFU, 0x14U);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_TX_COM_NEW_INT_FE_ICTRL_STG2MAIN_ULP, 0x1FU, 0x08U);

    /* WCD9395-specific noise filter resistor & TXFE2 MBHC clock reset */
    rc |= tb710_mic_swr_update(m, dev, WCD939X_MICB1_TEST_CTL_1, 0xE0U, 0xE0U);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_MICB2_TEST_CTL_1, 0xE0U, 0xE0U);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_MICB3_TEST_CTL_1, 0xE0U, 0xE0U);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_MICB4_TEST_CTL_1, 0xE0U, 0xE0U);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_TX_3_4_TEST_BLK_EN2, 0x01U, 0x00U);

    uint8_t vout = tb710_wcd_micb_vout(m->micbias_mv) & 0x3FU;
    rc |= tb710_mic_swr_update(m, dev, WCD939X_ANA_MICB1, 0x3FU, vout);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_ANA_MICB2, 0x3FU, vout);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_ANA_MICB3, 0x3FU, vout);
    rc |= tb710_mic_swr_update(m, dev, WCD939X_ANA_MICB4, 0x3FU, vout);
    return rc;
}

/* ---- SoundWire Bank Switch Helper (WCD9395 Slave Port 1 <-> Master DIN Port 2) ---- */
static int mic_swr_configure_ports_and_switch(TB710_MIC_CTX *m, uint8_t enable) {
    uint8_t dev = m->wcd_dev_num;
    uint8_t next_bank = (uint8_t)(m->cur_bank ^ 1U);

    /*
     * Verified against sm8650.dtsi (swr2) + android-tb710fu-stock.dts (qcom,tx-port-mapping):
     *   Slave Port 1 (WCD939X_ADC_1_4_PORT) -> Master DIN Port 2 (pconfig[2]: si=1, off1=0, off2=0, lane=1)
     *   ADC1 = BIT(0), ADC2 = BIT(1) -> ch_mask = 0x03 on both Master Port 2 and Slave Port 1.
     */
    const uint32_t m_port = 2U;
    const uint8_t  s_port = WCD939X_ADC_1_4_PORT;
    const uint8_t  si     = 1U;
    const uint8_t  off1   = 0U;
    const uint8_t  off2   = 0U;
    const uint8_t  lane   = m->swr_lane;
    const uint8_t  cm     = enable ? 0x03U : 0x00U;

    /* 1. Next bank frame shape on master */
    mic_upd32(m, TB710_MIC_REG_SWR_TX, SWRM_MCP_FRAME_CTRL_BANK_ADDR(next_bank), 0xFFU, SWRM_FRAME_50X16);

    /* 2. Master DIN Port 2 on next_bank */
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_DPn_BLOCK_CTRL_1(m_port), 0U);
    uint32_t pctrl = ((uint32_t)off1 << 8) | ((uint32_t)off2 << 16) | (uint32_t)si | ((uint32_t)cm << 24);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_DPn_PORT_CTRL_BANK(m_port, next_bank), pctrl);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_DPn_PORT_CTRL_2_BANK(m_port, next_bank), lane);
    mic_wr32(m, TB710_MIC_REG_SWR_TX, SWRM_DPn_PORT_HCTRL_BANK(m_port, next_bank), 0xF0U);

    /* 3. WCD9395 Slave TX Port 1 (ADC1 + ADC2) on next_bank */
    (void)tb710_mic_swr_write(m, dev, SDW_DPN_PORTCTRL(s_port), 0x00U);
    (void)tb710_mic_swr_write(m, dev, SDW_DPN_BLOCKCTRL1(s_port), 0x00U);
    (void)tb710_mic_swr_write(m, dev, SDW_DPN_SAMPLECTRL1(s_port, next_bank), si);
    (void)tb710_mic_swr_write(m, dev, SDW_DPN_SAMPLECTRL2(s_port, next_bank), 0x00U);
    (void)tb710_mic_swr_write(m, dev, SDW_DPN_OFFSETCTRL1(s_port, next_bank), off1);
    (void)tb710_mic_swr_write(m, dev, SDW_DPN_OFFSETCTRL2(s_port, next_bank), off2);
    (void)tb710_mic_swr_write(m, dev, SDW_DPN_HCTRL(s_port, next_bank), 0x0FU);
    (void)tb710_mic_swr_write(m, dev, SDW_DPN_LANECTRL(s_port, next_bank), lane);
    (void)tb710_mic_swr_write(m, dev, SDW_DPN_CHANNELEN(s_port, next_bank), cm);

    /* 4. Broadcast bank switch */
    uint16_t fctrl_reg = next_bank ? SDW_SCP_FRAMECTRL_B1 : SDW_SCP_FRAMECTRL_B0;
    int rc = tb710_mic_swr_write(m, SWRM_BROADCAST_DEV_NUM, fctrl_reg, (uint8_t)SWRM_FRAME_50X16);
    if (rc != 0) return rc;

    m->cur_bank = next_bank;
    return 0;
}

int tb710_mic_hw_bringup(TB710_MIC_CTX *m) {
    if (!m) return -1;
    if (m->initialized) return 0;

    int rc = mic_enable_clocks(m);
    if (rc != 0) return rc;

    rc = mic_swrm_init_and_enum(m);
    if (rc != 0) return rc;

    rc = mic_wcd9395_io_init(m);
    if (rc != 0) return rc;

    m->initialized = 1U;
    return 0;
}

int tb710_mic_hw_start(TB710_MIC_CTX *m) {
    if (!m) return -1;
    if (!m->initialized) {
        int rc = tb710_mic_hw_bringup(m);
        if (rc != 0) return rc;
    }

    uint8_t dev = m->wcd_dev_num;
    uint8_t adc_gain = (m->adc_gain > 20U) ? 20U : m->adc_gain;
    uint8_t adc_mode_val = m->adc_mode ? WCD939X_ADC_MODE_NORMAL : WCD939X_ADC_MODE_LP;
    uint8_t adc_mode_pair = (uint8_t)((adc_mode_val << 4) | adc_mode_val);
    uint8_t swr_clk_rate = m->adc_mode ? 0x00U : 0x11U; /* 0x00=9.6MHz (NORMAL), 0x11=4.8MHz (LP) */
    uint8_t hpf = (m->hpf_mode <= 2U) ? m->hpf_mode : 2U;

    /* 1. Enable WCD9395 TX analog/SC clocks + MICBIAS1 (AMIC1) & MICBIAS3 (AMIC3) */
    (void)tb710_mic_swr_update(m, dev, WCD939X_DIGITAL_CDC_ANA_CLK_CTL, 0x18U, 0x18U);
    (void)tb710_mic_swr_update(m, dev, WCD939X_DIGITAL_CDC_ANA_TX_CLK_CTL, 0x01U, 0x01U);
    (void)tb710_mic_swr_update(m, dev, WCD939X_MICB1_TEST_CTL_2, 0x07U, 0x01U);
    (void)tb710_mic_swr_update(m, dev, WCD939X_MICB2_TEST_CTL_2, 0x07U, 0x01U);
    (void)tb710_mic_swr_update(m, dev, WCD939X_MICB3_TEST_CTL_2, 0x07U, 0x01U);
    (void)tb710_mic_swr_update(m, dev, WCD939X_MICB4_TEST_CTL_2, 0x07U, 0x01U);
    (void)tb710_mic_swr_update(m, dev, WCD939X_ANA_MICB1, 0xC0U, 0x40U);
    (void)tb710_mic_swr_update(m, dev, WCD939X_ANA_MICB3, 0xC0U, 0x40U);
    mic_delay_ms(m, 5U);

    /* 2. WCD9395 ADC1 (AMIC1) & ADC2 (AMIC3) routing, gain, HPF init, mode & clocks */
    (void)tb710_mic_swr_update(m, dev, WCD939X_TX_NEW_CH12_MUX, 0x3FU, WCD939X_TX_CH12_MUX_AMIC1_AMIC3);
    (void)tb710_mic_swr_update(m, dev, WCD939X_DIGITAL_CDC_REQ_CTL, 0x03U, 0x02U);
    (void)tb710_mic_swr_update(m, dev, WCD939X_ANA_TX_CH1, 0x1FU, adc_gain);
    (void)tb710_mic_swr_update(m, dev, WCD939X_ANA_TX_CH2, 0x1FU, adc_gain);
    /* Both HPF1_INIT (bit 6) and HPF2_INIT (bit 5) live in WCD939X_ANA_TX_CH2 (wcd939x.c:1376-1428) */
    (void)tb710_mic_swr_update(m, dev, WCD939X_ANA_TX_CH2, 0x60U, 0x60U);
    (void)tb710_mic_swr_write(m, dev, WCD939X_DIGITAL_CDC_TX_ANA_MODE_0_1, adc_mode_pair);
    (void)tb710_mic_swr_write(m, dev, WCD939X_DIGITAL_CDC_TX_ANA_MODE_2_3, 0x00U);
    (void)tb710_mic_swr_update(m, dev, WCD939X_DIGITAL_CDC_DIG_CLK_CTL, 0xF0U, 0x30U);
    (void)tb710_mic_swr_write(m, dev, WCD939X_DIGITAL_SWR_TX_CLK_RATE, swr_clk_rate);
    (void)tb710_mic_swr_update(m, dev, WCD939X_ANA_TX_CH2, 0x60U, 0x00U);

    /* 3. Enable SoundWire TX Slave Port 1 & Master DIN Port 2 via bank switch */
    int rc = mic_swr_configure_ports_and_switch(m, 1U);
    if (rc != 0) return rc;

    /* 4. LPASS TX Macro DEC0 (L <- SWR_MIC0 = ADC1/AMIC1) & DEC1 (R <- SWR_MIC1 = ADC2/AMIC3) */
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_INP_MUX_ADC_MUXn_CFG1(0U), 0x03U, 0x01U);
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_INP_MUX_ADC_MUXn_CFG0(0U), 0x0FU, 0x01U);
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_INP_MUX_ADC_MUXn_CFG1(1U), 0x03U, 0x01U);
    mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_INP_MUX_ADC_MUXn_CFG0(1U), 0x0FU, 0x02U);

    for (uint32_t d = 0; d < 2U; d++) {
        mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TXn_TX_PATH_CFG0(d), 0xE6U, ((uint32_t)hpf << 5));
        mic_wr32(m, TB710_MIC_REG_TX_MACRO, CDC_TXn_TX_PATH_CTL(d), (1U << 5) | (1U << 4) | 4U);
        mic_wr32(m, TB710_MIC_REG_TX_MACRO, CDC_TXn_TX_VOL_CTL(d), tb710_tx_macro_vol_reg(m->gain_db[d]));
    }

    /* Settle analog bias & active HPF while muted (TX_MACRO_AMIC_UNMUTE_DELAY_MS = 100 ms) */
    mic_delay_ms(m, 100U);

    for (uint32_t d = 0; d < 2U; d++) {
        uint32_t muteBit = m->muted[d] ? (1U << 4) : 0U;
        mic_wr32(m, TB710_MIC_REG_TX_MACRO, CDC_TXn_TX_PATH_CTL(d), (1U << 5) | muteBit | 4U);
    }

    m->streaming = 1U;
    return 0;
}

void tb710_mic_hw_stop(TB710_MIC_CTX *m) {
    if (!m || !m->streaming) return;

    for (uint32_t d = 0; d < 2U; d++) {
        mic_wr32(m, TB710_MIC_REG_TX_MACRO, CDC_TXn_TX_PATH_CTL(d), (1U << 4) | 4U);
        mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_INP_MUX_ADC_MUXn_CFG0(d), 0x0FU, 0x00U);
    }

    if (m->wcd_dev_num != 0U) {
        (void)mic_swr_configure_ports_and_switch(m, 0U);
        uint8_t dev = m->wcd_dev_num;
        (void)tb710_mic_swr_update(m, dev, WCD939X_DIGITAL_CDC_DIG_CLK_CTL, 0xF0U, 0x00U);
        (void)tb710_mic_swr_write(m, dev, WCD939X_DIGITAL_CDC_TX_ANA_MODE_0_1, 0x00U);
        (void)tb710_mic_swr_write(m, dev, WCD939X_DIGITAL_CDC_TX_ANA_MODE_2_3, 0x00U);
        (void)tb710_mic_swr_update(m, dev, WCD939X_DIGITAL_CDC_ANA_TX_CLK_CTL, 0x01U, 0x00U);
        (void)tb710_mic_swr_update(m, dev, WCD939X_DIGITAL_CDC_ANA_CLK_CTL, 0x18U, 0x00U);
        (void)tb710_mic_swr_update(m, dev, WCD939X_ANA_MICB1, 0xC0U, 0x00U);
        (void)tb710_mic_swr_update(m, dev, WCD939X_ANA_MICB3, 0xC0U, 0x00U);
    }

    m->streaming = 0U;
}

void tb710_mic_hw_shutdown(TB710_MIC_CTX *m) {
    if (!m) return;
    tb710_mic_hw_stop(m);
    if (m->clocks_on) {
        mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_CLK_RST_CTRL_SWR_CONTROL, 1U, 0U);
        mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_CLK_RST_CTRL_FS_CNT_CONTROL, 1U, 0U);
        mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TX_CLK_RST_CTRL_MCLK_CONTROL, 1U, 0U);
        mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_CLK_RST_CTRL_FS_CNT_CONTROL, 1U, 0U);
        mic_upd32(m, TB710_MIC_REG_VA_MACRO, CDC_VA_CLK_RST_CTRL_MCLK_CONTROL, 1U, 0U);
        if (m->io.prm_clk) {
            (void)m->io.prm_clk(m->io.ctx, TB710_MIC_PRM_CLK_TX_MCLK, 0U, 0);
            (void)m->io.prm_clk(m->io.ctx, TB710_MIC_PRM_CLK_DCODEC,  0U, 0);
            (void)m->io.prm_clk(m->io.ctx, TB710_MIC_PRM_CLK_MACRO,   0U, 0);
        }
        m->clocks_on = 0U;
    }
    m->initialized = 0U;
}

void tb710_mic_set_gain(TB710_MIC_CTX *m, int ch, int8_t db) {
    if (!m || ch < 0 || ch > 1) return;
    if (db < -84) db = -84;
    if (db > 40)  db = 40;
    m->gain_db[ch] = db;
    if (m->streaming) {
        mic_wr32(m, TB710_MIC_REG_TX_MACRO, CDC_TXn_TX_VOL_CTL((uint32_t)ch), tb710_tx_macro_vol_reg(db));
    }
}

void tb710_mic_set_mute(TB710_MIC_CTX *m, int ch, uint8_t muted) {
    if (!m || ch < 0 || ch > 1) return;
    m->muted[ch] = muted ? 1U : 0U;
    if (m->streaming) {
        mic_upd32(m, TB710_MIC_REG_TX_MACRO, CDC_TXn_TX_PATH_CTL((uint32_t)ch),
                  (1U << 4), muted ? (1U << 4) : 0U);
    }
}
