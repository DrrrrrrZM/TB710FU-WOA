/*
 * tb710cam.c - Windows 11 ARM64 AVStream Triple-Camera Driver for Lenovo Pad Pro GT (TB710FU / SM8650)
 *   - Rear  Camera: OmniVision OV13B10 (13MP, CCI0 M1 @ 0x36, CSIPHY4 4-lane, CSID_LITE0, VFE_LITE0, GT9772B AF)
 *   - Front Camera: GalaxyCore GC13A2  (13MP, CCI0 M0 @ 0x39, CSIPHY1 4-lane, CSID_LITE1, VFE_LITE1)
 *   - Macro Camera: GalaxyCore GC02M1  (2MP,  CCI1 M0 @ 0x37, CSIPHY3 1-lane, CSID_LITE0, VFE_LITE0)
 *   - Software ISP: Black-level + Gray-World AWB + Vendor Chromatix CCM + Gamma 2.2 + Closed-loop AE/AF -> NV12
 */
#include <ntddk.h>
#include <ntstrsafe.h>
#include <windef.h>
#define INITGUID
#include <guiddef.h>
#include <ks.h>
#include <ksmedia.h>

#include "camss_hw_sm8650.h"
#include "camss_stream_sm8650.h"

#define CAM_POOL_TAG       'MACT'
#define CAM_COUNT          3U
#define CAM_WIDTH          1280U
#define CAM_HEIGHT         720U
#define CAM_NV12_SIZE      (CAM_WIDTH * CAM_HEIGHT * 3U / 2U)
#define CAM_W_43           1280U
#define CAM_H_43           960U
#define CAM_NV12_43_SIZE   (CAM_W_43 * CAM_H_43 * 3U / 2U)
#define CAM_W_VGA          640U
#define CAM_H_VGA          480U
#define CAM_NV12_VGA_SIZE  (CAM_W_VGA * CAM_H_VGA * 3U / 2U)
#define CAM_FPS            30U
#define CAM_FRAME_INTERVAL (10000000ULL / CAM_FPS)
#define CAM_BITRATE        (CAM_NV12_SIZE * 8U * CAM_FPS)
#define CAM_BITRATE_43     (CAM_NV12_43_SIZE * 8U * CAM_FPS)
#define CAM_BITRATE_VGA    (CAM_NV12_VGA_SIZE * 8U * CAM_FPS)

/* Rear:  {7A4B9011-8650-4C61-8101-4F5631334231} */
static const GUID CAM_REAR_FILTER_GUID  = { 0x7A4B9011, 0x8650, 0x4C61, { 0x81, 0x01, 0x4F, 0x56, 0x31, 0x33, 0x42, 0x31 } };
/* Front: {7A4B9012-8650-4C61-8102-474331334132} */
static const GUID CAM_FRONT_FILTER_GUID = { 0x7A4B9012, 0x8650, 0x4C61, { 0x81, 0x02, 0x47, 0x43, 0x31, 0x33, 0x41, 0x32 } };
/* Macro: {7A4B9013-8650-4C61-8103-474330324D31} */
static const GUID CAM_MACRO_FILTER_GUID = { 0x7A4B9013, 0x8650, 0x4C61, { 0x81, 0x03, 0x47, 0x43, 0x30, 0x32, 0x4D, 0x31 } };

typedef struct _CAM_PIN_CTX {
    PKSPIN         Pin;
    CAM_STREAM_HW *Hw;
    uint32_t       CamIdx;
    uint32_t       OutW;
    uint32_t       OutH;
    uint32_t       OutSize;
    BOOLEAN        Running;
    uint32_t       DeliveredFrames;
    uint32_t       LastHwFrames;
} CAM_PIN_CTX;

static CAM_SM8650_BRINGUP g_CamBringup;
static CAM_STREAM_HW      g_CamStream[CAM_COUNT];
static volatile uint8_t  *g_SharedCci0Va      = NULL;
static volatile uint8_t  *g_SharedCci1Va      = NULL;
static volatile uint8_t  *g_SharedCsidLite0Va = NULL;
static volatile uint8_t  *g_SharedVfeLite0Va  = NULL;
static uint8_t           *g_SharedDmaVa[2]    = { NULL, NULL };
static uint64_t           g_SharedDmaPa[2]    = { 0, 0 };
static uint32_t           g_SharedDmaAllocSz  = 0U;
static NTSTATUS           g_CamIrqConnectSt[2] = { STATUS_NOT_FOUND, STATUS_NOT_FOUND };
static ULONG              g_CamIrqVec[2] = { 0, 0 };
static KEVENT             g_CamHwReadyEvt;
static KMUTEX             g_CamPowerLock;
static LONG               g_CamHwReadyInit = 0;
static BOOLEAN            g_CamHwPowered = FALSE;
static LONG               g_CamActiveStreams = 0;

static VOID CamWriteFileStr(PCWSTR Path, PCSTR Text, BOOLEAN Append)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile = NULL;
    SIZE_T len = 0;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Path || !Text) return;
    if (!NT_SUCCESS(RtlStringCbLengthA(Text, 4096, &len)) || len == 0) return;

    RtlInitUnicodeString(&path, Path);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    ACCESS_MASK access = Append ? (FILE_APPEND_DATA | SYNCHRONIZE) : (FILE_WRITE_DATA | SYNCHRONIZE);
    ULONG disp = Append ? FILE_OPEN_IF : FILE_OVERWRITE_IF;
    if (NT_SUCCESS(ZwCreateFile(&hFile, access, &oa, &iosb, NULL,
                                FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                disp, FILE_WRITE_THROUGH | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
        LARGE_INTEGER off; off.QuadPart = 0;
        (VOID)ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)Text, (ULONG)len, Append ? NULL : &off, NULL);
        (VOID)ZwClose(hFile);
    }
}

static VOID CamLogStreamState(PCSTR Ev, CAM_STREAM_HW *hw)
{
    CHAR line[320];
    uint32_t b0 = 0, b1 = 0;
    if (hw && hw->dma_va[hw->ready_buf & 1U]) {
        const uint8_t *p = hw->dma_va[hw->ready_buf & 1U];
        b0 = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        b1 = (uint32_t)p[1024] | ((uint32_t)p[1025] << 8) | ((uint32_t)p[1026] << 16) | ((uint32_t)p[1027] << 24);
    }
    if (NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line),
        "[%s] cam=%u phy=%u csid_ver=0x%08X wr_ok=%u wr_err=0x%08X isr=%u frames=%u rx=0x%08X rdi=0x%08X luma=%u awb=(%u,%u) b0=0x%08X b1=0x%08X\r\n",
        Ev, hw ? hw->cam_idx : 9U, hw ? hw->csiphy_id : 0U, hw ? hw->csid_ver : 0U,
        hw ? hw->sensor_wr_ok : 0U, hw ? hw->sensor_wr_err : 0U,
        hw ? hw->isr_count : 0U, hw ? hw->hw_frames : 0U,
        hw ? hw->rx_irq_last : 0U, hw ? hw->rdi_irq_last : 0U,
        hw ? hw->isp.last_luma : 0U, hw ? hw->isp.awb_r : 0U, hw ? hw->isp.awb_b : 0U, b0, b1))) {
        CamWriteFileStr(L"\\??\\C:\\Users\\Public\\tb710_cam_stream.log", line, TRUE);
    }
}

static VOID CamPowerAcquire(VOID)
{
    KeWaitForSingleObject(&g_CamPowerLock, Executive, KernelMode, FALSE, NULL);
    g_CamActiveStreams++;
    if (!g_CamHwPowered) {
        if (g_CamBringup.rpmh_mask != 0U) {
            cam_sm8650_wake_sensors();
        } else {
            cam_sm8650_power_and_probe(&g_CamBringup);
        }
        g_CamHwPowered = TRUE;
    }
    KeReleaseMutex(&g_CamPowerLock, FALSE);
}

static VOID CamPowerRelease(VOID)
{
    KeWaitForSingleObject(&g_CamPowerLock, Executive, KernelMode, FALSE, NULL);
    if (g_CamActiveStreams > 0) g_CamActiveStreams--;
    if (g_CamActiveStreams == 0 && g_CamHwPowered) {
        cam_sm8650_power_down();
        g_CamHwPowered = FALSE;
    }
    KeReleaseMutex(&g_CamPowerLock, FALSE);
}

static VOID CamFrameDpc(PKDPC Dpc, PVOID DeferredContext, PVOID Arg1, PVOID Arg2)
{
    CAM_STREAM_HW *hw = (CAM_STREAM_HW *)DeferredContext;
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);
    if (hw && hw->streaming && hw->active_pin) {
        KsPinAttemptProcessing((PKSPIN)hw->active_pin, TRUE);
    }
}

static VOID CamMapStreamingMmio(VOID)
{
    PHYSICAL_ADDRESS pa;
    if (!g_SharedCci0Va) {
        pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CCI0;
        g_SharedCci0Va = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CCI, PAGE_READWRITE | PAGE_NOCACHE);
    }
    if (!g_SharedCci1Va) {
        pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CCI1;
        g_SharedCci1Va = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CCI, PAGE_READWRITE | PAGE_NOCACHE);
    }
    if (!g_SharedCsidLite0Va) {
        pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CSID_LITE0;
        g_SharedCsidLite0Va = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x1000U, PAGE_READWRITE | PAGE_NOCACHE);
    }
    if (!g_SharedVfeLite0Va) {
        pa.QuadPart = (LONGLONG)SM8650_CAM_PA_VFE_LITE0;
        g_SharedVfeLite0Va = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x2000U, PAGE_READWRITE | PAGE_NOCACHE);
    }

    /* Rear OV13B10: CCI0 M1 + CSIPHY4 (4-lane) + CSID_LITE0 + VFE_LITE0 */
    g_CamStream[0].cam_idx    = 0U;
    g_CamStream[0].csiphy_id  = 4U;
    g_CamStream[0].lane_cnt   = 4U;
    g_CamStream[0].settle_cnt = CSIPHY8650_SETTLE_OV13B10;
    g_CamStream[0].raw_w      = TB710_RAW_W;
    g_CamStream[0].raw_h      = TB710_RAW_H;
    g_CamStream[0].raw_stride = TB710_RAW_STRIDE;
    g_CamStream[0].raw_bytes  = TB710_RAW_BYTES;
    g_CamStream[0].cci_va     = g_SharedCci0Va;
    g_CamStream[0].csid_va    = g_SharedCsidLite0Va;
    g_CamStream[0].vfe_va     = g_SharedVfeLite0Va;
    if (!g_CamStream[0].csiphy_va) { pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CSIPHY4;    g_CamStream[0].csiphy_va = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x2000U, PAGE_READWRITE | PAGE_NOCACHE); }

    /* Front GC13A2: CCI0 M0 + CSIPHY1 (4-lane) + CSID_LITE1 + VFE_LITE1 */
    g_CamStream[1].cam_idx    = 1U;
    g_CamStream[1].csiphy_id  = 1U;
    g_CamStream[1].lane_cnt   = 4U;
    g_CamStream[1].settle_cnt = CSIPHY8650_SETTLE_GC13A2;
    g_CamStream[1].raw_w      = TB710_RAW_W;
    g_CamStream[1].raw_h      = TB710_RAW_H;
    g_CamStream[1].raw_stride = TB710_RAW_STRIDE;
    g_CamStream[1].raw_bytes  = TB710_RAW_BYTES;
    g_CamStream[1].cci_va     = g_SharedCci0Va;
    if (!g_CamStream[1].csiphy_va) { pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CSIPHY1;    g_CamStream[1].csiphy_va = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x2000U, PAGE_READWRITE | PAGE_NOCACHE); }
    if (!g_CamStream[1].csid_va)   { pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CSID_LITE1; g_CamStream[1].csid_va   = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x1000U, PAGE_READWRITE | PAGE_NOCACHE); }
    if (!g_CamStream[1].vfe_va)    { pa.QuadPart = (LONGLONG)SM8650_CAM_PA_VFE_LITE1;  g_CamStream[1].vfe_va    = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x2000U, PAGE_READWRITE | PAGE_NOCACHE); }

    /* Macro GC02M1: CCI1 M0 + CSIPHY3 (1-lane) + CSID_LITE0 + VFE_LITE0 */
    g_CamStream[2].cam_idx    = 2U;
    g_CamStream[2].csiphy_id  = 3U;
    g_CamStream[2].lane_cnt   = 1U;
    g_CamStream[2].settle_cnt = CSIPHY8650_SETTLE_GC02M1;
    g_CamStream[2].raw_w      = TB710_MACRO_RAW_W;
    g_CamStream[2].raw_h      = TB710_MACRO_RAW_H;
    g_CamStream[2].raw_stride = TB710_MACRO_RAW_STRIDE;
    g_CamStream[2].raw_bytes  = TB710_MACRO_RAW_BYTES;
    g_CamStream[2].cci_va     = g_SharedCci1Va;
    g_CamStream[2].csid_va    = g_SharedCsidLite0Va;
    g_CamStream[2].vfe_va     = g_SharedVfeLite0Va;
    if (!g_CamStream[2].csiphy_va) { pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CSIPHY3;    g_CamStream[2].csiphy_va = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x2000U, PAGE_READWRITE | PAGE_NOCACHE); }
}

static BOOLEAN CamEnsureSharedDma(VOID)
{
    if (!g_SharedDmaVa[0] || !g_SharedDmaVa[1]) {
        uint32_t sz = (TB710_RAW_BYTES + 4095U) & ~4095U;
        PHYSICAL_ADDRESS lo, hi, bd;
        lo.QuadPart = 0;
        hi.QuadPart = 0x000000FFFFFFFFFFLL;
        bd.QuadPart = 0;
        for (int b = 0; b < 2; b++) {
            if (!g_SharedDmaVa[b]) {
                PVOID va = MmAllocateContiguousMemorySpecifyCache(sz, lo, hi, bd, MmCached);
                if (!va) {
                    /* shortcut: fall back to single-buffer DMA when 2x4MB contiguous RAM is fragmented */
                    if (b == 1 && g_SharedDmaVa[0]) {
                        g_SharedDmaVa[1] = g_SharedDmaVa[0];
                        g_SharedDmaPa[1] = g_SharedDmaPa[0];
                        break;
                    }
                    return FALSE;
                }
                uint64_t pa = (uint64_t)MmGetPhysicalAddress(va).QuadPart;
                if (!pa || (pa & 0xFFULL) || pa + sz > 0x0000010000000000ULL) {
                    MmFreeContiguousMemorySpecifyCache(va, sz, MmCached);
                    return FALSE;
                }
                RtlZeroMemory(va, sz);
                cam_dcache_clean_inv(va, sz);
                g_SharedDmaVa[b] = (uint8_t *)va;
                g_SharedDmaPa[b] = pa;
            }
        }
        g_SharedDmaAllocSz = sz;
    }
    for (uint32_t i = 0; i < CAM_COUNT; i++) {
        g_CamStream[i].dma_va[0]    = g_SharedDmaVa[0];
        g_CamStream[i].dma_va[1]    = g_SharedDmaVa[1];
        g_CamStream[i].dma_pa[0]    = g_SharedDmaPa[0];
        g_CamStream[i].dma_pa[1]    = g_SharedDmaPa[1];
        g_CamStream[i].dma_alloc_sz = g_SharedDmaAllocSz;
    }
    return TRUE;
}

/* ---- Windows AVStream Capture Pin (1280x720 / 1280x960 / 640x480 NV12) ---- */
static VOID CamApplyPinFormat(CAM_PIN_CTX *ctx, PKSDATAFORMAT fmt)
{
    if (!ctx) return;
    uint32_t w = CAM_WIDTH, h = CAM_HEIGHT;
    if (fmt && fmt->FormatSize >= sizeof(KS_DATAFORMAT_VIDEOINFOHEADER)) {
        const KS_DATAFORMAT_VIDEOINFOHEADER *vh = (const KS_DATAFORMAT_VIDEOINFOHEADER *)fmt;
        LONG bw = vh->VideoInfoHeader.bmiHeader.biWidth;
        LONG bh = vh->VideoInfoHeader.bmiHeader.biHeight;
        if (bh < 0) bh = -bh;
        if ((bw == (LONG)CAM_WIDTH && bh == (LONG)CAM_HEIGHT) ||
            (bw == (LONG)CAM_W_43  && bh == (LONG)CAM_H_43)   ||
            (bw == (LONG)CAM_W_VGA && bh == (LONG)CAM_H_VGA)) {
            w = (uint32_t)bw;
            h = (uint32_t)bh;
        }
    }
    ctx->OutW    = w;
    ctx->OutH    = h;
    ctx->OutSize = w * h * 3U / 2U;
}

static NTSTATUS CamPinCreate(PKSPIN Pin, PIRP Irp)
{
    CAM_PIN_CTX *ctx;
    PKSFILTER filter = KsPinGetParentFilter(Pin);
    uint32_t camIdx = 0U;
    UNREFERENCED_PARAMETER(Irp);

    if (filter && filter->Descriptor && filter->Descriptor->ReferenceGuid) {
        if (RtlCompareMemory(filter->Descriptor->ReferenceGuid, &CAM_FRONT_FILTER_GUID, sizeof(GUID)) == sizeof(GUID)) {
            camIdx = 1U;
        } else if (RtlCompareMemory(filter->Descriptor->ReferenceGuid, &CAM_MACRO_FILTER_GUID, sizeof(GUID)) == sizeof(GUID)) {
            camIdx = 2U;
        }
    }
    ctx = (CAM_PIN_CTX *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ctx), CAM_POOL_TAG);
    if (!ctx) return STATUS_INSUFFICIENT_RESOURCES;
    ctx->Pin             = Pin;
    ctx->Hw              = &g_CamStream[camIdx];
    ctx->CamIdx          = camIdx;
    ctx->Running         = FALSE;
    ctx->DeliveredFrames = 0;
    ctx->LastHwFrames    = 0;
    CamApplyPinFormat(ctx, Pin->ConnectionFormat);
    Pin->Context         = ctx;
    return STATUS_SUCCESS;
}

static NTSTATUS CamPinSetDataFormat(PKSPIN Pin, PKSDATAFORMAT OldFormat, PKSMULTIPLE_ITEM OldAttributeList,
                                    const KSDATARANGE *DataRange, const KSATTRIBUTE_LIST *AttributeRange)
{
    UNREFERENCED_PARAMETER(OldFormat);
    UNREFERENCED_PARAMETER(OldAttributeList);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(AttributeRange);
    CamApplyPinFormat((CAM_PIN_CTX *)Pin->Context, Pin->ConnectionFormat);
    return STATUS_SUCCESS;
}

static NTSTATUS CamPinClose(PKSPIN Pin, PIRP Irp)
{
    CAM_PIN_CTX *ctx = (CAM_PIN_CTX *)Pin->Context;
    UNREFERENCED_PARAMETER(Irp);
    if (ctx) {
        if (ctx->Running && ctx->Hw) {
            ctx->Running = FALSE;
            ctx->Hw->active_pin = NULL;
            cam_stream_hw_stop(ctx->Hw);
            KeFlushQueuedDpcs();
            CamLogStreamState("CLOSE", ctx->Hw);
            CamPowerRelease();
        }
        ExFreePoolWithTag(ctx, CAM_POOL_TAG);
        Pin->Context = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS CamPinSetDeviceState(PKSPIN Pin, KSSTATE ToState, KSSTATE FromState)
{
    CAM_PIN_CTX *ctx = (CAM_PIN_CTX *)Pin->Context;
    UNREFERENCED_PARAMETER(FromState);
    if (!ctx || !ctx->Hw) return STATUS_SUCCESS;

    if (ToState == KSSTATE_RUN && !ctx->Running) {
        if (g_CamHwReadyInit) {
            LARGE_INTEGER to; to.QuadPart = -80000000LL;
            (VOID)KeWaitForSingleObject(&g_CamHwReadyEvt, Executive, KernelMode, FALSE, &to);
        }
        /* Shared DMA buffers (and Rear/Macro CSID_LITE0): serialize active streams */
        for (uint32_t i = 0; i < CAM_COUNT; i++) {
            if (i != ctx->CamIdx && g_CamStream[i].streaming) {
                return STATUS_DEVICE_BUSY;
            }
        }
        CamApplyPinFormat(ctx, Pin->ConnectionFormat);
        CamPowerAcquire();
        CamMapStreamingMmio();
        (VOID)CamEnsureSharedDma();
        ctx->Hw->active_pin  = Pin;
        ctx->DeliveredFrames = 0;
        ctx->LastHwFrames    = 0;
        BOOLEAN started = cam_stream_hw_start(ctx->Hw);
        ctx->Running = started;
        CamLogStreamState(started ? "RUN_OK" : "RUN_FAIL", ctx->Hw);
        if (!started) {
            ctx->Hw->active_pin = NULL;
            CamPowerRelease();
            return STATUS_DEVICE_NOT_READY;
        }
    } else if (ToState < KSSTATE_RUN && ctx->Running) {
        ctx->Running = FALSE;
        ctx->Hw->active_pin = NULL;
        cam_stream_hw_stop(ctx->Hw);
        KeFlushQueuedDpcs();
        CamLogStreamState("STOP", ctx->Hw);
        CamPowerRelease();
    }
    return STATUS_SUCCESS;
}

static NTSTATUS CamPinProcess(PKSPIN Pin)
{
    CAM_PIN_CTX *ctx = (CAM_PIN_CTX *)Pin->Context;
    PKSSTREAM_POINTER leading;

    if (!ctx || !ctx->Running || !ctx->Hw || !ctx->Hw->streaming) return STATUS_PENDING;
    CAM_STREAM_HW *hw = ctx->Hw;

    uint32_t curHw = hw->hw_frames;
    if (curHw == 0U || curHw <= ctx->LastHwFrames) {
        return STATUS_PENDING;
    }
    uint32_t ridx = hw->ready_buf & 1U;
    if (!hw->dma_va[ridx]) return STATUS_PENDING;

    leading = KsPinGetLeadingEdgeStreamPointer(Pin, KSSTREAM_POINTER_STATE_LOCKED);
    if (!leading) return STATUS_PENDING;

    uint32_t outSize = ctx->OutSize ? ctx->OutSize : CAM_NV12_SIZE;
    uint32_t outW    = ctx->OutW    ? ctx->OutW    : CAM_WIDTH;
    uint32_t outH    = ctx->OutH    ? ctx->OutH    : CAM_HEIGHT;
    if (leading->OffsetOut.Remaining >= outSize && leading->OffsetOut.Data != NULL) {
        cam_dcache_clean_inv(hw->dma_va[ridx], hw->raw_bytes);
        cam_raw10_isp_to_nv12(
            hw->dma_va[ridx], hw->raw_w, hw->raw_h, hw->raw_stride,
            &hw->isp, (uint8_t *)leading->OffsetOut.Data, outW, outH);
        leading->StreamHeader->DataUsed = outSize;
        leading->StreamHeader->OptionsFlags = KSSTREAM_HEADER_OPTIONSF_SPLICEPOINT;
        if (leading->StreamHeader->Size >= sizeof(KSSTREAM_HEADER)) {
            leading->StreamHeader->PresentationTime.Time = (LONGLONG)ctx->DeliveredFrames * (LONGLONG)CAM_FRAME_INTERVAL;
            leading->StreamHeader->PresentationTime.Numerator = 1;
            leading->StreamHeader->PresentationTime.Denominator = 1;
            leading->StreamHeader->Duration = CAM_FRAME_INTERVAL;
        }
        ctx->DeliveredFrames++;
        ctx->LastHwFrames = curHw;
        if (ctx->DeliveredFrames == 1U || ctx->DeliveredFrames == 30U) {
            CamLogStreamState("FRAME_OUT", hw);
        }
        KsStreamPointerAdvanceOffsetsAndUnlock(leading, 0, outSize, TRUE);
    } else {
        KsStreamPointerUnlock(leading, TRUE);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS CamPinIntersect(PVOID Context, PIRP Irp, PKSP_PIN PinInstance,
                                PKSDATARANGE CallerDataRange, PKSDATARANGE DescriptorDataRange,
                                ULONG BufferSize, PVOID Data, PULONG DataSize)
{
    const KS_DATARANGE_VIDEO *caller = (const KS_DATARANGE_VIDEO *)CallerDataRange;
    const KS_DATARANGE_VIDEO *desc   = (const KS_DATARANGE_VIDEO *)DescriptorDataRange;
    const ULONG fmtSize = sizeof(KS_DATAFORMAT_VIDEOINFOHEADER);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(PinInstance);

    if (caller->DataRange.FormatSize < sizeof(KSDATARANGE)) return STATUS_NO_MATCH;
    if (caller->DataRange.FormatSize >= sizeof(KS_DATARANGE_VIDEO)) {
        LONG cw = caller->VideoInfoHeader.bmiHeader.biWidth;
        LONG ch = caller->VideoInfoHeader.bmiHeader.biHeight;
        LONG dw = desc->VideoInfoHeader.bmiHeader.biWidth;
        LONG dh = desc->VideoInfoHeader.bmiHeader.biHeight;
        if (ch < 0) ch = -ch;
        if (dh < 0) dh = -dh;
        if (cw != 0 && ch != 0 && (cw != dw || ch != dh)) return STATUS_NO_MATCH;
    }
    *DataSize = fmtSize;
    if (BufferSize == 0) return STATUS_BUFFER_OVERFLOW;
    if (BufferSize < fmtSize) return STATUS_BUFFER_TOO_SMALL;

    KS_DATAFORMAT_VIDEOINFOHEADER *out = (KS_DATAFORMAT_VIDEOINFOHEADER *)Data;
    RtlZeroMemory(out, fmtSize);
    out->DataFormat = desc->DataRange;
    out->DataFormat.FormatSize = fmtSize;
    out->DataFormat.SampleSize = desc->DataRange.SampleSize;
    out->VideoInfoHeader = desc->VideoInfoHeader;
    return STATUS_SUCCESS;
}

#define DEFINE_NV12_RANGE(name, w, h, sz, br) \
static const KS_DATARANGE_VIDEO name = { \
    { \
        sizeof(KS_DATARANGE_VIDEO), 0, (sz), 0, \
        STATICGUIDOF(KSDATAFORMAT_TYPE_VIDEO), \
        { 0x3231564E, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } }, \
        STATICGUIDOF(KSDATAFORMAT_SPECIFIER_VIDEOINFO) \
    }, \
    TRUE, TRUE, KS_VIDEOSTREAM_CAPTURE, 0, \
    { \
        STATICGUIDOF(KSDATAFORMAT_SPECIFIER_VIDEOINFO), KS_AnalogVideo_None, \
        { (w), (h) }, { (w), (h) }, { (w), (h) }, 1, 1, 1, 1, \
        { (w), (h) }, { (w), (h) }, 1, 1, 0, 0, 0, 0, \
        CAM_FRAME_INTERVAL, CAM_FRAME_INTERVAL, (br), (br) \
    }, \
    { \
        { 0, 0, (w), (h) }, { 0, 0, (w), (h) }, (br), 0, CAM_FRAME_INTERVAL, \
        { sizeof(KS_BITMAPINFOHEADER), (w), (h), 1, 12, 0x3231564E, (sz), 0, 0, 0, 0 } \
    } \
}

DEFINE_NV12_RANGE(g_CamFormatNV12,     CAM_WIDTH, CAM_HEIGHT, CAM_NV12_SIZE,     CAM_BITRATE);
DEFINE_NV12_RANGE(g_CamFormatNV12_43,  CAM_W_43,  CAM_H_43,   CAM_NV12_43_SIZE,  CAM_BITRATE_43);
DEFINE_NV12_RANGE(g_CamFormatNV12_VGA, CAM_W_VGA, CAM_H_VGA,  CAM_NV12_VGA_SIZE, CAM_BITRATE_VGA);

static const PKSDATARANGE g_CamPinFormats[] = {
    (PKSDATARANGE)&g_CamFormatNV12,
    (PKSDATARANGE)&g_CamFormatNV12_43,
    (PKSDATARANGE)&g_CamFormatNV12_VGA
};

static const KSPIN_DISPATCH g_CamPinDispatch = {
    CamPinCreate, CamPinClose, CamPinProcess, NULL, CamPinSetDataFormat, CamPinSetDeviceState, NULL, NULL, NULL, NULL
};

static DECLARE_SIMPLE_FRAMING_EX(
    g_CamPinFraming,
    STATICGUIDOF(KSMEMORY_TYPE_KERNEL_NONPAGED),
    KSALLOCATOR_REQUIREMENTF_SYSTEM_MEMORY | KSALLOCATOR_REQUIREMENTF_PREFERENCES_ONLY,
    4, 0, CAM_NV12_VGA_SIZE, CAM_NV12_43_SIZE
);

static const KSPIN_DESCRIPTOR_EX g_CamPinDescriptors[] = {
    {
        &g_CamPinDispatch, NULL,
        {
            0, NULL, 0, NULL,
            SIZEOF_ARRAY(g_CamPinFormats), g_CamPinFormats,
            KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_BOTH,
            &PINNAME_VIDEO_CAPTURE, &PINNAME_VIDEO_CAPTURE, 0
        },
        KSPIN_FLAG_PROCESS_IN_RUN_STATE_ONLY | KSPIN_FLAG_ASYNCHRONOUS_PROCESSING,
        1, 1, &g_CamPinFraming, CamPinIntersect
    }
};

static const GUID g_CamFilterCategories[] = {
    { 0xE5323777, 0xF976, 0x4F5B, { 0x9B, 0x55, 0xB9, 0x46, 0x99, 0xC4, 0x6E, 0x44 } },
    STATICGUIDOF(KSCATEGORY_VIDEO),
    STATICGUIDOF(KSCATEGORY_CAPTURE)
};

static const KSFILTER_DESCRIPTOR g_RearFilterDesc = {
    NULL, NULL, KSFILTER_DESCRIPTOR_VERSION,
    KSFILTER_FLAG_DISPATCH_LEVEL_PROCESSING,
    &CAM_REAR_FILTER_GUID,
    DEFINE_KSFILTER_PIN_DESCRIPTORS(g_CamPinDescriptors),
    DEFINE_KSFILTER_CATEGORIES(g_CamFilterCategories),
    0, sizeof(KSNODE_DESCRIPTOR), NULL,
    0, NULL, NULL
};

static const KSFILTER_DESCRIPTOR g_FrontFilterDesc = {
    NULL, NULL, KSFILTER_DESCRIPTOR_VERSION,
    KSFILTER_FLAG_DISPATCH_LEVEL_PROCESSING,
    &CAM_FRONT_FILTER_GUID,
    DEFINE_KSFILTER_PIN_DESCRIPTORS(g_CamPinDescriptors),
    DEFINE_KSFILTER_CATEGORIES(g_CamFilterCategories),
    0, sizeof(KSNODE_DESCRIPTOR), NULL,
    0, NULL, NULL
};

static const KSFILTER_DESCRIPTOR g_MacroFilterDesc = {
    NULL, NULL, KSFILTER_DESCRIPTOR_VERSION,
    KSFILTER_FLAG_DISPATCH_LEVEL_PROCESSING,
    &CAM_MACRO_FILTER_GUID,
    DEFINE_KSFILTER_PIN_DESCRIPTORS(g_CamPinDescriptors),
    DEFINE_KSFILTER_CATEGORIES(g_CamFilterCategories),
    0, sizeof(KSNODE_DESCRIPTOR), NULL,
    0, NULL, NULL
};

static const PKSFILTER_DESCRIPTOR g_CamFilterDescs[] = {
    &g_FrontFilterDesc, /* Front camera first so default webcam/FaceHello picks GC13A2 */
    &g_RearFilterDesc,
    &g_MacroFilterDesc
};

static VOID CamConnectCsidIrqs(PCM_RESOURCE_LIST Translated)
{
    for (uint32_t i = 0; i < CAM_COUNT; i++) {
        KeInitializeSpinLock(&g_CamStream[i].lock);
        KeInitializeDpc(&g_CamStream[i].frame_dpc, CamFrameDpc, &g_CamStream[i]);
    }
    if (!Translated || Translated->Count == 0) return;
    PCM_PARTIAL_RESOURCE_LIST prl = &Translated->List[0].PartialResourceList;
    ULONG irqIdx = 0;
    for (ULONG i = 0; i < prl->Count && irqIdx < 2U; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = &prl->PartialDescriptors[i];
        if (d->Type != CmResourceTypeInterrupt) continue;
        CAM_STREAM_HW *hw = &g_CamStream[irqIdx];
        g_CamIrqVec[irqIdx] = d->u.Interrupt.Vector;
        KINTERRUPT_MODE mode = (d->Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? Latched : LevelSensitive;
        g_CamIrqConnectSt[irqIdx] = IoConnectInterrupt(
            &hw->irq_obj, CamCsidLiteIsr, hw, &hw->lock,
            d->u.Interrupt.Vector, (KIRQL)d->u.Interrupt.Level, (KIRQL)d->u.Interrupt.Level,
            mode, (d->ShareDisposition == CmResourceShareShared) ? TRUE : FALSE,
            d->u.Interrupt.Affinity, FALSE);
        irqIdx++;
    }
}

static VOID CamDisconnectCsidIrqs(VOID)
{
    for (int i = 0; i < 2; i++) {
        if (g_CamStream[i].irq_obj) {
            IoDisconnectInterrupt(g_CamStream[i].irq_obj);
            g_CamStream[i].irq_obj = NULL;
        }
    }
}

static VOID CamDeviceStop(PKSDEVICE Device, PIRP Irp)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Irp);
    for (uint32_t i = 0; i < CAM_COUNT; i++) {
        cam_stream_hw_stop(&g_CamStream[i]);
    }
    CamDisconnectCsidIrqs();
    KeFlushQueuedDpcs();
    for (uint32_t i = 0; i < CAM_COUNT; i++) {
        if (g_CamStream[i].csiphy_va) { MmUnmapIoSpace((PVOID)g_CamStream[i].csiphy_va, 0x2000U); g_CamStream[i].csiphy_va = NULL; }
        g_CamStream[i].cci_va = NULL;
        if (i == 1U) {
            if (g_CamStream[i].csid_va) { MmUnmapIoSpace((PVOID)g_CamStream[i].csid_va, 0x1000U); }
            if (g_CamStream[i].vfe_va)  { MmUnmapIoSpace((PVOID)g_CamStream[i].vfe_va,  0x2000U); }
        }
        g_CamStream[i].csid_va = NULL;
        g_CamStream[i].vfe_va  = NULL;
        for (int b = 0; b < 2; b++) {
            if (g_CamStream[i].dma_va[b] && g_CamStream[i].dma_va[b] != g_SharedDmaVa[b]) {
                MmFreeContiguousMemorySpecifyCache(g_CamStream[i].dma_va[b], g_CamStream[i].dma_alloc_sz, MmCached);
            }
            g_CamStream[i].dma_va[b] = NULL;
            g_CamStream[i].dma_pa[b] = 0;
        }
    }
    if (g_SharedDmaVa[1] && g_SharedDmaVa[1] != g_SharedDmaVa[0]) {
        MmFreeContiguousMemorySpecifyCache(g_SharedDmaVa[1], g_SharedDmaAllocSz, MmCached);
    }
    if (g_SharedDmaVa[0]) {
        MmFreeContiguousMemorySpecifyCache(g_SharedDmaVa[0], g_SharedDmaAllocSz, MmCached);
    }
    g_SharedDmaVa[0] = g_SharedDmaVa[1] = NULL;
    g_SharedDmaPa[0] = g_SharedDmaPa[1] = 0;
    g_SharedDmaAllocSz = 0U;
    if (g_SharedCsidLite0Va) { MmUnmapIoSpace((PVOID)g_SharedCsidLite0Va, 0x1000U); g_SharedCsidLite0Va = NULL; }
    if (g_SharedVfeLite0Va)  { MmUnmapIoSpace((PVOID)g_SharedVfeLite0Va,  0x2000U); g_SharedVfeLite0Va  = NULL; }
    if (g_SharedCci0Va)      { MmUnmapIoSpace((PVOID)g_SharedCci0Va, SM8650_CAM_SZ_CCI); g_SharedCci0Va = NULL; }
    if (g_SharedCci1Va)      { MmUnmapIoSpace((PVOID)g_SharedCci1Va, SM8650_CAM_SZ_CCI); g_SharedCci1Va = NULL; }
    if (g_CamHwReadyInit) {
        KeWaitForSingleObject(&g_CamPowerLock, Executive, KernelMode, FALSE, NULL);
        if (g_CamHwPowered) {
            cam_sm8650_power_down();
            g_CamHwPowered = FALSE;
        }
        KeReleaseMutex(&g_CamPowerLock, FALSE);
    }
}

static VOID CamDeviceSetPower(PKSDEVICE Device, PIRP Irp, DEVICE_POWER_STATE To, DEVICE_POWER_STATE From)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(From);
    if (To > PowerDeviceD0 && g_CamHwReadyInit) {
        for (uint32_t i = 0; i < CAM_COUNT; i++) {
            if (g_CamStream[i].streaming) cam_stream_hw_stop(&g_CamStream[i]);
        }
        KeWaitForSingleObject(&g_CamPowerLock, Executive, KernelMode, FALSE, NULL);
        if (g_CamHwPowered) {
            cam_sm8650_power_down();
            g_CamHwPowered = FALSE;
        }
        KeReleaseMutex(&g_CamPowerLock, FALSE);
    }
}

static NTSTATUS CamDeviceStart(PKSDEVICE Device, PIRP Irp,
                               PCM_RESOURCE_LIST TranslatedResourceList,
                               PCM_RESOURCE_LIST UntranslatedResourceList)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(UntranslatedResourceList);

    if (InterlockedCompareExchange(&g_CamHwReadyInit, 1, 0) == 0) {
        KeInitializeEvent(&g_CamHwReadyEvt, NotificationEvent, FALSE);
        KeInitializeMutex(&g_CamPowerLock, 0U);
        KeInitializeMutex(&g_CciMutex, 0U);
        InterlockedExchange(&g_CciMutexInit, 1);
        RtlZeroMemory(g_CamStream, sizeof(g_CamStream));
    }
    /* The root-enumerated devnode is always present, so this runs on every boot:
       signal readiness without touching the hardware. Rails, MCLK and sensors come
       up lazily in CamPowerAcquire when an app opens the camera. */
    KeSetEvent(&g_CamHwReadyEvt, IO_NO_INCREMENT, FALSE);

    CamConnectCsidIrqs(TranslatedResourceList);
    return STATUS_SUCCESS;
}

static const KSDEVICE_DISPATCH g_CamDeviceDispatch = {
    NULL, CamDeviceStart, NULL, NULL, NULL, CamDeviceStop,
    NULL, NULL, CamDeviceStop, NULL, CamDeviceStop, NULL, CamDeviceSetPower
};

static const KSDEVICE_DESCRIPTOR g_CamDeviceDesc = {
    &g_CamDeviceDispatch,
    SIZEOF_ARRAY(g_CamFilterDescs),
    g_CamFilterDescs,
    KSDEVICE_DESCRIPTOR_VERSION,
    0
};

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    return KsInitializeDriver(DriverObject, RegistryPath, &g_CamDeviceDesc);
}
