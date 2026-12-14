/*
 * tb710aud_hw.h - Lenovo TB710FU (SM8650 / Snapdragon 8 Gen 3) audio hardware engine.
 *
 * ADSP transport is NOT owned by this driver: tb710batt.sys owns the GPR channel and exposes
 * \??\TB710ADSP (see work/woa-audio/DESIGN.md section 4). This engine only opens that control
 * device and speaks AudioReach through TB710_IOCTL_GPR_SEND, owns the APPS-SMMU identity
 * mapping for its DMA ring, votes the LPASS clocks through PRM, and programs the four
 * Awinic AW88461 amplifiers on GENI I2C (i2c_hub_4, 0x00990000).
 */
#pragma once

#include <wdm.h>

#ifndef _VCRUNTIME_H
#define _VCRUNTIME_H
#endif
#ifndef _VCRT_COMPILER_PREPROCESSOR
#define _VCRT_COMPILER_PREPROCESSOR 1
#endif

#ifndef _STDINT
#define _STDINT
typedef INT8    int8_t;
typedef UINT8   uint8_t;
typedef INT16   int16_t;
typedef UINT16  uint16_t;
typedef INT32   int32_t;
typedef UINT32  uint32_t;
typedef INT64   int64_t;
typedef UINT64  uint64_t;
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------------------------------------
 * TB710ADSP control device ABI (DESIGN.md section 4, implemented by tb710batt.sys)
 * ------------------------------------------------------------------------------------------- */
#define TB710_IOCTL_GPR_SEND   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define TB710_IOCTL_ADSP_STATE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_READ_ACCESS)

typedef struct _TB710_GPR_SEND_REQ {
    ULONG DstPort;              /* 1 = APM, 2 = PRM, or a module instance ID */
    ULONG SrcPort;              /* 0x2000 for this driver */
    ULONG Token;
    ULONG Opcode;
    ULONG PayloadLen;           /* 0..1024, APM/PRM body without the 24-byte GPR header */
    UCHAR Payload[1024];
} TB710_GPR_SEND_REQ;

typedef struct _TB710_GPR_SEND_RSP {
    NTSTATUS Status;
    ULONG    RspOpcode;
    ULONG    RspStatus;
    ULONG    PayloadLen;
    UCHAR    Payload[1024];
} TB710_GPR_SEND_RSP;

typedef struct _TB710_ADSP_STATE_RSP {
    ULONG GlinkReady;
    ULONG PmicRtrReady;
    ULONG RxPackets;
    ULONG TxPackets;
    ULONG RxDropped;
} TB710_ADSP_STATE_RSP;

/* ---------------------------------------------------------------------------------------------
 * Stream format: 48 kHz, stereo endpoint; the TDM frame itself is 8 x 32-bit, 4 slots used.
 * ------------------------------------------------------------------------------------------- */
#define TB710_AUDIO_TAG           'B017'
#define TB710_SAMPLE_RATE         48000U
#define TB710_CHANNELS            2U
#define TB710_BITS_MIN            16U
#define TB710_BITS_MAX            32U
#define TB710_MAX_NOTIFY_EVENTS   8U
#define TB710_AMP_COUNT           4U           /* 4 x AW88461 on TDM slots 0..3 */

/* Volume range in 1/65536 dB, matching the donor's topology contract. */
#define TB710_VOL_MIN_DB_FIXED    (-96 * 65536)
#define TB710_VOL_MAX_DB_FIXED    (0)
#define TB710_VOL_STEP_DB_FIXED   (32768)      /* 0.5 dB */
#define TB710_VOL_DEFAULT_DB_FIXED (-18 * 65536)

/* Microphone capture format (48 kHz / 16-bit / stereo: AMIC1->L, AMIC3->R) & TX Macro gain */
#define TB710_MIC_SAMPLE_RATE          48000U
#define TB710_MIC_CHANNELS             2U
#define TB710_MIC_BITS                 16U
#define TB710_MIC_BLOCK_ALIGN          (TB710_MIC_CHANNELS * (TB710_MIC_BITS / 8U))
#define TB710_MIC_AVG_BYTES_PER_SEC    (TB710_MIC_SAMPLE_RATE * TB710_MIC_BLOCK_ALIGN)
#define TB710_MIC_VOL_MIN_DB_FIXED     (-24 * 65536)
#define TB710_MIC_VOL_MAX_DB_FIXED     (24 * 65536)
#define TB710_MIC_VOL_STEP_DB_FIXED    (65536)      /* 1.0 dB */
#define TB710_MIC_VOL_DEFAULT_DB_FIXED (12 * 65536)

typedef struct _TB710_AUD_HW TB710_AUD_HW;

/* Bounded logger -> C:\Windows\tb710audio.log */
VOID Tb710AudLogFmt(const char *fmt, ...);
VOID Tb710AudLogFlush(VOID);

/* Lifecycle (PASSIVE_LEVEL) */
NTSTATUS Tb710AudHwCreate(TB710_AUD_HW **OutHw);
VOID     Tb710AudHwDestroy(TB710_AUD_HW *Hw);

/* Stream management (PASSIVE_LEVEL) */
NTSTATUS Tb710AudHwAttachRing(
    TB710_AUD_HW *Hw,
    PVOID         RingVa,
    ULONGLONG     RingPa,
    ULONG         RingSize,
    ULONG         AllocSize,
    ULONG         NotificationCount,
    ULONG         BitsPerSample,
    ULONG        *OutFifoBytes
);
VOID Tb710AudHwDetachRing(TB710_AUD_HW *Hw);

NTSTATUS Tb710AudHwStartStream(TB710_AUD_HW *Hw);
VOID     Tb710AudHwStopStream(TB710_AUD_HW *Hw, BOOLEAN ResetPosition);

/* Position & notification events (may be called at <= DISPATCH_LEVEL) */
VOID Tb710AudHwGetPosition(
    TB710_AUD_HW *Hw,
    ULONGLONG    *OutPlayOffset,
    ULONGLONG    *OutWriteOffset
);
NTSTATUS Tb710AudHwRegisterEvent(TB710_AUD_HW *Hw, PKEVENT Event);
NTSTATUS Tb710AudHwUnregisterEvent(TB710_AUD_HW *Hw, PKEVENT Event);

/* Topology volume & mute: ADSP PARAM_ID_GAIN on the WR_SHARED_MEM_EP module. */
LONG    Tb710AudHwGetVolume(TB710_AUD_HW *Hw, LONG Channel);
VOID    Tb710AudHwSetVolume(TB710_AUD_HW *Hw, LONG Channel, LONG LevelFixedDb);
BOOLEAN Tb710AudHwGetMute(TB710_AUD_HW *Hw, LONG Channel);
VOID    Tb710AudHwSetMute(TB710_AUD_HW *Hw, LONG Channel, BOOLEAN Muted);

/* Capture stream management (WCD9395 AMIC1/AMIC3 -> SWR2 -> TX Macro -> TX_CODEC_DMA_TX_3) */
NTSTATUS Tb710AudHwCapAttachRing(
    TB710_AUD_HW *Hw,
    PVOID         RingVa,
    ULONGLONG     RingPa,
    ULONG         RingSize,
    ULONG         AllocSize,
    ULONG         NotificationCount,
    ULONG        *OutFifoBytes
);
VOID     Tb710AudHwCapDetachRing(TB710_AUD_HW *Hw);
NTSTATUS Tb710AudHwCapStartStream(TB710_AUD_HW *Hw);
VOID     Tb710AudHwCapStopStream(TB710_AUD_HW *Hw, BOOLEAN ResetPosition);
VOID     Tb710AudHwCapGetPosition(
    TB710_AUD_HW *Hw,
    ULONGLONG    *OutWriteOffset,
    ULONGLONG    *OutReadOffset
);
NTSTATUS Tb710AudHwCapRegisterEvent(TB710_AUD_HW *Hw, PKEVENT Event);
NTSTATUS Tb710AudHwCapUnregisterEvent(TB710_AUD_HW *Hw, PKEVENT Event);
LONG     Tb710AudHwCapGetVolume(TB710_AUD_HW *Hw, LONG Channel);
VOID     Tb710AudHwCapSetVolume(TB710_AUD_HW *Hw, LONG Channel, LONG LevelFixedDb);
BOOLEAN  Tb710AudHwCapGetMute(TB710_AUD_HW *Hw, LONG Channel);
VOID     Tb710AudHwCapSetMute(TB710_AUD_HW *Hw, LONG Channel, BOOLEAN Muted);

#ifdef __cplusplus
}
#endif
