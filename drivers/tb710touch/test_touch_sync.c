#include <assert.h>
#include <stdio.h>
#include "tb710touch_sync.h"

int main(void) {
    /* Verify SM8650 TLMM GPIO 162 input + rising-edge raw-status latch (GIC IRQ stays masked) */
    assert(TbTouchGpioCtlForInput(0x0000023Du) == 0x00000001u);
    assert(TbTouchGpioCtlForInput(0x000000C3u) == 0x000000C3u);

    uint32_t icfg = TbTouchGpioIntrCfgRisingLatch(0x00000742u);
    assert(icfg == 0x00000756u);
    assert((icfg & TLMM_INTR_CFG_ENABLE) == 0u);
    assert((icfg & TLMM_INTR_CFG_RAW_EN) != 0u);

    /* Hardware INT edge always reads immediately */
    assert(TbTouchDecideRead(1u, 0u, 0u, 0ULL) == TOUCH_READ_INT_EDGE);
    assert(TbTouchDecideRead(1u, 42u, 1u, 500ULL) == TOUCH_READ_INT_EDGE);

    /* Before first edge seen: fail-safe fallback every 4ms */
    assert(TbTouchDecideRead(0u, 0u, 0u, 3999ULL) == TOUCH_READ_NONE);
    assert(TbTouchDecideRead(0u, 0u, 0u, 4000ULL) == TOUCH_READ_FALLBACK);

    /* Once hardware INT is proven active: never duplicate-poll while idle or mid-frame */
    assert(TbTouchDecideRead(0u, 1u, 0u, 100000ULL) == TOUCH_READ_NONE);
    assert(TbTouchDecideRead(0u, 1u, 1u, 4500ULL) == TOUCH_READ_NONE);
    assert(TbTouchDecideRead(0u, 1u, 1u, 34999ULL) == TOUCH_READ_NONE);
    assert(TbTouchDecideRead(0u, 1u, 1u, 35000ULL) == TOUCH_READ_WATCHDOG);

    /* Active 500us poll during touch + 300ms tail, 2ms warm idle, 10ms deep idle (>=2s) */
    assert(TbTouchNextWaitUs(1u, 500000ULL) == TOUCH_ACTIVE_POLL_US);
    assert(TbTouchNextWaitUs(1u, 5000000ULL) == TOUCH_ACTIVE_POLL_US);
    assert(TbTouchNextWaitUs(0u, 299999ULL) == TOUCH_ACTIVE_POLL_US);
    assert(TbTouchNextWaitUs(0u, 300000ULL) == TOUCH_IDLE_POLL_US);
    assert(TbTouchNextWaitUs(0u, 1999999ULL) == TOUCH_IDLE_POLL_US);
    assert(TbTouchNextWaitUs(0u, 2000000ULL) == TOUCH_DEEP_IDLE_POLL_US);

    /* PLL period tracking (120Hz -> 8333us, rejects outliers, snaps on Hz switch 120->60Hz) */
    assert(TbTouchPllUpdatePeriodUs(0u, 8333u) == 8333u);
    assert(TbTouchPllUpdatePeriodUs(8333u, 8337u) == 8334u);
    assert(TbTouchPllUpdatePeriodUs(8333u, 16667u) == 16667u);
    assert(TbTouchPllUpdatePeriodUs(8333u, 1000u) == 0u);
    assert(TbTouchPllUpdatePeriodUs(8333u, 25000u) == 0u);

    /* PLL sleep plan: 8333us period, 200us elapsed -> sleep 6933us then spin */
    uint8_t spin = 0u;
    assert(TbTouchPllPlanSleepUs(8333u, 200ULL, &spin) == 6933u && spin == 1u);
    /* Within lead window -> sleep 0, enter spin directly */
    assert(TbTouchPllPlanSleepUs(8333u, 7300ULL, &spin) == 0u && spin == 1u);
    /* Past period+lead -> do not spin, fall back to active poll */
    assert(TbTouchPllPlanSleepUs(8333u, 9600ULL, &spin) == TOUCH_ACTIVE_POLL_US && spin == 0u);
    /* Unlocked -> active poll without spin */
    assert(TbTouchPllPlanSleepUs(0u, 200ULL, &spin) == TOUCH_ACTIVE_POLL_US && spin == 0u);

    /* 19.2 MHz QPC -> 100us HID ScanTime units */
    assert(TbTouchQpcToScanTime100us(19200000ULL, 19200000ULL) == 10000u);
    assert(TbTouchQpcToScanTime100us(192000ULL, 19200000ULL) == 100u);
    assert(TbTouchQpcToScanTime100us(1920ULL, 19200000ULL) == 1u);

    /* Charger mode mapping: 0=PoAc -> 0x53 (ON), 1=PoDc / 2=PoHot -> 0x51 (OFF) */
    assert(TbTouchChargerCmdForAcDc(0u) == NVT_CMD_CHARGER_ON);
    assert(TbTouchChargerCmdForAcDc(1u) == NVT_CMD_CHARGER_OFF);
    assert(TbTouchChargerCmdForAcDc(2u) == NVT_CMD_CHARGER_OFF);

    /* Frame classification: normal coord, empty 0xFF/0x00, DATA_PROTOCOL=30, 0x77x6, WDT FD/FE */
    uint8_t ptFinger[7]   = { 0x00, 0x09, 0x10, 0x20, 0x30, 0x40, 0x50 };
    uint8_t ptEmptyFF[7]  = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    uint8_t ptEmpty00[7]  = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    uint8_t ptProto30[7]  = { 0x00, 0xF0, 0x05, 0x01, 0x00, 0x00, 0x00 }; /* id=30 stylus event */
    uint8_t ptFw77[7]     = { 0x00, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77 };
    uint8_t ptSingle77[7] = { 0x00, 0x77, 0x00, 0x00, 0x00, 0x00, 0x00 };
    uint8_t ptWdtFD[7]    = { 0x00, 0xFD, 0xFD, 0xFD, 0xFD, 0xFD, 0xFD };
    uint8_t ptWdtFE[7]    = { 0x00, 0xFE, 0xFE, 0xFE, 0xFE, 0xFE, 0xFE };
    uint8_t ptWdtMix[7]   = { 0x00, 0xFE, 0xFD, 0xFE, 0xFD, 0xFE, 0xFD };
    assert(TbTouchClassifyFrame(ptFinger)   == TOUCH_FRAME_COORD);
    assert(TbTouchClassifyFrame(ptEmptyFF)  == TOUCH_FRAME_COORD); /* id=31 must NOT be skipped */
    assert(TbTouchClassifyFrame(ptEmpty00)  == TOUCH_FRAME_COORD);
    assert(TbTouchClassifyFrame(ptProto30)  == TOUCH_FRAME_PROTOCOL);
    assert(TbTouchClassifyFrame(ptFw77)     == TOUCH_FRAME_FW_RECOVERY);
    assert(TbTouchClassifyFrame(ptSingle77) == TOUCH_FRAME_COORD); /* single 0x77 is NOT recovery */
    assert(TbTouchClassifyFrame(ptWdtFD)    == TOUCH_FRAME_WDT_FD);
    assert(TbTouchClassifyFrame(ptWdtFE)    == TOUCH_FRAME_WDT_FE);
    assert(TbTouchClassifyFrame(ptWdtMix)   == TOUCH_FRAME_WDT_FE);

    /* Consecutive recovery thresholds: WDT > 10 frames, FW_RECOVERY >= 3 frames, reset on coord */
    uint32_t wdtRun = 0u, fwRun = 0u;
    for (int i = 0; i < 10; i++) {
        assert(TbTouchTrackRecovery(TOUCH_FRAME_WDT_FE, &wdtRun, &fwRun) == 0u);
    }
    assert(TbTouchTrackRecovery(TOUCH_FRAME_WDT_FE, &wdtRun, &fwRun) == 1u);
    assert(wdtRun == 0u);

    assert(TbTouchTrackRecovery(TOUCH_FRAME_FW_RECOVERY, &wdtRun, &fwRun) == 0u);
    assert(TbTouchTrackRecovery(TOUCH_FRAME_FW_RECOVERY, &wdtRun, &fwRun) == 0u);
    assert(TbTouchTrackRecovery(TOUCH_FRAME_COORD, &wdtRun, &fwRun) == 0u); /* resets streak */
    assert(fwRun == 0u);
    assert(TbTouchTrackRecovery(TOUCH_FRAME_FW_RECOVERY, &wdtRun, &fwRun) == 0u);
    assert(TbTouchTrackRecovery(TOUCH_FRAME_FW_RECOVERY, &wdtRun, &fwRun) == 0u);
    assert(TbTouchTrackRecovery(TOUCH_FRAME_FW_RECOVERY, &wdtRun, &fwRun) == 1u);
    assert(fwRun == 0u);

    /* TouchBoost signaling: immediate on finger-down, 100ms rate-limit on drag, off on hold/lift */
    assert(TbTouchShouldSignalBoost(0u, 1u, 0u, 0ULL) == 1u);
    assert(TbTouchShouldSignalBoost(0u, 1u, 1u, 0ULL) == 1u);
    assert(TbTouchShouldSignalBoost(1u, 1u, 0u, 50000ULL) == 0u);
    assert(TbTouchShouldSignalBoost(1u, 1u, 0u, 100000ULL) == 1u);
    assert(TbTouchShouldSignalBoost(1u, 1u, 1u, 200000ULL) == 0u);
    assert(TbTouchShouldSignalBoost(1u, 0u, 0u, 200000ULL) == 0u);

    puts("test_touch_sync: ALL PASSED");
    return 0;
}
