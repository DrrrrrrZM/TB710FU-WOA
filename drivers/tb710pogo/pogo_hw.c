/*
 * tb710pogo hardware layer (see pogo_hw.h for the evidence map).
 *
 * This is a polled first-cut UART: no GIC interrupt is connected yet.  The
 * callers must invoke PogoHwRead()/PogoHwWrite() from PASSIVE_LEVEL.
 * PogoHwInit() also sleeps during the optional QPROG fallback, so it likewise
 * must run at PASSIVE_LEVEL (IRP_MN_START_DEVICE path).
 */
#include "pogo_hw.h"
#include "pogo_log.h"

#define FW_SEQ_START                 0x00000001u
#define FW_SEQ_DONE_ST               0x00000001u
#define FW_SEQ_BYPASS               0x20000000u
#define SE_PROTOCOL_BYPASS          0x80000000u
#define SE_CTRL_WRITE_BYPASS        0x40000000u
#define SE_CLK_SW_BYPASS            0x80000000u
#define FW_CTRL_BYPASS              0x40000000u
#define S_CLK_DIV_FW_SEL_BMSB       0x40000000u
#define S_CLK_DIV_CTL_SEL_SW        0x20000000u
#define S_CLK_DIV_FW_ALT_B          0x00000000u
#define PROTO_MASK                  0x0000000Fu
#define SE_OFF(idx)                 ((ULONG)(idx) * 8u)
#define SE_CLK_SEL(idx)             ((ULONG)(idx) / 2u)
#define WRAP_QPROG_REVISION         0x00u
#define WRAP_SE_SELECT(off)         (WRAP_QPROG_BASE + (off) + 0x00u)
#define WRAP_SE_CTRL(off)           (WRAP_QPROG_BASE + (off) + 0x04u)
#define WRAP_S_CLK_CTRL_CFG(off)    (WRAP_QPROG_BASE + (off) + 0x18u)
#define WRAP_S_CLK_DIV_CFG(off)     (WRAP_QPROG_BASE + (off) + 0x1Cu)
#define FIFO_IF_DISABLE             0x00000001u

/* ---- TLMM input pins that must be muxed to QUP1 SE7 (dtsi:81-94) ---- */
#define POGO_TLMM_DRV_2MA           0u        /* (2 mA / 2) - 1 */
#define POGO_TLMM_NO_PULL           0u

/* ---- GENI SE UART registers (serial_msm_geni.c:26-55, tb710bt.c:207-269) ---- */
#define SE_GENI_FORCE_DEFAULT_REG   0x20u
#define SE_GENI_OUTPUT_CTRL         0x24u
#define SE_GENI_CGC_CTRL            0x28u
#define SE_GENI_STATUS              0x40u
#define SE_GENI_SER_M_CLK_CFG       0x48u
#define SE_GENI_SER_S_CLK_CFG       0x4Cu
#define SE_GENI_FW_REVISION_RO      0x68u
#define SE_GENI_CLK_SEL             0x7Cu
#define SE_GENI_IF_DISABLE_RO       0x64u
#define SE_UART_LOOPBACK_CFG        0x22Cu
#define SE_GENI_BYTE_GRAN           0x254u
#define SE_GENI_DMA_MODE_EN         0x258u
#define SE_UART_TX_TRANS_CFG        0x25Cu
#define SE_GENI_TX_PACKING_CFG0     0x260u
#define SE_GENI_TX_PACKING_CFG1     0x264u
#define SE_UART_TX_WORD_LEN         0x268u
#define SE_UART_TX_STOP_BIT_LEN     0x26Cu
#define SE_UART_TX_TRANS_LEN        0x270u
#define SE_UART_RX_TRANS_CFG        0x280u
#define SE_GENI_RX_PACKING_CFG0     0x284u
#define SE_GENI_RX_PACKING_CFG1     0x288u
#define SE_UART_RX_WORD_LEN         0x28Cu
#define SE_UART_RX_STALE_CNT        0x294u
#define SE_UART_TX_PARITY_CFG       0x2A4u
#define SE_UART_RX_PARITY_CFG       0x2A8u
#define SE_UART_MANUAL_RFR          0x2ACu
#define SE_GENI_M_CMD0              0x600u
#define SE_GENI_M_CMD_CTRL_REG      0x604u
#define SE_GENI_M_IRQ_STATUS        0x610u
#define SE_GENI_M_IRQ_EN            0x614u
#define SE_GENI_M_IRQ_CLEAR         0x618u
#define SE_GENI_S_CMD0              0x630u
#define SE_GENI_S_CMD_CTRL_REG      0x634u
#define SE_GENI_S_IRQ_STATUS        0x640u
#define SE_GENI_S_IRQ_EN            0x644u
#define SE_GENI_S_IRQ_CLEAR         0x648u
#define SE_GENI_TX_FIFOn            0x700u
#define SE_GENI_RX_FIFOn            0x780u
#define SE_GENI_TX_FIFO_STATUS      0x800u
#define SE_GENI_RX_FIFO_STATUS      0x804u
#define SE_GENI_TX_WATERMARK_REG    0x80Cu
#define SE_GENI_RX_WATERMARK_REG    0x810u
#define SE_GENI_RX_RFR_WATERMARK_REG 0x814u
#define SE_GSI_EVENT_EN             0xE18u
#define SE_IRQ_EN                   0xE1Cu
#define SE_HW_PARAM_0               0xE24u
#define SE_HW_PARAM_1               0xE28u
#define SE_DMA_GENERAL_CFG          0xE30u

#define FORCE_DEFAULT               0x1u
#define DEFAULT_CGC_EN              0x7Fu
#define FW_REV_PROTOCOL_MASK        0xFF00u
#define FW_REV_PROTOCOL_SHIFT       8u
#define GENI_SE_UART_PROTO          2u
#define S_STATUS_CMD_ACTIVE         0x1000u
#define SER_CLK_EN                  0x1u
#define CLK_DIV_SHIFT               4u
#define M_OPCODE_SHIFT              27u
#define S_OPCODE_SHIFT              27u
#define UART_START_TX               0x1u
#define UART_START_READ             0x1u
#define M_GENI_CMD_ABORT            0x2u
#define S_GENI_CMD_ABORT            0x2u
#define M_CMD_DONE_EN               0x1u
#define M_CMD_OVERRUN_EN            0x2u
#define M_ILLEGAL_CMD_EN            0x4u
#define M_CMD_FAILURE_EN            0x8u
#define M_CMD_CANCEL_EN             0x10u
#define M_CMD_ABORT_EN              0x20u
#define M_RX_FIFO_WATERMARK_EN      0x04000000u
#define M_RX_FIFO_LAST_EN           0x08000000u
#define M_TX_FIFO_WATERMARK_EN      0x40000000u
#define S_CMD_DONE_EN               0x1u
#define S_CMD_OVERRUN_EN            0x2u
#define S_ILLEGAL_CMD_EN            0x4u
#define S_CMD_FAILURE_EN            0x8u
#define S_CMD_CANCEL_EN             0x10u
#define S_CMD_ABORT_EN              0x20u
#define S_RX_FIFO_WATERMARK_EN      0x04000000u
#define S_RX_FIFO_LAST_EN           0x08000000u
#define M_ERROR_BITS (M_CMD_OVERRUN_EN | M_ILLEGAL_CMD_EN | M_CMD_FAILURE_EN | \
                      M_CMD_CANCEL_EN | M_CMD_ABORT_EN)
#define TX_FIFO_WC_MASK             0x07FFFFFFu
#define RX_FIFO_WC_MASK             0x01FFFFFFu
#define RX_LAST                     0x80000000u
#define RX_LAST_BYTE_VALID_MASK     0x70000000u
#define RX_LAST_BYTE_VALID_SHIFT    28u
#define UART_RX_WM                  2u
#define UART_TX_WM                  2u
#define UART_BITS_PER_CHAR          8u
#define UART_STOP_BIT_LEN_1         0u
#ifndef UART_CTS_MASK
#define UART_CTS_MASK               0x2u  /* serial_msm_geni.c:68, "ignore flow control" */
#endif
#define PACKING_4X8_LSB_CFG0        0x0004380Eu
#define PACKING_4X8_LSB_CFG1        0x000C3E0Eu
#define BYTES_PER_FIFO_WORD         4u
#define RX_STALE_CNT_VAL            160u

/* ---- GCC: gcc@0x100000, clock-sm8650.c:171-194, clock-sm8550.c:76-79 ---- */
#define GCC_GPLL0_MODE              0x00000u
#define GCC_GPLL0_VOTE              0x52020u
#define GCC_QUP1_VOTE               0x52008u   /* CORE2X b18, CORE b19, M_AHB b20, S_AHB b21 */
#define GCC_QUP1_VOTE_MASK          0x003C0000u
#define GCC_QUP1_S7_VOTE            0x52010u   /* bit16 = GCC_QUPV3_WRAP1_S7_CLK */
#define GCC_QUP1_S7_VOTE_BIT        0x00010000u
#define GCC_QUP1_S7_CMD_RCGR        0x18770u   /* Linux gcc-sm8650.c: gcc_qupv3_wrap1_s7_clk_src */
/* 0x18898 is the WRAP1 QSPI reference clock RCG, not UART7. */
#define GCC_RCG_CFG_VAL_14P7456M    0x00002601u
#define GCC_RCG_M_14P7456M          0x00000300u
#define GCC_RCG_N_14P7456M          0x0000C5F6u
#define GCC_RCG_M_29P4912M          0x00000600u
#define GCC_RCG_N_29P4912M          0x0000C8F6u
#define GCC_RCG_D                   0x0000C2F6u
#define QUP_HW_VER_2_5              0x20050000u

/* ---- QUP wrapper protocol switch (tb710bt.c:179-205) ---- */
#define WRAP_HW_VER                 0x04u
#define WRAP_QPROG_PROTOCOL         0x04u
#define WRAP_QPROG_WRITE_SEQ_START  0x08u
#define WRAP_QPROG_WRITE_SEQ_STATUS 0x0Cu
#define WRAP_SE_CLK_SEL             0x400u
#define WRAP_QPROG_BASE             0x800u
#define POGO_SE_INDEX               7u

static ULONG PogoSeRd(PPOGO_HW Hw, ULONG off)
{
    return ReadReg32((volatile ULONG *)(Hw->Se + off));
}
static VOID PogoSeWr(PPOGO_HW Hw, ULONG off, ULONG val)
{
    WriteReg32((volatile ULONG *)(Hw->Se + off), val);
}
static ULONG PogoGccRd(PPOGO_HW Hw, ULONG off)
{
    return ReadReg32((volatile ULONG *)(Hw->Gcc + off));
}
static VOID PogoGccWr(PPOGO_HW Hw, ULONG off, ULONG val)
{
    WriteReg32((volatile ULONG *)(Hw->Gcc + off), val);
}
static ULONG PogoWrapRd(PPOGO_HW Hw, ULONG off)
{
    return ReadReg32((volatile ULONG *)(Hw->Wrap + off));
}
static VOID PogoWrapWr(PPOGO_HW Hw, ULONG off, ULONG val)
{
    WriteReg32((volatile ULONG *)(Hw->Wrap + off), val);
}
static VOID PogoSeAbortRx(PPOGO_HW Hw)
{
    ULONG i;
    PogoSeWr(Hw, SE_GENI_S_CMD_CTRL_REG, S_GENI_CMD_ABORT);
    for (i = 0; i < 20000u; i++) {
        if ((PogoSeRd(Hw, SE_GENI_S_CMD_CTRL_REG) & S_GENI_CMD_ABORT) == 0) break;
    }
    PogoSeWr(Hw, SE_GENI_S_IRQ_CLEAR, S_CMD_DONE_EN | S_CMD_ABORT_EN);
    PogoSeWr(Hw, SE_GENI_FORCE_DEFAULT_REG, FORCE_DEFAULT);
    PogoSeWr(Hw, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFu);
    PogoSeWr(Hw, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
}

static VOID PogoSeAbortTx(PPOGO_HW Hw)
{
    ULONG i;
    PogoSeWr(Hw, SE_GENI_M_CMD_CTRL_REG, M_GENI_CMD_ABORT);
    for (i = 0; i < 20000u; i++) {
        if ((PogoSeRd(Hw, SE_GENI_M_CMD_CTRL_REG) & M_GENI_CMD_ABORT) == 0) break;
    }
    PogoSeWr(Hw, SE_GENI_M_IRQ_CLEAR, M_CMD_DONE_EN | M_CMD_ABORT_EN);
    PogoSeWr(Hw, SE_GENI_FORCE_DEFAULT_REG, FORCE_DEFAULT);
    PogoSeWr(Hw, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    PogoSeWr(Hw, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFu);
}

/* Vote GPLL0 + QUP1 AHB/core and SE7 gates (needed before touching SE regs). */
static BOOLEAN PogoGccVote(PPOGO_HW Hw)
{
    ULONG v, i;

    v = PogoGccRd(Hw, GCC_GPLL0_VOTE);
    PogoGccWr(Hw, GCC_GPLL0_VOTE, v | 1u);
    for (i = 0; i < 200000u; i++) {
        if ((PogoGccRd(Hw, GCC_GPLL0_MODE) & 0xC0000000u) == 0xC0000000u) break;
    }
    if (i >= 200000u) {
        POGO_LOG("GPLL0 did not lock\n");
        return FALSE;
    }

    v = PogoGccRd(Hw, GCC_QUP1_VOTE);
    PogoGccWr(Hw, GCC_QUP1_VOTE, v | GCC_QUP1_VOTE_MASK);
    v = PogoGccRd(Hw, GCC_QUP1_S7_VOTE);
    PogoGccWr(Hw, GCC_QUP1_S7_VOTE, v | GCC_QUP1_S7_VOTE_BIT);
    KeMemoryBarrier();
    Hw->ClocksOn = TRUE;
    return TRUE;
}

/*
 * Dummy delay for the QPROG sequence.  PogoHwInit() is called from
 * IRP_MN_START_DEVICE at PASSIVE_LEVEL, so sleeping is the right primitive.
 */
static VOID PogoDelayMs(ULONG Ms)
{
    LARGE_INTEGER interval;
    interval.QuadPart = -(LONGLONG)Ms * 10000LL;
    (VOID)KeDelayExecutionThread(0, FALSE, &interval);
}

/* geni_se_wrapper_toggle_bypass(): bypass the SE firmware write path. */
static VOID PogoWrapBypassWrite(PPOGO_HW Hw, ULONG Reg, ULONG Val)
{
    PogoWrapWr(Hw, Reg, Val);
}

static VOID PogoWrapToggleBypass(PPOGO_HW Hw)
{
    PogoWrapBypassWrite(Hw, WRAP_QPROG_WRITE_SEQ_START, FW_SEQ_START);
    PogoWrapBypassWrite(Hw, WRAP_QPROG_WRITE_SEQ_START, FW_SEQ_BYPASS);
    PogoWrapBypassWrite(Hw, WRAP_QPROG_WRITE_SEQ_START, 0u);
    PogoWrapBypassWrite(Hw, WRAP_QPROG_WRITE_SEQ_START, FW_SEQ_START);
    PogoWrapBypassWrite(Hw, WRAP_QPROG_WRITE_SEQ_START, FW_SEQ_BYPASS);
    PogoWrapBypassWrite(Hw, WRAP_QPROG_WRITE_SEQ_START, 0u);
}

static BOOLEAN PogoWrapWriteSeqStart(PPOGO_HW Hw)
{
    ULONG i, st = 0;
    BOOLEAN done = FALSE;

    PogoWrapWr(Hw, WRAP_QPROG_WRITE_SEQ_START, FW_SEQ_START);
    for (i = 0; i < 400u; i++) {
        PogoDelayMs(1);
        st = PogoWrapRd(Hw, WRAP_QPROG_WRITE_SEQ_STATUS);
        if (st & FW_SEQ_DONE_ST) {
            done = TRUE;
            break;
        }
    }
    POGO_LOG("QPROG write-seq status=0x%08X done=%u\n", st, done ? 1u : 0u);
    PogoDelayMs(1);
    PogoWrapWr(Hw, WRAP_QPROG_WRITE_SEQ_STATUS, 0u);
    return done;
}

/*
 * Best-effort fallback for firmware that booted SE7 with a non-UART protocol.
 * This is only executed after the SE7 RCG is running; on the normal XBL path
 * (SE7 already reports GENI_SE_UART_PROTO) the caller never enters here.
 *
 * TODO(hardware): validate every write against QUP1 SE7; 0x838/0x83C etc.
 * are the SE7-specific QPROG windows derived from the QUP2 SE6 sequence in
 * tb710bt.c.  The QPROG register set is not documented in the local U-Boot
 * or Linux sources.
 */
static BOOLEAN PogoWrapSelectUart(PPOGO_HW Hw)
{
    ULONG hwver, seFw, seProto, ifDis, off, selOff, ctrlOff;
    ULONG proto, rev, origSel, origCtl, divReg, clkDiv, sel;

    hwver = PogoWrapRd(Hw, WRAP_HW_VER);
    seFw = PogoSeRd(Hw, SE_GENI_FW_REVISION_RO);
    seProto = (seFw & FW_REV_PROTOCOL_MASK) >> FW_REV_PROTOCOL_SHIFT;
    ifDis = PogoSeRd(Hw, SE_GENI_IF_DISABLE_RO);
    POGO_LOG("wrapper hwver=0x%08X se_fw=0x%08X se_proto=%u if_dis=0x%08X\n",
             hwver, seFw, seProto, ifDis);
    if (seProto == GENI_SE_UART_PROTO) {
        return TRUE;
    }

    off = SE_OFF(POGO_SE_INDEX);
    selOff = WRAP_SE_SELECT(off);
    ctrlOff = WRAP_SE_CTRL(off);

    proto = PogoWrapRd(Hw, WRAP_QPROG_PROTOCOL) & PROTO_MASK;
    rev = PogoWrapRd(Hw, WRAP_QPROG_REVISION);
    POGO_LOG("QPROG rev=0x%08X proto=%u se_ctrl=0x%08X\n",
             rev, proto, PogoWrapRd(Hw, ctrlOff));

    origSel = PogoWrapRd(Hw, selOff);
    origCtl = PogoWrapRd(Hw, ctrlOff);
    if (proto != GENI_SE_UART_PROTO) {
        PogoWrapWr(Hw, ctrlOff, SE_PROTOCOL_BYPASS | SE_CTRL_WRITE_BYPASS);
        sel = origSel & ~PROTO_MASK;
        sel |= GENI_SE_UART_PROTO & PROTO_MASK;
        PogoWrapWr(Hw, selOff, sel);
        PogoWrapToggleBypass(Hw);
        (VOID)PogoWrapWriteSeqStart(Hw);
        PogoWrapWr(Hw, selOff, origSel);
        PogoWrapWr(Hw, ctrlOff, origCtl);
        proto = PogoWrapRd(Hw, WRAP_QPROG_PROTOCOL) & PROTO_MASK;
    }

    /* Program the SE7 clock config through the wrapper QPROG path. */
    PogoWrapWr(Hw, ctrlOff, SE_CLK_SW_BYPASS);
    PogoWrapWr(Hw, WRAP_S_CLK_CTRL_CFG(off), SE_CLK_SW_BYPASS);
    PogoWrapWr(Hw, WRAP_S_CLK_DIV_CFG(off),
               S_CLK_DIV_FW_SEL_BMSB | S_CLK_DIV_CTL_SEL_SW | S_CLK_DIV_FW_ALT_B);
    PogoWrapWr(Hw, ctrlOff, origCtl);
    PogoWrapWr(Hw, WRAP_S_CLK_CTRL_CFG(off), origCtl);

    divReg = (1u << 16) | ((POGO_SE_INDEX % 2u) << 1) |
             (SE_CLK_SEL(POGO_SE_INDEX) << 2);
    PogoWrapWr(Hw, WRAP_SE_CLK_SEL, divReg);
    clkDiv = PogoWrapRd(Hw, WRAP_SE_CLK_SEL);

    PogoWrapWr(Hw, ctrlOff, FW_CTRL_BYPASS);
    PogoWrapWr(Hw, WRAP_S_CLK_CTRL_CFG(off), FW_CTRL_BYPASS);
    PogoWrapWr(Hw, WRAP_S_CLK_DIV_CFG(off), FW_CTRL_BYPASS);
    (VOID)PogoWrapWriteSeqStart(Hw);
    PogoWrapWr(Hw, ctrlOff, 0u);
    PogoWrapWr(Hw, WRAP_S_CLK_CTRL_CFG(off), 0u);
    PogoWrapWr(Hw, WRAP_S_CLK_DIV_CFG(off), 0u);
    PogoWrapWr(Hw, ctrlOff, origCtl);
    PogoWrapWr(Hw, WRAP_S_CLK_CTRL_CFG(off), origCtl);
    PogoWrapWr(Hw, WRAP_S_CLK_DIV_CFG(off), origCtl);

    proto = PogoWrapRd(Hw, WRAP_QPROG_PROTOCOL) & PROTO_MASK;
    seFw = PogoSeRd(Hw, SE_GENI_FW_REVISION_RO);
    seProto = (seFw & FW_REV_PROTOCOL_MASK) >> FW_REV_PROTOCOL_SHIFT;
    POGO_LOG("after wrapper switch: qprog_proto=%u se_proto=%u se_clk_div=0x%08X (wrote 0x%08X)\n",
             proto, seProto, clkDiv, divReg);
    return proto == GENI_SE_UART_PROTO || seProto == GENI_SE_UART_PROTO;
}

/* Program the SE7 RCG after the QUP version (and thus oversampling) is known. */
static BOOLEAN PogoGccSetRate(PPOGO_HW Hw)
{
    ULONG v, j, m, n, cfg;

    if (Hw->Oversampling == 16u) {
        m = GCC_RCG_M_14P7456M;
        n = GCC_RCG_N_14P7456M;
    } else {
        m = GCC_RCG_M_29P4912M;
        n = GCC_RCG_N_29P4912M;
    }
    cfg = GCC_RCG_CFG_VAL_14P7456M;

    /* clk_rcg2 MND programming, clock-qcom.c:134-170 */
    PogoGccWr(Hw, GCC_QUP1_S7_CMD_RCGR + 0x08u, m);
    PogoGccWr(Hw, GCC_QUP1_S7_CMD_RCGR + 0x0Cu, n);
    PogoGccWr(Hw, GCC_QUP1_S7_CMD_RCGR + 0x10u, GCC_RCG_D);
    PogoGccWr(Hw, GCC_QUP1_S7_CMD_RCGR + 0x04u, cfg);
    KeMemoryBarrier();
    v = PogoGccRd(Hw, GCC_QUP1_S7_CMD_RCGR);
    PogoGccWr(Hw, GCC_QUP1_S7_CMD_RCGR, v | 1u);
    for (j = 0; j < 200000u; j++) {
        if ((PogoGccRd(Hw, GCC_QUP1_S7_CMD_RCGR) & 1u) == 0) break;
    }
    if (j >= 200000u) {
        POGO_LOG("SE7 RCG update timeout (0x%X)\n", GCC_QUP1_S7_CMD_RCGR);
        return FALSE;
    }
    Hw->ClockDiv = 1;
    return TRUE;
}

static BOOLEAN PogoTlmmSetUartPin(PPOGO_HW Hw, ULONG Gpio, ULONG *OrigCtl)
{
    ULONG base = POGO_TLMM_GPIO(Gpio);
    ULONG ctl, want, rd;

    ctl = ReadReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_CTL));
    *OrigCtl = ctl;
    want = ctl;
    want &= ~((POGO_TLMM_MUX_MASK << POGO_TLMM_MUX_SHIFT) |
              (POGO_TLMM_DRV_MASK << POGO_TLMM_DRV_SHIFT) |
              POGO_TLMM_PULL_MASK | POGO_TLMM_OE);
    want |= (POGO_TLMM_MUX_QUP1_SE7 & POGO_TLMM_MUX_MASK) << POGO_TLMM_MUX_SHIFT;
    want |= (POGO_TLMM_DRV_2MA & POGO_TLMM_DRV_MASK) << POGO_TLMM_DRV_SHIFT;
    want |= POGO_TLMM_NO_PULL & POGO_TLMM_PULL_MASK;
    WriteReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_CTL), want);

    rd = ReadReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_CTL));
    if (((rd >> POGO_TLMM_MUX_SHIFT) & POGO_TLMM_MUX_MASK) != POGO_TLMM_MUX_QUP1_SE7 ||
        ((rd >> POGO_TLMM_DRV_SHIFT) & POGO_TLMM_DRV_MASK) != POGO_TLMM_DRV_2MA ||
        (rd & POGO_TLMM_PULL_MASK) != POGO_TLMM_NO_PULL ||
        (rd & POGO_TLMM_OE) != 0) {
        POGO_LOG("GPIO%u UART pinmux readback failed (CTL 0x%08X -> 0x%08X, want 0x%08X)\n",
                 Gpio, ctl, rd, want);
        return FALSE;
    }
    POGO_LOG("GPIO%u UART pinmux OK (CTL 0x%08X -> 0x%08X)\n", Gpio, ctl, rd);
    return TRUE;
}

static VOID PogoGpioRestore(PPOGO_HW Hw)
{
    if (Hw->Tlmm == NULL) return;
    WriteReg32((volatile ULONG *)(Hw->Tlmm + POGO_TLMM_GPIO(POGO_GPIO_UART_TX) + POGO_TLMM_CTL),
               Hw->TxPinCtlOrig);
    WriteReg32((volatile ULONG *)(Hw->Tlmm + POGO_TLMM_GPIO(POGO_GPIO_UART_RX) + POGO_TLMM_CTL),
               Hw->RxPinCtlOrig);
    WriteReg32((volatile ULONG *)(Hw->Tlmm + POGO_TLMM_GPIO(POGO_GPIO_TX_EN) + POGO_TLMM_CTL),
               Hw->TxEnCtlOrig);
    WriteReg32((volatile ULONG *)(Hw->Tlmm + POGO_TLMM_GPIO(POGO_GPIO_TX_EN) + POGO_TLMM_IO),
               Hw->TxEnIoOrig);
    WriteReg32((volatile ULONG *)(Hw->Tlmm + POGO_TLMM_GPIO(POGO_GPIO_WAKE) + POGO_TLMM_CTL),
               Hw->WakeCtlOrig);
}

static BOOLEAN PogoSenseGpioConfig(PPOGO_HW Hw)
{
    ULONG base, ctl;

    if (Hw->Tlmm == NULL) return FALSE;
    if (Hw->PlugConfigured) return TRUE;

    /* GPIO81: input, pull-up (dtsi:31, core.c:997-1001). */
    base = POGO_TLMM_GPIO(POGO_GPIO_PLUG);
    Hw->PlugCtlOrig = ReadReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_CTL));
    ctl = Hw->PlugCtlOrig;
    ctl &= ~((POGO_TLMM_MUX_MASK << POGO_TLMM_MUX_SHIFT) |
             (POGO_TLMM_DRV_MASK << POGO_TLMM_DRV_SHIFT) |
             POGO_TLMM_PULL_MASK | POGO_TLMM_OE);
    ctl |= 3u; /* pull-up */
    WriteReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_CTL), ctl);
    Hw->PlugConfigured = TRUE;
    return TRUE;
}

BOOLEAN PogoHwSenseInit(PPOGO_HW Hw)
{
    if (Hw->Tlmm == NULL) {
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)POGO_TLMM_PHYS;
        Hw->Tlmm = (volatile UCHAR *)MmMapIoSpaceEx(pa, POGO_TLMM_SIZE,
                                                    PAGE_READWRITE | PAGE_NOCACHE);
        if (Hw->Tlmm == NULL) {
            POGO_LOG("TLMM sense map failed\n");
            return FALSE;
        }
    }
    return PogoSenseGpioConfig(Hw);
}

VOID PogoHwSenseCleanup(PPOGO_HW Hw)
{
    if (Hw->Tlmm != NULL && Hw->PlugConfigured) {
        WriteReg32((volatile ULONG *)(Hw->Tlmm +
                   POGO_TLMM_GPIO(POGO_GPIO_PLUG) + POGO_TLMM_CTL),
                   Hw->PlugCtlOrig);
        Hw->PlugConfigured = FALSE;
    }
    if (Hw->Tlmm != NULL && !Hw->GpioConfigured) {
        MmUnmapIoSpace((PVOID)Hw->Tlmm, POGO_TLMM_SIZE);
        Hw->Tlmm = NULL;
    }
}

static BOOLEAN PogoGpioConfig(PPOGO_HW Hw)
{
    ULONG base, ctl, io;
    BOOLEAN ok = TRUE;

    /* GPIO62/63: QUP1 SE7 TX/RX, function index 1 ("qup1_se7"), 2 mA,
     * bias-disable (dtsi:81-94, Linux pinctrl-sm8650.c).  Without this the
     * SE drives no pads even when all GENI registers are programmed. */
    if (!PogoTlmmSetUartPin(Hw, POGO_GPIO_UART_TX, &Hw->TxPinCtlOrig)) ok = FALSE;
    if (!PogoTlmmSetUartPin(Hw, POGO_GPIO_UART_RX, &Hw->RxPinCtlOrig)) ok = FALSE;

    if (!PogoSenseGpioConfig(Hw)) ok = FALSE;

    /* GPIO100: output low, no pull (dtsi:33, core.c:327-344, 1017). */
    base = POGO_TLMM_GPIO(POGO_GPIO_TX_EN);
    Hw->TxEnCtlOrig = ReadReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_CTL));
    Hw->TxEnIoOrig = ReadReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_IO));
    ctl = Hw->TxEnCtlOrig;
    ctl &= ~((POGO_TLMM_MUX_MASK << POGO_TLMM_MUX_SHIFT) |
             (POGO_TLMM_DRV_MASK << POGO_TLMM_DRV_SHIFT) |
             POGO_TLMM_PULL_MASK | POGO_TLMM_OE);
    ctl |= POGO_TLMM_OE;
    io = Hw->TxEnIoOrig & ~POGO_TLMM_IO_OUT;
    WriteReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_IO), io);
    WriteReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_CTL), ctl);

    /* GPIO137: input, bias-disable (dtsi:32, 104-109). Interrupt not wired yet. */
    base = POGO_TLMM_GPIO(POGO_GPIO_WAKE);
    Hw->WakeCtlOrig = ReadReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_CTL));
    ctl = Hw->WakeCtlOrig;
    ctl &= ~((POGO_TLMM_MUX_MASK << POGO_TLMM_MUX_SHIFT) |
             (POGO_TLMM_DRV_MASK << POGO_TLMM_DRV_SHIFT) |
             POGO_TLMM_PULL_MASK | POGO_TLMM_OE);
    WriteReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_CTL), ctl);
    return ok;
}

static BOOLEAN PogoGeniInit(PPOGO_HW Hw)
{
    ULONG div;
    ULONG irqEn;

    /* U-Boot serial_msm_geni.c:477-514 and tb710bt.c:945-1033. */
    PogoSeAbortRx(Hw);
    PogoSeAbortTx(Hw);

    PogoSeWr(Hw, SE_GSI_EVENT_EN, 0u);
    PogoSeWr(Hw, SE_IRQ_EN, 0u);
    PogoSeWr(Hw, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    PogoSeWr(Hw, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFu);
    PogoSeWr(Hw, SE_GENI_CGC_CTRL, PogoSeRd(Hw, SE_GENI_CGC_CTRL) | DEFAULT_CGC_EN);
    PogoSeWr(Hw, SE_DMA_GENERAL_CFG, PogoSeRd(Hw, SE_DMA_GENERAL_CFG) | 0x0Fu);
    PogoSeWr(Hw, SE_GENI_OUTPUT_CTRL, 0x7Fu);
    PogoSeWr(Hw, SE_GENI_FORCE_DEFAULT_REG, FORCE_DEFAULT);
    PogoSeWr(Hw, SE_GENI_DMA_MODE_EN, 0u);
    PogoSeWr(Hw, SE_GENI_CLK_SEL, 0u);
    KeMemoryBarrier();

    PogoSeWr(Hw, SE_GENI_TX_PACKING_CFG0, PACKING_4X8_LSB_CFG0);
    PogoSeWr(Hw, SE_GENI_TX_PACKING_CFG1, PACKING_4X8_LSB_CFG1);
    PogoSeWr(Hw, SE_GENI_RX_PACKING_CFG0, PACKING_4X8_LSB_CFG0);
    PogoSeWr(Hw, SE_GENI_RX_PACKING_CFG1, PACKING_4X8_LSB_CFG1);
    PogoSeWr(Hw, SE_GENI_BYTE_GRAN, 0u);

    PogoSeWr(Hw, SE_UART_MANUAL_RFR, 0u);
    PogoSeWr(Hw, SE_UART_LOOPBACK_CFG, 0u);
    /* 8N1, no parity, no hardware flow control (core.c:1270-1272: CS8|CREAD|CLOCAL). */
    PogoSeWr(Hw, SE_UART_TX_TRANS_CFG, UART_CTS_MASK);
    PogoSeWr(Hw, SE_UART_RX_TRANS_CFG, 0u);
    PogoSeWr(Hw, SE_UART_TX_PARITY_CFG, 0u);
    PogoSeWr(Hw, SE_UART_RX_PARITY_CFG, 0u);
    PogoSeWr(Hw, SE_UART_TX_WORD_LEN, UART_BITS_PER_CHAR);
    PogoSeWr(Hw, SE_UART_RX_WORD_LEN, UART_BITS_PER_CHAR);
    PogoSeWr(Hw, SE_UART_TX_STOP_BIT_LEN, UART_STOP_BIT_LEN_1);
    PogoSeWr(Hw, SE_UART_RX_STALE_CNT, RX_STALE_CNT_VAL);

    div = Hw->ClockDiv ? Hw->ClockDiv : 1u;
    PogoSeWr(Hw, SE_GENI_SER_M_CLK_CFG, SER_CLK_EN | ((div & 0xFFFu) << CLK_DIV_SHIFT));
    PogoSeWr(Hw, SE_GENI_SER_S_CLK_CFG, SER_CLK_EN | ((div & 0xFFFu) << CLK_DIV_SHIFT));

    PogoSeWr(Hw, SE_GENI_RX_WATERMARK_REG, UART_RX_WM);
    PogoSeWr(Hw, SE_GENI_TX_WATERMARK_REG, UART_TX_WM);
    PogoSeWr(Hw, SE_GENI_RX_RFR_WATERMARK_REG, 8u);

    irqEn = 0x0000003Fu | M_RX_FIFO_WATERMARK_EN | M_RX_FIFO_LAST_EN | M_TX_FIFO_WATERMARK_EN;
    PogoSeWr(Hw, SE_GENI_M_IRQ_EN, irqEn);
    PogoSeWr(Hw, SE_GENI_S_IRQ_EN, 0x0C00003Fu);
    KeMemoryBarrier();

    /* Drop anything the bootloader left in the RX FIFO. */
    {
        ULONG rxStatus = PogoSeRd(Hw, SE_GENI_RX_FIFO_STATUS);
        ULONG words = rxStatus & RX_FIFO_WC_MASK;
        ULONG i;
        for (i = 0; i < words && i < 256u; i++) {
            (void)ReadReg32((volatile ULONG *)(Hw->Se + SE_GENI_RX_FIFOn));
        }
        PogoSeWr(Hw, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFu);
        PogoSeWr(Hw, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    }

    /* Arm the secondary (RX) sequencer: UART_START_READ. */
    {
        ULONG sCmd = PogoSeRd(Hw, SE_GENI_S_CMD0);
        sCmd &= ~(0x1Fu << S_OPCODE_SHIFT);
        sCmd |= (UART_START_READ << S_OPCODE_SHIFT);
        PogoSeWr(Hw, SE_GENI_S_CMD0, sCmd);
    }
    KeMemoryBarrier();
    return TRUE;
}

BOOLEAN PogoHwInit(PPOGO_HW Hw)
{
    Hw->Mapped = FALSE;
    Hw->ClocksOn = FALSE;
    Hw->ProtocolReady = FALSE;
    Hw->GpioConfigured = FALSE;

    /* Keep the TLMM sense mapping (GPIO81) across detach/reattach. */
    if (!PogoHwSenseInit(Hw)) {
        PogoHwCleanup(Hw);
        return FALSE;
    }
    {
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)POGO_UART_PHYS;
        Hw->Se = (volatile UCHAR *)MmMapIoSpaceEx(pa, POGO_UART_SIZE,
                                                  PAGE_READWRITE | PAGE_NOCACHE);
        pa.QuadPart = (LONGLONG)POGO_QUP_WRAP_PHYS;
        Hw->Wrap = (volatile UCHAR *)MmMapIoSpaceEx(pa, POGO_QUP_WRAP_SIZE,
                                                    PAGE_READWRITE | PAGE_NOCACHE);
        pa.QuadPart = (LONGLONG)POGO_GCC_PHYS;
        Hw->Gcc = (volatile UCHAR *)MmMapIoSpaceEx(pa, POGO_GCC_SIZE,
                                                   PAGE_READWRITE | PAGE_NOCACHE);
    }
    if (!Hw->Se || !Hw->Wrap || !Hw->Gcc || !Hw->Tlmm) {
        POGO_LOG("MMIO map failed se=%p wrap=%p gcc=%p tlmm=%p\n",
                 Hw->Se, Hw->Wrap, Hw->Gcc, Hw->Tlmm);
        PogoHwCleanup(Hw);
        return FALSE;
    }
    Hw->Mapped = TRUE;

    /*
     * Bring-up order after the T5/U-Boot LDO rails are already on:
     *   1) pinmux/GPIO, 2) GCC votes + SE7 RCG, 3) GENI UART registers.
     * (The firmware side owns LDO1B/LDO8B in方案 C; this driver does not
     * touch RPMh/SPMI.)
     */
    {
        BOOLEAN gpioOk = PogoGpioConfig(Hw);
        Hw->GpioConfigured = TRUE;
        if (!gpioOk) {
            POGO_LOG("Pogo GPIO/pinmux setup failed\n");
            PogoHwCleanup(Hw);
            return FALSE;
        }
    }

    /* Clock the QUP block before reading/touching SE registers. */
    Hw->Oversampling = 16u;
    if (!PogoGccVote(Hw)) {
        PogoHwCleanup(Hw);
        return FALSE;
    }

    /* QUP version selects the UART oversampling (serial_msm_geni.c:448-475). */
    {
        ULONG hwver = PogoWrapRd(Hw, WRAP_HW_VER);
        Hw->Oversampling = (hwver >= QUP_HW_VER_2_5) ? 16u : 32u;
        POGO_LOG("QUP hwver=0x%08X oversampling=%u\n", hwver, Hw->Oversampling);
    }

    /*
     * Program the real SE7 RCG (0x18770; Linux gcc-sm8650.c
     * gcc_qupv3_wrap1_s7_clk_src) before touching UART registers.  The old
     * skeleton used 0x18898, which belongs to the WRAP1 QSPI ref clock.
     */
    if (!PogoGccSetRate(Hw)) {
        PogoHwCleanup(Hw);
        return FALSE;
    }

    /*
     * Normal XBL-loaded firmware should already report UART.  Only when it
     * does not do we run the (still hardware-unvalidated) wrapper switch.
     */
    {
        ULONG fw = PogoSeRd(Hw, SE_GENI_FW_REVISION_RO);
        ULONG proto = (fw & FW_REV_PROTOCOL_MASK) >> FW_REV_PROTOCOL_SHIFT;
        POGO_LOG("SE7 se_fw=0x%08X proto=%u\n", fw, proto);
        if (proto != GENI_SE_UART_PROTO) {
            POGO_LOG("SE7 not UART (proto=%u); trying wrapper protocol select\n", proto);
            if (!PogoWrapSelectUart(Hw)) {
                POGO_LOG("SE7 wrapper protocol select failed\n");
                PogoHwCleanup(Hw);
                return FALSE;
            }
            fw = PogoSeRd(Hw, SE_GENI_FW_REVISION_RO);
            proto = (fw & FW_REV_PROTOCOL_MASK) >> FW_REV_PROTOCOL_SHIFT;
            if (proto != GENI_SE_UART_PROTO) {
                POGO_LOG("SE7 still not UART after wrapper select (proto=%u)\n", proto);
                PogoHwCleanup(Hw);
                return FALSE;
            }
        } else {
            POGO_LOG("SE7 already in UART mode; wrapper switch not needed\n");
        }
        if (PogoSeRd(Hw, SE_GENI_IF_DISABLE_RO) & FIFO_IF_DISABLE) {
            POGO_LOG("SE7 FIFO interface disabled (IF_DISABLE_RO=0x%08X)\n",
                     PogoSeRd(Hw, SE_GENI_IF_DISABLE_RO));
            PogoHwCleanup(Hw);
            return FALSE;
        }
    }

    if (!PogoGeniInit(Hw)) {
        PogoHwCleanup(Hw);
        return FALSE;
    }

    Hw->ProtocolReady = TRUE;
    POGO_LOG("SE7 UART ready at %u baud, div=%u\n", POGO_UART_BAUD, Hw->ClockDiv);
    return TRUE;
}

VOID PogoHwCleanup(PPOGO_HW Hw)
{
    if (Hw->Tlmm != NULL && Hw->GpioConfigured) {
        PogoGpioRestore(Hw);
    }
    if (Hw->Se != NULL) { MmUnmapIoSpace((PVOID)Hw->Se, POGO_UART_SIZE); Hw->Se = NULL; }
    if (Hw->Wrap != NULL) { MmUnmapIoSpace((PVOID)Hw->Wrap, POGO_QUP_WRAP_SIZE); Hw->Wrap = NULL; }
    if (Hw->Gcc != NULL) { MmUnmapIoSpace((PVOID)Hw->Gcc, POGO_GCC_SIZE); Hw->Gcc = NULL; }
    Hw->Mapped = FALSE;
    Hw->ProtocolReady = FALSE;
    Hw->ClocksOn = FALSE;
    Hw->GpioConfigured = FALSE;
}

BOOLEAN PogoHwPlugPresent(PPOGO_HW Hw)
{
    ULONG base, level;
    if (Hw->Tlmm == NULL) return FALSE;
    base = POGO_TLMM_GPIO(POGO_GPIO_PLUG);
    level = ReadReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_IO)) & POGO_TLMM_IO_IN;
    /* Linux core.c:744-753: plug_gpio == 0 means "near" / attached. */
    return (level == 0) ? TRUE : FALSE;
}

VOID PogoHwTxEnable(PPOGO_HW Hw, BOOLEAN Enable)
{
    ULONG base, io;
    if (Hw->Tlmm == NULL) return;
    base = POGO_TLMM_GPIO(POGO_GPIO_TX_EN);
    io = ReadReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_IO));
    if (Enable) {
        io |= POGO_TLMM_IO_OUT;
    } else {
        io &= ~POGO_TLMM_IO_OUT;
    }
    WriteReg32((volatile ULONG *)(Hw->Tlmm + base + POGO_TLMM_IO), io);
}

ULONG PogoHwRead(PPOGO_HW Hw, UCHAR *Buf, ULONG Cap)
{
    ULONG status, words, total, got, i;
    volatile ULONG *fifo;

    if (Hw->Se == NULL || Buf == NULL || Cap == 0) return 0;

    status = PogoSeRd(Hw, SE_GENI_RX_FIFO_STATUS);
    words = status & RX_FIFO_WC_MASK;
    if (words == 0) {
        /* Re-arm RX if the previous command has completed. */
        if ((PogoSeRd(Hw, SE_GENI_STATUS) & S_STATUS_CMD_ACTIVE) == 0) {
            ULONG sCmd = PogoSeRd(Hw, SE_GENI_S_CMD0);
            sCmd &= ~(0x1Fu << S_OPCODE_SHIFT);
            sCmd |= (UART_START_READ << S_OPCODE_SHIFT);
            PogoSeWr(Hw, SE_GENI_S_CMD0, sCmd);
        }
        return 0;
    }

    total = words * BYTES_PER_FIFO_WORD;
    if (status & RX_LAST) {
        ULONG lastLen = (status & RX_LAST_BYTE_VALID_MASK) >> RX_LAST_BYTE_VALID_SHIFT;
        if (lastLen == 0) lastLen = BYTES_PER_FIFO_WORD;
        total = (words - 1u) * BYTES_PER_FIFO_WORD + lastLen;
    }

    fifo = (volatile ULONG *)(Hw->Se + SE_GENI_RX_FIFOn);
    got = 0;
    for (i = 0; i < words; i++) {
        ULONG v = ReadReg32(fifo);
        ULONG j;
        for (j = 0; j < BYTES_PER_FIFO_WORD; j++) {
            if (got >= total) break;
            if (got < Cap) {
                Buf[got] = (UCHAR)((v >> (8u * j)) & 0xFFu);
            }
            got++;
        }
    }
    got = (got < Cap) ? got : Cap;

    {
        ULONG sStatus = PogoSeRd(Hw, SE_GENI_S_IRQ_STATUS);
        PogoSeWr(Hw, SE_GENI_S_IRQ_CLEAR, sStatus);
        if (sStatus & (S_CMD_FAILURE_EN | S_CMD_ABORT_EN | S_CMD_OVERRUN_EN |
                       S_ILLEGAL_CMD_EN)) {
            PogoSeAbortRx(Hw);
        }
    }
    KeMemoryBarrier();
    return got;
}

BOOLEAN PogoHwWrite(PPOGO_HW Hw, const UCHAR *Buf, ULONG Len)
{
    ULONG i;

    if (Hw->Se == NULL || Buf == NULL) return FALSE;

    for (i = 0; i < Len; i++) {
        ULONG st = 0, tries;
        BOOLEAN done = FALSE;

        PogoSeWr(Hw, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
        PogoSeWr(Hw, SE_UART_TX_TRANS_LEN, 1u);
        PogoSeWr(Hw, SE_GENI_M_CMD0, UART_START_TX << M_OPCODE_SHIFT);

        for (tries = 0; tries < 100000u; tries++) {
            st = PogoSeRd(Hw, SE_GENI_M_IRQ_STATUS);
            if (st & M_TX_FIFO_WATERMARK_EN) break;
            KeStallExecutionProcessor(10);
        }
        if ((st & M_TX_FIFO_WATERMARK_EN) == 0) {
            PogoSeAbortTx(Hw);
            return FALSE;
        }
        PogoSeWr(Hw, SE_GENI_TX_FIFOn, Buf[i]);
        PogoSeWr(Hw, SE_GENI_M_IRQ_CLEAR, M_TX_FIFO_WATERMARK_EN);

        for (tries = 0; tries < 100000u; tries++) {
            st = PogoSeRd(Hw, SE_GENI_M_IRQ_STATUS);
            if (st & (M_CMD_DONE_EN | M_ERROR_BITS)) break;
            KeStallExecutionProcessor(10);
        }
        done = (st & M_CMD_DONE_EN) != 0;
        PogoSeWr(Hw, SE_GENI_M_IRQ_CLEAR, st);
        if (!done) {
            PogoSeAbortTx(Hw);
            return FALSE;
        }
    }
    KeMemoryBarrier();
    return TRUE;
}
