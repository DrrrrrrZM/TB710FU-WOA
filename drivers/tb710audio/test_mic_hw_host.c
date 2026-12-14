/*
 * test_mic_hw_host.c - Host assert-based self-check for tb710mic_hw.c (SM8650 + WCD9395).
 * Build & run: clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tb710mic_hw.c test_mic_hw_host.c -o /tmp/test_mic_hw && /tmp/test_mic_hw
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "tb710mic_hw.h"

typedef struct {
    uint32_t tlmm_cfg;
    uint32_t tlmm_io_seq[4];
    uint32_t tlmm_io_cnt;
    uint32_t lpi_cfg[16];
    uint32_t va_regs[0x100 / 4];
    uint32_t tx_regs[0x600 / 4];
    uint32_t swr_regs[0x5100 / 4];
    uint8_t  sdw_regs[0x4000];
    uint32_t last_rd_word;
    uint32_t prm_mask;
    uint32_t bcast_cnt;
    uint16_t last_bcast_reg;
} MOCK_HW;

static uint32_t mock_rd32(void *ctx, int region, uint32_t off) {
    MOCK_HW *h = (MOCK_HW *)ctx;
    if (region == TB710_MIC_REG_TLMM) {
        if (off == TB710_WCD9395_RST_GPIO * 0x1000U) return h->tlmm_cfg;
        return 0U;
    }
    if (region == TB710_MIC_REG_LPI_TLMM) {
        uint32_t pin = off / LPI_TLMM_REG_OFFSET;
        return (pin < 16U) ? h->lpi_cfg[pin] : 0U;
    }
    if (region == TB710_MIC_REG_VA_MACRO && off < sizeof(h->va_regs)) return h->va_regs[off / 4U];
    if (region == TB710_MIC_REG_TX_MACRO && off < sizeof(h->tx_regs)) return h->tx_regs[off / 4U];
    if (region == TB710_MIC_REG_SWR_TX) {
        if (off == SWRM_V2_0_CMD_FIFO_STATUS) return (1U << 16);
        if (off == SWRM_V2_0_CMD_FIFO_RD_FIFO_ADDR) return h->last_rd_word;
        if (off < sizeof(h->swr_regs)) return h->swr_regs[off / 4U];
    }
    return 0U;
}

static void mock_wr32(void *ctx, int region, uint32_t off, uint32_t val) {
    MOCK_HW *h = (MOCK_HW *)ctx;
    if (region == TB710_MIC_REG_TLMM) {
        if (off == TB710_WCD9395_RST_GPIO * 0x1000U) h->tlmm_cfg = val;
        else if (off == TB710_WCD9395_RST_GPIO * 0x1000U + 4U && h->tlmm_io_cnt < 4U) {
            h->tlmm_io_seq[h->tlmm_io_cnt++] = val;
        }
        return;
    }
    if (region == TB710_MIC_REG_LPI_TLMM) {
        uint32_t pin = off / LPI_TLMM_REG_OFFSET;
        if (pin < 16U) h->lpi_cfg[pin] = val;
        return;
    }
    if (region == TB710_MIC_REG_VA_MACRO && off < sizeof(h->va_regs)) { h->va_regs[off / 4U] = val; return; }
    if (region == TB710_MIC_REG_TX_MACRO && off < sizeof(h->tx_regs)) { h->tx_regs[off / 4U] = val; return; }
    if (region == TB710_MIC_REG_SWR_TX) {
        if (off == SWRM_V2_0_CMD_FIFO_WR_CMD) {
            uint16_t reg = (uint16_t)(val & 0xFFFFU);
            uint8_t  dev = (uint8_t)((val >> 20) & 0x0FU);
            uint8_t  dat = (uint8_t)((val >> 24) & 0xFFU);
            if (dev == SWRM_BROADCAST_DEV_NUM) {
                h->bcast_cnt++;
                h->last_bcast_reg = reg;
                h->swr_regs[SWRM_V2_0_INTERRUPT_STATUS / 4U] |= (1U << 10);
            } else if (reg < sizeof(h->sdw_regs)) {
                h->sdw_regs[reg] = dat;
            }
            return;
        }
        if (off == SWRM_V2_0_CMD_FIFO_RD_CMD) {
            uint16_t reg = (uint16_t)(val & 0xFFFFU);
            uint8_t  cid = (uint8_t)((val >> 16) & 0x0FU);
            uint8_t  dat = (reg < sizeof(h->sdw_regs)) ? h->sdw_regs[reg] : 0U;
            h->last_rd_word = ((uint32_t)cid << 8) | dat;
            return;
        }
        if (off == SWRM_V2_0_INTERRUPT_CLEAR) {
            h->swr_regs[SWRM_V2_0_INTERRUPT_STATUS / 4U] &= ~val;
            return;
        }
        if (off == SWRM_COMP_CFG_ADDR && val == 3U) {
            h->swr_regs[SWRM_V2_0_LINK_STATUS / 4U] = 1U;
        }
        if (off < sizeof(h->swr_regs)) h->swr_regs[off / 4U] = val;
    }
}

static void mock_delay(void *ctx, uint32_t v) { (void)ctx; (void)v; }

static int mock_prm(void *ctx, uint32_t clk_id, uint32_t freq_hz, int enable) {
    MOCK_HW *h = (MOCK_HW *)ctx;
    uint32_t bit = 0U;
    if (clk_id == TB710_MIC_PRM_CLK_MACRO) bit = 1U;
    else if (clk_id == TB710_MIC_PRM_CLK_DCODEC) bit = 2U;
    else if (clk_id == TB710_MIC_PRM_CLK_TX_MCLK) {
        if (enable) assert(freq_hz == TB710_MIC_MCLK_FREQ_HZ);
        bit = 4U;
    }
    if (enable) h->prm_mask |= bit;
    else h->prm_mask &= ~bit;
    return 0;
}

int main(void) {
    MOCK_HW hw;
    memset(&hw, 0, sizeof(hw));
    /* Pre-seed GPIO 107 with EGPIO_PRESENT (bit 11) */
    hw.tlmm_cfg = (1U << 11);
    /* Pre-seed SWR2 v2.0.0 with WCD9395 (mfr=0x0217, part=0x010E) attached at dev_num=2 */
    hw.swr_regs[SWRM_COMP_HW_VERSION / 4U] = 0x02000000U;
    hw.swr_regs[SWRM_MCP_SLV_STATUS / 4U] = (1U << (2U * 2U));
    hw.swr_regs[SWRM_ENUMERATOR_SLAVE_DEV_ID_1(2U) / 4U] = (0x01U << 24) | (0x17U << 16) | (0x02U << 8) | 0x20U;
    hw.swr_regs[SWRM_ENUMERATOR_SLAVE_DEV_ID_2(2U) / 4U] = 0x0000000EU;
    hw.sdw_regs[WCD939X_DIGITAL_EFUSE_REG_0] = 0x0AU; /* WCD9395: (val>>1)&0xF == 5 */
    hw.sdw_regs[WCD939X_DIGITAL_CHIP_ID0] = 0x95U;
    hw.sdw_regs[WCD939X_DIGITAL_CHIP_ID1] = 0x93U;

    TB710_MIC_IO io = { &hw, mock_rd32, mock_wr32, mock_delay, mock_delay, mock_prm, NULL };
    TB710_MIC_CTX mic;
    tb710_mic_init_ctx(&mic, &io);

    assert(tb710_wcd_micb_vout(1800U) == 0x10U);
    assert(tb710_wcd_micb_vout(2750U) == 0x23U);
    assert(tb710_tx_macro_vol_reg(-100) == (uint8_t)(int8_t)-84);
    assert(tb710_tx_macro_vol_reg(60) == 40U);

    assert(tb710_mic_hw_start(&mic) == 0);
    assert(hw.prm_mask == 7U);
    assert(mic.wcd_dev_num == 2U);
    assert(mic.wcd_efuse_id == 0x0AU);
    assert(mic.wcd_chip_id == 0x00009395U);
    assert(mic.cur_bank == 1U);

    /* SM8650 LPI TLMM same-reg slew bit 11 on gpio0,1,2,14 */
    assert(hw.lpi_cfg[0]  == ((1U << 2) | 0U | (1U << 11)));
    assert(hw.lpi_cfg[1]  == ((1U << 2) | 2U | (1U << 11)));
    assert(hw.lpi_cfg[2]  == ((1U << 2) | 2U | (1U << 11)));
    assert(hw.lpi_cfg[14] == ((1U << 2) | 2U | (1U << 11)));

    /* WCD9395 reset on GPIO 107: EGPIO_EN claimed, OE=1, low then high */
    assert((hw.tlmm_cfg & ((1U << 12) | (1U << 9))) == ((1U << 12) | (1U << 9)));
    assert(hw.tlmm_io_cnt == 2U && hw.tlmm_io_seq[0] == 0U && hw.tlmm_io_seq[1] == 2U);

    /* WCD9395 MICBIAS1 & MICBIAS3 = 1.80 V enabled, AMIC1/AMIC3 mux, ADC_LP, HPF released */
    assert(hw.sdw_regs[WCD939X_ANA_MICB1] == (0x40U | 0x10U));
    assert(hw.sdw_regs[WCD939X_ANA_MICB3] == (0x40U | 0x10U));
    assert(hw.sdw_regs[WCD939X_TX_NEW_CH12_MUX] == WCD939X_TX_CH12_MUX_AMIC1_AMIC3);
    assert(hw.sdw_regs[WCD939X_ANA_TX_CH1] == 12U);
    assert(hw.sdw_regs[WCD939X_ANA_TX_CH2] == 12U); /* HPF1/2 init bits 6:5 cleared */
    assert(hw.sdw_regs[WCD939X_DIGITAL_CDC_TX_ANA_MODE_0_1] == 0x55U);
    assert(hw.sdw_regs[WCD939X_DIGITAL_SWR_TX_CLK_RATE] == 0x11U);
    assert(hw.sdw_regs[SDW_DPN_CHANNELEN(1U, 1U)] == 0x03U);
    assert(hw.sdw_regs[SDW_DPN_LANECTRL(1U, 1U)] == 1U);
    assert(hw.swr_regs[SWRM_DPn_PORT_CTRL_BANK(2U, 1U) / 4U] == ((0x03U << 24) | 1U));
    assert(hw.swr_regs[SWRM_DPn_PORT_CTRL_2_BANK(2U, 1U) / 4U] == 1U);
    assert(hw.last_bcast_reg == SDW_SCP_FRAMECTRL_B1);

    /* TX Macro DEC0 <- SWR_MIC0, DEC1 <- SWR_MIC1, +12 dB, unmuted */
    assert(hw.tx_regs[CDC_TX_INP_MUX_ADC_MUXn_CFG0(0U) / 4U] == 1U);
    assert(hw.tx_regs[CDC_TX_INP_MUX_ADC_MUXn_CFG0(1U) / 4U] == 2U);
    assert(hw.tx_regs[CDC_TXn_TX_VOL_CTL(0U) / 4U] == 12U);
    assert(hw.tx_regs[CDC_TXn_TX_PATH_CTL(0U) / 4U] == ((1U << 5) | 4U));

    /* Live gain & mute controls */
    tb710_mic_set_gain(&mic, 0, -6);
    assert(hw.tx_regs[CDC_TXn_TX_VOL_CTL(0U) / 4U] == (uint8_t)(int8_t)-6);
    tb710_mic_set_mute(&mic, 1, 1U);
    assert((hw.tx_regs[CDC_TXn_TX_PATH_CTL(1U) / 4U] & (1U << 4)) != 0U);

    /* Stop & shutdown */
    tb710_mic_hw_stop(&mic);
    assert(mic.streaming == 0U);
    assert(hw.sdw_regs[SDW_DPN_CHANNELEN(1U, 0U)] == 0x00U);
    assert((hw.sdw_regs[WCD939X_ANA_MICB1] & 0xC0U) == 0U);
    assert((hw.sdw_regs[WCD939X_ANA_MICB3] & 0xC0U) == 0U);

    tb710_mic_hw_shutdown(&mic);
    assert(hw.prm_mask == 0U);
    assert(mic.initialized == 0U);

    printf("test_mic_hw_host: PASS (SM8650 LPI/SWR2/WCD9395/TX-Macro verified)\n");
    return 0;
}
