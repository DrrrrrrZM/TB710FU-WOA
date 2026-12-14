/*
 * tb710aud_hw.c - Lenovo TB710FU (SM8650 / Snapdragon 8 Gen 3) audio hardware engine.
 *
 * Ported from the working SM8550 (Samsung S23) driver drivers/s23audio/s23aud_hw.c. What changed:
 *   - The transport is gone: no SMEM/GLINK/IPCC parsing, no ADSP PIL, no RPMh/AOSS QMP, no SMC.
 *     tb710batt.sys owns the GPR channel and exposes \??\TB710ADSP with TB710_IOCTL_GPR_SEND
 *     (work/woa-audio/DESIGN.md section 4); every AudioReach/PRM command goes through it.
 *   - SoC moved to SM8650: GENI I2C SE moved to i2c_hub_4 (0x00990000) with the SM8650 GCC
 *     bit/register numbers, TLMM pins are the board's real ones, APPS-SMMU SID list is a table
 *     because the SM8650 SIDs are not known yet.
 *   - Hardware endpoint is SECONDARY_TDM_RX_0 (MODULE_ID_TDM_SINK) instead of I2S_SINK, with the
 *     exact PARAM_ID_TDM_INTF_CFG layout the board's ADSP firmware expects
 *     (scx-build sound/soc/qcom/qdsp6/audioreach.c: tb710fu_tdm_intf_cfg).
 *   - Two CS35L43 became four Awinic AW88461 on TDM slots 0..3, register tables generated from
 *     the stock ACF file by tools/acf2regs.py (never hand-transcribed).
 *   - Topology volume drives ADSP PARAM_ID_GAIN on WR_SHARED_MEM_EP; the amps stay at a fixed
 *     ACF safe level.
 *
 * Every hardware write path logs through a stable prefix ([HW] [GPR] [TDM] [SMMU] [AW] [RT]).
 */
#include <ntddk.h>
#include "tb710aud_hw.h"
#include "tb710mic_hw.h"
#include "aw88461_acf_regs.h"
#include <stdarg.h>
#include <stdio.h>

/* ============================================================================
 * SM8650 physical map. Everything about SMEM/IPCC/PIL went away with the transport.
 * ========================================================================== */
#define PA_GCC_BASE             0x00100000ULL
#define SZ_GCC                  0x00060000U
#define PA_TLMM_BASE            0x0F100000ULL
#define SZ_TLMM                 0x00100000U
#define PA_APPS_SMMU            0x15000000ULL
#define SZ_APPS_SMMU            0x00100000U
#define AUDIO_SMMU_SID_BITS     (1ULL << 32)

/* GENI SE for i2c_hub_4 = i2c@990000 (sm8650.dtsi). Clock numbers from clk/qcom/gcc-sm8650.c:
 *   gcc_qupv3_i2c_s4_clk      enable 0x52008 BIT(14), halt 0x17074, rcg 0x17078
 *   gcc_qupv3_i2c_core_clk    enable 0x52008 BIT(8),  halt 0x23004
 *   gcc_qupv3_i2c_s_ahb_clk   enable 0x52008 BIT(7),  halt 0x23000
 * Pins (SDA/SCL) = gpio72/gpio73, function i2chub0_se4 = func 1 (pinctrl-sm8650.c). */
#define PA_I2C_HUB_SE4_BASE     0x00990000ULL
#define SZ_SE                   0x00004000U
#define GCC_QUPV3_I2C_VOTE      0x52008U
#define GCC_VOTE_SE4_BIT        (1U << 14)
#define GCC_VOTE_CORE_BIT       (1U << 8)
#define GCC_VOTE_AHB_BIT        (1U << 7)
#define GCC_SE4_HALT_REG        0x17074U
#define GCC_SE4_RCG_CMD_REG     0x17078U
#define GCC_QUPV3_CORE_HALT_REG 0x23004U
#define GCC_QUPV3_AHB_HALT_REG  0x23000U
#define TLMM_I2C_SDA            72U
#define TLMM_I2C_SCL            73U

/* TDM pins: sm8650-lenovo-tb710fu-kshim.dts gpio121 sck / gpio122 data0 / gpio123 ws /
 * gpio124 data1, all function i2s1_* = func 1 in pinctrl-sm8650.c. */
#define TLMM_TDM_PINS           121U
#define TLMM_TDM_PIN_COUNT      4U
#define TLMM_TDM_FUNC_SEL       1U

/* TLMM register layout (pinctrl-sm8650.c PC_GPIO): CTL at 0x1000*n (mux_bit 2, pull_bit 0,
 * drv_bit 6, oe_bit 9, egpio_present 11, egpio_enable 12 [1=APPS owns pin, 0=remote egpio]),
 * IO at CTL+4 (in_bit 0, out_bit 1). */
#define TLMM_CTL(p)             ((p) * 0x1000U)
#define TLMM_MUX_MASK           (0x7U << 2)
#define TLMM_PULL_MASK          0x3U
#define TLMM_EGPIO_PRESENT      (1U << 11)
#define TLMM_EGPIO_EN           (1U << 12)
#define TLMM_OE                 (1U << 9)
#define TLMM_OUT                (1U << 1)

/* Amplifier reset lines (stock DTS reset-gpios: amp0 gpio9, amp1 gpio8, amp2 gpio2, amp3 gpio60;
 * active-low RSTN: drive 0 to assert reset, 1 to release). */
static const ULONG g_AwResetGpio[TB710_AMP_COUNT] = { 9U, 8U, 2U, 60U };
static const UCHAR g_AwAddr7[TB710_AMP_COUNT] = { 0x34U, 0x35U, 0x36U, 0x37U };

/* ============================================================================
 * GENI I2C (offsets are GENI-IP generic; unchanged from the donor)
 * ========================================================================== */
#define GENI_FORCE_DEFAULT_REG  0x020U
#define GENI_OUTPUT_CTRL        0x024U
#define GENI_CGC_CTRL           0x028U
#define SE_GENI_STATUS          0x040U
#define GENI_SER_M_CLK_CFG      0x048U
#define SE_GENI_CLK_SEL         0x07CU
#define SE_GENI_BYTE_GRAN       0x254U
#define SE_GENI_DMA_MODE_EN     0x258U
#define SE_GENI_TX_PACKING_CFG0 0x260U
#define SE_GENI_TX_PACKING_CFG1 0x264U
#define SE_I2C_TX_TRANS_LEN     0x26CU
#define SE_I2C_RX_TRANS_LEN     0x270U
#define SE_I2C_SCL_COUNTERS     0x278U
#define SE_GENI_RX_PACKING_CFG0 0x284U
#define SE_GENI_RX_PACKING_CFG1 0x288U
#define SE_GENI_M_CMD0          0x600U
#define SE_GENI_M_CMD_CTRL_REG  0x604U
#define SE_GENI_M_IRQ_STATUS    0x610U
#define SE_GENI_M_IRQ_CLEAR     0x618U
#define SE_GENI_S_IRQ_CLEAR     0x648U
#define SE_GENI_TX_FIFOn        0x700U
#define SE_GENI_RX_FIFOn        0x780U
#define SE_GENI_RX_FIFO_STATUS  0x804U
#define SE_GENI_TX_WATERMARK    0x80CU
#define SE_GENI_RX_WATERMARK    0x810U
#define SE_DMA_TX_IRQ_CLR       0xC44U
#define SE_DMA_RX_IRQ_CLR       0xD44U
#define SE_GSI_EVENT_EN         0xE18U
#define SE_IRQ_EN               0xE1CU
#define SE_DMA_GENERAL_CFG      0xE30U
#define M_GENI_CMD_ACTIVE       (1U << 0)
#define M_GENI_CMD_ABORT        (1U << 1)
#define M_CMD_DONE_EN           (1U << 0)
#define M_I2C_ERR_MASK          ((1U << 1) | (1U << 2) | (1U << 3) | (1U << 5) | \
                                 (1U << 9) | (1U << 10) | (1U << 12) | (1U << 13))
#define I2C_OP_WRITE            1U
#define I2C_OP_READ             2U
#define I2C_STOP_STRETCH        (1U << 2)   /* hold bus (no STOP) for repeated-START; 0 emits STOP */
#define I2C_SLV_ADDR_SHFT       9U
#define PACKING_4X8_MSB_CFG0    0x0007F8FEU
#define PACKING_4X8_MSB_CFG1    0x000FFEFEU
#define I2C_100K_SER_M_CLK_CFG  ((7U << 4) | 1U)
#define I2C_100K_SCL_COUNTERS   ((10U << 20) | (11U << 10) | 26U)

/* ============================================================================
 * GPR / AudioReach / PRM wire IDs (unchanged from the donor except the TDM endpoint)
 * ========================================================================== */
#define GPR_DOMAIN_ADSP             2U
#define GPR_DOMAIN_APPS             3U
#define APM_MODULE_INSTANCE_ID      0x00000001U
#define PRM_MODULE_INSTANCE_ID      0x00000002U
#define CLIENT_GPR_PORT             0x00002000U
/* APM graph/lifecycle commands come from the APM module iid, not from a client port:
 * GPR_APM_MODULE_IID = 1 in include/dt-bindings/soc/qcom,gpr.h, and both the kernel
 * (audioreach_alloc_apm_cmd_pkt) and the s23 donor use it as the source port. */
#define GPR_APM_MODULE_IID          0x00000001U

#define GPR_IBASIC_RSP_RESULT              0x02001005U
#define APM_CMD_GET_SPF_STATE              0x01001021U
#define APM_CMD_RSP_GET_SPF_STATE          0x02001007U
#define APM_CMD_GRAPH_OPEN                 0x01001000U
#define APM_CMD_GRAPH_PREPARE              0x01001001U
#define APM_CMD_GRAPH_START                0x01001002U
#define APM_CMD_GRAPH_STOP                 0x01001003U
#define APM_CMD_GRAPH_CLOSE                0x01001004U
#define APM_CMD_SET_CFG                    0x01001006U
#define APM_CMD_SHARED_MEM_MAP_REGIONS     0x0100100CU
#define APM_CMD_RSP_SHARED_MEM_MAP_REGIONS 0x02001001U
#define APM_CMD_SHARED_MEM_UNMAP_REGIONS   0x0100100DU

#define PRM_CMD_REQUEST_HW_RSC      0x0100100FU
#define PRM_CMD_RELEASE_HW_RSC      0x01001010U
#define PRM_CMD_RSP_REQUEST_HW_RSC  0x02001002U
#define PRM_CMD_RSP_RELEASE_HW_RSC  0x02001003U
#define PARAM_ID_RSC_LPASS_CORE     0x0800102BU   /* PRM module clock-id gate (SM8550 wording) */
#define PARAM_ID_RSC_HW_CORE        0x08001032U   /* SM8650 kernel q6prm.c: core vote lives here */
#define PARAM_ID_RSC_AUDIO_HW_CLK   0x0800102CU

#define APM_PARAM_ID_CONTAINER_CONFIG 0x08001000U
#define APM_PARAM_ID_SUB_GRAPH_CONFIG 0x08001001U
#define APM_PARAM_ID_MODULE_LIST      0x08001002U
#define APM_PARAM_ID_MODULE_PROP      0x08001003U
#define APM_PARAM_ID_MODULE_CONN      0x08001004U
#define APM_PARAM_ID_SUB_GRAPH_LIST   0x08001005U
#define APM_PARAM_ID_GAIN             0x08001006U
#define APM_SG_PROP_PERF_MODE         0x0800100EU
#define APM_SG_PROP_DIRECTION         0x0800100FU
#define APM_SG_PROP_SCENARIO_ID       0x08001010U
#define APM_CONT_PROP_CAP_LIST        0x08001011U
#define APM_CONT_PROP_GRAPH_POS       0x08001012U
#define APM_CONT_PROP_STACK_SIZE      0x08001013U
#define APM_CONT_PROP_PROC_DOMAIN     0x08001014U
#define APM_CONTAINER_TYPE_ID_SC      0x0B001000U
#define APM_CONTAINER_TYPE_ID_GC      0x0B001001U
#define APM_MOD_PROP_PORT_INFO        0x08001015U

#define MODULE_ID_WR_SHARED_MEM_EP    0x07001000U
#define MODULE_ID_PCM_CNV             0x07001003U
#define MODULE_ID_PCM_DEC             0x07001005U
#define MODULE_ID_SH_MEM_PULL_MODE    0x07001006U   /* hardware circular DMA ring (zero GPR streaming) */
#define MODULE_ID_TDM_SINK            0x0700100EU   /* SECONDARY_TDM_RX_0 */
#define MODULE_ID_MFC                 0x07001015U   /* 2ch -> 4ch {FL,FR,FL,FR} upmix */
#define PARAM_ID_PCM_OUTPUT_FORMAT_CFG 0x08001008U
#define PARAM_ID_SH_MEM_PULL_PUSH_MODE_CFG 0x0800100AU
#define PARAM_ID_MEDIA_FORMAT          0x0800100CU
#define PARAM_ID_HW_EP_MF_CFG          0x08001017U
#define PARAM_ID_HW_EP_FS_FACTOR       0x08001018U
#define PARAM_ID_TDM_INTF_CFG          0x0800101BU
#define PARAM_ID_MFC_OUTPUT_MEDIA_FORMAT 0x08001024U
#define DATA_FORMAT_FIXED_POINT        1U
#define MEDIA_FMT_ID_PCM               0x09001000U
#define DATA_CMD_WR_SH_MEM_EP_DATA_BUFFER_V2   0x0400100AU
#define DATA_CMD_RSP_WR_SH_MEM_EP_DATA_DONE_V2 0x05001004U

#define SG_STREAM_ID   0x00004001U
#define SG_DEV_ID      0x00004002U
#define CONT_STREAM_ID 0x00005001U
#define CONT_DEV_ID    0x00005002U
#define MIID_WR_SHMEM  0x00006001U
#define MIID_PCM_DEC   0x00006002U
#define MIID_PCM_CNV   0x00006003U
#define MIID_MFC       0x00006004U
#define MIID_TDM_SINK  0x00006010U
#define POS_BUF_SIZE   4096U

/* Capture graph IDs (single subgraph + single container: CODEC_DMA_SOURCE -> PCM_ENC -> SH_MEM_PUSH_MODE) */
#define SG_CAP_ID          0x00004012U
#define CONT_CAP_ID        0x00005012U
#define MIID_CAP_DMA_SRC   0x00006020U
#define MIID_CAP_PCM_ENC   0x00006021U
#define MIID_CAP_PUSH_SHM  0x00006022U

#define TB710_RES_PLAYBACK 0x01U
#define TB710_RES_CAPTURE  0x02U

typedef struct _AR_SHMEM_POS_BUF {
    volatile uint32_t FrameCounter;
    volatile uint32_t Index;
    volatile uint32_t TimestampUsLo;
    volatile uint32_t TimestampUsHi;
} AR_SHMEM_POS_BUF;

/* TDM endpoint: 8 x 32-bit frame, slots 0..3, internal sync, lpaif 0 / intf 1. */
#define TDM_LPAIF_TYPE            0U
#define TDM_INTF_IDX              1U
#define TDM_SYNC_SRC              1U
#define TDM_SLOT_MASK             0xFU
#define TDM_SLOTS_PER_FRAME       8U
#define TDM_SLOT_WIDTH            32U
#define TDM_EP_CHANNELS           4U    /* slots 0..3, one per AW88461 */
#define TDM_EP_BITS               32U

/* PRM audio clock: Q6PRM_LPASS_CLK_ID_SEC_MI2S_IBIT (q6prm.h) drives LPAIF interface 1.
 * Bit clock for one 8-slot, 32-bit frame at 48 kHz:
 *     8 slots * 32 bit * 48000 Hz = 12,288,000 Hz
 * Both id and rate are overridable (TdmClkId / TdmClkHz) because SM8650's LPAIF could take the
 * TDM bit clock from a different generator or expect the 2-channel 32-bit rate (1,536,000). */
#define TB710_TDM_CLK_ID_DEFAULT  0x102U
#define TB710_TDM_CLK_HZ_DEFAULT  12288000U
#define TB710_LPASS_CORE_ID       1U

/* APPS-SMMU identity mapping for the audio DMA ring. The donor's SM8550 list is the default;
 * SM8650 SIDs are NOT verified yet, so every mapping attempt is logged and the first SID can be
 * overridden with HKLM\...\Services\tb710audio\Parameters\SidOverride. */
typedef struct _TB710_SMMU_SID {
    uint32_t Sid;
    uint32_t Mask;
} TB710_SMMU_SID;

static const TB710_SMMU_SID g_Tb710SmmuSids[] = {
    { 0x1001U, 0x0080U },   /* LPAIF (SM8550 donor default) */
    { 0x1061U, 0x0000U },   /* LPASS general (SM8550 donor default) */
};
#define TB710_SMMU_SID_COUNT (sizeof(g_Tb710SmmuSids) / sizeof(g_Tb710SmmuSids[0]))

/* ============================================================================
 * AW88461 register map / bit meanings (sound/soc/codecs/aw88461.c, PID 0x2308)
 * ========================================================================== */
#define AW88461_REG_ID          0x00U
#define AW88461_REG_SYSST       0x01U
#define AW88461_REG_SYSINTM     0x03U
#define AW88461_REG_SYSCTRL     0x04U
#define AW88461_REG_SYSCTRL2    0x05U
#define AW88461_REG_NGCTRL3     0x5EU
#define AW88461_CHIP_ID         0x2308U
#define AW88461_SOFT_RESET      0x55AAU
#define AW88461_PWDN            (1U << 0)
#define AW88461_AMPPD           (1U << 1)
#define AW88461_HMUTE           (1U << 8)
#define AW88461_TXEN            (1U << 13)
#define AW88461_ULS_HMUTE       (1U << 15)
#define AW88461_VOLUME          0x3FFU              /* GENMASK(9, 0) */
#define AW88461_PLL_LOCK        ((1U << 4) | (1U << 0))
#define AW88461_BOOST_READY     (1U << 9)
#define AW88461_SWITCHING       (1U << 8)
#define AW88461_FAULTS          ((1U << 14) | (1U << 11) | (1U << 5) | (1U << 3) | (1U << 1))
#define AW88461_NOISE_GATE      (1U << 0)

/* Factory calibration & acoustic balance from persist.img + HyperOS (tb-audio-init):
 *   - /factory/audio/aw_cali_f0.bin: 2133, 2073 Hz (tweeters amp0/1 @0x34/0x35),
 *                                     578,  594 Hz (woofers  amp2/3 @0x36/0x37).
 *     HyperOS attenuates tweeters by +10 steps (~-0.94 dB) relative to woofers.
 *   - /factory/audio/aw_cali.bin: Re = 6629, 6688, 6659, 6818 mOhm.
 *     Power-equalization trim 10*log10(Re_max/Re_i) / 0.0940625 dB -> +1, +1, +1, +0 steps.
 * Without Awinic's closed-source ADSP I/V thermal protection, apply a default -3.0 dB (32-step)
 * safety ceiling (halves peak voice-coil heat & cuts excursion 30%), overridable via registry
 * Parameters\AmpExtraAtten. */
static const uint32_t g_AwTuneOffset[TB710_AMP_COUNT] = { 11U, 11U, 1U, 0U };
#define TB710_AMP_SAFETY_ATTEN_DEFAULT 32U

/* ntddk.h does not declare this one; ntoskrnl.exe exports it (checked in the generated .def). */
NTSYSAPI NTSTATUS NTAPI ZwWaitForSingleObject(HANDLE Handle, BOOLEAN Alertable, PLARGE_INTEGER Timeout);

/* ============================================================================
 * Bounded logger -> C:\Windows\tb710audio.log
 * ========================================================================== */
#define LOG_CAP 32768U
/* aligned(8): every one of these is touched with a single 32/64-bit access; the COFF section
 * alignment clang picks for a mixed char/number group is not enough for lld's LDR/STR check. */
static KSPIN_LOCK g_logLock __attribute__((aligned(8)));
static BOOLEAN    g_logLockInit __attribute__((aligned(8))) = FALSE;
static char       g_logBuf[LOG_CAP] __attribute__((aligned(8)));
static ULONG      g_logPos __attribute__((aligned(8))) = 0U;

static VOID LogAppendLocked(const char *s) {
    while (*s && g_logPos < LOG_CAP - 1U) {
        g_logBuf[g_logPos++] = *s++;
    }
    g_logBuf[g_logPos] = 0;
}

VOID Tb710AudLogFmt(const char *fmt, ...) {
    char tmp[320];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf(tmp, sizeof(tmp) - 1U, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    tmp[sizeof(tmp) - 1U] = 0;

    if (g_logLockInit) {
        KIRQL irql;
        KeAcquireSpinLock(&g_logLock, &irql);
        if (g_logPos + (ULONG)n >= LOG_CAP - 64U) {
            ULONG half = LOG_CAP / 2U;
            RtlMoveMemory(g_logBuf, g_logBuf + half, g_logPos - half);
            g_logPos -= half;
        }
        LogAppendLocked(tmp);
        KeReleaseSpinLock(&g_logLock, irql);
    }
}

VOID Tb710AudLogFlush(VOID) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !g_logLockInit) return;
    char *copy = (char *)ExAllocatePool2(POOL_FLAG_NON_PAGED, LOG_CAP, TB710_AUDIO_TAG);
    if (!copy) return;

    ULONG len;
    KIRQL irql;
    KeAcquireSpinLock(&g_logLock, &irql);
    len = g_logPos;
    if (len > 0U) RtlCopyMemory(copy, g_logBuf, len);
    KeReleaseSpinLock(&g_logLock, irql);

    if (len > 0U) {
        UNICODE_STRING u;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK isb;
        HANDLE fh = NULL;
        RtlInitUnicodeString(&u, L"\\??\\C:\\Windows\\tb710audio.log");
        InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (NT_SUCCESS(ZwCreateFile(&fh, GENERIC_WRITE | SYNCHRONIZE, &oa, &isb, NULL,
                                    FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0))) {
            (void)ZwWriteFile(fh, NULL, NULL, NULL, &isb, copy, len, NULL, NULL);
            ZwClose(fh);
        }
    }
    ExFreePoolWithTag(copy, TB710_AUDIO_TAG);
}

/* ============================================================================
 * MMIO / packing helpers
 * ========================================================================== */
static VOID SleepMs(ULONG ms) {
    LARGE_INTEGER li;
    li.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &li);
}

static ULONG Tb710AudReadRegDword(PCWSTR ValName, ULONG DefaultVal) {
    UNICODE_STRING uk, uv;
    OBJECT_ATTRIBUTES oa;
    HANDLE hk = NULL;
    ULONG val = DefaultVal;
    UCHAR kvBuf[64];
    ULONG rlen = 0U;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !ValName) return val;
    RtlInitUnicodeString(&uk, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\tb710audio\\Parameters");
    InitializeObjectAttributes(&oa, &uk, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&hk, KEY_READ, &oa))) return val;
    RtlInitUnicodeString(&uv, ValName);
    if (NT_SUCCESS(ZwQueryValueKey(hk, &uv, KeyValuePartialInformation, kvBuf, sizeof(kvBuf), &rlen))) {
        KEY_VALUE_PARTIAL_INFORMATION *kv = (KEY_VALUE_PARTIAL_INFORMATION *)kvBuf;
        if (kv->Type == REG_DWORD && kv->DataLength >= sizeof(ULONG)) {
            RtlCopyMemory(&val, kv->Data, sizeof(ULONG));
        }
    }
    ZwClose(hk);
    return val;
}

static volatile uint8_t *MapIo(uint64_t pa, SIZE_T sz) {
    PHYSICAL_ADDRESS p;
    p.QuadPart = (LONGLONG)pa;
    return (volatile uint8_t *)MmMapIoSpaceEx(p, sz, PAGE_READWRITE | PAGE_NOCACHE);
}

static VOID UnmapIo(volatile uint8_t **pp, SIZE_T sz) {
    if (pp && *pp) {
        MmUnmapIoSpace((PVOID)*pp, sz);
        *pp = NULL;
    }
}

static uint32_t Rd32(const volatile uint8_t *b, uint32_t o) {
    KeMemoryBarrier();
    return *(const volatile uint32_t *)(b + o);
}

static VOID Wr32(volatile uint8_t *b, uint32_t o, uint32_t v) {
    KeMemoryBarrier();
    *(volatile uint32_t *)(b + o) = v;
    KeMemoryBarrier();
}

static BOOLEAN PollMaskMs(const volatile uint8_t *b, uint32_t off, uint32_t mask, uint32_t expect, ULONG ms) {
    ULONG tries = ms * 10U + 1U;
    for (ULONG t = 0; t < tries; t++) {
        if ((Rd32(b, off) & mask) == expect) return TRUE;
        KeStallExecutionProcessor(100U);
    }
    return FALSE;
}

static uint32_t Le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t PutU32(uint8_t *p, uint32_t off, uint32_t v) {
    RtlCopyMemory(p + off, &v, 4);
    return off + 4U;
}
static uint32_t PutU16(uint8_t *p, uint32_t off, uint16_t v) {
    RtlCopyMemory(p + off, &v, 2);
    return off + 2U;
}
static uint32_t PutProp(uint8_t *p, uint32_t off, uint32_t id, uint32_t val) {
    off = PutU32(p, off, id);
    off = PutU32(p, off, 4U);
    return PutU32(p, off, val);
}

static VOID LockMutex(PKMUTEX m) {
    (void)KeWaitForSingleObject(m, Executive, KernelMode, FALSE, NULL);
}
static VOID UnlockMutex(PKMUTEX m) {
    (void)KeReleaseMutex(m, FALSE);
}

/* ============================================================================
 * Context
 * ========================================================================== */
typedef struct _APPS_SMMU_AUDIO_CTX {
    volatile uint8_t *smmu;
    uint32_t pgSize;
    uint32_t cbBase;
    uint32_t cbIdx;
    uint32_t s0;
    uint32_t s1;
    uint32_t sid[2];
    uint32_t origS2cr0;
    uint32_t origS2cr1;
    BOOLEAN  active;
} APPS_SMMU_AUDIO_CTX;

struct _TB710_AUD_HW {
    KMUTEX              CtrlLock;      /* graph/stream state */
    KMUTEX              AmpLock;       /* amplifier I2C + hardware volume/mute */
    KSPIN_LOCK          EventLock;
    KSPIN_LOCK          PosLock;       /* protects ADSP pull-mode position accumulation */

    volatile uint8_t   *Gcc;
    volatile uint8_t   *Tlmm;
    volatile uint8_t   *Se;
    volatile uint8_t   *LpiTlmm;
    volatile uint8_t   *VaMacro;
    volatile uint8_t   *TxMacro;
    volatile uint8_t   *SwrTx;

    /* \??\TB710ADSP GPR transport owned by tb710batt.sys */
    HANDLE              AdspHandle;
    BOOLEAN             AdspOpen;
    BOOLEAN             SpfReady;
    uint32_t            RspOpcode;
    uint32_t            RspStatus;
    uint32_t            RspPayLen;
    uint8_t             RspPay[256];

    APPS_SMMU_AUDIO_CTX Smmu;
    uint32_t            SmmuUsers;
    uint32_t            LpassCoreUsers;
    BOOLEAN             ClocksOn;
    BOOLEAN             GraphOpen;
    BOOLEAN             AmpsPowered;
    BOOLEAN             AmpsPresent;
    uint8_t             AmpMask;        /* bit i = amp i (0x34+i) identified */
    ULONG               AmpFraming;     /* AW_FRAME_* detected at probe */
    uint32_t            AmpTxEn[TB710_AMP_COUNT];
    uint32_t            AmpVol[TB710_AMP_COUNT];
    uint32_t            MemHandle;
    uint32_t            PosMemHandle;
    AR_SHMEM_POS_BUF   *PosVa;          /* 4 KB MmNonCached ADSP position buffer */
    ULONGLONG           PosPa;
    ULONGLONG           PosDmaAddr;
    ULONG               SidOverride;
    ULONG               TdmClkId;
    ULONG               TdmClkHz;
    ULONG               AmpExtraAtten;  /* safety headroom in AW88461 steps (default 32 = -3 dB) */

    /* Attached WaveRT ring buffer */
    uint8_t            *RingVa;
    ULONGLONG           RingPa;
    ULONGLONG           DspDmaAddr;
    uint32_t            RingSize;
    uint32_t            AllocSize;
    uint32_t            NotifyCount;
    uint32_t            PeriodBytes;
    uint32_t            FifoBytes;
    uint32_t            BytesPerMs;
    uint32_t            HostBits;

    /* Volume & mute state (ch 0 = left, ch 1 = right) */
    LONG                VolFixedDb[2];
    BOOLEAN             Muted[2];

    /* Real-time notification thread (1 ms high-res timer reading ADSP pull-mode PosVa) */
    HANDLE              PumpThreadHandle;
    PEX_TIMER           PumpTimer;
    BOOLEAN             PumpHighResTimer;
    KEVENT              PumpWakeEvent;
    KEVENT              PumpTickEvent;
    KEVENT              PumpStopEvent;
    KEVENT              PumpIdleEvent;
    volatile LONG       PumpTerminate;
    volatile LONG       StreamActive;
    volatile LONG       StreamStopReq;

    LONGLONG            CompletedBytes;
    uint32_t            LastPosIndex;
    uint32_t            LastFrameCounter;
    LARGE_INTEGER       QpcFreq;

    PKEVENT             NotifyEvents[TB710_MAX_NOTIFY_EVENTS];

    /* Microphone capture engine (WCD9395 + SoundWire TX + LPASS TX Macro + SH_MEM_PUSH_MODE) */
    TB710_MIC_CTX       Mic;
    BOOLEAN             CapGraphOpen;
    uint32_t            CapMemHandle;
    uint32_t            CapPosMemHandle;
    AR_SHMEM_POS_BUF   *CapPosVa;
    ULONGLONG           CapPosPa;
    ULONGLONG           CapPosDmaAddr;
    uint8_t            *CapRingVa;
    ULONGLONG           CapRingPa;
    ULONGLONG           CapDspDmaAddr;
    uint32_t            CapRingSize;
    uint32_t            CapAllocSize;
    uint32_t            CapNotifyCount;
    uint32_t            CapPeriodBytes;
    uint32_t            CapFifoBytes;
    uint32_t            CapBytesPerMs;
    LONG                CapVolFixedDb[2];
    BOOLEAN             CapMuted[2];
    LONG                MicDigGainOffset;
    KSPIN_LOCK          CapEventLock;
    KSPIN_LOCK          CapPosLock;
    HANDLE              CapPumpThreadHandle;
    PEX_TIMER           CapPumpTimer;
    KEVENT              CapPumpWakeEvent;
    KEVENT              CapPumpTickEvent;
    KEVENT              CapPumpStopEvent;
    KEVENT              CapPumpIdleEvent;
    volatile LONG       CapPumpTerminate;
    volatile LONG       CapStreamActive;
    volatile LONG       CapStreamStopReq;
    LONGLONG            CapWriteBytes;
    uint32_t            CapLastPosIndex;
    uint32_t            CapLastFrameCounter;
    PKEVENT             CapNotifyEvents[TB710_MAX_NOTIFY_EVENTS];
};

/* ============================================================================
 * GPR client over \??\TB710ADSP (DESIGN.md section 4)
 * ========================================================================== */
static BOOLEAN Tb710AdspOpen(TB710_AUD_HW *Hw) {
    if (Hw->AdspOpen && Hw->AdspHandle) return TRUE;

    UNICODE_STRING u;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK isb;
    HANDLE fh = NULL;
    RtlInitUnicodeString(&u, L"\\??\\TB710ADSP");
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS st = ZwCreateFile(&fh, GENERIC_READ | GENERIC_WRITE, &oa, &isb, NULL,
                               FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st)) {
        Tb710AudLogFmt("[GPR] open \\??\\TB710ADSP failed st=0x%08x\r\n", st);
        return FALSE;
    }
    Hw->AdspHandle = fh;
    Hw->AdspOpen = TRUE;

    TB710_ADSP_STATE_RSP state;
    RtlZeroMemory(&state, sizeof(state));
    if (NT_SUCCESS(ZwDeviceIoControlFile(fh, NULL, NULL, NULL, &isb, TB710_IOCTL_ADSP_STATE,
                                         NULL, 0U, &state, sizeof(state)))) {
        Tb710AudLogFmt("[GPR] ADSP state: glink=%u pmic_rtr=%u rx=%u tx=%u dropped=%u\r\n",
                       state.GlinkReady, state.PmicRtrReady, state.RxPackets,
                       state.TxPackets, state.RxDropped);
    } else {
        Tb710AudLogFmt("[GPR] ADSP_STATE ioctl failed\r\n");
    }
    return TRUE;
}

static VOID Tb710AdspClose(TB710_AUD_HW *Hw) {
    if (Hw->AdspHandle) {
        ZwClose(Hw->AdspHandle);
        Hw->AdspHandle = NULL;
    }
    Hw->AdspOpen = FALSE;
    Hw->SpfReady = FALSE;
}

/*
 * One synchronous GPR round trip. Fills Hw->Rsp* with whatever packet tb710batt hands back:
 * an IBASIC ack, a PRM response, or - on the streaming path - a DATA_DONE for an earlier buffer
 * (the transport has no separate poll, so a send is also our only way to learn about responses).
 */
static BOOLEAN Tb710AdspGprSend(
    TB710_AUD_HW *Hw,
    ULONG         DstPort,
    ULONG         SrcPort,
    ULONG         Token,
    ULONG         Opcode,
    const VOID   *Pay,
    ULONG         Plen
) {
    if (!Hw->AdspOpen && !Tb710AdspOpen(Hw)) return FALSE;
    if (Plen > 1024U) return FALSE;

    TB710_GPR_SEND_REQ req;
    TB710_GPR_SEND_RSP rsp;
    IO_STATUS_BLOCK isb;
    NTSTATUS st;

    RtlZeroMemory(&req, sizeof(req));
    RtlZeroMemory(&rsp, sizeof(rsp));
    req.DstPort = DstPort;
    req.SrcPort = SrcPort;
    req.Token = Token;
    req.Opcode = Opcode;
    req.PayloadLen = Plen;
    if (Plen > 0U && Pay) RtlCopyMemory(req.Payload, Pay, Plen);

    st = ZwDeviceIoControlFile(Hw->AdspHandle, NULL, NULL, NULL, &isb, TB710_IOCTL_GPR_SEND,
                               &req, sizeof(req), &rsp, sizeof(rsp));
    if (!NT_SUCCESS(st)) {
        Tb710AudLogFmt("[GPR] ioctl failed st=0x%08x op=0x%08x dst=0x%x len=%u\r\n", st, Opcode, DstPort, Plen);
        /* A closed/removed control device: drop the handle so the next call retries cleanly. */
        if (st == STATUS_INVALID_HANDLE || st == STATUS_FILE_CLOSED) {
            Hw->AdspHandle = NULL;
            Hw->AdspOpen = FALSE;
        }
        return FALSE;
    }

    Hw->RspOpcode = rsp.RspOpcode;
    Hw->RspStatus = rsp.RspStatus;
    Hw->RspPayLen = (rsp.PayloadLen > sizeof(Hw->RspPay)) ? (uint32_t)sizeof(Hw->RspPay) : rsp.PayloadLen;
    if (Hw->RspPayLen > 0U) RtlCopyMemory(Hw->RspPay, rsp.Payload, Hw->RspPayLen);
    return TRUE;
}

/* Donor-shaped helper: send one APM/PRM command and validate the response. */
static BOOLEAN GprSendSync(TB710_AUD_HW *Hw, uint32_t dstPort, uint32_t srcPort, uint32_t token,
                           uint32_t opcode, const void *pay, uint32_t plen, uint32_t expRspOp) {
    if (!Tb710AdspGprSend(Hw, dstPort, srcPort, token, opcode, pay, plen)) return FALSE;

    /* This ADSP answers PRM with {param_id, status} (GET_SPF_STATE answers {state}), so the
     * transport's generic "first word is the status" rule misreads an echoed param id as an
     * error code. Promote the real status when the first word is in PARAM_ID space. */
    if (Hw->RspOpcode == APM_CMD_RSP_SHARED_MEM_MAP_REGIONS) {
        /* 4-byte payload is mem_map_handle, not an error code (failures return IBASIC_RSP_RESULT). */
        Hw->RspStatus = 0U;
    } else if (Hw->RspStatus >= 0x08000000U && Hw->RspPayLen >= 8U) {
        Hw->RspStatus = Le32(Hw->RspPay + 4);
    }

    if (expRspOp != 0U && Hw->RspOpcode != expRspOp && Hw->RspOpcode != GPR_IBASIC_RSP_RESULT) {
        Tb710AudLogFmt("[GPR] unexpected rsp op=0x%08x (want 0x%08x) for op=0x%08x\r\n",
                       Hw->RspOpcode, expRspOp, opcode);
        return FALSE;
    }
    if (opcode != APM_CMD_GET_SPF_STATE && Hw->RspStatus != 0U) {
        Tb710AudLogFmt("[GPR] err op=0x%08x st=0x%x dst=0x%x rspop=0x%08x len=%u pay=%08x %08x %08x %08x\r\n",
                       opcode, Hw->RspStatus, dstPort, Hw->RspOpcode, Hw->RspPayLen,
                       Hw->RspPayLen >= 4U ? Le32(Hw->RspPay + 0) : 0U,
                       Hw->RspPayLen >= 8U ? Le32(Hw->RspPay + 4) : 0U,
                       Hw->RspPayLen >= 12U ? Le32(Hw->RspPay + 8) : 0U,
                       Hw->RspPayLen >= 16U ? Le32(Hw->RspPay + 12) : 0U);
        return FALSE;
    }
    return TRUE;
}

/* ============================================================================
 * PRM clocks: LPASS core + TDM interface bit clock
 * ========================================================================== */
static BOOLEAN PrmHwCoreReq(TB710_AUD_HW *Hw, uint32_t paramId, uint32_t hwCoreId, BOOLEAN enable) {
    uint8_t p[36];
    uint32_t szCmd = 20U, mod = PRM_MODULE_INSTANCE_ID, ps = 4U;
    RtlZeroMemory(p, sizeof(p));
    RtlCopyMemory(p + 12, &szCmd, 4);
    RtlCopyMemory(p + 16, &mod, 4);
    RtlCopyMemory(p + 20, &paramId, 4);
    RtlCopyMemory(p + 24, &ps, 4);
    RtlCopyMemory(p + 32, &hwCoreId, 4);
    BOOLEAN ok = GprSendSync(Hw, PRM_MODULE_INSTANCE_ID, CLIENT_GPR_PORT, 1U,
                             enable ? PRM_CMD_REQUEST_HW_RSC : PRM_CMD_RELEASE_HW_RSC, p, sizeof(p),
                             enable ? PRM_CMD_RSP_REQUEST_HW_RSC : PRM_CMD_RSP_RELEASE_HW_RSC);
    Tb710AudLogFmt("[TDM] PRM core %s id=%u -> %s st=0x%x\r\n",
                   enable ? "req" : "rel", hwCoreId, ok ? "ok" : "FAIL", Hw->RspStatus);
    return ok;
}

static BOOLEAN PrmAudioClkReq(TB710_AUD_HW *Hw, uint32_t clkId, uint32_t freqHz, BOOLEAN enable) {
    if (enable) {
        uint8_t p[52];
        uint32_t szCmd = 36U, mod = PRM_MODULE_INSTANCE_ID, pid = PARAM_ID_RSC_AUDIO_HW_CLK, ps = 20U;
        uint32_t nclk = 1U, attri = 1U, root = 0U;
        RtlZeroMemory(p, sizeof(p));
        RtlCopyMemory(p + 12, &szCmd, 4);
        RtlCopyMemory(p + 16, &mod, 4);
        RtlCopyMemory(p + 20, &pid, 4);
        RtlCopyMemory(p + 24, &ps, 4);
        RtlCopyMemory(p + 32, &nclk, 4);
        RtlCopyMemory(p + 36, &clkId, 4);
        RtlCopyMemory(p + 40, &freqHz, 4);
        RtlCopyMemory(p + 44, &attri, 4);
        RtlCopyMemory(p + 48, &root, 4);
        BOOLEAN ok = GprSendSync(Hw, PRM_MODULE_INSTANCE_ID, CLIENT_GPR_PORT, 2U,
                                 PRM_CMD_REQUEST_HW_RSC, p, sizeof(p), PRM_CMD_RSP_REQUEST_HW_RSC);
        Tb710AudLogFmt("[TDM] PRM clk req id=0x%x hz=%u -> %s st=0x%x\r\n",
                       clkId, freqHz, ok ? "ok" : "FAIL", Hw->RspStatus);
        return ok;
    } else {
        uint8_t p[40];
        uint32_t szCmd = 24U, mod = PRM_MODULE_INSTANCE_ID, pid = PARAM_ID_RSC_AUDIO_HW_CLK, ps = 8U;
        uint32_t nclk = 1U;
        RtlZeroMemory(p, sizeof(p));
        RtlCopyMemory(p + 12, &szCmd, 4);
        RtlCopyMemory(p + 16, &mod, 4);
        RtlCopyMemory(p + 20, &pid, 4);
        RtlCopyMemory(p + 24, &ps, 4);
        RtlCopyMemory(p + 32, &nclk, 4);
        RtlCopyMemory(p + 36, &clkId, 4);
        BOOLEAN ok = GprSendSync(Hw, PRM_MODULE_INSTANCE_ID, CLIENT_GPR_PORT, 3U,
                                 PRM_CMD_RELEASE_HW_RSC, p, sizeof(p), PRM_CMD_RSP_RELEASE_HW_RSC);
        Tb710AudLogFmt("[TDM] PRM clk rel id=0x%x -> %s st=0x%x\r\n",
                       clkId, ok ? "ok" : "FAIL", Hw->RspStatus);
        return ok;
    }
}

/* ============================================================================
 * AudioReach graph: WR_SHARED_MEM_EP -> PCM_DEC -> PCM_CNV -> TDM_SINK
 * (payload builders kept from the donor; only the sink module and the transport changed)
 * ========================================================================== */
static BOOLEAN TryGraphOpenCfg(TB710_AUD_HW *Hw, uint32_t streamCap, uint32_t devCap, uint32_t devDir, uint32_t devPos) {
    uint8_t *buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 1024U, TB710_AUDIO_TAG);
    if (!buf) return FALSE;
    uint32_t o = 16U;

    /* Single subgraph + single container. Measured on this ADSP: the two-subgraph layout
     * (stream 0x4001 dir=2 + device 0x4040 dir=1, i.e. what tplg has) is rejected with
     * status 0x18, while one subgraph holding all modules opens with status 0 (see the
     * [PROBE] ladder in the log). */
    uint32_t sgStart = o;
    o = PutU32(buf, o, APM_MODULE_INSTANCE_ID);
    o = PutU32(buf, o, APM_PARAM_ID_SUB_GRAPH_CONFIG);
    uint32_t sgPsizeOff = o; o += 4U;
    o = PutU32(buf, o, 0U);
    o = PutU32(buf, o, 1U);
    o = PutU32(buf, o, SG_DEV_ID); o = PutU32(buf, o, 3U);
    o = PutProp(buf, o, APM_SG_PROP_PERF_MODE,   2U);
    o = PutProp(buf, o, APM_SG_PROP_DIRECTION,   devDir);
    o = PutProp(buf, o, APM_SG_PROP_SCENARIO_ID, 1U);
    o = (o + 7U) & ~7U;
    PutU32(buf, sgPsizeOff, o - sgStart - 16U);

    uint32_t cStart = o;
    o = PutU32(buf, o, APM_MODULE_INSTANCE_ID);
    o = PutU32(buf, o, APM_PARAM_ID_CONTAINER_CONFIG);
    uint32_t cPsizeOff = o; o += 4U;
    o = PutU32(buf, o, 0U);
    o = PutU32(buf, o, 1U);
    o = PutU32(buf, o, CONT_DEV_ID);
    o = PutU32(buf, o, 4U);
    o = PutU32(buf, o, APM_CONT_PROP_CAP_LIST); o = PutU32(buf, o, 8U);
    o = PutU32(buf, o, 1U); o = PutU32(buf, o, devCap);
    o = PutProp(buf, o, APM_CONT_PROP_GRAPH_POS,   1U);
    o = PutProp(buf, o, APM_CONT_PROP_STACK_SIZE,  8192U);
    o = PutProp(buf, o, APM_CONT_PROP_PROC_DOMAIN, 2U);
    o = (o + 7U) & ~7U;
    PutU32(buf, cPsizeOff, o - cStart - 16U);

    uint32_t mlStart = o;
    o = PutU32(buf, o, APM_MODULE_INSTANCE_ID);
    o = PutU32(buf, o, APM_PARAM_ID_MODULE_LIST);
    uint32_t mlPsizeOff = o; o += 4U;
    o = PutU32(buf, o, 0U);
    o = PutU32(buf, o, 1U);
    o = PutU32(buf, o, SG_DEV_ID); o = PutU32(buf, o, CONT_DEV_ID); o = PutU32(buf, o, 5U);
    o = PutU32(buf, o, MODULE_ID_SH_MEM_PULL_MODE); o = PutU32(buf, o, MIID_WR_SHMEM);
    o = PutU32(buf, o, MODULE_ID_PCM_DEC);          o = PutU32(buf, o, MIID_PCM_DEC);
    o = PutU32(buf, o, MODULE_ID_MFC);              o = PutU32(buf, o, MIID_MFC);
    o = PutU32(buf, o, MODULE_ID_PCM_CNV);          o = PutU32(buf, o, MIID_PCM_CNV);
    o = PutU32(buf, o, MODULE_ID_TDM_SINK);         o = PutU32(buf, o, MIID_TDM_SINK);
    o = (o + 7U) & ~7U;
    PutU32(buf, mlPsizeOff, o - mlStart - 16U);

    uint32_t mpStart = o;
    o = PutU32(buf, o, APM_MODULE_INSTANCE_ID);
    o = PutU32(buf, o, APM_PARAM_ID_MODULE_PROP);
    uint32_t mpPsizeOff = o; o += 4U;
    o = PutU32(buf, o, 0U);
    o = PutU32(buf, o, 5U);
    static const uint32_t miids[5] = { MIID_WR_SHMEM, MIID_PCM_DEC, MIID_MFC, MIID_PCM_CNV, MIID_TDM_SINK };
    static const uint32_t maxIp[5] = { 0U, 1U, 1U, 1U, 1U };
    static const uint32_t maxOp[5] = { 1U, 1U, 1U, 1U, 0U };
    for (int i = 0; i < 5; i++) {
        o = PutU32(buf, o, miids[i]); o = PutU32(buf, o, 1U);
        o = PutU32(buf, o, APM_MOD_PROP_PORT_INFO); o = PutU32(buf, o, 8U);
        o = PutU32(buf, o, maxIp[i]); o = PutU32(buf, o, maxOp[i]);
    }
    o = (o + 7U) & ~7U;
    PutU32(buf, mpPsizeOff, o - mpStart - 16U);

    uint32_t mcStart = o;
    o = PutU32(buf, o, APM_MODULE_INSTANCE_ID);
    o = PutU32(buf, o, APM_PARAM_ID_MODULE_CONN);
    uint32_t mcPsizeOff = o; o += 4U;
    o = PutU32(buf, o, 0U);
    o = PutU32(buf, o, 4U);
    o = PutU32(buf, o, MIID_WR_SHMEM); o = PutU32(buf, o, 1U); o = PutU32(buf, o, MIID_PCM_DEC);  o = PutU32(buf, o, 2U);
    o = PutU32(buf, o, MIID_PCM_DEC);  o = PutU32(buf, o, 1U); o = PutU32(buf, o, MIID_MFC);      o = PutU32(buf, o, 2U);
    o = PutU32(buf, o, MIID_MFC);      o = PutU32(buf, o, 1U); o = PutU32(buf, o, MIID_PCM_CNV);  o = PutU32(buf, o, 2U);
    o = PutU32(buf, o, MIID_PCM_CNV);  o = PutU32(buf, o, 1U); o = PutU32(buf, o, MIID_TDM_SINK); o = PutU32(buf, o, 2U);
    o = (o + 7U) & ~7U;
    PutU32(buf, mcPsizeOff, o - mcStart - 16U);

    PutU32(buf, 12U, o - 16U);
    Tb710AudLogFmt("[HW] GRAPH_OPEN payload %u bytes (cap=0x%x devDir=%u devPos=%u)\r\n", o, streamCap, devDir, devPos);
    BOOLEAN ok = GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x10U,
                             APM_CMD_GRAPH_OPEN, buf, o, 0U);
    ExFreePoolWithTag(buf, TB710_AUDIO_TAG);
    return ok;
}

/* TDM hardware endpoint: PARAM_ID_TDM_INTF_CFG + PARAM_ID_HW_EP_MF_CFG +
 * PARAM_ID_HW_EP_FRAME_SIZE_FACTOR in one APM_CMD_SET_CFG, byte layout identical to
 * struct tb710fu_tdm_intf_cfg (scx-build .../qdsp6/audioreach.c) including its 8-byte padding. */
static BOOLEAN ArSetTdmEndpoint(TB710_AUD_HW *Hw) {
    uint8_t cfg[128];
    uint32_t k = 16U;
    RtlZeroMemory(cfg, sizeof(cfg));

    /* tb710fu_tdm_intf_cfg: 44 bytes packed, param_size 28, padded to 48 */
    k = PutU32(cfg, k, MIID_TDM_SINK); k = PutU32(cfg, k, PARAM_ID_TDM_INTF_CFG);
    k = PutU32(cfg, k, 28U);           k = PutU32(cfg, k, 0U);
    k = PutU32(cfg, k, TDM_LPAIF_TYPE);
    k = PutU32(cfg, k, TDM_INTF_IDX);
    k = PutU16(cfg, k, TDM_SYNC_SRC);
    k = PutU16(cfg, k, 1U);                 /* ctrl_data_out_enable */
    k = PutU32(cfg, k, TDM_SLOT_MASK);
    k = PutU16(cfg, k, TDM_SLOTS_PER_FRAME);
    k = PutU16(cfg, k, TDM_SLOT_WIDTH);
    k = PutU16(cfg, k, 0U);                 /* sync_mode: short */
    k = PutU16(cfg, k, 0U);                 /* ctrl_invert_sync_pulse */
    k = PutU16(cfg, k, 0U);                 /* ctrl_sync_data_delay */
    k = PutU16(cfg, k, 0U);                 /* reserved */
    k = (k + 7U) & ~7U;
    Tb710AudLogFmt("[TDM] intf cfg: lpaif=%u intf=%u sync_src=%u out_en=%u mask=0x%x slots=%u "
                   "width=%u mode=0 invert=0 delay=0 (payload %u B)\r\n",
                   TDM_LPAIF_TYPE, TDM_INTF_IDX, TDM_SYNC_SRC, 1U, TDM_SLOT_MASK,
                   TDM_SLOTS_PER_FRAME, TDM_SLOT_WIDTH, 44U);

    /* apm_module_hw_ep_mf_cfg: 28 bytes packed, param_size 16, padded to 32 */
    k = PutU32(cfg, k, MIID_TDM_SINK); k = PutU32(cfg, k, PARAM_ID_HW_EP_MF_CFG);
    k = PutU32(cfg, k, 16U);           k = PutU32(cfg, k, 0U);
    k = PutU32(cfg, k, TB710_SAMPLE_RATE);
    k = PutU16(cfg, k, TDM_EP_BITS);          /* bit_width  = slot width */
    k = PutU16(cfg, k, TDM_EP_CHANNELS);      /* num_channels = slots 0..3   */
    k = PutU32(cfg, k, DATA_FORMAT_FIXED_POINT);
    k = (k + 7U) & ~7U;
    Tb710AudLogFmt("[TDM] hw ep mf: rate=%u bits=%u ch=%u dfmt=%u\r\n",
                   TB710_SAMPLE_RATE, TDM_EP_BITS, TDM_EP_CHANNELS, DATA_FORMAT_FIXED_POINT);

    /* apm_module_frame_size_factor_cfg: 20 bytes packed, param_size 8, padded to 24 */
    k = PutU32(cfg, k, MIID_TDM_SINK); k = PutU32(cfg, k, PARAM_ID_HW_EP_FS_FACTOR);
    k = PutU32(cfg, k, 8U);            k = PutU32(cfg, k, 0U);
    k = PutU32(cfg, k, 1U);
    k = (k + 7U) & ~7U;

    PutU32(cfg, 12U, k - 16U);
    Tb710AudLogFmt("[TDM] APM_CMD_SET_CFG size=%u param_bytes=%u\r\n", k, k - 16U);
    return GprSendSync(Hw, APM_MODULE_INSTANCE_ID, CLIENT_GPR_PORT, 0x12U, APM_CMD_SET_CFG, cfg, k, 0U);
}

/* Stream & upmix formats:
 *   WR_SHMEM (2ch HostBits) -> PCM_DEC (2ch HostBits, deinterleaved) ->
 *   MFC (4ch 32-bit {FL,FR,FL,FR}) -> PCM_CNV (4ch 32-bit {FL,FR,FL,FR}, interleaved) -> TDM_SINK */
static BOOLEAN ArSetStreamFormat(TB710_AUD_HW *Hw) {
    uint32_t bits = Hw->HostBits;
    uint16_t ch = (uint16_t)TB710_CHANNELS;
    uint8_t pfmt[128];
    uint32_t k = 16U;
    RtlZeroMemory(pfmt, sizeof(pfmt));

    /* PCM_DEC: deinterleaved (1), host bit-width, 2 ch {FL, FR}. */
    k = PutU32(pfmt, k, MIID_PCM_DEC);
    k = PutU32(pfmt, k, PARAM_ID_PCM_OUTPUT_FORMAT_CFG);
    k = PutU32(pfmt, k, 32U); k = PutU32(pfmt, k, 0U);
    k = PutU32(pfmt, k, DATA_FORMAT_FIXED_POINT); k = PutU32(pfmt, k, MEDIA_FMT_ID_PCM); k = PutU32(pfmt, k, 20U);
    k = PutU16(pfmt, k, (uint16_t)bits); k = PutU16(pfmt, k, 1U);
    k = PutU16(pfmt, k, (uint16_t)bits); k = PutU16(pfmt, k, (uint16_t)(bits - 1U));
    k = PutU16(pfmt, k, 1U); k = PutU16(pfmt, k, 1U);
    k = PutU16(pfmt, k, 0U); k = PutU16(pfmt, k, ch);
    pfmt[k++] = 1U; pfmt[k++] = 2U; k += 2U;

    /* PCM_CNV: interleaved (3), 32-bit, 4 ch {FL, FR, FL, FR} matching TDM_SINK slots 0..3. */
    k = PutU32(pfmt, k, MIID_PCM_CNV);
    k = PutU32(pfmt, k, PARAM_ID_PCM_OUTPUT_FORMAT_CFG);
    k = PutU32(pfmt, k, 32U); k = PutU32(pfmt, k, 0U);
    k = PutU32(pfmt, k, DATA_FORMAT_FIXED_POINT); k = PutU32(pfmt, k, MEDIA_FMT_ID_PCM); k = PutU32(pfmt, k, 20U);
    k = PutU16(pfmt, k, (uint16_t)TDM_EP_BITS); k = PutU16(pfmt, k, 1U);
    k = PutU16(pfmt, k, (uint16_t)TDM_EP_BITS); k = PutU16(pfmt, k, (uint16_t)(TDM_EP_BITS - 1U));
    k = PutU16(pfmt, k, 1U); k = PutU16(pfmt, k, 3U);
    k = PutU16(pfmt, k, 0U); k = PutU16(pfmt, k, (uint16_t)TDM_EP_CHANNELS);
    pfmt[k++] = 1U; pfmt[k++] = 2U; pfmt[k++] = 1U; pfmt[k++] = 2U;

    PutU32(pfmt, 12U, k - 16U);
    if (!GprSendSync(Hw, APM_MODULE_INSTANCE_ID, CLIENT_GPR_PORT, 0x13U, APM_CMD_SET_CFG, pfmt, k, 0U)) {
        Tb710AudLogFmt("[RT] PCM output format (%u bit -> 4ch 32 bit) rejected\r\n", bits);
        return FALSE;
    }

    /* MFC: duplicate stereo {FL, FR} onto 4ch {FL, FR, FL, FR} 32-bit (audioreach.c:897-902). */
    uint8_t mfc[48];
    k = 16U;
    RtlZeroMemory(mfc, sizeof(mfc));
    k = PutU32(mfc, k, MIID_MFC); k = PutU32(mfc, k, PARAM_ID_MFC_OUTPUT_MEDIA_FORMAT);
    k = PutU32(mfc, k, 16U);      k = PutU32(mfc, k, 0U);
    k = PutU32(mfc, k, TB710_SAMPLE_RATE);
    k = PutU16(mfc, k, (uint16_t)TDM_EP_BITS);
    k = PutU16(mfc, k, (uint16_t)TDM_EP_CHANNELS);
    k = PutU16(mfc, k, 1U); k = PutU16(mfc, k, 2U);
    k = PutU16(mfc, k, 1U); k = PutU16(mfc, k, 2U);
    PutU32(mfc, 12U, k - 16U);
    if (!GprSendSync(Hw, APM_MODULE_INSTANCE_ID, CLIENT_GPR_PORT, 0x17U, APM_CMD_SET_CFG, mfc, k, 0U)) {
        Tb710AudLogFmt("[TDM] MFC 2ch->4ch SET_CFG rejected st=0x%x\r\n", Hw->RspStatus);
        return FALSE;
    }
    Tb710AudLogFmt("[TDM] MFC 2ch->4ch {FL,FR,FL,FR} 32bit ok\r\n");

    uint8_t mf[64];
    k = 16U;
    RtlZeroMemory(mf, sizeof(mf));
    k = PutU32(mf, k, MIID_WR_SHMEM); k = PutU32(mf, k, PARAM_ID_MEDIA_FORMAT);
    k = PutU32(mf, k, 32U); k = PutU32(mf, k, 0U);
    k = PutU32(mf, k, 1U); k = PutU32(mf, k, MEDIA_FMT_ID_PCM); k = PutU32(mf, k, 20U);
    k = PutU32(mf, k, TB710_SAMPLE_RATE);
    k = PutU16(mf, k, (uint16_t)bits); k = PutU16(mf, k, 1U);
    k = PutU16(mf, k, (uint16_t)bits); k = PutU16(mf, k, (uint16_t)(bits - 1U));
    k = PutU16(mf, k, 1U); k = PutU16(mf, k, ch);
    mf[k++] = 1U; mf[k++] = 2U;
    k = (k + 7U) & ~7U;
    PutU32(mf, 12U, k - 16U);
    if (!GprSendSync(Hw, MIID_WR_SHMEM, CLIENT_GPR_PORT, 0x14U, APM_CMD_SET_CFG, mf, k, 0U)) {
        Tb710AudLogFmt("[RT] WR_SHARED_MEM_EP media format (%u bit %u ch) rejected\r\n", bits, ch);
        return FALSE;
    }
    Tb710AudLogFmt("[RT] stream format: %u Hz, %u bit, %u ch -> 4ch 32 bit TDM\r\n",
                   TB710_SAMPLE_RATE, bits, ch);
    return TRUE;
}

/* ============================================================================
 * AW88461 PID 2308 hardware volume math (-0.0940625 dB/step = -301/3200 dB/step).
 * In 1/65536 dB fixed-point: 1 step = 65536 * 301 / 3200 = 154112 / 25 units.
 * ========================================================================== */
static uint32_t AwDbToAttenSteps(LONG fixedDb) {
    if (fixedDb >= 0) return 0U;
    uint64_t att = (uint64_t)(-(LONGLONG)fixedDb);
    uint64_t steps = (att * 25ULL + 77056ULL) / 154112ULL;
    return (steps > AW88461_VOLUME) ? AW88461_VOLUME : (uint32_t)steps;
}

static uint32_t AwComputeAmpAtten(const TB710_AUD_HW *Hw, uint32_t amp) {
    uint32_t total = Hw->AmpVol[amp] + g_AwTuneOffset[amp] + Hw->AmpExtraAtten +
                     AwDbToAttenSteps(Hw->VolFixedDb[amp & 1U]);
    return (total > AW88461_VOLUME) ? AW88461_VOLUME : total;
}

static uint32_t Tb710RingDelta(uint32_t prev, uint32_t cur, uint32_t ringSize) {
    if (ringSize == 0U || prev >= ringSize || cur >= ringSize) return 0U;
    return (cur >= prev) ? (cur - prev) : (ringSize - prev + cur);
}

static BOOLEAN AwAttenSelfCheck(VOID) {
    BOOLEAN ok = (AwDbToAttenSteps(0) == 0U) &&
                 (AwDbToAttenSteps(-6 * 65536) == 64U) &&
                 (AwDbToAttenSteps(-12 * 65536) == 128U) &&
                 (AwDbToAttenSteps(-18 * 65536) == 191U) &&
                 (AwDbToAttenSteps(-96 * 65536) == 1021U) &&
                 (AwDbToAttenSteps(-100 * 65536) == AW88461_VOLUME) &&
                 (Tb710RingDelta(1000U, 2500U, 7680U) == 1500U) &&
                 (Tb710RingDelta(7000U, 300U, 7680U) == 980U) &&
                 (Tb710RingDelta(0U, 0U, 7680U) == 0U);
    uint32_t prev = 0U;
    for (LONG db = 0; db >= TB710_VOL_MIN_DB_FIXED && ok; db -= TB710_VOL_STEP_DB_FIXED) {
        uint32_t s = AwDbToAttenSteps(db);
        if (s < prev || s > AW88461_VOLUME) ok = FALSE;
        prev = s;
    }
    return ok;
}

static BOOLEAN ArMapSharedRegion(TB710_AUD_HW *Hw, uint64_t dmaAddr, uint32_t sizeBytes,
                                 uint32_t propFlags, uint32_t token, uint32_t *outHandle) {
    uint8_t mp[20];
    uint16_t pool = 3U, nreg = 1U;
    uint32_t paLo = (uint32_t)(dmaAddr & 0xFFFFFFFFULL), paHi = (uint32_t)(dmaAddr >> 32);
    RtlZeroMemory(mp, sizeof(mp));
    RtlCopyMemory(mp + 0, &pool, 2); RtlCopyMemory(mp + 2, &nreg, 2);
    RtlCopyMemory(mp + 4, &propFlags, 4);
    RtlCopyMemory(mp + 8, &paLo, 4); RtlCopyMemory(mp + 12, &paHi, 4);
    RtlCopyMemory(mp + 16, &sizeBytes, 4);
    if (!GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, token,
                     APM_CMD_SHARED_MEM_MAP_REGIONS, mp, sizeof(mp), APM_CMD_RSP_SHARED_MEM_MAP_REGIONS) ||
        Hw->RspPayLen < 4U) {
        return FALSE;
    }
    *outHandle = Le32(Hw->RspPay);
    return TRUE;
}

static BOOLEAN ArSetPullPushModeCfg(TB710_AUD_HW *Hw, uint32_t miid, uint64_t ringDma, uint32_t ringSize,
                                    uint32_t ringHandle, uint64_t posDma, uint32_t posHandle, uint32_t token) {
    uint8_t cfg[64];
    uint32_t k = 16U;
    RtlZeroMemory(cfg, sizeof(cfg));
    /* PARAM_ID_SH_MEM_PULL_PUSH_MODE_CFG (audioreach.c:2070-2105): 16B param hdr + 28B cfg = 44B. */
    k = PutU32(cfg, k, miid);
    k = PutU32(cfg, k, PARAM_ID_SH_MEM_PULL_PUSH_MODE_CFG);
    k = PutU32(cfg, k, 28U);
    k = PutU32(cfg, k, 0U);
    k = PutU32(cfg, k, (uint32_t)(ringDma & 0xFFFFFFFFULL));
    k = PutU32(cfg, k, (uint32_t)(ringDma >> 32));
    k = PutU32(cfg, k, ringSize);
    k = PutU32(cfg, k, ringHandle);
    k = PutU32(cfg, k, (uint32_t)(posDma & 0xFFFFFFFFULL));
    k = PutU32(cfg, k, (uint32_t)(posDma >> 32));
    k = PutU32(cfg, k, posHandle);
    PutU32(cfg, 12U, k - 16U);
    BOOLEAN ok = GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, token,
                             APM_CMD_SET_CFG, cfg, k, 0U);
    Tb710AudLogFmt("[HW] SH_MEM_PULL_PUSH miid=0x%x ring=0x%llx(%u B h=0x%x) pos=0x%llx(h=0x%x) -> %s st=0x%x\r\n",
                   miid, ringDma, ringSize, ringHandle, posDma, posHandle, ok ? "ok" : "FAIL", Hw->RspStatus);
    return ok;
}

static BOOLEAN ArOpenAndStartGraph(TB710_AUD_HW *Hw, uint64_t dspDmaAddr, uint32_t allocSz,
                                   uint32_t *outMemHandle, uint32_t *outPosMemHandle,
                                   BOOLEAN *inOutGraphOpened) {
    BOOLEAN opened = (inOutGraphOpened && *inOutGraphOpened);
    if (!opened) {
        if (!TryGraphOpenCfg(Hw, APM_CONTAINER_TYPE_ID_GC, APM_CONTAINER_TYPE_ID_GC, 1U, 1U) &&
            !TryGraphOpenCfg(Hw, APM_CONTAINER_TYPE_ID_GC, APM_CONTAINER_TYPE_ID_GC, 2U, 1U)) {
            Tb710AudLogFmt("[HW] GRAPH_OPEN failed\r\n");
            return FALSE;
        }
        if (inOutGraphOpened) *inOutGraphOpened = TRUE;
    }
    Tb710AudLogFmt("[HW] GRAPH_OPEN ok (single sg 0x%x cont 0x%x: pull->dec->mfc->cnv->tdm)\r\n",
                   SG_DEV_ID, CONT_DEV_ID);

    if (Hw->PosVa) RtlZeroMemory(Hw->PosVa, POS_BUF_SIZE);

    if (!ArMapSharedRegion(Hw, dspDmaAddr, allocSz, 0U, 0x11U, outMemHandle)) {
        Tb710AudLogFmt("[HW] SHARED_MEM_MAP ring failed (pa=0x%llx size=%u)\r\n", dspDmaAddr, allocSz);
        return FALSE;
    }
    Tb710AudLogFmt("[HW] shared mem map ring pa=0x%llx size=%u handle=0x%08x\r\n",
                   dspDmaAddr, allocSz, *outMemHandle);

    /* Position buffer mapped uncached (property_flag = 0x2, q6apm.c:245). */
    if (!ArMapSharedRegion(Hw, Hw->PosDmaAddr, POS_BUF_SIZE, 0x2U, 0x10011U, outPosMemHandle)) {
        Tb710AudLogFmt("[HW] SHARED_MEM_MAP pos failed (pa=0x%llx)\r\n", Hw->PosDmaAddr);
        return FALSE;
    }
    Tb710AudLogFmt("[HW] shared mem map pos  pa=0x%llx size=%u handle=0x%08x\r\n",
                   Hw->PosDmaAddr, POS_BUF_SIZE, *outPosMemHandle);

    if (!ArSetPullPushModeCfg(Hw, MIID_WR_SHMEM, dspDmaAddr, Hw->RingSize, *outMemHandle,
                              Hw->PosDmaAddr, *outPosMemHandle, 0x18U)) {
        return FALSE;
    }

    /* The TDM endpoint config must be in place before PREPARE. */
    if (!ArSetTdmEndpoint(Hw)) {
        Tb710AudLogFmt("[TDM] endpoint SET_CFG rejected by ADSP\r\n");
        return FALSE;
    }
    Tb710AudLogFmt("[TDM] endpoint SET_CFG ok\r\n");
    if (!ArSetStreamFormat(Hw)) return FALSE;

    uint8_t gm2[40];
    RtlZeroMemory(gm2, sizeof(gm2));
    PutU32(gm2, 12U, 24U);                 /* payload_size: 16B param hdr + 8B sub-graph list */
    PutU32(gm2, 16U, APM_MODULE_INSTANCE_ID); PutU32(gm2, 20U, APM_PARAM_ID_SUB_GRAPH_LIST);
    PutU32(gm2, 24U, 8U);                  /* param_size: u32 count + one u32 id */
    PutU32(gm2, 32U, 1U); PutU32(gm2, 36U, SG_DEV_ID);
    if (!GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x15U, APM_CMD_GRAPH_PREPARE, gm2, sizeof(gm2), 0U)) {
        Tb710AudLogFmt("[HW] GRAPH_PREPARE failed st=0x%x\r\n", Hw->RspStatus);
        return FALSE;
    }
    Tb710AudLogFmt("[HW] GRAPH_PREPARE ok\r\n");
    if (!GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x16U, APM_CMD_GRAPH_START, gm2, sizeof(gm2), 0U)) {
        Tb710AudLogFmt("[HW] GRAPH_START failed st=0x%x\r\n", Hw->RspStatus);
        return FALSE;
    }
    Tb710AudLogFmt("[HW] GRAPH_START ok\r\n");
    return TRUE;
}

static VOID ArStopAndCloseGraph(TB710_AUD_HW *Hw, uint32_t memHandle, uint32_t posMemHandle) {
    uint8_t gm2[40];
    RtlZeroMemory(gm2, sizeof(gm2));
    PutU32(gm2, 12U, 24U);                 /* payload_size: 16B param hdr + 8B sub-graph list */
    PutU32(gm2, 16U, APM_MODULE_INSTANCE_ID); PutU32(gm2, 20U, APM_PARAM_ID_SUB_GRAPH_LIST);
    PutU32(gm2, 24U, 8U);                  /* param_size: u32 count + one u32 id */
    PutU32(gm2, 32U, 1U); PutU32(gm2, 36U, SG_DEV_ID);
    (void)GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x1EU, APM_CMD_GRAPH_STOP, gm2, sizeof(gm2), 0U);
    (void)GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x1FU, APM_CMD_GRAPH_CLOSE, gm2, sizeof(gm2), 0U);
    if (memHandle != 0U) {
        (void)GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x20U,
                          APM_CMD_SHARED_MEM_UNMAP_REGIONS, &memHandle, 4U, 0U);
    }
    if (posMemHandle != 0U) {
        (void)GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x21U,
                          APM_CMD_SHARED_MEM_UNMAP_REGIONS, &posMemHandle, 4U, 0U);
    }
}

/* ============================================================================
 * APPS-SMMU (0x15000000) identity bypass for the ADSP audio SIDs
 * ========================================================================== */
static VOID AppsSmmuUnmapAudio(APPS_SMMU_AUDIO_CTX *ctx) {
    if (!ctx) return;
    if (ctx->active && ctx->smmu) {
        Wr32(ctx->smmu, 0x0800U + 4U * ctx->s0, 0U);
        Wr32(ctx->smmu, 0x0800U + 4U * ctx->s1, 0U);
        Wr32(ctx->smmu, 0x0C00U + 4U * ctx->s0, ctx->origS2cr0);
        Wr32(ctx->smmu, 0x0C00U + 4U * ctx->s1, ctx->origS2cr1);
        uint32_t cbOff = ctx->cbBase + ctx->cbIdx * ctx->pgSize;
        Wr32(ctx->smmu, cbOff + 0x000U, 0U);
        Wr32(ctx->smmu, 0x070U, 0U);
        (void)PollMaskMs(ctx->smmu, 0x074U, 1U, 0U, 10U);
        ctx->active = FALSE;
        Tb710AudLogFmt("[SMMU] unmapped SID 0x%x (SMR[%u]) / SID 0x%x (SMR[%u])\r\n",
                       ctx->sid[0], ctx->s0, ctx->sid[1], ctx->s1);
    }
    UnmapIo(&ctx->smmu, SZ_APPS_SMMU);
}

static BOOLEAN AppsSmmuMapAudio(APPS_SMMU_AUDIO_CTX *ctx, ULONG SidOverride) {
    RtlZeroMemory(ctx, sizeof(*ctx));
    ctx->smmu = MapIo(PA_APPS_SMMU, SZ_APPS_SMMU);
    if (!ctx->smmu) {
        Tb710AudLogFmt("[SMMU] MmMapIoSpaceEx(0x%llx) failed\r\n", PA_APPS_SMMU);
        return FALSE;
    }

    uint32_t sid[TB710_SMMU_SID_COUNT];
    uint32_t msk[TB710_SMMU_SID_COUNT];
    for (uint32_t i = 0; i < TB710_SMMU_SID_COUNT; i++) {
        sid[i] = g_Tb710SmmuSids[i].Sid;
        msk[i] = g_Tb710SmmuSids[i].Mask;
    }
    if (SidOverride != 0U) {
        sid[0] = SidOverride;
        msk[0] = 0U;
        Tb710AudLogFmt("[SMMU] SidOverride registry -> using SID 0x%x (mask 0)\r\n", sid[0]);
    }

    uint32_t sidr0 = Rd32(ctx->smmu, 0x020U);
    uint32_t sidr1 = Rd32(ctx->smmu, 0x024U);
    if (sidr0 == 0U || sidr0 == 0xFFFFFFFFU) {
        Tb710AudLogFmt("[SMMU] SIDR0=0x%x: APPS SMMU not alive\r\n", sidr0);
        UnmapIo(&ctx->smmu, SZ_APPS_SMMU);
        return FALSE;
    }
    uint32_t pgSize  = (sidr1 & (1U << 31)) ? 0x10000U : 0x1000U;
    uint32_t numPage = 1U << (((sidr1 >> 28) & 7U) + 1U);
    uint32_t numCb   = sidr1 & 0xFFU;
    uint32_t numSmr  = sidr0 & 0xFFU;
    if (numSmr > 128U) numSmr = 128U;
    uint32_t cbBase  = numPage * pgSize;
    Tb710AudLogFmt("[SMMU] SIDR0=0x%08x SIDR1=0x%08x -> %u SMR, %u CB, page 0x%x, CB base 0x%x\r\n",
                   sidr0, sidr1, numSmr, numCb, pgSize, cbBase);
    if (cbBase + pgSize > SZ_APPS_SMMU || numCb < 10U) {
        UnmapIo(&ctx->smmu, SZ_APPS_SMMU);
        return FALSE;
    }

    uint32_t cbUsedMask[8] = { 0 };
    uint32_t s0 = 0xFFFFFFFFU, s1 = 0xFFFFFFFFU;
    for (uint32_t i = 0U; i < numSmr; i++) {
        uint32_t smr  = Rd32(ctx->smmu, 0x0800U + 4U * i);
        uint32_t s2cr = Rd32(ctx->smmu, 0x0C00U + 4U * i);
        if (smr & 0x80000000U) {
            uint32_t id   = smr & 0x7FFFU;
            uint32_t mask = (smr >> 16) & 0x7FFFU;
            for (uint32_t s = 0; s < TB710_SMMU_SID_COUNT; s++) {
                if (((sid[s] ^ id) & ~(mask | msk[s])) == 0U) {
                    Tb710AudLogFmt("[SMMU] SID 0x%x already mapped by SMR[%u] (id=0x%x mask=0x%x)\r\n",
                                   sid[s], i, id, mask);
                    UnmapIo(&ctx->smmu, SZ_APPS_SMMU);
                    return FALSE;
                }
            }
            if (((s2cr >> 16) & 3U) == 0U) {
                uint32_t cb = s2cr & 0xFFU;
                cbUsedMask[cb >> 5] |= (1U << (cb & 31U));
            }
        } else if (smr == 0U && s2cr == 0x00020000U) {
            if (s0 == 0xFFFFFFFFU) s0 = i;
            else if (s1 == 0xFFFFFFFFU) s1 = i;
        }
    }
    if (s0 == 0xFFFFFFFFU || s1 == 0xFFFFFFFFU) {
        Tb710AudLogFmt("[SMMU] no free SMR pair found (s0=%u s1=%u)\r\n", s0, s1);
        UnmapIo(&ctx->smmu, SZ_APPS_SMMU);
        return FALSE;
    }

    uint32_t cbIdx = 0xFFFFFFFFU;
    for (INT32 c = (INT32)numCb - 2; c >= 8; c--) {
        uint32_t uc = (uint32_t)c;
        if (cbBase + (uc + 1U) * pgSize > SZ_APPS_SMMU) continue;
        if (cbUsedMask[uc >> 5] & (1U << (uc & 31U))) continue;
        uint32_t sctlr = Rd32(ctx->smmu, cbBase + uc * pgSize + 0x00U);
        uint32_t fsr   = Rd32(ctx->smmu, cbBase + uc * pgSize + 0x58U);
        uint32_t cbar  = Rd32(ctx->smmu, pgSize + 4U * uc);
        uint32_t cba2r = Rd32(ctx->smmu, pgSize + 0x800U + 4U * uc);
        if ((sctlr & 0x61U) == 0U && (fsr & ~0x400U) == 0U &&
            ((cbar == 0U && cba2r == 0U) || (cbar == 0x0001F300U && cba2r == 1U))) {
            cbIdx = uc;
            break;
        }
    }
    if (cbIdx == 0xFFFFFFFFU) {
        Tb710AudLogFmt("[SMMU] no free identity CB below %u\r\n", numCb);
        UnmapIo(&ctx->smmu, SZ_APPS_SMMU);
        return FALSE;
    }

    uint32_t cbOff = cbBase + cbIdx * pgSize;
    ctx->pgSize = pgSize; ctx->cbBase = cbBase; ctx->cbIdx = cbIdx;
    ctx->s0 = s0; ctx->s1 = s1;
    ctx->sid[0] = sid[0]; ctx->sid[1] = sid[1];

    /* Stage-1 identity bypass: SCTLR.M=0, translation disabled, flat memory attributes. */
    Wr32(ctx->smmu, cbOff + 0x000U, 0U);
    Wr32(ctx->smmu, pgSize + 0x800U + 4U * cbIdx, 0x00000001U);
    Wr32(ctx->smmu, pgSize + 0x000U + 4U * cbIdx, 0x0001F300U);
    Wr32(ctx->smmu, cbOff + 0x010U, 0x00000060U);
    Wr32(ctx->smmu, cbOff + 0x020U, 0U); Wr32(ctx->smmu, cbOff + 0x024U, 0U);
    Wr32(ctx->smmu, cbOff + 0x028U, 0U); Wr32(ctx->smmu, cbOff + 0x02CU, 0U);
    Wr32(ctx->smmu, cbOff + 0x030U, 0x80A000A0U);
    Wr32(ctx->smmu, cbOff + 0x034U, 0U); Wr32(ctx->smmu, cbOff + 0x038U, 0U); Wr32(ctx->smmu, cbOff + 0x03CU, 0U);
    Wr32(ctx->smmu, cbOff + 0x000U, 0x0A5F00E0U);

    ctx->origS2cr0 = Rd32(ctx->smmu, 0x0C00U + 4U * s0);
    ctx->origS2cr1 = Rd32(ctx->smmu, 0x0C00U + 4U * s1);
    for (uint32_t s = 0; s < TB710_SMMU_SID_COUNT; s++) {
        uint32_t smrIdx = (s == 0U) ? s0 : s1;
        uint32_t smrVal = 0x80000000U | (msk[s] << 16) | sid[s];
        Wr32(ctx->smmu, 0x0C00U + 4U * smrIdx, cbIdx);
        Wr32(ctx->smmu, 0x0800U + 4U * smrIdx, smrVal);
        Tb710AudLogFmt("[SMMU] mapped SID 0x%x mask 0x%x -> SMR[%u] S2CR.CB=%u SMR=0x%08x\r\n",
                       sid[s], msk[s], smrIdx, cbIdx, smrVal);
    }
    Wr32(ctx->smmu, 0x070U, 0U);
    (void)PollMaskMs(ctx->smmu, 0x074U, 1U, 0U, 10U);
    ctx->active = TRUE;
    Tb710AudLogFmt("[SMMU] identity CB[%u]@0x%x ready sGFSR=0x%x\r\n",
                   cbIdx, cbOff, Rd32(ctx->smmu, 0x048U));
    return TRUE;
}

/* Shared-resource refcounting under CtrlLock for concurrent playback + capture */
static BOOLEAN SmmuAcquireLocked(TB710_AUD_HW *Hw, uint32_t clientBit) {
    if (Hw->SmmuUsers & clientBit) return TRUE;
    if (Hw->SmmuUsers == 0U && !AppsSmmuMapAudio(&Hw->Smmu, Hw->SidOverride)) {
        return FALSE;
    }
    Hw->SmmuUsers |= clientBit;
    return TRUE;
}

static VOID SmmuReleaseLocked(TB710_AUD_HW *Hw, uint32_t clientBit) {
    if (!(Hw->SmmuUsers & clientBit)) return;
    Hw->SmmuUsers &= ~clientBit;
    if (Hw->SmmuUsers == 0U && Hw->Smmu.active) {
        AppsSmmuUnmapAudio(&Hw->Smmu);
    }
}

static BOOLEAN LpassCoreAcquireLocked(TB710_AUD_HW *Hw, uint32_t clientBit) {
    if (Hw->LpassCoreUsers & clientBit) return TRUE;
    BOOLEAN ok = TRUE;
    if (Hw->LpassCoreUsers == 0U) {
        ok = PrmHwCoreReq(Hw, PARAM_ID_RSC_HW_CORE, TB710_LPASS_CORE_ID, TRUE);
    }
    if (ok) Hw->LpassCoreUsers |= clientBit;
    return ok;
}

static VOID LpassCoreReleaseLocked(TB710_AUD_HW *Hw, uint32_t clientBit) {
    if (!(Hw->LpassCoreUsers & clientBit)) return;
    Hw->LpassCoreUsers &= ~clientBit;
    if (Hw->LpassCoreUsers == 0U) {
        (void)PrmHwCoreReq(Hw, PARAM_ID_RSC_HW_CORE, TB710_LPASS_CORE_ID, FALSE);
    }
}

/* ============================================================================
 * GCC / TLMM / GENI I2C
 * ========================================================================== */
static VOID EnableHubI2cSe(TB710_AUD_HW *Hw) {
    volatile uint8_t *gcc = Hw->Gcc;
    volatile uint8_t *tlmm = Hw->Tlmm;

    uint32_t v = Rd32(gcc, GCC_QUPV3_I2C_VOTE);
    Wr32(gcc, GCC_QUPV3_I2C_VOTE, v | GCC_VOTE_CORE_BIT | GCC_VOTE_AHB_BIT | GCC_VOTE_SE4_BIT);
    BOOLEAN ahb = PollMaskMs(gcc, GCC_QUPV3_AHB_HALT_REG, 0x80000000U, 0U, 20U);
    BOOLEAN core = PollMaskMs(gcc, GCC_QUPV3_CORE_HALT_REG, 0x80000000U, 0U, 20U);
    if (Rd32(gcc, GCC_SE4_RCG_CMD_REG) & 0x80000000U) {
        Wr32(gcc, GCC_SE4_RCG_CMD_REG + 4U, 0U);
        Wr32(gcc, GCC_SE4_RCG_CMD_REG, 1U);
        (void)PollMaskMs(gcc, GCC_SE4_RCG_CMD_REG, 1U, 0U, 10U);
    }
    BOOLEAN se = PollMaskMs(gcc, GCC_SE4_HALT_REG, 0x80000000U, 0U, 20U);
    Tb710AudLogFmt("[AW] GENI SE4 clocks: ahb=%u core=%u se=%u vote=0x%08x\r\n",
                   ahb ? 1U : 0U, core ? 1U : 0U, se ? 1U : 0U,
                   Rd32(gcc, GCC_QUPV3_I2C_VOTE));

    /* SDA/SCL to func 1 with pull-up, drive strength 2 (pinctrl-sm8650: drv_bit 6). */
    for (uint32_t i = 0; i < 2U; i++) {
        uint32_t pin = (i == 0U) ? TLMM_I2C_SDA : TLMM_I2C_SCL;
        uint32_t cfg = Rd32(tlmm, TLMM_CTL(pin));
        cfg &= ~(TLMM_MUX_MASK | TLMM_PULL_MASK | (0x7U << 6));
        if (cfg & TLMM_EGPIO_PRESENT) cfg |= TLMM_EGPIO_EN;
        cfg |= (1U << 2) | TLMM_PULL_MASK | (2U << 6);
        Wr32(tlmm, TLMM_CTL(pin), cfg);
        Tb710AudLogFmt("[AW] TLMM gpio%u i2c cfg=0x%08x\r\n", pin, cfg);
    }
    KeStallExecutionProcessor(50U);
}

static VOID GeniI2cAbort(volatile uint8_t *se) {
    Wr32(se, SE_GENI_M_CMD_CTRL_REG, M_GENI_CMD_ABORT);
    (void)PollMaskMs(se, SE_GENI_STATUS, M_GENI_CMD_ACTIVE, 0U, 10U);
    Wr32(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
}

static VOID GeniI2cSetup(volatile uint8_t *se) {
    Wr32(se, SE_GSI_EVENT_EN, 0U);
    Wr32(se, SE_IRQ_EN, 0U);
    Wr32(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
    Wr32(se, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFU);
    Wr32(se, SE_DMA_TX_IRQ_CLR, 0xFFFFFFFFU);
    Wr32(se, SE_DMA_RX_IRQ_CLR, 0xFFFFFFFFU);
    Wr32(se, GENI_CGC_CTRL, Rd32(se, GENI_CGC_CTRL) | 0x7FU);
    Wr32(se, SE_DMA_GENERAL_CFG, Rd32(se, SE_DMA_GENERAL_CFG) | 0x0FU);
    Wr32(se, GENI_OUTPUT_CTRL, 0x7FU);
    Wr32(se, GENI_FORCE_DEFAULT_REG, 1U);
    Wr32(se, SE_GENI_DMA_MODE_EN, 0U);
    for (uint32_t d = 0U; d < 16U; d++) {
        if ((Rd32(se, SE_GENI_RX_FIFO_STATUS) & 0x01FFFFFFU) == 0U) break;
        (void)Rd32(se, SE_GENI_RX_FIFOn);
    }
    Wr32(se, SE_GENI_BYTE_GRAN, 0U);
    Wr32(se, SE_GENI_TX_PACKING_CFG0, PACKING_4X8_MSB_CFG0);
    Wr32(se, SE_GENI_TX_PACKING_CFG1, PACKING_4X8_MSB_CFG1);
    Wr32(se, SE_GENI_RX_PACKING_CFG0, PACKING_4X8_MSB_CFG0);
    Wr32(se, SE_GENI_RX_PACKING_CFG1, PACKING_4X8_MSB_CFG1);
    Wr32(se, SE_GENI_CLK_SEL, 0U);
    Wr32(se, GENI_SER_M_CLK_CFG, I2C_100K_SER_M_CLK_CFG);
    Wr32(se, SE_I2C_SCL_COUNTERS, I2C_100K_SCL_COUNTERS);
    Wr32(se, SE_GENI_TX_WATERMARK, 0U);
    Wr32(se, SE_GENI_RX_WATERMARK, 1U);
}

/* GENI 4x8 FIFO packing (i2c-qcom-geni.c / s23aud_hw.c): byte i occupies bits [8i+7 : 8i]. */
static uint32_t GeniPackBytes(const uint8_t *b, uint32_t n) {
    uint32_t w = 0U;
    for (uint32_t i = 0; i < n; i++) w |= (uint32_t)b[i] << (8U * i);
    return w;
}

static uint32_t GeniI2cWrite(volatile uint8_t *se, uint8_t addr7, const uint8_t *buf, uint32_t n) {
    if (Rd32(se, SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) GeniI2cAbort(se);
    if (Rd32(se, SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) return 0xE0000002U;
    GeniI2cSetup(se);

    /* BIT(2) = STOP_STRETCH (hold bus); 0 emits normal STOP on completion. */
    uint32_t mp = ((uint32_t)(addr7 & 0x7FU) << I2C_SLV_ADDR_SHFT);
    Wr32(se, SE_I2C_TX_TRANS_LEN, n);
    Wr32(se, SE_GENI_M_CMD0, (I2C_OP_WRITE << 27) | mp);
    for (uint32_t off = 0; off < n; off += 4U) {
        uint32_t chunk = (n - off > 4U) ? 4U : (n - off);
        Wr32(se, SE_GENI_TX_FIFOn, GeniPackBytes(buf + off, chunk));
    }

    uint32_t st = 0U;
    for (ULONG t = 0; t < 4000U; t++) {
        st = Rd32(se, SE_GENI_M_IRQ_STATUS);
        if (st & (M_CMD_DONE_EN | M_I2C_ERR_MASK)) {
            Wr32(se, SE_GENI_M_IRQ_CLEAR, st);
            if (st & M_I2C_ERR_MASK) { GeniI2cAbort(se); return st; }
            return 0U;
        }
        KeStallExecutionProcessor(5U);
    }
    GeniI2cAbort(se);
    return 0xE0000040U;
}

/* Combined repeated-START write-then-read (STOP_STRETCH on TX, STOP on RX). */
static uint32_t GeniI2cWriteRead(volatile uint8_t *se, uint8_t addr7,
                                 const uint8_t *tx, uint32_t txLen,
                                 uint8_t *rx, uint32_t rxLen) {
    if (Rd32(se, SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) GeniI2cAbort(se);
    if (Rd32(se, SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) return 0xE0000002U;
    GeniI2cSetup(se);

    uint32_t mp = ((uint32_t)(addr7 & 0x7FU) << I2C_SLV_ADDR_SHFT) | I2C_STOP_STRETCH;
    Wr32(se, SE_I2C_TX_TRANS_LEN, txLen);
    Wr32(se, SE_GENI_M_CMD0, (I2C_OP_WRITE << 27) | mp);
    Wr32(se, SE_GENI_TX_FIFOn, GeniPackBytes(tx, txLen));

    uint32_t st = 0U;
    BOOLEAN done = FALSE;
    for (ULONG t = 0; t < 4000U; t++) {
        st = Rd32(se, SE_GENI_M_IRQ_STATUS);
        if (st & (M_CMD_DONE_EN | M_I2C_ERR_MASK)) {
            Wr32(se, SE_GENI_M_IRQ_CLEAR, st);
            done = TRUE;
            break;
        }
        KeStallExecutionProcessor(5U);
    }
    if (!done || (st & M_I2C_ERR_MASK)) { GeniI2cAbort(se); return done ? st : 0xE0000010U; }

    mp = ((uint32_t)(addr7 & 0x7FU) << I2C_SLV_ADDR_SHFT);
    Wr32(se, SE_I2C_RX_TRANS_LEN, rxLen);
    Wr32(se, SE_GENI_M_CMD0, (I2C_OP_READ << 27) | mp);

    done = FALSE;
    for (ULONG t = 0; t < 4000U; t++) {
        st = Rd32(se, SE_GENI_M_IRQ_STATUS);
        if (st & (M_CMD_DONE_EN | M_I2C_ERR_MASK)) {
            Wr32(se, SE_GENI_M_IRQ_CLEAR, st);
            done = TRUE;
            break;
        }
        KeStallExecutionProcessor(5U);
    }
    if (!done || (st & M_I2C_ERR_MASK)) { GeniI2cAbort(se); return done ? st : 0xE0000020U; }
    if ((Rd32(se, SE_GENI_RX_FIFO_STATUS) & 0x01FFFFFFU) == 0U) return 0xE0000030U;
    uint32_t rxw = Rd32(se, SE_GENI_RX_FIFOn);
    for (uint32_t i = 0; i < rxLen; i++) rx[i] = (uint8_t)(rxw >> (8U * i));
    return 0U;
}

/* ============================================================================
 * AW88461 register access. The vendor driver (sound/soc/codecs/aw88461.c) is an 8-bit register
 * address with a big-endian 16-bit value; DESIGN.md/task assumed a 16-bit register address.
 * Both are implemented and the probe logs which one returns the real chip ID (0x2308), so the
 * answer comes from the hardware instead of from a guess.
 * ========================================================================== */
#define AW_FRAME_8_16   0U
#define AW_FRAME_16_16  1U

static uint32_t AwReadReg(TB710_AUD_HW *Hw, UCHAR addr7, UCHAR reg, uint16_t *val) {
    uint8_t tx[2];
    uint8_t rx[2];
    uint32_t txLen;

    if (Hw->AmpFraming == AW_FRAME_16_16) {
        tx[0] = reg;
        tx[1] = 0U;
        txLen = 2U;
    } else {
        tx[0] = reg;
        txLen = 1U;
    }
    uint32_t err = GeniI2cWriteRead(Hw->Se, addr7, tx, txLen, rx, 2U);
    if (err != 0U) return err;
    *val = (uint16_t)(((uint16_t)rx[0] << 8) | rx[1]);   /* big-endian, REGMAP_ENDIAN_BIG */
    return 0U;
}

static uint32_t AwWriteReg(TB710_AUD_HW *Hw, UCHAR addr7, UCHAR reg, uint16_t val) {
    uint8_t buf[4];
    uint32_t txLen;
    if (Hw->AmpFraming == AW_FRAME_16_16) {
        buf[0] = reg;
        buf[1] = 0U;
        buf[2] = (uint8_t)(val >> 8);
        buf[3] = (uint8_t)val;
        txLen = 4U;
    } else {
        buf[0] = reg;
        buf[1] = (uint8_t)(val >> 8);
        buf[2] = (uint8_t)val;
        txLen = 3U;
    }
    return GeniI2cWrite(Hw->Se, addr7, buf, txLen);
}

static uint32_t AwUpdateBits(TB710_AUD_HW *Hw, UCHAR addr7, UCHAR reg, uint16_t mask, uint16_t val) {
    uint16_t cur = 0U;
    uint32_t err = AwReadReg(Hw, addr7, reg, &cur);
    if (err != 0U) return err;
    return AwWriteReg(Hw, addr7, reg, (uint16_t)((cur & ~mask) | (val & mask)));
}

/* AW88461 RSTN is active-low (aw882xx_hw_reset drives 0 for 1ms then 1 to release reset).
 * Note: gpio2 has egpio_present (bit 11); per pinctrl-msm.c, setting egpio_enable (bit 12)
 * claims pin ownership for APPS TLMM (clearing it hands the pin to remote egpio). */
static VOID AwSetResetLine(TB710_AUD_HW *Hw, BOOLEAN Assert) {
    for (uint32_t i = 0; i < TB710_AMP_COUNT; i++) {
        uint32_t pin = g_AwResetGpio[i];
        uint32_t cfg = Rd32(Hw->Tlmm, TLMM_CTL(pin));
        cfg &= ~(TLMM_MUX_MASK | TLMM_PULL_MASK | (0x7U << 6));  /* func 0 = plain GPIO */
        if (cfg & TLMM_EGPIO_PRESENT) cfg |= TLMM_EGPIO_EN;      /* APPS claims egpio pin */
        cfg |= (2U << 6) | TLMM_OE;                              /* 6 mA drive, output enabled */
        Wr32(Hw->Tlmm, TLMM_CTL(pin), cfg);
        Wr32(Hw->Tlmm, TLMM_CTL(pin) + 4U, Assert ? 0U : TLMM_OUT);
    }
}

static uint8_t AwProbeChipId(TB710_AUD_HW *Hw) {
    uint8_t mask = 0U;
    for (uint32_t i = 0; i < TB710_AMP_COUNT; i++) {
        uint16_t id = 0U;
        uint32_t err = AwReadReg(Hw, g_AwAddr7[i], AW88461_REG_ID, &id);
        Tb710AudLogFmt("[AW] amp%u @0x%02x chip id=0x%04x err=0x%x framing=%s\r\n",
                       i, g_AwAddr7[i], id, err,
                       (Hw->AmpFraming == AW_FRAME_16_16) ? "16/16" : "8/16BE");
        if (err == 0U && id == AW88461_CHIP_ID) mask |= (uint8_t)(1U << i);
    }
    return mask;
}

/* Write one ACF register table, applying the vendor's power/volume overrides. */
static uint32_t AwWriteAcfTable(TB710_AUD_HW *Hw, UCHAR addr7, uint32_t amp,
                                const AW88461_REG_PAIR *tbl, uint32_t count) {
    uint32_t err = 0U;
    for (uint32_t i = 0; i < count && err == 0U; i++) {
        uint8_t reg = (uint8_t)tbl[i].Reg;
        uint16_t val = tbl[i].Val;
        if (reg == 0xFFU) continue;                          /* ACF sentinel */
        if (reg == AW88461_REG_SYSINTM) val = 0xFFFFU;
        if (reg == AW88461_REG_SYSCTRL) {
            Hw->AmpTxEn[amp] = val & AW88461_TXEN;
            val |= (uint16_t)(AW88461_PWDN | AW88461_AMPPD | AW88461_HMUTE | AW88461_ULS_HMUTE);
            val &= (uint16_t)~AW88461_TXEN;
        }
        if (reg == AW88461_REG_SYSCTRL2) {
            Hw->AmpVol[amp] = val & AW88461_VOLUME;
            val = (uint16_t)((val & ~AW88461_VOLUME) | AW88461_VOLUME);   /* start fully attenuated */
        }
        err = AwWriteReg(Hw, addr7, reg, val);
        if (err != 0U) Tb710AudLogFmt("[AW] amp%u @0x%02x write reg 0x%02x=0x%04x err=0x%x\r\n",
                                      amp, addr7, reg, val, err);
    }
    return err;
}

static uint32_t AwFadeVolume(TB710_AUD_HW *Hw, UCHAR addr7, uint32_t from, uint32_t to, ULONG delayUs) {
    uint32_t cur = from;
    uint32_t err = 0U;
    while (cur != to && err == 0U) {
        err = AwUpdateBits(Hw, addr7, AW88461_REG_SYSCTRL2, AW88461_VOLUME, (uint16_t)cur);
        if (err != 0U) return err;
        KeStallExecutionProcessor(delayUs);
        if (cur < to) cur = (cur + 64U < to) ? (cur + 64U) : to;
        else          cur = (cur > to + 64U) ? (cur - 64U) : to;
    }
    return AwUpdateBits(Hw, addr7, AW88461_REG_SYSCTRL2, AW88461_VOLUME, (uint16_t)to);
}

static uint32_t AwApplyAmpGainLocked(TB710_AUD_HW *Hw, uint32_t amp) {
    UCHAR a = g_AwAddr7[amp];
    BOOLEAN muted = Hw->Muted[amp & 1U];
    if (muted) {
        uint32_t err = AwUpdateBits(Hw, a, AW88461_REG_SYSCTRL2, AW88461_VOLUME, AW88461_VOLUME);
        err |= AwUpdateBits(Hw, a, AW88461_REG_SYSCTRL, AW88461_HMUTE, AW88461_HMUTE);
        return err;
    }
    uint32_t vol = AwComputeAmpAtten(Hw, amp);
    uint32_t err = AwUpdateBits(Hw, a, AW88461_REG_SYSCTRL2, AW88461_VOLUME, (uint16_t)vol);
    err |= AwUpdateBits(Hw, a, AW88461_REG_SYSCTRL, (uint16_t)(AW88461_HMUTE | AW88461_ULS_HMUTE), 0U);
    return err;
}

static VOID AwForceSafeOff(TB710_AUD_HW *Hw, UCHAR addr7) {
    (void)AwUpdateBits(Hw, addr7, AW88461_REG_SYSCTRL,
                       (uint16_t)(AW88461_HMUTE | AW88461_ULS_HMUTE | AW88461_TXEN |
                                  AW88461_AMPPD | AW88461_PWDN),
                       (uint16_t)(AW88461_HMUTE | AW88461_ULS_HMUTE |
                                  AW88461_AMPPD | AW88461_PWDN));
}

/* Power all detected amps up or down in lockstep (~15-20 ms total instead of 4x serial waits),
 * keeping L/R speakers phase-aligned at startup and forcing any faulted amp back to PWDN+HMUTE. */
static VOID AwPowerAll(TB710_AUD_HW *Hw, BOOLEAN Up) {
    if (!Hw->AmpsPresent || Hw->AmpMask == 0U) return;
    LockMutex(&Hw->AmpLock);
    if (Up) {
        uint8_t active = 0U;
        uint32_t lastErr = 0U;
        for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
            if (!(Hw->AmpMask & (1U << amp))) continue;
            uint32_t err = AwUpdateBits(Hw, g_AwAddr7[amp], AW88461_REG_SYSCTRL, AW88461_PWDN, 0U);
            if (err == 0U) active |= (uint8_t)(1U << amp);
            else { lastErr = err; AwForceSafeOff(Hw, g_AwAddr7[amp]); }
        }
        SleepMs(2U);

        /* Poll PLL lock across all active amps in parallel (100 ms vendor budget). */
        uint8_t locked = 0U;
        uint16_t lastSt[TB710_AMP_COUNT] = { 0 };
        for (uint32_t t = 0; t < 50U && locked != active; t++) {
            for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
                if (!(active & (1U << amp)) || (locked & (1U << amp))) continue;
                uint16_t st = 0U;
                if (AwReadReg(Hw, g_AwAddr7[amp], AW88461_REG_SYSST, &st) == 0U) {
                    lastSt[amp] = st;
                    if ((st & AW88461_PLL_LOCK) == AW88461_PLL_LOCK) locked |= (uint8_t)(1U << amp);
                }
            }
            if (locked != active) SleepMs(2U);
        }
        for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
            if ((active & (1U << amp)) && !(locked & (1U << amp))) {
                Tb710AudLogFmt("[AW] amp%u @0x%02x PLL lock timeout sysst=0x%04x\r\n",
                               amp, g_AwAddr7[amp], lastSt[amp]);
                AwForceSafeOff(Hw, g_AwAddr7[amp]);
                lastErr = 0xE0000050U;
            }
        }
        active = locked;

        uint16_t wantReady[TB710_AMP_COUNT] = { 0 };
        for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
            if (!(active & (1U << amp))) continue;
            UCHAR a = g_AwAddr7[amp];
            uint32_t err = AwUpdateBits(Hw, a, AW88461_REG_SYSCTRL, AW88461_AMPPD, 0U);
            if (err != 0U) { lastErr = err; active &= (uint8_t)~(1U << amp); AwForceSafeOff(Hw, a); continue; }
            uint16_t ng = 0U;
            wantReady[amp] = (uint16_t)(AW88461_PLL_LOCK | AW88461_BOOST_READY);
            if (AwReadReg(Hw, a, AW88461_REG_NGCTRL3, &ng) == 0U && (ng & AW88461_NOISE_GATE) == 0U) {
                wantReady[amp] |= AW88461_SWITCHING;
            }
        }
        if (active != 0U) SleepMs(2U);

        uint8_t readyMask = 0U;
        for (uint32_t t = 0; t < 10U && readyMask != active; t++) {
            for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
                if (!(active & (1U << amp)) || (readyMask & (1U << amp))) continue;
                uint16_t st = 0U;
                if (AwReadReg(Hw, g_AwAddr7[amp], AW88461_REG_SYSST, &st) == 0U) {
                    lastSt[amp] = st;
                    if ((st & wantReady[amp]) == wantReady[amp]) readyMask |= (uint8_t)(1U << amp);
                }
            }
            if (readyMask != active) SleepMs(2U);
        }

        uint8_t upMask = 0U;
        for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
            if (!(active & (1U << amp))) continue;
            UCHAR a = g_AwAddr7[amp];
            if (!(readyMask & (1U << amp))) {
                Tb710AudLogFmt("[AW] amp%u @0x%02x not ready sysst=0x%04x want=0x%04x\r\n",
                               amp, a, lastSt[amp], wantReady[amp]);
                AwForceSafeOff(Hw, a);
                lastErr = 0xE0000051U;
                continue;
            }
            if (lastSt[amp] & AW88461_FAULTS) {
                Tb710AudLogFmt("[AW] amp%u @0x%02x fault sysst=0x%04x\r\n", amp, a, lastSt[amp]);
                AwForceSafeOff(Hw, a);
                lastErr = 0xE0000052U;
                continue;
            }
            uint32_t err = AwUpdateBits(Hw, a, AW88461_REG_SYSCTRL, AW88461_TXEN, (uint16_t)Hw->AmpTxEn[amp]);
            BOOLEAN muted = Hw->Muted[amp & 1U];
            uint32_t vol = AwComputeAmpAtten(Hw, amp);
            if (err == 0U && !muted) {
                err = AwUpdateBits(Hw, a, AW88461_REG_SYSCTRL, (uint16_t)(AW88461_HMUTE | AW88461_ULS_HMUTE), 0U);
                if (err == 0U) err = AwFadeVolume(Hw, a, AW88461_VOLUME, vol, 100U);
            } else if (err == 0U) {
                err = AwUpdateBits(Hw, a, AW88461_REG_SYSCTRL2, AW88461_VOLUME, AW88461_VOLUME);
            }
            Tb710AudLogFmt("[AW] amp%u @0x%02x powered up sysst=0x%04x vol=%u mute=%u err=0x%x\r\n",
                           amp, a, lastSt[amp], vol, muted ? 1U : 0U, err);
            if (err == 0U) upMask |= (uint8_t)(1U << amp);
            else { lastErr = err; AwForceSafeOff(Hw, a); }
        }
        Hw->AmpsPowered = (upMask != 0U);
        Tb710AudLogFmt("[AW] power up mask=0x%x/0x%x (lastErr=0x%x)\r\n", upMask, Hw->AmpMask, lastErr);
    } else if (Hw->AmpsPowered) {
        for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
            if (!(Hw->AmpMask & (1U << amp))) continue;
            UCHAR a = g_AwAddr7[amp];
            (void)AwUpdateBits(Hw, a, AW88461_REG_SYSCTRL, AW88461_ULS_HMUTE, AW88461_ULS_HMUTE);
            (void)AwFadeVolume(Hw, a, AwComputeAmpAtten(Hw, amp), AW88461_VOLUME, 150U);
            (void)AwUpdateBits(Hw, a, AW88461_REG_SYSCTRL, AW88461_HMUTE, AW88461_HMUTE);
        }
        SleepMs(10U);
        for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
            if (!(Hw->AmpMask & (1U << amp))) continue;
            (void)AwUpdateBits(Hw, g_AwAddr7[amp], AW88461_REG_SYSCTRL, AW88461_TXEN, 0U);
        }
        SleepMs(1U);
        for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
            if (!(Hw->AmpMask & (1U << amp))) continue;
            (void)AwUpdateBits(Hw, g_AwAddr7[amp], AW88461_REG_SYSCTRL,
                               (uint16_t)(AW88461_AMPPD | AW88461_PWDN),
                               (uint16_t)(AW88461_AMPPD | AW88461_PWDN));
        }
        Hw->AmpsPowered = FALSE;
        Tb710AudLogFmt("[AW] power down ok\r\n");
    }
    UnlockMutex(&Hw->AmpLock);
}

/* Reset, identify and load the ACF profile into all four amplifiers (PASSIVE_LEVEL). */
static BOOLEAN AwInitAll(TB710_AUD_HW *Hw) {
    if (!Hw->Se || !Hw->Tlmm) return FALSE;
    EnableHubI2cSe(Hw);

    /* Vendor probe order (aw88461.c): assert reset, 1 ms, release, >= 2 ms, then read the ID. */
    AwSetResetLine(Hw, TRUE);
    SleepMs(1U);
    AwSetResetLine(Hw, FALSE);
    SleepMs(2U);
    for (uint32_t i = 0; i < TB710_AMP_COUNT; i++) {
        uint32_t pin = g_AwResetGpio[i];
        Tb710AudLogFmt("[AW] rst gpio%u ctl=0x%08x io=0x%x\r\n",
                       pin, Rd32(Hw->Tlmm, TLMM_CTL(pin)), Rd32(Hw->Tlmm, TLMM_CTL(pin) + 4U));
    }

    Hw->AmpFraming = AW_FRAME_8_16;
    Hw->AmpMask = AwProbeChipId(Hw);
    if (Hw->AmpMask == 0U) {
        Tb710AudLogFmt("[AW] 8/16 framing found no amps, retrying 16/16\r\n");
        SleepMs(1U);
        AwSetResetLine(Hw, TRUE);
        SleepMs(1U);
        AwSetResetLine(Hw, FALSE);
        SleepMs(2U);
        Hw->AmpFraming = AW_FRAME_16_16;
        Hw->AmpMask = AwProbeChipId(Hw);
        if (Hw->AmpMask == 0U) {
            Tb710AudLogFmt("[AW] no framing identified any AW88461 - amplifiers disabled\r\n");
            return FALSE;
        }
    }

    uint8_t readyMask = 0U;
    for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
        if ((Hw->AmpMask & (1U << amp)) == 0U) continue;
        UCHAR a = g_AwAddr7[amp];
        uint32_t err = AwWriteReg(Hw, a, AW88461_REG_ID, AW88461_SOFT_RESET);
        if (err != 0U) {
            Tb710AudLogFmt("[AW] amp%u @0x%02x soft reset err=0x%x\r\n", amp, a, err);
            continue;
        }
        SleepMs(1U);
        err = AwWriteAcfTable(Hw, a, amp, g_Aw88461AcfMusic,
                              (uint32_t)(sizeof(g_Aw88461AcfMusic) / sizeof(g_Aw88461AcfMusic[0])));
        for (uint32_t i = 0; i < AW88461_TDM_SLOT_REGS && err == 0U; i++) {
            err = AwWriteReg(Hw, a, (uint8_t)g_Aw88461TdmSlot[amp][i].Reg,
                             g_Aw88461TdmSlot[amp][i].Val);
        }
        uint16_t ctl1 = 0U;
        (void)AwReadReg(Hw, a, 0x06U, &ctl1);
        Tb710AudLogFmt("[AW] amp%u @0x%02x slot%u ACF loaded err=0x%x I2SCTRL1=0x%04x txen=0x%x vol=%u\r\n",
                       amp, a, amp, err, ctl1, Hw->AmpTxEn[amp], Hw->AmpVol[amp]);
        if (err == 0U) readyMask |= (uint8_t)(1U << amp);
    }
    Hw->AmpMask = readyMask;
    Hw->AmpsPresent = (readyMask != 0U);
    Tb710AudLogFmt("[AW] AW88461 ready mask=0x%x for TDM slots 0..3, %u bit, %u Hz\r\n",
                   readyMask, TDM_SLOT_WIDTH, TB710_SAMPLE_RATE);
    return Hw->AmpsPresent;
}

/* ============================================================================
 * Pull-mode position reader & 1 ms high-res WaveRT notification thread
 * (Zero GPR traffic during playback: ADSP pulls RingPa directly in hardware.)
 * ========================================================================== */
static VOID SignalNotificationEvents(TB710_AUD_HW *Hw) {
    KIRQL irql;
    KeAcquireSpinLock(&Hw->EventLock, &irql);
    for (ULONG i = 0; i < TB710_MAX_NOTIFY_EVENTS; i++) {
        if (Hw->NotifyEvents[i]) {
            KeSetEvent(Hw->NotifyEvents[i], IO_SOUND_INCREMENT, FALSE);
        }
    }
    KeReleaseSpinLock(&Hw->EventLock, irql);
}

static ULONGLONG Tb710AudSamplePullPos(TB710_AUD_HW *Hw, ULONGLONG *OutPrevBytes) {
    KIRQL irql;
    KeAcquireSpinLock(&Hw->PosLock, &irql);
    ULONGLONG prevBytes = (ULONGLONG)Hw->CompletedBytes;
    const AR_SHMEM_POS_BUF *pb = Hw->PosVa;
    if (pb && Hw->RingSize > 0U && InterlockedCompareExchange(&Hw->StreamActive, 0, 0)) {
        uint32_t fc1 = 0U, fc2 = 1U, idx = Hw->LastPosIndex;
        for (int r = 0; r < 10; r++) {
            KeMemoryBarrier();
            fc1 = pb->FrameCounter;
            KeMemoryBarrier();
            idx = pb->Index;
            KeMemoryBarrier();
            fc2 = pb->FrameCounter;
            if (fc1 == fc2) break;
        }
        if (fc1 == fc2 && idx < Hw->RingSize) {
            uint32_t delta = Tb710RingDelta(Hw->LastPosIndex, idx, Hw->RingSize);
            Hw->LastPosIndex = idx;
            Hw->LastFrameCounter = fc1;
            Hw->CompletedBytes += (LONGLONG)delta;
        }
    }
    ULONGLONG curBytes = (ULONGLONG)Hw->CompletedBytes;
    KeReleaseSpinLock(&Hw->PosLock, irql);
    if (OutPrevBytes) *OutPrevBytes = prevBytes;
    return curBytes;
}

static VOID Tb710AudPumpTimerCb(_In_ PEX_TIMER Timer, _In_opt_ PVOID Context) {
    UNREFERENCED_PARAMETER(Timer);
    PKEVENT ev = (PKEVENT)Context;
    if (ev) KeSetEvent(ev, IO_SOUND_INCREMENT, FALSE);
}

static VOID Tb710AudPumpThreadProc(PVOID Context) {
    TB710_AUD_HW *Hw = (TB710_AUD_HW *)Context;
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY + 4);

    EXT_SET_PARAMETERS timerParams;
    ExInitializeSetTimerParameters(&timerParams);
    PVOID waitObjs[2];
    waitObjs[0] = &Hw->PumpTickEvent;
    waitObjs[1] = &Hw->PumpStopEvent;

    while (!InterlockedCompareExchange(&Hw->PumpTerminate, 0, 0)) {
        KeSetEvent(&Hw->PumpIdleEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(&Hw->PumpWakeEvent, Executive, KernelMode, FALSE, NULL);
        if (InterlockedCompareExchange(&Hw->PumpTerminate, 0, 0)) break;
        if (!InterlockedCompareExchange(&Hw->StreamActive, 0, 0)) continue;

        KeClearEvent(&Hw->PumpIdleEvent);
        ULONGLONG lastPeriod = (Hw->PeriodBytes > 0U) ?
            (Tb710AudSamplePullPos(Hw, NULL) / Hw->PeriodBytes) : 0ULL;

        while (!InterlockedCompareExchange(&Hw->StreamStopReq, 0, 0) &&
               !InterlockedCompareExchange(&Hw->PumpTerminate, 0, 0)) {
            ULONGLONG curBytes = Tb710AudSamplePullPos(Hw, NULL);
            if (Hw->PeriodBytes > 0U) {
                ULONGLONG curPeriod = curBytes / Hw->PeriodBytes;
                if (curPeriod != lastPeriod) {
                    lastPeriod = curPeriod;
                    SignalNotificationEvents(Hw);
                }
            }
            if (Hw->PumpTimer) {
                KeClearEvent(&Hw->PumpTickEvent);
                (void)ExSetTimer(Hw->PumpTimer, -10000LL, 0LL, &timerParams);   /* 1 ms high-res tick */
                (void)KeWaitForMultipleObjects(2U, waitObjs, WaitAny, Executive, KernelMode, FALSE, NULL, NULL);
            } else {
                SleepMs(1U);
            }
        }
        if (Hw->PumpTimer) (void)ExCancelTimer(Hw->PumpTimer, NULL);
        KeSetEvent(&Hw->PumpIdleEvent, IO_NO_INCREMENT, FALSE);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ============================================================================
 * SPF bring-up: the ADSP is already booted and GLINK is owned by tb710batt
 * ========================================================================== */
static BOOLEAN EnsureSpfReadyLocked(TB710_AUD_HW *Hw) {
    if (Hw->SpfReady) return TRUE;
    if (!Tb710AdspOpen(Hw)) {
        Tb710AudLogFmt("[GPR] adsp control device unavailable (tb710batt not loaded?)\r\n");
        return FALSE;
    }
    for (int t = 0; t < 20; t++) {
        if (GprSendSync(Hw, APM_MODULE_INSTANCE_ID, CLIENT_GPR_PORT, (uint32_t)(100 + t),
                        APM_CMD_GET_SPF_STATE, NULL, 0U, APM_CMD_RSP_GET_SPF_STATE) &&
            Hw->RspStatus == 1U) {
            Hw->SpfReady = TRUE;
            Tb710AudLogFmt("[GPR] SPF state = 1 (AudioReach alive)\r\n");
            return TRUE;
        }
        SleepMs(100U);
    }
    Tb710AudLogFmt("[GPR] SPF never reported state 1\r\n");
    return FALSE;
}

/* ============================================================================
 * Public API
 * ========================================================================== */
static VOID Tb710AudCapPumpThreadProc(PVOID Context);

NTSTATUS Tb710AudHwCreate(TB710_AUD_HW **OutHw) {
    if (!g_logLockInit) {
        KeInitializeSpinLock(&g_logLock);
        g_logLockInit = TRUE;
    }
    Tb710AudLogFmt("=== tb710audio.sys v1.1.1.0 starting (SM8650 / TB710FU + WCD9395 Mic) ===\r\n");
    Tb710AudLogFlush();

    TB710_AUD_HW *hw = (TB710_AUD_HW *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(TB710_AUD_HW), TB710_AUDIO_TAG);
    if (!hw) return STATUS_INSUFFICIENT_RESOURCES;

    KeInitializeMutex(&hw->CtrlLock, 0U);
    KeInitializeMutex(&hw->AmpLock, 0U);
    KeInitializeSpinLock(&hw->EventLock);
    KeInitializeSpinLock(&hw->PosLock);
    KeInitializeSpinLock(&hw->CapEventLock);
    KeInitializeSpinLock(&hw->CapPosLock);
    KeInitializeEvent(&hw->PumpWakeEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&hw->PumpTickEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&hw->PumpStopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&hw->PumpIdleEvent, NotificationEvent, TRUE);
    KeInitializeEvent(&hw->CapPumpWakeEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&hw->CapPumpTickEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&hw->CapPumpStopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&hw->CapPumpIdleEvent, NotificationEvent, TRUE);
    (void)KeQueryPerformanceCounter(&hw->QpcFreq);
    if (hw->QpcFreq.QuadPart <= 0) hw->QpcFreq.QuadPart = 19200000LL;

    hw->PumpTimer = ExAllocateTimer(Tb710AudPumpTimerCb, &hw->PumpTickEvent, EX_TIMER_HIGH_RESOLUTION);
    if (hw->PumpTimer) {
        hw->PumpHighResTimer = TRUE;
    } else {
        hw->PumpTimer = ExAllocateTimer(Tb710AudPumpTimerCb, &hw->PumpTickEvent, 0U);
        hw->PumpHighResTimer = FALSE;
    }
    hw->CapPumpTimer = ExAllocateTimer(Tb710AudPumpTimerCb, &hw->CapPumpTickEvent, EX_TIMER_HIGH_RESOLUTION);
    if (!hw->CapPumpTimer) {
        hw->CapPumpTimer = ExAllocateTimer(Tb710AudPumpTimerCb, &hw->CapPumpTickEvent, 0U);
    }

    PHYSICAL_ADDRESS lo, hi, boundary;
    lo.QuadPart = 0LL;
    hi.QuadPart = 0xFFFFFFFFLL;
    boundary.QuadPart = 0LL;
    hw->PosVa = (AR_SHMEM_POS_BUF *)MmAllocateContiguousMemorySpecifyCache(
        POS_BUF_SIZE, lo, hi, boundary, MmNonCached);
    if (!hw->PosVa) {
        Tb710AudLogFmt("[HW] FATAL: failed to allocate 4 KB pull-mode position buffer\r\n");
        Tb710AudLogFlush();
        Tb710AudHwDestroy(hw);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(hw->PosVa, POS_BUF_SIZE);
    hw->PosPa = (ULONGLONG)MmGetPhysicalAddress(hw->PosVa).QuadPart;
    hw->PosDmaAddr = hw->PosPa | AUDIO_SMMU_SID_BITS;

    hw->CapPosVa = (AR_SHMEM_POS_BUF *)MmAllocateContiguousMemorySpecifyCache(
        POS_BUF_SIZE, lo, hi, boundary, MmNonCached);
    if (!hw->CapPosVa) {
        Tb710AudLogFmt("[MIC] FATAL: failed to allocate 4 KB push-mode position buffer\r\n");
        Tb710AudLogFlush();
        Tb710AudHwDestroy(hw);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(hw->CapPosVa, POS_BUF_SIZE);
    hw->CapPosPa = (ULONGLONG)MmGetPhysicalAddress(hw->CapPosVa).QuadPart;
    hw->CapPosDmaAddr = hw->CapPosPa | AUDIO_SMMU_SID_BITS;

    hw->VolFixedDb[0] = TB710_VOL_DEFAULT_DB_FIXED;
    hw->VolFixedDb[1] = TB710_VOL_DEFAULT_DB_FIXED;
    hw->Muted[0] = FALSE;
    hw->Muted[1] = FALSE;
    hw->CapVolFixedDb[0] = TB710_MIC_VOL_DEFAULT_DB_FIXED;
    hw->CapVolFixedDb[1] = TB710_MIC_VOL_DEFAULT_DB_FIXED;
    hw->CapMuted[0] = FALSE;
    hw->CapMuted[1] = FALSE;
    hw->HostBits = TB710_BITS_MAX;

    hw->SidOverride = Tb710AudReadRegDword(L"SidOverride", 0U);
    hw->TdmClkId = Tb710AudReadRegDword(L"TdmClkId", TB710_TDM_CLK_ID_DEFAULT);
    hw->TdmClkHz = Tb710AudReadRegDword(L"TdmClkHz", TB710_TDM_CLK_HZ_DEFAULT);
    hw->AmpExtraAtten = Tb710AudReadRegDword(L"AmpExtraAtten", TB710_AMP_SAFETY_ATTEN_DEFAULT);
    if (hw->AmpExtraAtten > 512U) hw->AmpExtraAtten = 512U;
    if (hw->TdmClkId == 0U) hw->TdmClkId = TB710_TDM_CLK_ID_DEFAULT;
    if (hw->TdmClkHz == 0U) hw->TdmClkHz = TB710_TDM_CLK_HZ_DEFAULT;
    Tb710AudLogFmt("[HW] params: SidOverride=0x%x TdmClkId=0x%x TdmClkHz=%u AmpExtraAtten=%u hires=%u posPa=0x%llx\r\n",
                   hw->SidOverride, hw->TdmClkId, hw->TdmClkHz, hw->AmpExtraAtten,
                   hw->PumpHighResTimer ? 1U : 0U, hw->PosPa);
    Tb710AudLogFmt("[HW] AW atten + ring self-check (-18 dB -> %u steps): %s\r\n",
                   AwDbToAttenSteps(TB710_VOL_DEFAULT_DB_FIXED),
                   AwAttenSelfCheck() ? "pass" : "FAIL");

    hw->Gcc  = MapIo(PA_GCC_BASE, SZ_GCC);
    hw->Tlmm = MapIo(PA_TLMM_BASE, SZ_TLMM);
    hw->Se   = MapIo(PA_I2C_HUB_SE4_BASE, SZ_SE);
    if (!hw->Gcc || !hw->Tlmm || !hw->Se) {
        Tb710AudLogFmt("[HW] FATAL: failed to map GCC/TLMM/GENI SE4\r\n");
        Tb710AudLogFlush();
        Tb710AudHwDestroy(hw);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    hw->LpiTlmm = MapIo(TB710_MIC_PA_LPI_TLMM, TB710_MIC_SZ_LPI_TLMM);
    hw->VaMacro = MapIo(TB710_MIC_PA_VA_MACRO, TB710_MIC_SZ_VA_MACRO);
    hw->TxMacro = MapIo(TB710_MIC_PA_TX_MACRO, TB710_MIC_SZ_TX_MACRO);
    hw->SwrTx   = MapIo(TB710_MIC_PA_SWR_TX, TB710_MIC_SZ_SWR_TX);
    Tb710AudLogFmt("[HW] mapped GCC/TLMM/GENI; mic MMIO lpi=%u va=%u tx=%u swr=%u\r\n",
                   hw->LpiTlmm ? 1U : 0U, hw->VaMacro ? 1U : 0U,
                   hw->TxMacro ? 1U : 0U, hw->SwrTx ? 1U : 0U);

    /* Amplifiers are probed lazily on the first START: PnP start stays fast and the I2C hub may
     * still be owned by whatever driver brought it up at boot. */

    HANDLE hThread = NULL;
    NTSTATUS st = PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                       Tb710AudPumpThreadProc, hw);
    if (!NT_SUCCESS(st)) {
        Tb710AudLogFmt("[HW] PsCreateSystemThread failed st=0x%08x\r\n", st);
        Tb710AudLogFlush();
        Tb710AudHwDestroy(hw);
        return st;
    }
    hw->PumpThreadHandle = hThread;     /* kept open: waited on in Destroy, closed there */

    HANDLE hCapThread = NULL;
    st = PsCreateSystemThread(&hCapThread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                              Tb710AudCapPumpThreadProc, hw);
    if (!NT_SUCCESS(st)) {
        Tb710AudLogFmt("[MIC] PsCreateSystemThread failed st=0x%08x\r\n", st);
        Tb710AudLogFlush();
        Tb710AudHwDestroy(hw);
        return st;
    }
    hw->CapPumpThreadHandle = hCapThread;

    Tb710AudLogFmt("[HW] Tb710AudHwCreate ready\r\n");
    Tb710AudLogFlush();
    *OutHw = hw;
    return STATUS_SUCCESS;
}

VOID Tb710AudHwDestroy(TB710_AUD_HW *Hw) {
    if (!Hw) return;
    Tb710AudLogFmt("[HW] Tb710AudHwDestroy begin\r\n");

    Tb710AudHwStopStream(Hw, TRUE);
    Tb710AudHwCapStopStream(Hw, TRUE);
    LockMutex(&Hw->CtrlLock);
    if (Hw->Mic.initialized) tb710_mic_hw_shutdown(&Hw->Mic);
    UnlockMutex(&Hw->CtrlLock);

    if (Hw->CapPumpThreadHandle) {
        InterlockedExchange(&Hw->CapPumpTerminate, 1);
        KeSetEvent(&Hw->CapPumpStopEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&Hw->CapPumpWakeEvent, IO_NO_INCREMENT, FALSE);
        LARGE_INTEGER forever;
        forever.QuadPart = 0;
        (void)ZwWaitForSingleObject(Hw->CapPumpThreadHandle, FALSE, &forever);
        ZwClose(Hw->CapPumpThreadHandle);
        Hw->CapPumpThreadHandle = NULL;
    }
    if (Hw->CapPumpTimer) {
        (void)ExDeleteTimer(Hw->CapPumpTimer, TRUE, TRUE, NULL);
        Hw->CapPumpTimer = NULL;
    }
    if (Hw->CapPosVa) {
        MmFreeContiguousMemorySpecifyCache(Hw->CapPosVa, POS_BUF_SIZE, MmNonCached);
        Hw->CapPosVa = NULL;
    }

    if (Hw->PumpThreadHandle) {
        InterlockedExchange(&Hw->PumpTerminate, 1);
        KeSetEvent(&Hw->PumpStopEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&Hw->PumpWakeEvent, IO_NO_INCREMENT, FALSE);
        LARGE_INTEGER forever;
        forever.QuadPart = 0;           /* relative 0 = wait indefinitely */
        (void)ZwWaitForSingleObject(Hw->PumpThreadHandle, FALSE, &forever);
        ZwClose(Hw->PumpThreadHandle);
        Hw->PumpThreadHandle = NULL;
    }
    if (Hw->PumpTimer) {
        (void)ExDeleteTimer(Hw->PumpTimer, TRUE, TRUE, NULL);
        Hw->PumpTimer = NULL;
    }
    if (Hw->PosVa) {
        MmFreeContiguousMemorySpecifyCache(Hw->PosVa, POS_BUF_SIZE, MmNonCached);
        Hw->PosVa = NULL;
    }

    Tb710AdspClose(Hw);
    UnmapIo(&Hw->SwrTx, TB710_MIC_SZ_SWR_TX);
    UnmapIo(&Hw->TxMacro, TB710_MIC_SZ_TX_MACRO);
    UnmapIo(&Hw->VaMacro, TB710_MIC_SZ_VA_MACRO);
    UnmapIo(&Hw->LpiTlmm, TB710_MIC_SZ_LPI_TLMM);
    UnmapIo(&Hw->Se, SZ_SE);
    UnmapIo(&Hw->Tlmm, SZ_TLMM);
    UnmapIo(&Hw->Gcc, SZ_GCC);

    Tb710AudLogFmt("[HW] Tb710AudHwDestroy done\r\n");
    Tb710AudLogFlush();
    ExFreePoolWithTag(Hw, TB710_AUDIO_TAG);
}

NTSTATUS Tb710AudHwAttachRing(
    TB710_AUD_HW *Hw,
    PVOID         RingVa,
    ULONGLONG     RingPa,
    ULONG         RingSize,
    ULONG         AllocSize,
    ULONG         NotificationCount,
    ULONG         BitsPerSample,
    ULONG        *OutFifoBytes
) {
    if (!Hw || !RingVa || RingSize == 0U || AllocSize < RingSize) return STATUS_INVALID_PARAMETER;
    if (BitsPerSample != 16U && BitsPerSample != 32U) return STATUS_INVALID_PARAMETER;

    ULONG blockAlign = TB710_CHANNELS * (BitsPerSample / 8U);
    ULONG fiveMs  = (TB710_SAMPLE_RATE / 200U) * blockAlign;   /* 240 frames */
    if (RingSize < fiveMs) return STATUS_INVALID_PARAMETER;

    LockMutex(&Hw->CtrlLock);
    Hw->RingVa      = (uint8_t *)RingVa;
    Hw->RingPa      = RingPa;
    Hw->DspDmaAddr  = RingPa | AUDIO_SMMU_SID_BITS;
    Hw->RingSize    = RingSize;
    Hw->AllocSize   = AllocSize;
    Hw->HostBits    = BitsPerSample;
    Hw->BytesPerMs  = (TB710_SAMPLE_RATE / 1000U) * blockAlign;
    Hw->NotifyCount = (NotificationCount >= 1U) ? NotificationCount : 2U;
    Hw->PeriodBytes = RingSize / Hw->NotifyCount;
    if (Hw->PeriodBytes < fiveMs) Hw->PeriodBytes = fiveMs;

    Hw->FifoBytes = 2U * Hw->BytesPerMs;     /* 2 ms covers ADSP 1 ms container DMA read-ahead */
    if (Hw->FifoBytes > Hw->PeriodBytes / 2U) Hw->FifoBytes = Hw->PeriodBytes / 2U;
    if (OutFifoBytes) *OutFifoBytes = Hw->FifoBytes;

    {
        KIRQL irql;
        KeAcquireSpinLock(&Hw->PosLock, &irql);
        Hw->CompletedBytes = 0LL;
        Hw->LastPosIndex = 0U;
        Hw->LastFrameCounter = 0U;
        KeReleaseSpinLock(&Hw->PosLock, irql);
    }

    Tb710AudLogFmt("[RT] AttachRing va=%p pa=0x%llx sz=%u alloc=%u n=%u bits=%u period=%u fifo=%u\r\n",
                   RingVa, RingPa, RingSize, AllocSize, Hw->NotifyCount,
                   BitsPerSample, Hw->PeriodBytes, Hw->FifoBytes);
    Tb710AudLogFlush();
    UnlockMutex(&Hw->CtrlLock);
    return STATUS_SUCCESS;
}

VOID Tb710AudHwDetachRing(TB710_AUD_HW *Hw) {
    if (!Hw) return;
    Tb710AudHwStopStream(Hw, TRUE);
    LockMutex(&Hw->CtrlLock);
    Hw->RingVa   = NULL;
    Hw->RingPa   = 0ULL;
    Hw->RingSize = 0U;
    UnlockMutex(&Hw->CtrlLock);
}

NTSTATUS Tb710AudHwStartStream(TB710_AUD_HW *Hw) {
    if (!Hw) return STATUS_INVALID_PARAMETER;
    LockMutex(&Hw->CtrlLock);
    if (InterlockedCompareExchange(&Hw->StreamActive, 0, 0)) {
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_SUCCESS;
    }
    if (!Hw->RingVa || Hw->RingSize == 0U) {
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_INVALID_DEVICE_STATE;
    }

    if (!EnsureSpfReadyLocked(Hw)) {
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_DEVICE_NOT_READY;
    }

    /* 0. Open the graph BEFORE voting clocks / muxing pins. If a stale graph from a prior
     *    crash/reload returns 0x18, close SG_DEV_ID once and retry. */
    BOOLEAN graphOpened = TryGraphOpenCfg(Hw, APM_CONTAINER_TYPE_ID_GC, APM_CONTAINER_TYPE_ID_GC, 1U, 1U);
    if (!graphOpened && Hw->RspStatus == 0x18U) {
        Tb710AudLogFmt("[HW] GRAPH_OPEN returned 0x18 (stale graph?), closing 0x%x and retrying\r\n", SG_DEV_ID);
        ArStopAndCloseGraph(Hw, 0U, 0U);
        graphOpened = TryGraphOpenCfg(Hw, APM_CONTAINER_TYPE_ID_GC, APM_CONTAINER_TYPE_ID_GC, 1U, 1U);
    }
    if (!graphOpened) {
        Tb710AudLogFmt("[HW] pre-open GRAPH_OPEN failed (st=0x%x), clocks still attempted\r\n", Hw->RspStatus);
    }

    /* 1. PRM clocks: LPASS core (refcounted with capture) + TDM bit clock. */
    if (!LpassCoreAcquireLocked(Hw, TB710_RES_PLAYBACK)) {
        Tb710AudLogFmt("[TDM] LPASS core vote rejected, continuing (clock vote decides)\r\n");
    }
    if (!PrmAudioClkReq(Hw, Hw->TdmClkId, Hw->TdmClkHz, TRUE)) {
        Tb710AudLogFmt("[TDM] PRM clock enable failed\r\n");
        if (graphOpened) ArStopAndCloseGraph(Hw, 0U, 0U);
        LpassCoreReleaseLocked(Hw, TB710_RES_PLAYBACK);
        Tb710AudLogFlush();
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_UNSUCCESSFUL;
    }
    Hw->ClocksOn = TRUE;

    /* 2. TDM pins to func 1, 8 mA drive, bias-disable (matching kshim DTS tdm1_*_active). */
    for (uint32_t i = 0; i < TLMM_TDM_PIN_COUNT; i++) {
        uint32_t pin = TLMM_TDM_PINS + i;
        uint32_t cfg = Rd32(Hw->Tlmm, TLMM_CTL(pin));
        cfg &= ~(TLMM_MUX_MASK | TLMM_PULL_MASK | (0x7U << 6));
        if (cfg & TLMM_EGPIO_PRESENT) cfg |= TLMM_EGPIO_EN;
        cfg |= (TLMM_TDM_FUNC_SEL << 2) | (3U << 6);
        Wr32(Hw->Tlmm, TLMM_CTL(pin), cfg);
        Tb710AudLogFmt("[TDM] TLMM gpio%u cfg=0x%08x (func %u, 8mA)\r\n", pin, cfg, TLMM_TDM_FUNC_SEL);
    }
    KeStallExecutionProcessor(100U);

    /* 3. APPS-SMMU identity bypass (refcounted with capture). */
    if (!SmmuAcquireLocked(Hw, TB710_RES_PLAYBACK)) {
        Tb710AudLogFmt("[SMMU] mapping failed\r\n");
        if (graphOpened) ArStopAndCloseGraph(Hw, 0U, 0U);
        (void)PrmAudioClkReq(Hw, Hw->TdmClkId, Hw->TdmClkHz, FALSE);
        LpassCoreReleaseLocked(Hw, TB710_RES_PLAYBACK);
        Hw->ClocksOn = FALSE;
        Tb710AudLogFlush();
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_UNSUCCESSFUL;
    }

    /* 3.5 Probe & load ACF into all four AW88461 BEFORE GRAPH_START (I2C only, no TDM clock needed). */
    if (!Hw->AmpsPresent) {
        if (!AwInitAll(Hw)) {
            Tb710AudLogFmt("[AW] amp init failed - streaming without speakers\r\n");
        }
    }

    /* 4. AudioReach: GRAPH_OPEN, ring+pos map, PULL_MODE cfg, TDM, stream format, PREPARE, START. */
    Hw->MemHandle = 0U;
    Hw->PosMemHandle = 0U;
    if (!ArOpenAndStartGraph(Hw, Hw->DspDmaAddr, Hw->AllocSize, &Hw->MemHandle, &Hw->PosMemHandle, &graphOpened)) {
        Tb710AudLogFmt("[HW] ArOpenAndStartGraph failed (closing graph=%u h=0x%x posH=0x%x)\r\n",
                       graphOpened ? 1U : 0U, Hw->MemHandle, Hw->PosMemHandle);
        if (graphOpened) {
            ArStopAndCloseGraph(Hw, Hw->MemHandle, Hw->PosMemHandle);
            Hw->MemHandle = 0U;
            Hw->PosMemHandle = 0U;
        }
        SmmuReleaseLocked(Hw, TB710_RES_PLAYBACK);
        (void)PrmAudioClkReq(Hw, Hw->TdmClkId, Hw->TdmClkHz, FALSE);
        LpassCoreReleaseLocked(Hw, TB710_RES_PLAYBACK);
        Hw->ClocksOn = FALSE;
        Tb710AudLogFlush();
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_UNSUCCESSFUL;
    }
    Hw->GraphOpen = TRUE;

    /* 5. Wake 1 ms high-res WaveRT notification thread immediately so no period is missed while amps power up. */
    {
        KIRQL irql;
        KeAcquireSpinLock(&Hw->PosLock, &irql);
        Hw->LastPosIndex = 0U;
        Hw->LastFrameCounter = 0U;
        KeReleaseSpinLock(&Hw->PosLock, irql);
    }
    KeClearEvent(&Hw->PumpStopEvent);
    InterlockedExchange(&Hw->StreamStopReq, 0);
    InterlockedExchange(&Hw->StreamActive, 1);
    KeSetEvent(&Hw->PumpWakeEvent, IO_SOUND_INCREMENT, FALSE);

    /* 6. Power up all four AW88461 in parallel (~15-20 ms; requires active TDM clocks for PLL lock). */
    AwPowerAll(Hw, TRUE);

    {
        uint32_t sgfsr = 0U, cbfsr = 0U;
        if (Hw->Smmu.active && Hw->Smmu.smmu) {
            uint32_t cbOff = Hw->Smmu.cbBase + Hw->Smmu.cbIdx * Hw->Smmu.pgSize;
            sgfsr = Rd32(Hw->Smmu.smmu, 0x048U);
            cbfsr = Rd32(Hw->Smmu.smmu, cbOff + 0x58U);
        }
        Tb710AudLogFmt("[HW] Stream STARTED (PULL_MODE h=0x%08x posH=0x%08x fc=%u idx=%u sGFSR=0x%x cbFSR=0x%x)\r\n",
                       Hw->MemHandle, Hw->PosMemHandle,
                       Hw->PosVa ? Hw->PosVa->FrameCounter : 0U,
                       Hw->PosVa ? Hw->PosVa->Index : 0U, sgfsr, cbfsr);
    }
    Tb710AudLogFlush();
    UnlockMutex(&Hw->CtrlLock);
    return STATUS_SUCCESS;
}

VOID Tb710AudHwStopStream(TB710_AUD_HW *Hw, BOOLEAN ResetPosition) {
    if (!Hw) return;
    LockMutex(&Hw->CtrlLock);

    if (InterlockedCompareExchange(&Hw->StreamActive, 0, 0)) {
        ULONGLONG finalBytes = Tb710AudSamplePullPos(Hw, NULL);
        InterlockedExchange(&Hw->StreamStopReq, 1);
        KeSetEvent(&Hw->PumpStopEvent, IO_NO_INCREMENT, FALSE);
        LARGE_INTEGER timeout;
        timeout.QuadPart = -500LL * 10000LL;
        (void)KeWaitForSingleObject(&Hw->PumpIdleEvent, Executive, KernelMode, FALSE, &timeout);
        InterlockedExchange(&Hw->StreamActive, 0);
        Tb710AudLogFmt("[HW] Stream stopped (pull_fc=%u pull_idx=%u bytes=%llu)\r\n",
                       Hw->LastFrameCounter, Hw->LastPosIndex, finalBytes);
    }

    AwPowerAll(Hw, FALSE);

    if (Hw->GraphOpen) {
        ArStopAndCloseGraph(Hw, Hw->MemHandle, Hw->PosMemHandle);
        Hw->MemHandle = 0U;
        Hw->PosMemHandle = 0U;
        Hw->GraphOpen = FALSE;
    }
    SmmuReleaseLocked(Hw, TB710_RES_PLAYBACK);
    if (Hw->ClocksOn) {
        (void)PrmAudioClkReq(Hw, Hw->TdmClkId, Hw->TdmClkHz, FALSE);
        LpassCoreReleaseLocked(Hw, TB710_RES_PLAYBACK);
        Hw->ClocksOn = FALSE;
    }

    if (ResetPosition) {
        KIRQL irql;
        KeAcquireSpinLock(&Hw->PosLock, &irql);
        Hw->CompletedBytes = 0LL;
        Hw->LastPosIndex = 0U;
        Hw->LastFrameCounter = 0U;
        KeReleaseSpinLock(&Hw->PosLock, irql);
    }

    Tb710AudLogFlush();
    UnlockMutex(&Hw->CtrlLock);
}

VOID Tb710AudHwGetPosition(TB710_AUD_HW *Hw, ULONGLONG *OutPlayOffset, ULONGLONG *OutWriteOffset) {
    if (!Hw || !OutPlayOffset || !OutWriteOffset) return;

    ULONGLONG playPos = Tb710AudSamplePullPos(Hw, NULL);
    if (!InterlockedCompareExchange(&Hw->StreamActive, 0, 0)) {
        *OutPlayOffset  = playPos;
        *OutWriteOffset = playPos;
        return;
    }
    *OutPlayOffset  = playPos;
    *OutWriteOffset = playPos + (ULONGLONG)Hw->FifoBytes;
}

NTSTATUS Tb710AudHwRegisterEvent(TB710_AUD_HW *Hw, PKEVENT Event) {
    if (!Hw || !Event) return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&Hw->EventLock, &irql);
    for (ULONG i = 0; i < TB710_MAX_NOTIFY_EVENTS; i++) {
        if (Hw->NotifyEvents[i] == Event) {
            KeReleaseSpinLock(&Hw->EventLock, irql);
            return STATUS_SUCCESS;
        }
    }
    for (ULONG i = 0; i < TB710_MAX_NOTIFY_EVENTS; i++) {
        if (Hw->NotifyEvents[i] == NULL) {
            Hw->NotifyEvents[i] = Event;
            KeReleaseSpinLock(&Hw->EventLock, irql);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLock(&Hw->EventLock, irql);
    return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS Tb710AudHwUnregisterEvent(TB710_AUD_HW *Hw, PKEVENT Event) {
    if (!Hw || !Event) return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&Hw->EventLock, &irql);
    for (ULONG i = 0; i < TB710_MAX_NOTIFY_EVENTS; i++) {
        if (Hw->NotifyEvents[i] == Event) {
            Hw->NotifyEvents[i] = NULL;
            KeReleaseSpinLock(&Hw->EventLock, irql);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLock(&Hw->EventLock, irql);
    return STATUS_NOT_FOUND;
}

LONG Tb710AudHwGetVolume(TB710_AUD_HW *Hw, LONG Channel) {
    if (!Hw) return TB710_VOL_DEFAULT_DB_FIXED;
    return Hw->VolFixedDb[(Channel == 1) ? 1 : 0];
}

VOID Tb710AudHwSetVolume(TB710_AUD_HW *Hw, LONG Channel, LONG LevelFixedDb) {
    if (!Hw) return;
    if (LevelFixedDb > TB710_VOL_MAX_DB_FIXED) LevelFixedDb = TB710_VOL_MAX_DB_FIXED;
    if (LevelFixedDb < TB710_VOL_MIN_DB_FIXED) LevelFixedDb = TB710_VOL_MIN_DB_FIXED;

    /* AmpLock only (never CtrlLock) to preserve CtrlLock -> AmpLock lock ordering. */
    LockMutex(&Hw->AmpLock);
    uint32_t chMask = 0U;
    if (Channel < 0) {
        Hw->VolFixedDb[0] = LevelFixedDb;
        Hw->VolFixedDb[1] = LevelFixedDb;
        chMask = 3U;
    } else if (Channel == 0 || Channel == 1) {
        Hw->VolFixedDb[Channel] = LevelFixedDb;
        chMask = (1U << (uint32_t)Channel);
    }
    uint32_t err = 0U;
    if (Hw->AmpsPowered && Hw->AmpMask != 0U) {
        for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
            if ((Hw->AmpMask & (1U << amp)) && (chMask & (1U << (amp & 1U)))) {
                err |= AwApplyAmpGainLocked(Hw, amp);
            }
        }
    }
    Tb710AudLogFmt("[AW] volume ch=%d %d dB (powered=%u err=0x%x)\r\n",
                   (int)Channel, (int)(LevelFixedDb / 65536), Hw->AmpsPowered ? 1U : 0U, err);
    UnlockMutex(&Hw->AmpLock);
}

BOOLEAN Tb710AudHwGetMute(TB710_AUD_HW *Hw, LONG Channel) {
    if (!Hw) return FALSE;
    return Hw->Muted[(Channel == 1) ? 1 : 0];
}

VOID Tb710AudHwSetMute(TB710_AUD_HW *Hw, LONG Channel, BOOLEAN Muted) {
    if (!Hw) return;
    LockMutex(&Hw->AmpLock);
    uint32_t chMask = 0U;
    if (Channel < 0) {
        Hw->Muted[0] = Muted;
        Hw->Muted[1] = Muted;
        chMask = 3U;
    } else if (Channel == 0 || Channel == 1) {
        Hw->Muted[Channel] = Muted;
        chMask = (1U << (uint32_t)Channel);
    }
    uint32_t err = 0U;
    if (Hw->AmpsPowered && Hw->AmpMask != 0U) {
        for (uint32_t amp = 0; amp < TB710_AMP_COUNT; amp++) {
            if ((Hw->AmpMask & (1U << amp)) && (chMask & (1U << (amp & 1U)))) {
                err |= AwApplyAmpGainLocked(Hw, amp);
            }
        }
    }
    Tb710AudLogFmt("[AW] mute ch=%d muted=%u (powered=%u err=0x%x)\r\n",
                   (int)Channel, Muted ? 1U : 0U, Hw->AmpsPowered ? 1U : 0U, err);
    UnlockMutex(&Hw->AmpLock);
}

/* ============================================================================
 * Microphone Capture Engine (WCD9395 + SoundWire TX + LPASS TX Macro + SH_MEM_PUSH_MODE)
 * ========================================================================== */
static volatile uint8_t *MicRegionBase(TB710_AUD_HW *Hw, int region) {
    switch (region) {
    case TB710_MIC_REG_TLMM:     return Hw->Tlmm;
    case TB710_MIC_REG_LPI_TLMM: return Hw->LpiTlmm;
    case TB710_MIC_REG_VA_MACRO: return Hw->VaMacro;
    case TB710_MIC_REG_TX_MACRO: return Hw->TxMacro;
    case TB710_MIC_REG_SWR_TX:   return Hw->SwrTx;
    default:                     return NULL;
    }
}

static uint32_t MicIoRd32(void *ctx, int region, uint32_t off) {
    TB710_AUD_HW *Hw = (TB710_AUD_HW *)ctx;
    volatile uint8_t *b = MicRegionBase(Hw, region);
    return b ? Rd32(b, off) : 0U;
}

static void MicIoWr32(void *ctx, int region, uint32_t off, uint32_t val) {
    TB710_AUD_HW *Hw = (TB710_AUD_HW *)ctx;
    volatile uint8_t *b = MicRegionBase(Hw, region);
    if (b) Wr32(b, off, val);
}

static void MicIoDelayUs(void *ctx, uint32_t us) {
    UNREFERENCED_PARAMETER(ctx);
    KeStallExecutionProcessor(us);
}

static void MicIoDelayMs(void *ctx, uint32_t ms) {
    UNREFERENCED_PARAMETER(ctx);
    SleepMs(ms);
}

static int MicIoPrmClk(void *ctx, uint32_t clkId, uint32_t freqHz, int enable) {
    TB710_AUD_HW *Hw = (TB710_AUD_HW *)ctx;
    if (!Hw) return -1;
    BOOLEAN en = enable ? TRUE : FALSE;
    BOOLEAN ok = FALSE;
    if (clkId == TB710_MIC_PRM_CLK_MACRO) {
        if (en) ok = LpassCoreAcquireLocked(Hw, TB710_RES_CAPTURE);
        else { LpassCoreReleaseLocked(Hw, TB710_RES_CAPTURE); ok = TRUE; }
    } else if (clkId == TB710_MIC_PRM_CLK_DCODEC) {
        ok = PrmHwCoreReq(Hw, PARAM_ID_RSC_HW_CORE, 2U, en);
    } else {
        ok = PrmAudioClkReq(Hw, clkId, freqHz, en);
    }
    Tb710AudLogFmt("[MIC] PRM clk=0x%x hz=%u en=%d -> %s\r\n", clkId, freqHz, enable, ok ? "ok" : "FAIL");
    return ok ? 0 : -1;
}

static void MicIoLog(void *ctx, const char *msg) {
    UNREFERENCED_PARAMETER(ctx);
    if (msg) Tb710AudLogFmt("[MIC] %s\r\n", msg);
}

static int8_t ClampMicDb(LONG dbLong) {
    if (dbLong < -84) dbLong = -84;
    if (dbLong > 40)  dbLong = 40;
    return (int8_t)dbLong;
}

static VOID MicEnsureCtxInitLocked(TB710_AUD_HW *Hw) {
    if (Hw->Mic.io.rd32) return;
    TB710_MIC_IO io;
    io.ctx      = Hw;
    io.rd32     = MicIoRd32;
    io.wr32     = MicIoWr32;
    io.delay_us = MicIoDelayUs;
    io.delay_ms = MicIoDelayMs;
    io.prm_clk  = MicIoPrmClk;
    io.log_fn   = MicIoLog;
    tb710_mic_init_ctx(&Hw->Mic, &io);

    ULONG adcGain = Tb710AudReadRegDword(L"MicAdcGain", 12U);
    ULONG adcMode = Tb710AudReadRegDword(L"MicAdcMode", 0U);
    ULONG biasMv  = Tb710AudReadRegDword(L"MicBiasMv", 1800U);
    ULONG hpfMode = Tb710AudReadRegDword(L"MicHpfMode", 2U);
    ULONG swrLane = Tb710AudReadRegDword(L"MicLane", 1U);
    Hw->MicDigGainOffset = (LONG)Tb710AudReadRegDword(L"MicDigGainOffset", 0U);

    if (adcGain > 20U) adcGain = 20U;
    if (biasMv < 1000U || biasMv > 2850U) biasMv = 1800U;
    if (hpfMode > 2U) hpfMode = 2U;
    if (swrLane > 3U) swrLane = 1U;

    Hw->Mic.adc_gain   = (uint8_t)adcGain;
    Hw->Mic.adc_mode   = adcMode ? 1U : 0U;
    Hw->Mic.micbias_mv = biasMv;
    Hw->Mic.hpf_mode   = (uint8_t)hpfMode;
    Hw->Mic.swr_lane   = (uint8_t)swrLane;
    Hw->Mic.gain_db[0] = ClampMicDb(Hw->CapVolFixedDb[0] / 65536 + Hw->MicDigGainOffset);
    Hw->Mic.gain_db[1] = ClampMicDb(Hw->CapVolFixedDb[1] / 65536 + Hw->MicDigGainOffset);
    Hw->Mic.muted[0]   = Hw->CapMuted[0] ? 1U : 0U;
    Hw->Mic.muted[1]   = Hw->CapMuted[1] ? 1U : 0U;
    Tb710AudLogFmt("[MIC] cfg: bias=%umV adc_gain=%u mode=%s hpf=%u lane=%u dig_off=%d\r\n",
                   Hw->Mic.micbias_mv, Hw->Mic.adc_gain,
                   Hw->Mic.adc_mode ? "NORMAL(9.6M)" : "LP(4.8M)",
                   Hw->Mic.hpf_mode, Hw->Mic.swr_lane, (int)Hw->MicDigGainOffset);
}

static BOOLEAN TryCapGraphOpenCfg(TB710_AUD_HW *Hw, uint32_t scenarioId) {
    uint8_t *buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 1024U, TB710_AUDIO_TAG);
    if (!buf) return FALSE;
    uint32_t o = 16U;

    /* Single subgraph + single container: CODEC_DMA_SOURCE -> PCM_ENC -> SH_MEM_PUSH_MODE */
    uint32_t sgStart = o;
    o = PutU32(buf, o, APM_MODULE_INSTANCE_ID);
    o = PutU32(buf, o, APM_PARAM_ID_SUB_GRAPH_CONFIG);
    uint32_t sgPsizeOff = o; o += 4U;
    o = PutU32(buf, o, 0U);
    o = PutU32(buf, o, 1U);
    o = PutU32(buf, o, SG_CAP_ID); o = PutU32(buf, o, 3U);
    o = PutProp(buf, o, APM_SG_PROP_PERF_MODE,   2U);
    o = PutProp(buf, o, APM_SG_PROP_DIRECTION,   1U /* TX */);
    o = PutProp(buf, o, APM_SG_PROP_SCENARIO_ID, scenarioId);
    o = (o + 7U) & ~7U;
    PutU32(buf, sgPsizeOff, o - sgStart - 16U);

    uint32_t cStart = o;
    o = PutU32(buf, o, APM_MODULE_INSTANCE_ID);
    o = PutU32(buf, o, APM_PARAM_ID_CONTAINER_CONFIG);
    uint32_t cPsizeOff = o; o += 4U;
    o = PutU32(buf, o, 0U);
    o = PutU32(buf, o, 1U);
    o = PutU32(buf, o, CONT_CAP_ID);
    o = PutU32(buf, o, 4U);
    o = PutU32(buf, o, APM_CONT_PROP_CAP_LIST); o = PutU32(buf, o, 8U);
    o = PutU32(buf, o, 1U); o = PutU32(buf, o, APM_CONTAINER_TYPE_ID_GC);
    o = PutProp(buf, o, APM_CONT_PROP_GRAPH_POS,   1U);
    o = PutProp(buf, o, APM_CONT_PROP_STACK_SIZE,  8192U);
    o = PutProp(buf, o, APM_CONT_PROP_PROC_DOMAIN, 2U);
    o = (o + 7U) & ~7U;
    PutU32(buf, cPsizeOff, o - cStart - 16U);

    uint32_t mlStart = o;
    o = PutU32(buf, o, APM_MODULE_INSTANCE_ID);
    o = PutU32(buf, o, APM_PARAM_ID_MODULE_LIST);
    uint32_t mlPsizeOff = o; o += 4U;
    o = PutU32(buf, o, 0U);
    o = PutU32(buf, o, 1U);
    o = PutU32(buf, o, SG_CAP_ID); o = PutU32(buf, o, CONT_CAP_ID); o = PutU32(buf, o, 3U);
    o = PutU32(buf, o, AR_MODULE_ID_CODEC_DMA_SOURCE); o = PutU32(buf, o, MIID_CAP_DMA_SRC);
    o = PutU32(buf, o, AR_MODULE_ID_PCM_ENC);          o = PutU32(buf, o, MIID_CAP_PCM_ENC);
    o = PutU32(buf, o, AR_MODULE_ID_SH_MEM_PUSH_MODE); o = PutU32(buf, o, MIID_CAP_PUSH_SHM);
    o = (o + 7U) & ~7U;
    PutU32(buf, mlPsizeOff, o - mlStart - 16U);

    uint32_t mpStart = o;
    o = PutU32(buf, o, APM_MODULE_INSTANCE_ID);
    o = PutU32(buf, o, APM_PARAM_ID_MODULE_PROP);
    uint32_t mpPsizeOff = o; o += 4U;
    o = PutU32(buf, o, 0U);
    o = PutU32(buf, o, 3U);
    static const uint32_t miids[3] = { MIID_CAP_DMA_SRC, MIID_CAP_PCM_ENC, MIID_CAP_PUSH_SHM };
    static const uint32_t maxIp[3] = { 0U, 1U, 1U };
    static const uint32_t maxOp[3] = { 1U, 1U, 0U };
    for (int i = 0; i < 3; i++) {
        o = PutU32(buf, o, miids[i]); o = PutU32(buf, o, 1U);
        o = PutU32(buf, o, APM_MOD_PROP_PORT_INFO); o = PutU32(buf, o, 8U);
        o = PutU32(buf, o, maxIp[i]); o = PutU32(buf, o, maxOp[i]);
    }
    o = (o + 7U) & ~7U;
    PutU32(buf, mpPsizeOff, o - mpStart - 16U);

    uint32_t mcStart = o;
    o = PutU32(buf, o, APM_MODULE_INSTANCE_ID);
    o = PutU32(buf, o, APM_PARAM_ID_MODULE_CONN);
    uint32_t mcPsizeOff = o; o += 4U;
    o = PutU32(buf, o, 0U);
    o = PutU32(buf, o, 2U);
    o = PutU32(buf, o, MIID_CAP_DMA_SRC); o = PutU32(buf, o, 1U); o = PutU32(buf, o, MIID_CAP_PCM_ENC);  o = PutU32(buf, o, 2U);
    o = PutU32(buf, o, MIID_CAP_PCM_ENC); o = PutU32(buf, o, 1U); o = PutU32(buf, o, MIID_CAP_PUSH_SHM); o = PutU32(buf, o, 2U);
    o = (o + 7U) & ~7U;
    PutU32(buf, mcPsizeOff, o - mcStart - 16U);

    PutU32(buf, 12U, o - 16U);
    Tb710AudLogFmt("[MIC] CAP GRAPH_OPEN payload %u B (scen=%u)\r\n", o, scenarioId);
    BOOLEAN ok = GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x30U,
                             APM_CMD_GRAPH_OPEN, buf, o, 0U);
    ExFreePoolWithTag(buf, TB710_AUDIO_TAG);
    return ok;
}

static VOID ArStopAndCloseCapGraph(TB710_AUD_HW *Hw, uint32_t memHandle, uint32_t posMemHandle) {
    uint8_t gm2[40];
    RtlZeroMemory(gm2, sizeof(gm2));
    PutU32(gm2, 12U, 24U);
    PutU32(gm2, 16U, APM_MODULE_INSTANCE_ID); PutU32(gm2, 20U, APM_PARAM_ID_SUB_GRAPH_LIST);
    PutU32(gm2, 24U, 8U);
    PutU32(gm2, 32U, 1U); PutU32(gm2, 36U, SG_CAP_ID);
    (void)GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x3EU, APM_CMD_GRAPH_STOP, gm2, sizeof(gm2), 0U);
    (void)GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x3FU, APM_CMD_GRAPH_CLOSE, gm2, sizeof(gm2), 0U);
    if (memHandle != 0U) {
        (void)GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x40U,
                          APM_CMD_SHARED_MEM_UNMAP_REGIONS, &memHandle, 4U, 0U);
    }
    if (posMemHandle != 0U) {
        (void)GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x41U,
                          APM_CMD_SHARED_MEM_UNMAP_REGIONS, &posMemHandle, 4U, 0U);
    }
}

static BOOLEAN ArOpenAndStartCapGraph(TB710_AUD_HW *Hw, uint64_t dspDmaAddr, uint32_t allocSz,
                                      uint32_t *outMemHandle, uint32_t *outPosMemHandle,
                                      BOOLEAN *outGraphOpened) {
    *outGraphOpened = FALSE;
    BOOLEAN opened = TryCapGraphOpenCfg(Hw, 2U /* RECORD */);
    if (!opened && Hw->RspStatus == 0x18U) {
        Tb710AudLogFmt("[MIC] CAP GRAPH_OPEN 0x18 (stale?), closing 0x%x and retrying\r\n", SG_CAP_ID);
        ArStopAndCloseCapGraph(Hw, 0U, 0U);
        opened = TryCapGraphOpenCfg(Hw, 2U);
    }
    if (!opened) {
        opened = TryCapGraphOpenCfg(Hw, 1U);
    }
    if (!opened) {
        Tb710AudLogFmt("[MIC] CAP GRAPH_OPEN failed st=0x%x\r\n", Hw->RspStatus);
        return FALSE;
    }
    *outGraphOpened = TRUE;
    Tb710AudLogFmt("[MIC] CAP GRAPH_OPEN ok (sg 0x%x cont 0x%x: dma_src->pcm_enc->push)\r\n",
                   SG_CAP_ID, CONT_CAP_ID);

    if (Hw->CapPosVa) RtlZeroMemory(Hw->CapPosVa, POS_BUF_SIZE);

    if (!ArMapSharedRegion(Hw, dspDmaAddr, allocSz, 0U, 0x31U, outMemHandle)) {
        Tb710AudLogFmt("[MIC] CAP SHARED_MEM_MAP ring failed\r\n");
        return FALSE;
    }
    if (!ArMapSharedRegion(Hw, Hw->CapPosDmaAddr, POS_BUF_SIZE, 0x2U, 0x10031U, outPosMemHandle)) {
        Tb710AudLogFmt("[MIC] CAP SHARED_MEM_MAP pos failed\r\n");
        return FALSE;
    }

    if (!ArSetPullPushModeCfg(Hw, MIID_CAP_PUSH_SHM, dspDmaAddr, Hw->CapRingSize, *outMemHandle,
                              Hw->CapPosDmaAddr, *outPosMemHandle, 0x38U)) {
        return FALSE;
    }

    /* CODEC_DMA_SOURCE: HW_EP_MF_CFG + HW_EP_FS_FACTOR + CODEC_DMA_INTF_CFG + POWER_MODE */
    uint8_t cfg[160];
    uint32_t k = 16U;
    RtlZeroMemory(cfg, sizeof(cfg));
    k = PutU32(cfg, k, MIID_CAP_DMA_SRC); k = PutU32(cfg, k, PARAM_ID_HW_EP_MF_CFG);
    k = PutU32(cfg, k, 16U);              k = PutU32(cfg, k, 0U);
    k = PutU32(cfg, k, TB710_MIC_SAMPLE_RATE);
    k = PutU16(cfg, k, TB710_MIC_BITS);   k = PutU16(cfg, k, TB710_MIC_CHANNELS);
    k = PutU32(cfg, k, DATA_FORMAT_FIXED_POINT); k += 4U;

    k = PutU32(cfg, k, MIID_CAP_DMA_SRC); k = PutU32(cfg, k, PARAM_ID_HW_EP_FS_FACTOR);
    k = PutU32(cfg, k, 8U);               k = PutU32(cfg, k, 0U);
    k = PutU32(cfg, k, 1U);               k += 4U;

    k = PutU32(cfg, k, MIID_CAP_DMA_SRC); k = PutU32(cfg, k, AR_PARAM_ID_CODEC_DMA_INTF_CFG);
    k = PutU32(cfg, k, 16U);              k = PutU32(cfg, k, 0U);
    k = PutU32(cfg, k, AR_LPAIF_INTF_TYPE_RXTX);
    k = PutU32(cfg, k, AR_CODEC_DMA_TX_3_INDEX);
    k = PutU32(cfg, k, 0x03U); /* DEC0 + DEC1 */
    k += 4U;

    k = PutU32(cfg, k, MIID_CAP_DMA_SRC); k = PutU32(cfg, k, AR_PARAM_ID_HW_EP_POWER_MODE_CFG);
    k = PutU32(cfg, k, 8U);               k = PutU32(cfg, k, 0U);
    k = PutU32(cfg, k, 0U);               k += 4U;
    PutU32(cfg, 12U, k - 16U);
    if (!GprSendSync(Hw, APM_MODULE_INSTANCE_ID, CLIENT_GPR_PORT, 0x32U, APM_CMD_SET_CFG, cfg, k, 0U)) {
        Tb710AudLogFmt("[MIC] CODEC_DMA_SOURCE SET_CFG failed st=0x%x\r\n", Hw->RspStatus);
        return FALSE;
    }
    Tb710AudLogFmt("[MIC] CODEC_DMA_SOURCE SET_CFG ok (TX_CODEC_DMA_TX_3 mask=0x3)\r\n");

    /* PCM_ENC: 48 kHz, 16-bit, 2 ch interleaved {FL, FR} */
    uint8_t pfmt[64];
    k = 16U;
    RtlZeroMemory(pfmt, sizeof(pfmt));
    k = PutU32(pfmt, k, MIID_CAP_PCM_ENC); k = PutU32(pfmt, k, PARAM_ID_PCM_OUTPUT_FORMAT_CFG);
    k = PutU32(pfmt, k, 32U);              k = PutU32(pfmt, k, 0U);
    k = PutU32(pfmt, k, DATA_FORMAT_FIXED_POINT); k = PutU32(pfmt, k, MEDIA_FMT_ID_PCM); k = PutU32(pfmt, k, 20U);
    k = PutU16(pfmt, k, TB710_MIC_BITS);   k = PutU16(pfmt, k, 1U /* LSB */);
    k = PutU16(pfmt, k, TB710_MIC_BITS);   k = PutU16(pfmt, k, TB710_MIC_BITS - 1U);
    k = PutU16(pfmt, k, 1U /* LE */);      k = PutU16(pfmt, k, 1U /* INTERLEAVED */);
    k = PutU16(pfmt, k, 0U);               k = PutU16(pfmt, k, TB710_MIC_CHANNELS);
    pfmt[k++] = 1U; pfmt[k++] = 2U; k += 2U;
    PutU32(pfmt, 12U, k - 16U);
    if (!GprSendSync(Hw, APM_MODULE_INSTANCE_ID, CLIENT_GPR_PORT, 0x33U, APM_CMD_SET_CFG, pfmt, k, 0U)) {
        Tb710AudLogFmt("[MIC] PCM_ENC SET_CFG failed st=0x%x\r\n", Hw->RspStatus);
        return FALSE;
    }
    Tb710AudLogFmt("[MIC] PCM_ENC SET_CFG ok (48k 16b 2ch interleaved)\r\n");

    uint8_t gm2[40];
    RtlZeroMemory(gm2, sizeof(gm2));
    PutU32(gm2, 12U, 24U);
    PutU32(gm2, 16U, APM_MODULE_INSTANCE_ID); PutU32(gm2, 20U, APM_PARAM_ID_SUB_GRAPH_LIST);
    PutU32(gm2, 24U, 8U);
    PutU32(gm2, 32U, 1U); PutU32(gm2, 36U, SG_CAP_ID);
    if (!GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x34U, APM_CMD_GRAPH_PREPARE, gm2, sizeof(gm2), 0U)) {
        Tb710AudLogFmt("[MIC] CAP GRAPH_PREPARE failed st=0x%x\r\n", Hw->RspStatus);
        return FALSE;
    }
    if (!GprSendSync(Hw, APM_MODULE_INSTANCE_ID, GPR_APM_MODULE_IID, 0x35U, APM_CMD_GRAPH_START, gm2, sizeof(gm2), 0U)) {
        Tb710AudLogFmt("[MIC] CAP GRAPH_START failed st=0x%x\r\n", Hw->RspStatus);
        return FALSE;
    }
    Tb710AudLogFmt("[MIC] CAP GRAPH_PREPARE + GRAPH_START ok\r\n");
    return TRUE;
}

static VOID SignalCapNotificationEvents(TB710_AUD_HW *Hw) {
    KIRQL irql;
    KeAcquireSpinLock(&Hw->CapEventLock, &irql);
    for (ULONG i = 0; i < TB710_MAX_NOTIFY_EVENTS; i++) {
        if (Hw->CapNotifyEvents[i]) {
            KeSetEvent(Hw->CapNotifyEvents[i], IO_SOUND_INCREMENT, FALSE);
        }
    }
    KeReleaseSpinLock(&Hw->CapEventLock, irql);
}

static ULONGLONG Tb710AudSamplePushPos(TB710_AUD_HW *Hw) {
    KIRQL irql;
    KeAcquireSpinLock(&Hw->CapPosLock, &irql);
    const AR_SHMEM_POS_BUF *pb = Hw->CapPosVa;
    if (pb && Hw->CapRingSize > 0U && InterlockedCompareExchange(&Hw->CapStreamActive, 0, 0)) {
        uint32_t fc1 = 0U, fc2 = 1U, idx = Hw->CapLastPosIndex;
        for (int r = 0; r < 10; r++) {
            KeMemoryBarrier();
            fc1 = pb->FrameCounter;
            KeMemoryBarrier();
            idx = pb->Index;
            KeMemoryBarrier();
            fc2 = pb->FrameCounter;
            if (fc1 == fc2) break;
        }
        if (fc1 == fc2 && idx < Hw->CapRingSize) {
            uint32_t delta = Tb710RingDelta(Hw->CapLastPosIndex, idx, Hw->CapRingSize);
            Hw->CapLastPosIndex = idx;
            Hw->CapLastFrameCounter = fc1;
            Hw->CapWriteBytes += (LONGLONG)delta;
        }
    }
    ULONGLONG curBytes = (ULONGLONG)Hw->CapWriteBytes;
    KeReleaseSpinLock(&Hw->CapPosLock, irql);
    return curBytes;
}

static VOID Tb710AudCapPumpThreadProc(PVOID Context) {
    TB710_AUD_HW *Hw = (TB710_AUD_HW *)Context;
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY + 4);

    EXT_SET_PARAMETERS timerParams;
    ExInitializeSetTimerParameters(&timerParams);
    PVOID waitObjs[2];
    waitObjs[0] = &Hw->CapPumpTickEvent;
    waitObjs[1] = &Hw->CapPumpStopEvent;

    while (!InterlockedCompareExchange(&Hw->CapPumpTerminate, 0, 0)) {
        KeSetEvent(&Hw->CapPumpIdleEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(&Hw->CapPumpWakeEvent, Executive, KernelMode, FALSE, NULL);
        if (InterlockedCompareExchange(&Hw->CapPumpTerminate, 0, 0)) break;
        if (!InterlockedCompareExchange(&Hw->CapStreamActive, 0, 0)) continue;

        KeClearEvent(&Hw->CapPumpIdleEvent);
        ULONGLONG lastPeriod = (Hw->CapPeriodBytes > 0U) ?
            (Tb710AudSamplePushPos(Hw) / Hw->CapPeriodBytes) : 0ULL;

        while (!InterlockedCompareExchange(&Hw->CapStreamStopReq, 0, 0) &&
               !InterlockedCompareExchange(&Hw->CapPumpTerminate, 0, 0)) {
            ULONGLONG curBytes = Tb710AudSamplePushPos(Hw);
            if (Hw->CapPeriodBytes > 0U) {
                ULONGLONG curPeriod = curBytes / Hw->CapPeriodBytes;
                if (curPeriod != lastPeriod) {
                    lastPeriod = curPeriod;
                    SignalCapNotificationEvents(Hw);
                }
            }
            if (Hw->CapPumpTimer) {
                KeClearEvent(&Hw->CapPumpTickEvent);
                (void)ExSetTimer(Hw->CapPumpTimer, -10000LL, 0LL, &timerParams);
                (void)KeWaitForMultipleObjects(2U, waitObjs, WaitAny, Executive, KernelMode, FALSE, NULL, NULL);
            } else {
                SleepMs(1U);
            }
        }
        if (Hw->CapPumpTimer) (void)ExCancelTimer(Hw->CapPumpTimer, NULL);
        KeSetEvent(&Hw->CapPumpIdleEvent, IO_NO_INCREMENT, FALSE);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS Tb710AudHwCapAttachRing(
    TB710_AUD_HW *Hw,
    PVOID         RingVa,
    ULONGLONG     RingPa,
    ULONG         RingSize,
    ULONG         AllocSize,
    ULONG         NotificationCount,
    ULONG        *OutFifoBytes
) {
    if (!Hw || !RingVa || RingSize == 0U || AllocSize < RingSize) return STATUS_INVALID_PARAMETER;
    ULONG fiveMs = (TB710_MIC_SAMPLE_RATE / 200U) * TB710_MIC_BLOCK_ALIGN;
    if (RingSize < fiveMs) return STATUS_INVALID_PARAMETER;

    LockMutex(&Hw->CtrlLock);
    Hw->CapRingVa      = (uint8_t *)RingVa;
    Hw->CapRingPa      = RingPa;
    Hw->CapDspDmaAddr  = RingPa | AUDIO_SMMU_SID_BITS;
    Hw->CapRingSize    = RingSize;
    Hw->CapAllocSize   = AllocSize;
    Hw->CapBytesPerMs  = (TB710_MIC_SAMPLE_RATE / 1000U) * TB710_MIC_BLOCK_ALIGN;
    Hw->CapNotifyCount = (NotificationCount >= 1U) ? NotificationCount : 2U;
    Hw->CapPeriodBytes = RingSize / Hw->CapNotifyCount;
    if (Hw->CapPeriodBytes < fiveMs) Hw->CapPeriodBytes = fiveMs;
    Hw->CapFifoBytes = 2U * Hw->CapBytesPerMs;
    if (Hw->CapFifoBytes > Hw->CapPeriodBytes / 2U) Hw->CapFifoBytes = Hw->CapPeriodBytes / 2U;
    if (OutFifoBytes) *OutFifoBytes = Hw->CapFifoBytes;

    {
        KIRQL irql;
        KeAcquireSpinLock(&Hw->CapPosLock, &irql);
        Hw->CapWriteBytes = 0LL;
        Hw->CapLastPosIndex = 0U;
        Hw->CapLastFrameCounter = 0U;
        KeReleaseSpinLock(&Hw->CapPosLock, irql);
    }

    Tb710AudLogFmt("[MIC] CapAttachRing va=%p pa=0x%llx sz=%u alloc=%u n=%u period=%u fifo=%u\r\n",
                   RingVa, RingPa, RingSize, AllocSize, Hw->CapNotifyCount,
                   Hw->CapPeriodBytes, Hw->CapFifoBytes);
    Tb710AudLogFlush();
    UnlockMutex(&Hw->CtrlLock);
    return STATUS_SUCCESS;
}

VOID Tb710AudHwCapDetachRing(TB710_AUD_HW *Hw) {
    if (!Hw) return;
    Tb710AudHwCapStopStream(Hw, TRUE);
    LockMutex(&Hw->CtrlLock);
    Hw->CapRingVa   = NULL;
    Hw->CapRingPa   = 0ULL;
    Hw->CapRingSize = 0U;
    UnlockMutex(&Hw->CtrlLock);
}

NTSTATUS Tb710AudHwCapStartStream(TB710_AUD_HW *Hw) {
    if (!Hw) return STATUS_INVALID_PARAMETER;
    LockMutex(&Hw->CtrlLock);
    if (InterlockedCompareExchange(&Hw->CapStreamActive, 0, 0)) {
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_SUCCESS;
    }
    if (!Hw->CapRingVa || Hw->CapRingSize == 0U || !Hw->LpiTlmm || !Hw->VaMacro || !Hw->TxMacro || !Hw->SwrTx) {
        Tb710AudLogFmt("[MIC] CapStartStream invalid state (ring=%p sz=%u mmio=%u)\r\n",
                       Hw->CapRingVa, Hw->CapRingSize,
                       (Hw->LpiTlmm && Hw->VaMacro && Hw->TxMacro && Hw->SwrTx) ? 1U : 0U);
        Tb710AudLogFlush();
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (!EnsureSpfReadyLocked(Hw)) {
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_DEVICE_NOT_READY;
    }
    if (!SmmuAcquireLocked(Hw, TB710_RES_CAPTURE)) {
        Tb710AudLogFmt("[MIC] SMMU acquire failed\r\n");
        Tb710AudLogFlush();
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_UNSUCCESSFUL;
    }

    MicEnsureCtxInitLocked(Hw);
    int mrc = tb710_mic_hw_start(&Hw->Mic);
    Tb710AudLogFmt("[MIC] tb710_mic_hw_start rc=%d swrm=0x%08x link=0x%x slv=0x%x dev=%u efuse=0x%02x chip=0x%08x bank=%u\r\n",
                   mrc, Hw->Mic.swrm_version, Hw->Mic.last_link_status, Hw->Mic.last_slv_status,
                   Hw->Mic.wcd_dev_num, Hw->Mic.wcd_efuse_id, Hw->Mic.wcd_chip_id, Hw->Mic.cur_bank);
    if (mrc != 0) {
        SmmuReleaseLocked(Hw, TB710_RES_CAPTURE);
        Tb710AudLogFlush();
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_UNSUCCESSFUL;
    }

    Hw->CapMemHandle = 0U;
    Hw->CapPosMemHandle = 0U;
    BOOLEAN graphOpened = FALSE;
    if (!ArOpenAndStartCapGraph(Hw, Hw->CapDspDmaAddr, Hw->CapAllocSize,
                                &Hw->CapMemHandle, &Hw->CapPosMemHandle, &graphOpened)) {
        if (graphOpened) {
            ArStopAndCloseCapGraph(Hw, Hw->CapMemHandle, Hw->CapPosMemHandle);
            Hw->CapMemHandle = 0U;
            Hw->CapPosMemHandle = 0U;
        }
        tb710_mic_hw_stop(&Hw->Mic);
        SmmuReleaseLocked(Hw, TB710_RES_CAPTURE);
        Tb710AudLogFlush();
        UnlockMutex(&Hw->CtrlLock);
        return STATUS_UNSUCCESSFUL;
    }
    Hw->CapGraphOpen = TRUE;

    {
        KIRQL irql;
        KeAcquireSpinLock(&Hw->CapPosLock, &irql);
        Hw->CapLastPosIndex = 0U;
        Hw->CapLastFrameCounter = 0U;
        KeReleaseSpinLock(&Hw->CapPosLock, irql);
    }
    KeClearEvent(&Hw->CapPumpStopEvent);
    InterlockedExchange(&Hw->CapStreamStopReq, 0);
    InterlockedExchange(&Hw->CapStreamActive, 1);
    KeSetEvent(&Hw->CapPumpWakeEvent, IO_SOUND_INCREMENT, FALSE);

    {
        uint32_t sgfsr = 0U, cbfsr = 0U;
        if (Hw->Smmu.active && Hw->Smmu.smmu) {
            uint32_t cbOff = Hw->Smmu.cbBase + Hw->Smmu.cbIdx * Hw->Smmu.pgSize;
            sgfsr = Rd32(Hw->Smmu.smmu, 0x048U);
            cbfsr = Rd32(Hw->Smmu.smmu, cbOff + 0x58U);
        }
        Tb710AudLogFmt("[MIC] Capture STARTED (PUSH_MODE h=0x%08x posH=0x%08x fc=%u idx=%u sGFSR=0x%x cbFSR=0x%x)\r\n",
                       Hw->CapMemHandle, Hw->CapPosMemHandle,
                       Hw->CapPosVa ? Hw->CapPosVa->FrameCounter : 0U,
                       Hw->CapPosVa ? Hw->CapPosVa->Index : 0U, sgfsr, cbfsr);
    }
    Tb710AudLogFlush();
    UnlockMutex(&Hw->CtrlLock);
    return STATUS_SUCCESS;
}

VOID Tb710AudHwCapStopStream(TB710_AUD_HW *Hw, BOOLEAN ResetPosition) {
    if (!Hw) return;
    LockMutex(&Hw->CtrlLock);

    if (InterlockedCompareExchange(&Hw->CapStreamActive, 0, 0)) {
        ULONGLONG finalBytes = Tb710AudSamplePushPos(Hw);
        InterlockedExchange(&Hw->CapStreamStopReq, 1);
        KeSetEvent(&Hw->CapPumpStopEvent, IO_NO_INCREMENT, FALSE);
        LARGE_INTEGER timeout;
        timeout.QuadPart = -500LL * 10000LL;
        (void)KeWaitForSingleObject(&Hw->CapPumpIdleEvent, Executive, KernelMode, FALSE, &timeout);
        InterlockedExchange(&Hw->CapStreamActive, 0);

        /* Quick PCM sanity check on ring buffer before teardown */
        ULONG nz = 0U;
        LONG peakL = 0, peakR = 0;
        if (Hw->CapRingVa && Hw->CapRingSize >= 4U) {
            const int16_t *s = (const int16_t *)Hw->CapRingVa;
            ULONG frames = Hw->CapRingSize / 4U;
            for (ULONG i = 0; i < frames; i++) {
                LONG l = s[i * 2U], r = s[i * 2U + 1U];
                if (l != 0 || r != 0) nz++;
                if (l < 0) l = -l;
                if (r < 0) r = -r;
                if (l > peakL) peakL = l;
                if (r > peakR) peakR = r;
            }
        }
        Tb710AudLogFmt("[MIC] Capture stopped (push_fc=%u push_idx=%u bytes=%llu nz=%u peakL=%d peakR=%d)\r\n",
                       Hw->CapLastFrameCounter, Hw->CapLastPosIndex, finalBytes, nz, (int)peakL, (int)peakR);
    }

    if (Hw->CapGraphOpen) {
        ArStopAndCloseCapGraph(Hw, Hw->CapMemHandle, Hw->CapPosMemHandle);
        Hw->CapMemHandle = 0U;
        Hw->CapPosMemHandle = 0U;
        Hw->CapGraphOpen = FALSE;
    }
    if (Hw->Mic.streaming) {
        tb710_mic_hw_stop(&Hw->Mic);
    }
    SmmuReleaseLocked(Hw, TB710_RES_CAPTURE);

    if (ResetPosition) {
        KIRQL irql;
        KeAcquireSpinLock(&Hw->CapPosLock, &irql);
        Hw->CapWriteBytes = 0LL;
        Hw->CapLastPosIndex = 0U;
        Hw->CapLastFrameCounter = 0U;
        KeReleaseSpinLock(&Hw->CapPosLock, irql);
    }

    Tb710AudLogFlush();
    UnlockMutex(&Hw->CtrlLock);
}

VOID Tb710AudHwCapGetPosition(TB710_AUD_HW *Hw, ULONGLONG *OutWriteOffset, ULONGLONG *OutReadOffset) {
    if (!Hw) {
        if (OutWriteOffset) *OutWriteOffset = 0ULL;
        if (OutReadOffset)  *OutReadOffset  = 0ULL;
        return;
    }
    ULONGLONG w = Tb710AudSamplePushPos(Hw);
    if (OutWriteOffset) *OutWriteOffset = w;
    if (OutReadOffset)  *OutReadOffset  = w;
}

NTSTATUS Tb710AudHwCapRegisterEvent(TB710_AUD_HW *Hw, PKEVENT Event) {
    if (!Hw || !Event) return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&Hw->CapEventLock, &irql);
    for (ULONG i = 0; i < TB710_MAX_NOTIFY_EVENTS; i++) {
        if (Hw->CapNotifyEvents[i] == Event) {
            KeReleaseSpinLock(&Hw->CapEventLock, irql);
            return STATUS_SUCCESS;
        }
    }
    for (ULONG i = 0; i < TB710_MAX_NOTIFY_EVENTS; i++) {
        if (!Hw->CapNotifyEvents[i]) {
            Hw->CapNotifyEvents[i] = Event;
            KeReleaseSpinLock(&Hw->CapEventLock, irql);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLock(&Hw->CapEventLock, irql);
    return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS Tb710AudHwCapUnregisterEvent(TB710_AUD_HW *Hw, PKEVENT Event) {
    if (!Hw || !Event) return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&Hw->CapEventLock, &irql);
    for (ULONG i = 0; i < TB710_MAX_NOTIFY_EVENTS; i++) {
        if (Hw->CapNotifyEvents[i] == Event) {
            Hw->CapNotifyEvents[i] = NULL;
            KeReleaseSpinLock(&Hw->CapEventLock, irql);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLock(&Hw->CapEventLock, irql);
    return STATUS_NOT_FOUND;
}

LONG Tb710AudHwCapGetVolume(TB710_AUD_HW *Hw, LONG Channel) {
    if (!Hw) return TB710_MIC_VOL_DEFAULT_DB_FIXED;
    return Hw->CapVolFixedDb[(Channel == 1) ? 1 : 0];
}

VOID Tb710AudHwCapSetVolume(TB710_AUD_HW *Hw, LONG Channel, LONG LevelFixedDb) {
    if (!Hw) return;
    if (LevelFixedDb > TB710_MIC_VOL_MAX_DB_FIXED) LevelFixedDb = TB710_MIC_VOL_MAX_DB_FIXED;
    if (LevelFixedDb < TB710_MIC_VOL_MIN_DB_FIXED) LevelFixedDb = TB710_MIC_VOL_MIN_DB_FIXED;
    int8_t db = ClampMicDb(LevelFixedDb / 65536 + Hw->MicDigGainOffset);
    LockMutex(&Hw->CtrlLock);
    if (Channel < 0) {
        Hw->CapVolFixedDb[0] = LevelFixedDb;
        Hw->CapVolFixedDb[1] = LevelFixedDb;
        tb710_mic_set_gain(&Hw->Mic, 0, db);
        tb710_mic_set_gain(&Hw->Mic, 1, db);
    } else if (Channel == 0 || Channel == 1) {
        Hw->CapVolFixedDb[Channel] = LevelFixedDb;
        tb710_mic_set_gain(&Hw->Mic, (int)Channel, db);
    }
    UnlockMutex(&Hw->CtrlLock);
}

BOOLEAN Tb710AudHwCapGetMute(TB710_AUD_HW *Hw, LONG Channel) {
    if (!Hw) return FALSE;
    return Hw->CapMuted[(Channel == 1) ? 1 : 0];
}

VOID Tb710AudHwCapSetMute(TB710_AUD_HW *Hw, LONG Channel, BOOLEAN Muted) {
    if (!Hw) return;
    LockMutex(&Hw->CtrlLock);
    if (Channel < 0) {
        Hw->CapMuted[0] = Muted;
        Hw->CapMuted[1] = Muted;
        tb710_mic_set_mute(&Hw->Mic, 0, Muted ? 1U : 0U);
        tb710_mic_set_mute(&Hw->Mic, 1, Muted ? 1U : 0U);
    } else if (Channel == 0 || Channel == 1) {
        Hw->CapMuted[Channel] = Muted;
        tb710_mic_set_mute(&Hw->Mic, (int)Channel, Muted ? 1U : 0U);
    }
    UnlockMutex(&Hw->CtrlLock);
}
