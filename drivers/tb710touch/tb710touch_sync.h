#pragma once

#include <stdint.h>

/* SM8650 TLMM GPIO register offsets & bitfields (verified from Linux pinctrl-sm8650.c & pinctrl-msm.c) */
#define TLMM_GPIO_CTL_OFF          0x00u
#define TLMM_GPIO_IO_OFF           0x04u
#define TLMM_GPIO_INTR_CFG_OFF     0x08u
#define TLMM_GPIO_INTR_STATUS_OFF  0x0Cu

#define TLMM_GPIO_CTL_MUX_MASK     (0xFu << 2)
#define TLMM_GPIO_CTL_OE_BIT       (1u << 9)

#define TLMM_INTR_CFG_ENABLE       (1u << 0)  /* 0 = masked from GIC summary IRQ */
#define TLMM_INTR_CFG_POLARITY     (1u << 1)  /* 1 = high / rising */
#define TLMM_INTR_CFG_DETECT_MASK  (3u << 2)
#define TLMM_INTR_CFG_DETECT_POS   (1u << 2)  /* 01b = positive edge */
#define TLMM_INTR_CFG_RAW_EN       (1u << 4)  /* 1 = latch edge into INTR_STATUS while masked */

#define TOUCH_ACTIVE_POLL_US       500u
#define TOUCH_IDLE_POLL_US         2000u
#define TOUCH_DEEP_IDLE_POLL_US    10000u
#define TOUCH_ACTIVE_TAIL_US       300000ULL
#define TOUCH_DEEP_IDLE_AFTER_US   2000000ULL
#define TOUCH_FALLBACK_POLL_US     4000ULL
#define TOUCH_STUCK_WATCHDOG_US    35000ULL

/* Phase-locked predictive wakeup parameters (handles 60..360 Hz TDDI scan rates) */
#define TOUCH_PLL_MIN_PERIOD_US    2500u
#define TOUCH_PLL_MAX_PERIOD_US    18000u
#define TOUCH_PLL_LEAD_US          1200u     /* wake 1.2 ms before predicted hardware INT edge */
#define TOUCH_PLL_MIN_SLEEP_US     400u
#define TOUCH_PLL_SPIN_CAP_US      2000u     /* bounded spin cap if edge does not arrive (lift/Hz switch) */

typedef enum _TOUCH_READ_MODE {
    TOUCH_READ_NONE = 0,
    TOUCH_READ_INT_EDGE = 1,
    TOUCH_READ_FALLBACK = 2,
    TOUCH_READ_WATCHDOG = 3
} TOUCH_READ_MODE;

/* Force TLMM GPIO input (func=0, OE=0), preserving board pull & drive strength */
static inline uint32_t TbTouchGpioCtlForInput(uint32_t origCtl) {
    return origCtl & ~(TLMM_GPIO_CTL_MUX_MASK | TLMM_GPIO_CTL_OE_BIT);
}

/* Arm TLMM raw rising-edge latch into GPIO_INTR_STATUS without enabling GIC IRQ */
static inline uint32_t TbTouchGpioIntrCfgRisingLatch(uint32_t origCfg) {
    uint32_t v = origCfg & ~(TLMM_INTR_CFG_ENABLE | TLMM_INTR_CFG_POLARITY | TLMM_INTR_CFG_DETECT_MASK);
    return v | TLMM_INTR_CFG_RAW_EN | TLMM_INTR_CFG_DETECT_POS | TLMM_INTR_CFG_POLARITY;
}

/* Decide whether to issue an SPI read on this wakeup */
static inline TOUCH_READ_MODE TbTouchDecideRead(
    uint8_t  edgeLatched,
    uint32_t intEdgeCount,
    uint8_t  anyDown,
    uint64_t sinceLastReadUs
) {
    if (edgeLatched) {
        return TOUCH_READ_INT_EDGE;
    }
    if (intEdgeCount == 0u) {
        return (sinceLastReadUs >= TOUCH_FALLBACK_POLL_US) ? TOUCH_READ_FALLBACK : TOUCH_READ_NONE;
    }
    if (anyDown && sinceLastReadUs >= TOUCH_STUCK_WATCHDOG_US) {
        return TOUCH_READ_WATCHDOG;
    }
    return TOUCH_READ_NONE;
}

/* Select sub-ms poll during touch/tail, 2ms warm idle, 10ms deep untouched idle
 * so Silver CPU 0 clears its 6.7ms C2 residency while keeping first-touch lag <=10ms. */
static inline uint32_t TbTouchNextWaitUs(uint8_t anyDown, uint64_t sinceLastEventUs) {
    if (anyDown || sinceLastEventUs < TOUCH_ACTIVE_TAIL_US) {
        return TOUCH_ACTIVE_POLL_US;
    }
    if (sinceLastEventUs >= TOUCH_DEEP_IDLE_AFTER_US) {
        return TOUCH_DEEP_IDLE_POLL_US;
    }
    return TOUCH_IDLE_POLL_US;
}

/* Track hardware TDDI scan period with 1/4 EMA (resets cleanly if refresh rate changes) */
static inline uint32_t TbTouchPllUpdatePeriodUs(uint32_t prevPeriodUs, uint32_t dtUs) {
    if (dtUs < TOUCH_PLL_MIN_PERIOD_US || dtUs > TOUCH_PLL_MAX_PERIOD_US) {
        return 0u;
    }
    if (prevPeriodUs == 0u) {
        return dtUs;
    }
    uint32_t diff = (dtUs > prevPeriodUs) ? (dtUs - prevPeriodUs) : (prevPeriodUs - dtUs);
    if (diff > (prevPeriodUs / 4u)) {
        return dtUs;
    }
    return (prevPeriodUs * 3u + dtUs + 2u) / 4u;
}

/* Compute predictive sleep duration before bounded edge spin (0 = enter spin directly) */
static inline uint32_t TbTouchPllPlanSleepUs(uint32_t periodUs, uint64_t elapsedSinceEdgeUs, uint8_t *outDoSpin) {
    if (periodUs < TOUCH_PLL_MIN_PERIOD_US || periodUs > TOUCH_PLL_MAX_PERIOD_US) {
        *outDoSpin = 0u;
        return TOUCH_ACTIVE_POLL_US;
    }
    if (elapsedSinceEdgeUs >= (uint64_t)periodUs + (uint64_t)TOUCH_PLL_LEAD_US) {
        *outDoSpin = 0u;
        return TOUCH_ACTIVE_POLL_US;
    }
    if (elapsedSinceEdgeUs + (uint64_t)TOUCH_PLL_LEAD_US >= (uint64_t)periodUs) {
        *outDoSpin = 1u;
        return 0u;
    }
    uint64_t sleepUs = (uint64_t)periodUs - elapsedSinceEdgeUs - (uint64_t)TOUCH_PLL_LEAD_US;
    if (sleepUs < (uint64_t)TOUCH_PLL_MIN_SLEEP_US) {
        *outDoSpin = 1u;
        return 0u;
    }
    *outDoSpin = 1u;
    return (uint32_t)sleepUs;
}

/* Convert QPC ticks to HID 16-bit ScanTime in strict 100 us units */
static inline uint16_t TbTouchQpcToScanTime100us(uint64_t qpc, uint64_t freq) {
    if (freq == 0ULL) return 0u;
    return (uint16_t)((qpc * 10000ULL) / freq);
}

/* Novatek NT36532 charger noise-rejection & frame classification (matches Linux NT36XXX_SPI) */
#define NVT_DATA_PROTOCOL_ID       30u
#define NVT_CMD_CHARGER_OFF        0x51u
#define NVT_CMD_CHARGER_ON         0x53u
#define NVT_WDT_RECOV_THRESHOLD    10u /* Linux nvt_wdt_fw_recovery: >10 consecutive 0xFD/0xFE */
#define NVT_FW_RECOV_THRESHOLD     3u  /* consecutive 6-byte 0x77 handshake frames before reflash */

typedef enum _TOUCH_FRAME_KIND {
    TOUCH_FRAME_COORD = 0,
    TOUCH_FRAME_FW_RECOVERY = 1, /* pt[1..6] == 0x77 */
    TOUCH_FRAME_WDT_FD = 2,      /* pt[1..6] in {0xFD,0xFE}, pt[1] != 0xFE */
    TOUCH_FRAME_WDT_FE = 3,      /* pt[1..6] in {0xFD,0xFE}, pt[1] == 0xFE (clear ACI err) */
    TOUCH_FRAME_PROTOCOL = 4     /* (pt[1] >> 3) == 30 (non-finger event; never 0xFF id=31) */
} TOUCH_FRAME_KIND;

static inline TOUCH_FRAME_KIND TbTouchClassifyFrame(const uint8_t pt[7]) {
    uint8_t all77 = 1u;
    uint8_t allWdt = 1u;
    for (uint32_t i = 1u; i <= 6u; i++) {
        if (pt[i] != 0x77u) all77 = 0u;
        if (pt[i] != 0xFDu && pt[i] != 0xFEu) allWdt = 0u;
    }
    if (all77) return TOUCH_FRAME_FW_RECOVERY;
    if (allWdt) return (pt[1] == 0xFEu) ? TOUCH_FRAME_WDT_FE : TOUCH_FRAME_WDT_FD;
    if ((uint8_t)(pt[1] >> 3) == NVT_DATA_PROTOCOL_ID) return TOUCH_FRAME_PROTOCOL;
    return TOUCH_FRAME_COORD;
}

/* Returns 1 when consecutive WDT or FW-recovery frames reach reflash threshold */
static inline uint8_t TbTouchTrackRecovery(
    TOUCH_FRAME_KIND kind,
    uint32_t *wdtRun,
    uint32_t *fwRecovRun
) {
    if (kind == TOUCH_FRAME_WDT_FD || kind == TOUCH_FRAME_WDT_FE) {
        *fwRecovRun = 0u;
        (*wdtRun)++;
        if (*wdtRun > NVT_WDT_RECOV_THRESHOLD) {
            *wdtRun = 0u;
            return 1u;
        }
        return 0u;
    }
    if (kind == TOUCH_FRAME_FW_RECOVERY) {
        *wdtRun = 0u;
        (*fwRecovRun)++;
        if (*fwRecovRun >= NVT_FW_RECOV_THRESHOLD) {
            *fwRecovRun = 0u;
            return 1u;
        }
        return 0u;
    }
    *wdtRun = 0u;
    *fwRecovRun = 0u;
    return 0u;
}

/* Map Windows GUID_ACDC_POWER_SOURCE value (0=PoAc, 1=PoDc, 2=PoHot) to NVT charger cmd */
static inline uint8_t TbTouchChargerCmdForAcDc(uint32_t acDcCondition) {
    return (acDcCondition == 0u) ? NVT_CMD_CHARGER_ON : NVT_CMD_CHARGER_OFF;
}

/* Rate-limited TouchBoost trigger for tb710pep (\Callback\Tb710PepBoost):
 * fire immediately on finger-down, then at most every 100 ms while moving. */
#define TOUCH_BOOST_MIN_INTERVAL_US 100000ULL

static inline uint8_t TbTouchShouldSignalBoost(
    uint8_t  prevAnyDown,
    uint8_t  nowStillDown,
    uint8_t  sameAsPrev,
    uint64_t sinceLastBoostUs
) {
    if (!nowStillDown) return 0u;
    if (!prevAnyDown)  return 1u; /* finger-down: immediate 0 ms boost */
    if (!sameAsPrev && sinceLastBoostUs >= TOUCH_BOOST_MIN_INTERVAL_US) return 1u;
    return 0u;
}
