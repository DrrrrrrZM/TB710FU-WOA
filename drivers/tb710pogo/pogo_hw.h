/*
 * tb710pogo hardware layer: QUP1 SE7 UART (0x00A9C000) on SM8650 / TB710FU.
 *
 * Addresses and register layouts are taken from local, read-only evidence:
 *   - src/TB710FU-Archlinux/deploy/pogo-pen/dts/sm8650-lenovo-tb710fu-pogo-pen.dtsi
 *     (uart7 reg 0xa9c000, IRQ SPI 579, GCC_QUPV3_WRAP1_S7_CLK, pins gpio62/63)
 *   - src/TB710FU-WOA-main/drivers/tb710bt/tb710bt.c:109-353, 678-1033
 *     (GCC vote/RCG and GENI SE UART init for the sibling QUP2 SE6 UART)
 *   - src/u-boot-2026.10/drivers/serial/serial_msm_geni.c
 *   - src/u-boot-2026.10/drivers/clk/qcom/clock-sm8650.c:180 (S7 vote bit)
 *
 * The SE7-specific GCC RCG base (0x18770) and the 14.7456/29.4912 MHz MND
 * values match Linux's SM8650 gcc-sm8650.c (gcc_qupv3_wrap1_s7_clk_src,
 * cmd_rcgr = 0x18770).  0x18898, used by the earlier skeleton, is the
 * WRAP1 QSPI reference clock RCG and must not be written for UART7.
 *
 * The wrapper protocol-select fallback is ported from tb710bt.c and is only
 * attempted when the firmware left SE7 in a non-UART protocol.  The normal
 * target path (XBL loaded UART firmware) leaves it untouched; hardware
 * validation of the fallback is still pending.
 */
#ifndef POGO_HW_H
#define POGO_HW_H

#include "pogo_compat.h"

#define POGO_UART_PHYS        0x00A9C000ULL
#define POGO_UART_SIZE        0x4000u
#define POGO_QUP_WRAP_PHYS    0x00AC0000ULL   /* geniqup@ac0000 */
#define POGO_QUP_WRAP_SIZE    0x2000u
#define POGO_GCC_PHYS         0x00100000ULL
#define POGO_GCC_SIZE         0x100000u
#define POGO_TLMM_PHYS        0x0F100000ULL
#define POGO_TLMM_SIZE        0x100000u

#define POGO_GPIO_UART_TX     62u   /* QUP1 SE7 TX, TLMM function "qup1_se7" (index 1) */
#define POGO_GPIO_UART_RX     63u   /* QUP1 SE7 RX, TLMM function "qup1_se7" (index 1) */
#define POGO_GPIO_PLUG        81u   /* plug detection, pull-up, 0 = attached */
#define POGO_GPIO_TX_EN       100u  /* UART TX enable to keyboard MCU */
#define POGO_GPIO_WAKE        137u  /* keyboard wake line (not used by polling) */
#define POGO_TLMM_MUX_QUP1_SE7 1u   /* funcs[0]=gpio, funcs[1]=qup1_se7 (pinctrl-sm8650.c) */

#define POGO_UART_IRQ_SPI     579u  /* GIC SPI, dtsi:57. ACPI GSIV would be 611. */
#define POGO_UART_BAUD        921600u

/* TLMM, verified against pinctrl-sm8650 layout in tb710bl.c:24-29 / tb710bt.c:121-139 */
#define POGO_TLMM_GPIO(n)     ((ULONG)(n) * 0x1000u)
#define POGO_TLMM_CTL         0x00u
#define POGO_TLMM_IO          0x04u
#define POGO_TLMM_MUX_SHIFT   2
#define POGO_TLMM_MUX_MASK    0xFu
#define POGO_TLMM_PULL_MASK   0x3u
#define POGO_TLMM_DRV_SHIFT   6
#define POGO_TLMM_DRV_MASK    0x7u
#define POGO_TLMM_OE          0x200u
#define POGO_TLMM_IO_IN       0x1u
#define POGO_TLMM_IO_OUT      0x2u

typedef struct _POGO_HW {
    volatile UCHAR *Se;
    volatile UCHAR *Wrap;
    volatile UCHAR *Gcc;
    volatile UCHAR *Tlmm;
    ULONG  TxPinCtlOrig, RxPinCtlOrig;
    ULONG  PlugCtlOrig, TxEnCtlOrig, WakeCtlOrig;
    ULONG  TxEnIoOrig;
    ULONG  Oversampling;
    ULONG  ClockDiv;
    BOOLEAN Mapped;
    BOOLEAN ClocksOn;
    BOOLEAN ProtocolReady;
    BOOLEAN GpioConfigured;
    BOOLEAN PlugConfigured;
} POGO_HW, *PPOGO_HW;

/* Map TLMM and configure only GPIO81 so insertion is visible while UART is off. */
BOOLEAN PogoHwSenseInit(PPOGO_HW Hw);
VOID    PogoHwSenseCleanup(PPOGO_HW Hw);

BOOLEAN PogoHwInit(PPOGO_HW Hw);
VOID    PogoHwCleanup(PPOGO_HW Hw);

/* GPIO81 raw level: FALSE (0) means keyboard attached (Linux core.c:744-753). */
BOOLEAN PogoHwPlugPresent(PPOGO_HW Hw);
VOID    PogoHwTxEnable(PPOGO_HW Hw, BOOLEAN Enable);

ULONG   PogoHwRead(PPOGO_HW Hw, UCHAR *Buf, ULONG Cap);
BOOLEAN PogoHwWrite(PPOGO_HW Hw, const UCHAR *Buf, ULONG Len);

#endif /* POGO_HW_H */
