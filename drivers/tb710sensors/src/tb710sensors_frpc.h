/* SPDX-License-Identifier: MIT
 * tb710sensors_frpc.h — APPS-SMMU + FastRPC sensors_pd reverse tunnel (apps_std)
 * over \??\TB710ADSP (owned by tb710batt.sys).
 *
 * Brings up ADSP sensors_pd (INIT_ATTACH_SNS -> adsp_default_listener_register ->
 * adsp_listener_init2/next2 loop) and serves C:\TB710_DRIVERS\tb710sensors\fs\ so
 * Qualcomm SEE registers BMI3x0 accel/gyro SUIDs on SM8650 / TB710FU.
 */
#pragma once

#include <ntifs.h>
#include <stdint.h>
#include "../../tb710batt/tb710adsp_abi.h"

/* ---- APPS-SMMU (0x15000000) identity bypass for FastRPC compute-cb@3 ---- */
#define FRPC_PA_APPS_SMMU       0x15000000ULL
#define FRPC_SZ_APPS_SMMU       0x00100000U
#define FRPC_SID_INDEX          3ULL            /* compute-cb@3: reg = <3> */
#define FRPC_SID_POS            32U             /* SM8650 default_soc_data.sid_pos */
#define FRPC_DMA_SID_OFFSET     (FRPC_SID_INDEX << FRPC_SID_POS)
#define FRPC_DMA_BUF_SIZE       (256U * 1024U)  /* 256 KB contiguous < 4 GB */

/* FastRPC wire constants (Linux drivers/misc/fastrpc.c) */
#define FRPC_ALIGN              128U
#define FRPC_MAX_FDLIST         16U
#define FRPC_MAX_CRCLIST        64U
#define FRPC_INIT_HANDLE        1U
#define FRPC_LISTENER_HANDLE    3U
#define FRPC_SENSORS_PD         2U
#define FRPC_CLIENT_ID          1

#define FRPC_SCALARS(method, inb, outb) \
    ((((uint32_t)(method) & 0x1FU) << 24) | (((uint32_t)(inb) & 0xFFU) << 16) | (((uint32_t)(outb) & 0xFFU) << 8))
#define FRPC_SC_METHOD(sc)      (((sc) >> 24) & 0x1FU)
#define FRPC_SC_INBUFS(sc)      (((sc) >> 16) & 0xFFU)
#define FRPC_SC_OUTBUFS(sc)     (((sc) >> 8) & 0xFFU)

#define FRPC_AEE_SUCCESS        0U
#define FRPC_AEE_EFAILED        1U
#define FRPC_AEE_ENOMEMORY      2U
#define FRPC_AEE_EUNSUPPORTED   20U
#define FRPC_AEE_EBADPARM       22U

#define FRPC_MAX_FDS            64
#define FRPC_MAX_IOBUFS         8
#define FRPC_POOL_TAG           'rFsT'

#pragma pack(push, 1)
typedef struct _FRPC_MSG {
    int32_t  client_id;
    int32_t  tid;
    uint64_t ctx;
    uint32_t handle;
    uint32_t sc;
    uint64_t addr;
    uint64_t size;
} FRPC_MSG;

typedef struct _FRPC_RSP {
    uint64_t ctx;
    int32_t  retval;
} FRPC_RSP;

typedef struct _FRPC_REMOTE_BUF {
    uint64_t pv;
    uint64_t len;
} FRPC_REMOTE_BUF;

typedef struct _FRPC_INVOKE_BUF {
    uint32_t num;
    uint32_t pgidx;
} FRPC_INVOKE_BUF;

typedef struct _FRPC_PHY_PAGE {
    uint64_t addr;
    uint64_t size;
} FRPC_PHY_PAGE;
#pragma pack(pop)

_Static_assert(sizeof(FRPC_MSG) == 40, "FRPC_MSG must be 40 bytes");
_Static_assert(sizeof(FRPC_RSP) == 12, "FRPC_RSP must be 12 bytes");

typedef struct _FRPC_IOBUF {
    uint8_t *p;
    uint32_t s;
} FRPC_IOBUF;

typedef struct _FRPC_FD_SLOT {
    HANDLE  h;
    BOOLEAN used;
    BOOLEAN isDir;
    BOOLEAN dirRestart;
} FRPC_FD_SLOT;

typedef struct _FRPC_SMMU_CTX {
    volatile uint8_t *smmu;
    uint32_t pgSize;
    uint32_t cbBase;
    uint32_t cbIdx;
    uint32_t s0;
    uint32_t s1;
    uint32_t origS2cr0;
    uint32_t origS2cr1;
    BOOLEAN  active;
} FRPC_SMMU_CTX;

typedef struct _FRPC_CTX {
    HANDLE          adspHandle;
    FRPC_SMMU_CTX   smmu;
    uint8_t        *dmaBuf;
    uint64_t        dmaPhys;
    uint32_t        nextCtxId;
    volatile LONG  *stopping;
    volatile LONG  *displayOff;
    PKEVENT         wakeEvent;
    FRPC_FD_SLOT    fds[FRPC_MAX_FDS];
    uint32_t        rpcCount;
    uint32_t        openOkCount;
    BOOLEAN         attached;
    BOOLEAN         listenerReady;
} FRPC_CTX;

/* Logger callback provided by tb710sensors.c */
extern VOID TbSnsLogFmt(const char *fmt, ...);

static __inline uint32_t FrpcRd32(volatile uint8_t *b, uint32_t off) {
    return READ_REGISTER_ULONG((volatile ULONG *)(b + off));
}
static __inline void FrpcWr32(volatile uint8_t *b, uint32_t off, uint32_t v) {
    WRITE_REGISTER_ULONG((volatile ULONG *)(b + off), v);
}

static VOID FrpcSleepMs(ULONG ms) {
    LARGE_INTEGER d;
    d.QuadPart = -((LONGLONG)ms * 10000LL);
    KeDelayExecutionThread(KernelMode, FALSE, &d);
}

static VOID FrpcSmmuUnmap(FRPC_SMMU_CTX *ctx) {
    if (!ctx) return;
    if (ctx->active && ctx->smmu) {
        FrpcWr32(ctx->smmu, 0x0800U + 4U * ctx->s0, 0U);
        FrpcWr32(ctx->smmu, 0x0800U + 4U * ctx->s1, 0U);
        FrpcWr32(ctx->smmu, 0x0C00U + 4U * ctx->s0, ctx->origS2cr0);
        FrpcWr32(ctx->smmu, 0x0C00U + 4U * ctx->s1, ctx->origS2cr1);
        uint32_t cbOff = ctx->cbBase + ctx->cbIdx * ctx->pgSize;
        FrpcWr32(ctx->smmu, cbOff + 0x000U, 0U);
        FrpcWr32(ctx->smmu, 0x070U, 0U);
        for (uint32_t t = 0; t < 20; t++) {
            if ((FrpcRd32(ctx->smmu, 0x074U) & 1U) == 0U) break;
            KeStallExecutionProcessor(50);
        }
        ctx->active = FALSE;
        TbSnsLogFmt("[FRPC-SMMU] unmapped SMR[%u]/SMR[%u] CB[%u]\r\n", ctx->s0, ctx->s1, ctx->cbIdx);
    }
    if (ctx->smmu) {
        MmUnmapIoSpace((PVOID)ctx->smmu, FRPC_SZ_APPS_SMMU);
        ctx->smmu = NULL;
    }
}

static BOOLEAN FrpcSmmuMap(FRPC_SMMU_CTX *ctx) {
    static const uint32_t sids[2] = { 0x1003U, 0x1043U };
    static const uint32_t msks[2] = { 0x0080U, 0x0020U };
    PHYSICAL_ADDRESS pa;

    RtlZeroMemory(ctx, sizeof(*ctx));
    pa.QuadPart = (LONGLONG)FRPC_PA_APPS_SMMU;
    ctx->smmu = (volatile uint8_t *)MmMapIoSpaceEx(pa, FRPC_SZ_APPS_SMMU, PAGE_READWRITE | PAGE_NOCACHE);
    if (!ctx->smmu) {
        TbSnsLogFmt("[FRPC-SMMU] MmMapIoSpaceEx failed\r\n");
        return FALSE;
    }

    uint32_t sidr0 = FrpcRd32(ctx->smmu, 0x020U);
    uint32_t sidr1 = FrpcRd32(ctx->smmu, 0x024U);
    if (sidr0 == 0U || sidr0 == 0xFFFFFFFFU) {
        TbSnsLogFmt("[FRPC-SMMU] SIDR0=0x%x not alive\r\n", sidr0);
        FrpcSmmuUnmap(ctx);
        return FALSE;
    }
    uint32_t pgSize  = (sidr1 & (1U << 31)) ? 0x10000U : 0x1000U;
    uint32_t numPage = 1U << (((sidr1 >> 28) & 7U) + 1U);
    uint32_t numCb   = sidr1 & 0xFFU;
    uint32_t numSmr  = sidr0 & 0xFFU;
    if (numSmr > 128U) numSmr = 128U;
    uint32_t cbBase  = numPage * pgSize;
    if (cbBase + pgSize > FRPC_SZ_APPS_SMMU || numCb < 10U) {
        FrpcSmmuUnmap(ctx);
        return FALSE;
    }

    uint32_t cbUsedMask[8] = { 0 };
    uint32_t s0 = 0xFFFFFFFFU, s1 = 0xFFFFFFFFU;
    for (uint32_t i = 0U; i < numSmr; i++) {
        uint32_t smr  = FrpcRd32(ctx->smmu, 0x0800U + 4U * i);
        uint32_t s2cr = FrpcRd32(ctx->smmu, 0x0C00U + 4U * i);
        if (smr & 0x80000000U) {
            uint32_t id   = smr & 0x7FFFU;
            uint32_t mask = (smr >> 16) & 0x7FFFU;
            for (uint32_t s = 0; s < 2U; s++) {
                if (((sids[s] ^ id) & ~(mask | msks[s])) == 0U) {
                    TbSnsLogFmt("[FRPC-SMMU] SID 0x%x already mapped in SMR[%u] (id=0x%x m=0x%x)\r\n",
                                sids[s], i, id, mask);
                    FrpcSmmuUnmap(ctx);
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
        TbSnsLogFmt("[FRPC-SMMU] no free SMR pair\r\n");
        FrpcSmmuUnmap(ctx);
        return FALSE;
    }

    /* Pick a free identity CB from numCb-4 downward so we stay away from audio's CB[67]. */
    uint32_t cbIdx = 0xFFFFFFFFU;
    for (INT32 c = (INT32)numCb - 4; c >= 8; c--) {
        uint32_t uc = (uint32_t)c;
        if (cbBase + (uc + 1U) * pgSize > FRPC_SZ_APPS_SMMU) continue;
        if (cbUsedMask[uc >> 5] & (1U << (uc & 31U))) continue;
        uint32_t sctlr = FrpcRd32(ctx->smmu, cbBase + uc * pgSize + 0x00U);
        uint32_t fsr   = FrpcRd32(ctx->smmu, cbBase + uc * pgSize + 0x58U);
        uint32_t cbar  = FrpcRd32(ctx->smmu, pgSize + 4U * uc);
        uint32_t cba2r = FrpcRd32(ctx->smmu, pgSize + 0x800U + 4U * uc);
        if ((sctlr & 0x61U) == 0U && (fsr & ~0x400U) == 0U &&
            ((cbar == 0U && cba2r == 0U) || (cbar == 0x0001F300U && cba2r == 1U))) {
            cbIdx = uc;
            break;
        }
    }
    if (cbIdx == 0xFFFFFFFFU) {
        TbSnsLogFmt("[FRPC-SMMU] no free identity CB\r\n");
        FrpcSmmuUnmap(ctx);
        return FALSE;
    }

    uint32_t cbOff = cbBase + cbIdx * pgSize;
    ctx->pgSize = pgSize; ctx->cbBase = cbBase; ctx->cbIdx = cbIdx;
    ctx->s0 = s0; ctx->s1 = s1;

    FrpcWr32(ctx->smmu, cbOff + 0x000U, 0U);
    FrpcWr32(ctx->smmu, pgSize + 0x800U + 4U * cbIdx, 0x00000001U);
    FrpcWr32(ctx->smmu, pgSize + 0x000U + 4U * cbIdx, 0x0001F300U);
    FrpcWr32(ctx->smmu, cbOff + 0x010U, 0x00000060U);
    FrpcWr32(ctx->smmu, cbOff + 0x020U, 0U); FrpcWr32(ctx->smmu, cbOff + 0x024U, 0U);
    FrpcWr32(ctx->smmu, cbOff + 0x028U, 0U); FrpcWr32(ctx->smmu, cbOff + 0x02CU, 0U);
    FrpcWr32(ctx->smmu, cbOff + 0x030U, 0x80A000A0U);
    FrpcWr32(ctx->smmu, cbOff + 0x034U, 0U); FrpcWr32(ctx->smmu, cbOff + 0x038U, 0U); FrpcWr32(ctx->smmu, cbOff + 0x03CU, 0U);
    FrpcWr32(ctx->smmu, cbOff + 0x000U, 0x0A5F00E0U);

    ctx->origS2cr0 = FrpcRd32(ctx->smmu, 0x0C00U + 4U * s0);
    ctx->origS2cr1 = FrpcRd32(ctx->smmu, 0x0C00U + 4U * s1);
    for (uint32_t s = 0; s < 2U; s++) {
        uint32_t smrIdx = (s == 0U) ? s0 : s1;
        uint32_t smrVal = 0x80000000U | (msks[s] << 16) | sids[s];
        FrpcWr32(ctx->smmu, 0x0C00U + 4U * smrIdx, cbIdx);
        FrpcWr32(ctx->smmu, 0x0800U + 4U * smrIdx, smrVal);
    }
    FrpcWr32(ctx->smmu, 0x070U, 0U);
    for (uint32_t t = 0; t < 20; t++) {
        if ((FrpcRd32(ctx->smmu, 0x074U) & 1U) == 0U) break;
        KeStallExecutionProcessor(50);
    }
    ctx->active = TRUE;
    TbSnsLogFmt("[FRPC-SMMU] identity CB[%u] ready SMR[%u]=0x1003/0x80 SMR[%u]=0x1043/0x20 sGFSR=0x%x\r\n",
                cbIdx, s0, s1, FrpcRd32(ctx->smmu, 0x048U));
    return TRUE;
}

static NTSTATUS FrpcAdspIoctl(HANDLE h, ULONG code, PVOID inBuf, ULONG inLen, PVOID outBuf, ULONG outLen) {
    IO_STATUS_BLOCK iosb;
    RtlZeroMemory(&iosb, sizeof(iosb));
    return ZwDeviceIoControlFile(h, NULL, NULL, NULL, &iosb, code, inBuf, inLen, outBuf, outLen);
}

/* Synchronous FastRPC invoke using our contiguous identity-mapped DMA buffer. */
static NTSTATUS FrpcInvoke(FRPC_CTX *f, BOOLEAN isKernel, uint32_t handle, uint32_t sc,
                           FRPC_IOBUF *bufs, uint32_t totalBufs, int32_t *outRetval, ULONG timeoutMs) {
    uint32_t inBufs = FRPC_SC_INBUFS(sc);
    uint32_t nscalars = inBufs + FRPC_SC_OUTBUFS(sc);
    if (totalBufs != nscalars || nscalars > FRPC_MAX_IOBUFS) return STATUS_INVALID_PARAMETER;

    uint32_t metaSize = (uint32_t)((sizeof(FRPC_REMOTE_BUF) + sizeof(FRPC_INVOKE_BUF) + sizeof(FRPC_PHY_PAGE)) * nscalars +
                                   sizeof(uint64_t) * FRPC_MAX_FDLIST + sizeof(uint32_t) * FRPC_MAX_CRCLIST);
    uint32_t curOff = (metaSize + FRPC_ALIGN - 1U) & ~(FRPC_ALIGN - 1U);

    uint32_t bufOffs[FRPC_MAX_IOBUFS];
    for (uint32_t i = 0; i < nscalars; i++) {
        bufOffs[i] = 0;
        if (bufs[i].s > 0) {
            curOff = (curOff + FRPC_ALIGN - 1U) & ~(FRPC_ALIGN - 1U);
            if (curOff + bufs[i].s > FRPC_DMA_BUF_SIZE) return STATUS_BUFFER_OVERFLOW;
            bufOffs[i] = curOff;
            curOff += bufs[i].s;
        }
    }
    uint32_t pktSize = (curOff + 4095U) & ~4095U;
    if (pktSize > FRPC_DMA_BUF_SIZE) return STATUS_BUFFER_OVERFLOW;

    RtlZeroMemory(f->dmaBuf, pktSize);
    FRPC_REMOTE_BUF *rpra = (FRPC_REMOTE_BUF *)f->dmaBuf;
    FRPC_INVOKE_BUF *list = (FRPC_INVOKE_BUF *)(rpra + nscalars);
    FRPC_PHY_PAGE   *pages = (FRPC_PHY_PAGE *)(list + nscalars);
    uint64_t dmaBase = f->dmaPhys | FRPC_DMA_SID_OFFSET;

    for (uint32_t i = 0; i < nscalars; i++) {
        uint32_t len = bufs[i].s;
        rpra[i].len = len;
        list[i].num = len ? 1U : 0U;
        list[i].pgidx = i;
        if (len) {
            uint64_t off = bufOffs[i];
            uint64_t pageOff = off & ~4095ULL;
            uint64_t pageEnd = (off + len - 1ULL) & ~4095ULL;
            rpra[i].pv    = (uint64_t)(uintptr_t)(f->dmaBuf + off);
            pages[i].addr = dmaBase + pageOff;
            pages[i].size = (pageEnd - pageOff) + 4096ULL;
            if (i < inBufs && bufs[i].p) {
                RtlCopyMemory(f->dmaBuf + off, bufs[i].p, len);
            }
        }
    }
    KeMemoryBarrier();

    uint32_t cid = f->nextCtxId++;
    if (cid == 0 || cid > 250) { f->nextCtxId = 2; cid = 1; }
    uint64_t ctxVal = ((uint64_t)cid << 4) | (uint64_t)FRPC_SENSORS_PD;

    FRPC_MSG msg;
    RtlZeroMemory(&msg, sizeof(msg));
    msg.client_id = isKernel ? 0 : FRPC_CLIENT_ID;
    msg.tid       = 100;
    msg.ctx       = ctxVal;
    msg.handle    = handle;
    msg.sc        = sc;
    msg.addr      = dmaBase;
    msg.size      = pktSize;

    TB710_FRPC_SEND_REQ sreq;
    RtlZeroMemory(&sreq, sizeof(sreq));
    sreq.Len = sizeof(msg);
    RtlCopyMemory(sreq.Data, &msg, sizeof(msg));
    NTSTATUS st = FrpcAdspIoctl(f->adspHandle, TB710_IOCTL_FRPC_SEND, &sreq, sizeof(sreq), NULL, 0);
    if (!NT_SUCCESS(st)) return st;

    ULONG waited = 0;
    while (waited < timeoutMs) {
        if (f->stopping && InterlockedCompareExchange(f->stopping, 0, 0) != 0) {
            return STATUS_CANCELLED;
        }
        TB710_FRPC_RECV_REQ rreq;
        TB710_FRPC_RECV_RSP rrsp;
        rreq.TimeoutMs = (timeoutMs - waited > 200U) ? 200U : (timeoutMs - waited);
        rreq.Reserved  = 0;
        st = FrpcAdspIoctl(f->adspHandle, TB710_IOCTL_FRPC_RECV, &rreq, sizeof(rreq), &rrsp, sizeof(rrsp));
        if (!NT_SUCCESS(st)) return st;
        if (rrsp.HasMsg && rrsp.Len >= sizeof(FRPC_RSP)) {
            FRPC_RSP rsp;
            RtlCopyMemory(&rsp, rrsp.Data, sizeof(rsp));
            if ((rsp.ctx & 0xFF0ULL) == (ctxVal & 0xFF0ULL)) {
                KeMemoryBarrier();
                for (uint32_t i = inBufs; i < nscalars; i++) {
                    if (bufs[i].s && bufs[i].p) {
                        uint32_t cp = (uint32_t)rpra[i].len;
                        if (cp > bufs[i].s) cp = bufs[i].s;
                        RtlCopyMemory(bufs[i].p, f->dmaBuf + bufOffs[i], cp);
                    }
                }
                if (outRetval) *outRetval = rsp.retval;
                return STATUS_SUCCESS;
            }
        }
        waited += rreq.TimeoutMs;
    }
    return STATUS_IO_TIMEOUT;
}

/* Linux sends FASTRPC_RMID_INIT_RELEASE on every fastrpc close; without it the sensors_pd
 * stays bound to our (dead) client and the next attach after a driver restart fails with
 * 0x80000140 until the ADSP is rebooted. */
static VOID FrpcReleasePd(FRPC_CTX *f) {
    if (!f->adspHandle || !f->dmaBuf || !f->smmu.active) return;
    FRPC_IOBUF b[1];
    int32_t cid = FRPC_CLIENT_ID;
    int32_t rv = -1;
    NTSTATUS st;
    b[0].p = (uint8_t *)&cid;
    b[0].s = sizeof(cid);
    st = FrpcInvoke(f, TRUE, FRPC_INIT_HANDLE, FRPC_SCALARS(1, 1, 0), b, 1, &rv, 4000);
    TbSnsLogFmt("[FRPC] INIT_RELEASE st=0x%08x rv=%d\r\n", st, rv);
    f->attached = FALSE;
    f->listenerReady = FALSE;
}

/* ---- Virtual path translation to \??\C:\TB710_DRIVERS\tb710sensors\fs\... ---- */static BOOLEAN FrpcStrStartsWith(const char *s, const char *pfx) {
    while (*pfx) { if (*s++ != *pfx++) return FALSE; }
    return TRUE;
}

static BOOLEAN FrpcTranslatePath(const char *envVar, const char *virt, WCHAR *outW, ULONG capW) {
    static const WCHAR kRoot[] = L"\\??\\C:\\TB710_DRIVERS\\tb710sensors\\fs\\";
    const char *rel = NULL;
    const char *subPrefix = "";

    if (!virt || !virt[0]) return FALSE;
    /* Reject path traversal */
    for (const char *p = virt; *p; p++) {
        if (p[0] == '.' && p[1] == '.') return FALSE;
    }

    if (FrpcStrStartsWith(virt, "/mnt/vendor/persist/sensors/")) {
        subPrefix = "sensors/"; rel = virt + 28;
    } else if (FrpcStrStartsWith(virt, "/persist/sensors/")) {
        subPrefix = "sensors/"; rel = virt + 17;
    } else if (FrpcStrStartsWith(virt, "/vendor/etc/sensors/sns_reg_config")) {
        subPrefix = "sensors/sns_reg.conf"; rel = "";
    } else if (FrpcStrStartsWith(virt, "/system/vendor/etc/sensors/sns_reg_config")) {
        subPrefix = "sensors/sns_reg.conf"; rel = "";
    } else if (FrpcStrStartsWith(virt, "/vendor/etc/sensors/")) {
        subPrefix = "sensors/"; rel = virt + 20;
    } else if (FrpcStrStartsWith(virt, "/system/vendor/etc/sensors/")) {
        subPrefix = "sensors/"; rel = virt + 27;
    } else if (FrpcStrStartsWith(virt, "/sys/devices/soc0/")) {
        subPrefix = "socinfo/"; rel = virt + 18;
    } else if (virt[0] != '/') {
        if (envVar && strcmp(envVar, "ADSP_AVS_CFG_PATH") == 0) {
            subPrefix = "acdb/"; rel = virt;
        } else {
            subPrefix = "sensors/"; rel = virt;
        }
    } else {
        return FALSE;
    }

    ULONG pos = 0;
    for (ULONG i = 0; kRoot[i] && pos + 1 < capW; i++) outW[pos++] = kRoot[i];
    for (const char *p = subPrefix; *p && pos + 1 < capW; p++) {
        outW[pos++] = (*p == '/') ? L'\\' : (WCHAR)(UCHAR)(*p);
    }
    for (const char *p = rel; *p && pos + 1 < capW; p++) {
        outW[pos++] = (*p == '/') ? L'\\' : (WCHAR)(UCHAR)(*p);
    }
    /* Strip trailing backslash unless root */
    while (pos > 8 && outW[pos - 1] == L'\\') pos--;
    outW[pos] = L'\0';
    return TRUE;
}

static int FrpcAllocFd(FRPC_CTX *f, HANDLE h, BOOLEAN isDir) {
    for (int i = 1; i < FRPC_MAX_FDS; i++) {
        if (!f->fds[i].used) {
            f->fds[i].h = h;
            f->fds[i].used = TRUE;
            f->fds[i].isDir = isDir;
            f->fds[i].dirRestart = TRUE;
            return i;
        }
    }
    return -1;
}

static VOID FrpcCloseAllFds(FRPC_CTX *f) {
    for (int i = 1; i < FRPC_MAX_FDS; i++) {
        if (f->fds[i].used) {
            if (f->fds[i].h) ZwClose(f->fds[i].h);
            f->fds[i].h = NULL;
            f->fds[i].used = FALSE;
        }
    }
}

/* ---- Reverse-tunnel inbufs decoder / outbufs encoder (hexagonrpcd iobuffer.c) ---- */
static BOOLEAN FrpcDecodeInbufs(const uint8_t *src, uint32_t srcLen, uint32_t nIn,
                                FRPC_IOBUF *out, uint32_t maxOut) {
    if (nIn > maxOut) return FALSE;
    uint32_t off = 0;
    for (uint32_t i = 0; i < nIn; i++) {
        if (off + 4U > srcLen) return FALSE;
        uint32_t sz = *(const uint32_t *)(src + off);
        off += 4U;
        if (sz > 0) {
            off = (off + 7U) & ~7U;
            if (off + sz > srcLen) return FALSE;
            out[i].p = (uint8_t *)(src + off);
            out[i].s = sz;
            off += sz;
        } else {
            out[i].p = NULL;
            out[i].s = 0;
        }
    }
    return TRUE;
}

static uint32_t FrpcEncodeOutbufs(const FRPC_IOBUF *out, uint32_t nOut, uint8_t *dst, uint32_t cap) {
    uint32_t off = 0;
    for (uint32_t i = 0; i < nOut; i++) {
        if (off + 4U > cap) return 0;
        *(uint32_t *)(dst + off) = out[i].s;
        off += 4U;
        if (out[i].s > 0) {
            uint32_t aligned = (off + 7U) & ~7U;
            if (aligned + out[i].s > cap) return 0;
            while (off < aligned) dst[off++] = 0;
            RtlCopyMemory(dst + off, out[i].p, out[i].s);
            off += out[i].s;
        }
    }
    return off;
}

/* ---- Handle one reverse-tunnel RPC from ADSP sensors_pd ---- */
static uint32_t FrpcHandleReverseCall(FRPC_CTX *f, uint32_t handle, uint32_t sc,
                                      const FRPC_IOBUF *in, uint32_t nIn,
                                      FRPC_IOBUF *out, uint32_t *outNOut,
                                      uint8_t *scratch, uint32_t scratchCap) {
    uint32_t nOut = FRPC_SC_OUTBUFS(sc);
    uint32_t method = FRPC_SC_METHOD(sc);
    const uint8_t *primIn = (nIn > 0) ? in[0].p : NULL;
    uint32_t primInLen = (nIn > 0) ? in[0].s : 0;

    if (method >= 31U && primIn && primInLen >= 4U) {
        method = *(const uint32_t *)primIn;
        primIn += 4U;
        primInLen -= 4U;
    }

    *outNOut = nOut;
    for (uint32_t i = 0; i < nOut && i < FRPC_MAX_IOBUFS; i++) { out[i].p = NULL; out[i].s = 0; }
    f->rpcCount++;

    /* handle 0 = localctl (remotectl) */
    if (handle == 0U) {
        if (method == 0U && nIn >= 2 && nOut >= 2 && primInLen >= 8U) {
            uint32_t errCap = *(const uint32_t *)(primIn + 4);
            if (errCap > 256U) errCap = 256U;
            const char *name = (const char *)in[1].p;
            uint32_t *pOut = (uint32_t *)scratch;
            uint8_t *errBuf = scratch + 16U;
            RtlZeroMemory(scratch, 16U + errCap);
            out[0].p = (uint8_t *)pOut; out[0].s = 8U;
            out[1].p = errBuf; out[1].s = errCap;
            if (name && strcmp(name, "apps_std") == 0) {
                pOut[0] = 1U; pOut[1] = 0U;
                return 0U;
            }
            TbSnsLogFmt("[FRPC] localctl open unknown '%s'\r\n", name ? name : "?");
            pOut[0] = 0U; pOut[1] = (uint32_t)-5;
            return (uint32_t)-5;
        }
        if (method == 1U && nIn >= 1 && nOut >= 2 && primInLen >= 4U) {
            uint32_t errCap = *(const uint32_t *)primIn;
            if (errCap > 256U) errCap = 256U;
            RtlZeroMemory(scratch, 16U + errCap);
            out[0].p = scratch; out[0].s = 4U;
            out[1].p = scratch + 16U; out[1].s = errCap;
            return 0U;
        }
        return FRPC_AEE_EUNSUPPORTED;
    }

    /* handle 1 = apps_std */
    if (handle != 1U) return FRPC_AEE_EUNSUPPORTED;

    switch (method) {
    case 2U: /* fflush */
        if (nOut >= 1) { RtlZeroMemory(scratch, 4U); out[0].p = scratch; out[0].s = 4U; }
        return 0U;

    case 3U: /* fclose */
        if (primIn && primInLen >= 4U) {
            uint32_t fd = *(const uint32_t *)primIn;
            if (fd > 0 && fd < FRPC_MAX_FDS && f->fds[fd].used) {
                if (f->fds[fd].h) ZwClose(f->fds[fd].h);
                f->fds[fd].h = NULL;
                f->fds[fd].used = FALSE;
                return 0U;
            }
        }
        return FRPC_AEE_EFAILED;

    case 4U: { /* fread */
        if (!primIn || primInLen < 8U || nOut < 2) return FRPC_AEE_EBADPARM;
        uint32_t fd = *(const uint32_t *)(primIn + 0);
        uint32_t want = *(const uint32_t *)(primIn + 4);
        if (want > scratchCap - 64U) want = scratchCap - 64U;
        uint32_t *pOut = (uint32_t *)scratch;
        uint8_t *data = scratch + 16U;
        pOut[0] = 0; pOut[1] = 1;
        out[0].p = (uint8_t *)pOut; out[0].s = 8U;
        out[1].p = data; out[1].s = want;
        if (fd == 0 || fd >= FRPC_MAX_FDS || !f->fds[fd].used || f->fds[fd].isDir) return FRPC_AEE_EFAILED;
        IO_STATUS_BLOCK iosb;
        RtlZeroMemory(&iosb, sizeof(iosb));
        NTSTATUS st = ZwReadFile(f->fds[fd].h, NULL, NULL, NULL, &iosb, data, want, NULL, NULL);
        if (st == STATUS_END_OF_FILE) {
            pOut[0] = 0; pOut[1] = 1;
            return 0U;
        }
        if (!NT_SUCCESS(st)) return FRPC_AEE_EFAILED;
        pOut[0] = (uint32_t)iosb.Information;
        pOut[1] = (pOut[0] < want) ? 1U : 0U;
        return 0U;
    }

    case 5U: { /* fwrite */
        if (!primIn || primInLen < 8U || nIn < 2 || nOut < 1) return FRPC_AEE_EBADPARM;
        uint32_t fd = *(const uint32_t *)(primIn + 0);
        uint32_t len = *(const uint32_t *)(primIn + 4);
        if (len > in[1].s) len = in[1].s;
        uint32_t *pOut = (uint32_t *)scratch;
        *pOut = 0;
        out[0].p = (uint8_t *)pOut; out[0].s = 4U;
        if (fd == 0 || fd >= FRPC_MAX_FDS || !f->fds[fd].used || f->fds[fd].isDir) return FRPC_AEE_EFAILED;
        IO_STATUS_BLOCK iosb;
        RtlZeroMemory(&iosb, sizeof(iosb));
        NTSTATUS st = ZwWriteFile(f->fds[fd].h, NULL, NULL, NULL, &iosb, in[1].p, len, NULL, NULL);
        if (!NT_SUCCESS(st)) return FRPC_AEE_EFAILED;
        *pOut = (uint32_t)iosb.Information;
        return 0U;
    }

    case 9U: { /* fseek */
        if (!primIn || primInLen < 12U) return FRPC_AEE_EBADPARM;
        uint32_t fd = *(const uint32_t *)(primIn + 0);
        int32_t  off = *(const int32_t *)(primIn + 4);
        uint32_t whence = *(const uint32_t *)(primIn + 8);
        if (fd == 0 || fd >= FRPC_MAX_FDS || !f->fds[fd].used) return FRPC_AEE_EFAILED;
        IO_STATUS_BLOCK iosb;
        FILE_POSITION_INFORMATION pos;
        FILE_STANDARD_INFORMATION std;
        RtlZeroMemory(&pos, sizeof(pos));
        if (whence == 0U) {
            pos.CurrentByteOffset.QuadPart = off;
        } else if (whence == 1U) {
            if (!NT_SUCCESS(ZwQueryInformationFile(f->fds[fd].h, &iosb, &pos, sizeof(pos), FilePositionInformation)))
                return FRPC_AEE_EFAILED;
            pos.CurrentByteOffset.QuadPart += off;
        } else if (whence == 2U) {
            if (!NT_SUCCESS(ZwQueryInformationFile(f->fds[fd].h, &iosb, &std, sizeof(std), FileStandardInformation)))
                return FRPC_AEE_EFAILED;
            pos.CurrentByteOffset.QuadPart = std.EndOfFile.QuadPart + off;
        } else {
            return FRPC_AEE_EBADPARM;
        }
        if (pos.CurrentByteOffset.QuadPart < 0) pos.CurrentByteOffset.QuadPart = 0;
        if (!NT_SUCCESS(ZwSetInformationFile(f->fds[fd].h, &iosb, &pos, sizeof(pos), FilePositionInformation)))
            return FRPC_AEE_EFAILED;
        return 0U;
    }

    case 19U: /* fopen_with_env */
    case 36U: { /* fopen_with_env2 */
        if (nIn < 5 || nOut < 1 || !in[1].p || !in[3].p || !in[4].p) return FRPC_AEE_EBADPARM;
        const char *env = (const char *)in[1].p;
        const char *path = (const char *)in[3].p;
        const char *mode = (const char *)in[4].p;
        uint32_t *pOut = (uint32_t *)scratch;
        *pOut = 0;
        out[0].p = (uint8_t *)pOut; out[0].s = 4U;

        WCHAR wpath[320];
        if (!FrpcTranslatePath(env, path, wpath, 320)) return FRPC_AEE_EFAILED;

        UNICODE_STRING u;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;
        HANDLE h = NULL;
        RtlInitUnicodeString(&u, wpath);
        InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        ACCESS_MASK acc = FILE_GENERIC_READ;
        ULONG disp = FILE_OPEN;
        if (mode[0] == 'w') {
            acc = FILE_GENERIC_WRITE | FILE_GENERIC_READ;
            disp = FILE_OVERWRITE_IF;
        } else if (mode[0] == 'a') {
            acc = FILE_APPEND_DATA | FILE_GENERIC_WRITE | SYNCHRONIZE;
            disp = FILE_OPEN_IF;
        }
        NTSTATUS st = ZwCreateFile(&h, acc, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, disp,
                                   FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
        if (!NT_SUCCESS(st)) return FRPC_AEE_EFAILED;
        int fd = FrpcAllocFd(f, h, FALSE);
        if (fd < 0) { ZwClose(h); return FRPC_AEE_ENOMEMORY; }
        *pOut = (uint32_t)fd;
        f->openOkCount++;
        if (f->openOkCount <= 12U) {
            TbSnsLogFmt("[FRPC] open(%s, %s) -> fd=%d\r\n", path, mode, fd);
        }
        return 0U;
    }

    case 26U: { /* opendir */
        if (nIn < 2 || nOut < 1 || !in[1].p) return FRPC_AEE_EBADPARM;
        const char *path = (const char *)in[1].p;
        uint64_t *pOut = (uint64_t *)scratch;
        *pOut = 0;
        out[0].p = (uint8_t *)pOut; out[0].s = 8U;
        WCHAR wpath[320];
        if (!FrpcTranslatePath(NULL, path, wpath, 320)) return FRPC_AEE_EFAILED;
        UNICODE_STRING u;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;
        HANDLE h = NULL;
        RtlInitUnicodeString(&u, wpath);
        InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        NTSTATUS st = ZwCreateFile(&h, FILE_LIST_DIRECTORY | SYNCHRONIZE, &oa, &iosb, NULL,
                                   FILE_ATTRIBUTE_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   FILE_OPEN, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        if (!NT_SUCCESS(st)) return FRPC_AEE_EFAILED;
        int fd = FrpcAllocFd(f, h, TRUE);
        if (fd < 0) { ZwClose(h); return FRPC_AEE_ENOMEMORY; }
        *pOut = (uint64_t)fd;
        TbSnsLogFmt("[FRPC] opendir(%s) -> fd=%d\r\n", path, fd);
        return 0U;
    }

    case 27U: { /* closedir */
        if (!primIn || primInLen < 8U) return FRPC_AEE_EBADPARM;
        uint64_t fd = *(const uint64_t *)primIn;
        if (fd > 0 && fd < FRPC_MAX_FDS && f->fds[fd].used) {
            if (f->fds[fd].h) ZwClose(f->fds[fd].h);
            f->fds[fd].h = NULL;
            f->fds[fd].used = FALSE;
            return 0U;
        }
        return FRPC_AEE_EFAILED;
    }

    case 28U: { /* readdir */
        if (!primIn || primInLen < 8U || nOut < 1) return FRPC_AEE_EBADPARM;
        uint64_t fd = *(const uint64_t *)primIn;
        /* out[0]: { uint32_t inode; char name[256]; uint32_t is_eof; } = 264 bytes */
        uint8_t *pOut = scratch;
        RtlZeroMemory(pOut, 264U);
        out[0].p = pOut; out[0].s = 264U;
        if (fd == 0 || fd >= FRPC_MAX_FDS || !f->fds[fd].used || !f->fds[fd].isDir) return FRPC_AEE_EFAILED;

        uint8_t dirBuf[1024];
        IO_STATUS_BLOCK iosb;
        RtlZeroMemory(&iosb, sizeof(iosb));
        BOOLEAN restart = f->fds[fd].dirRestart;
        f->fds[fd].dirRestart = FALSE;
        NTSTATUS st = ZwQueryDirectoryFile(f->fds[fd].h, NULL, NULL, NULL, &iosb,
                                           dirBuf, sizeof(dirBuf), FileDirectoryInformation,
                                           TRUE, NULL, restart);
        if (st == STATUS_NO_MORE_FILES || st == STATUS_NO_SUCH_FILE) {
            *(uint32_t *)(pOut + 260U) = 1U; /* is_eof */
            return 0U;
        }
        if (!NT_SUCCESS(st)) return FRPC_AEE_EFAILED;
        PFILE_DIRECTORY_INFORMATION info = (PFILE_DIRECTORY_INFORMATION)dirBuf;
        ULONG nchars = info->FileNameLength / sizeof(WCHAR);
        if (nchars > 254U) nchars = 254U;
        for (ULONG i = 0; i < nchars; i++) {
            WCHAR wc = info->FileName[i];
            pOut[4U + i] = (wc < 128) ? (uint8_t)wc : (uint8_t)'_';
        }
        pOut[4U + nchars] = 0;
        *(uint32_t *)(pOut + 260U) = (nchars == 0U) ? 1U : 0U;
        return 0U;
    }

    case 31U: { /* stat */
        if (nIn < 2 || nOut < 1 || !in[1].p) return FRPC_AEE_EBADPARM;
        const char *path = (const char *)in[1].p;
        /* 13 fields per apps_std_stat_def = 96 bytes */
        uint8_t *pOut = scratch;
        RtlZeroMemory(pOut, 96U);
        out[0].p = pOut; out[0].s = 96U;
        WCHAR wpath[320];
        if (!FrpcTranslatePath(NULL, path, wpath, 320)) return FRPC_AEE_EFAILED;
        UNICODE_STRING u;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;
        HANDLE h = NULL;
        RtlInitUnicodeString(&u, wpath);
        InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        NTSTATUS st = ZwCreateFile(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &iosb, NULL,
                                   FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        if (!NT_SUCCESS(st)) return FRPC_AEE_EFAILED;
        FILE_STANDARD_INFORMATION std;
        FILE_BASIC_INFORMATION bas;
        RtlZeroMemory(&std, sizeof(std));
        RtlZeroMemory(&bas, sizeof(bas));
        ZwQueryInformationFile(h, &iosb, &std, sizeof(std), FileStandardInformation);
        ZwQueryInformationFile(h, &iosb, &bas, sizeof(bas), FileBasicInformation);
        ZwClose(h);
        /* mode @ 24, nlink @ 28, size @ 40 */
        *(uint32_t *)(pOut + 24U) = (bas.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 0040755U : 0100644U;
        *(uint32_t *)(pOut + 28U) = 1U;
        *(uint64_t *)(pOut + 40U) = (uint64_t)std.EndOfFile.QuadPart;
        return 0U;
    }

    case 33U: { /* rename */
        if (nIn < 3 || !in[1].p || !in[2].p) return FRPC_AEE_EBADPARM;
        WCHAR wOld[320], wNew[320];
        if (!FrpcTranslatePath(NULL, (const char *)in[1].p, wOld, 320)) return FRPC_AEE_EFAILED;
        if (!FrpcTranslatePath(NULL, (const char *)in[2].p, wNew, 320)) return FRPC_AEE_EFAILED;
        UNICODE_STRING uOld;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;
        HANDLE h = NULL;
        RtlInitUnicodeString(&uOld, wOld);
        InitializeObjectAttributes(&oa, &uOld, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        NTSTATUS st = ZwCreateFile(&h, DELETE | SYNCHRONIZE, &oa, &iosb, NULL,
                                   FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        if (!NT_SUCCESS(st)) return FRPC_AEE_EFAILED;
        ULONG newBytes = (ULONG)(wcslen(wNew) * sizeof(WCHAR));
        ULONG riSz = sizeof(FILE_RENAME_INFORMATION) + newBytes;
        PFILE_RENAME_INFORMATION ri = (PFILE_RENAME_INFORMATION)ExAllocatePool2(POOL_FLAG_NON_PAGED, riSz, FRPC_POOL_TAG);
        if (!ri) { ZwClose(h); return FRPC_AEE_ENOMEMORY; }
        RtlZeroMemory(ri, riSz);
        ri->ReplaceIfExists = TRUE;
        ri->FileNameLength = newBytes;
        RtlCopyMemory(ri->FileName, wNew, newBytes);
        st = ZwSetInformationFile(h, &iosb, ri, riSz, FileRenameInformation);
        ExFreePoolWithTag(ri, FRPC_POOL_TAG);
        ZwClose(h);
        return NT_SUCCESS(st) ? 0U : FRPC_AEE_EFAILED;
    }

    default:
        TbSnsLogFmt("[FRPC] unsupported apps_std method=%u sc=0x%08x\r\n", method, sc);
        return FRPC_AEE_EUNSUPPORTED;
    }
}

/* Main worker entry: brings up SMMU + FastRPC sensors_pd reverse tunnel and serves files. */
static VOID FrpcRunLoop(FRPC_CTX *f) {
    /* 1. Wait for \??\TB710ADSP and GLINK fastrpcglink-apps-dsp READY */
    UNICODE_STRING uAdsp;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    RtlInitUnicodeString(&uAdsp, L"\\??\\TB710ADSP");
    InitializeObjectAttributes(&oa, &uAdsp, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    for (int tries = 0; tries < 60; tries++) {
        if (f->stopping && InterlockedCompareExchange(f->stopping, 0, 0) != 0) return;
        if (!f->adspHandle) {
            NTSTATUS st = ZwCreateFile(&f->adspHandle, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE,
                                       &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                                       FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
            if (!NT_SUCCESS(st)) {
                f->adspHandle = NULL;
                FrpcSleepMs(500);
                continue;
            }
        }
        TB710_FRPC_STATE_RSP fst;
        RtlZeroMemory(&fst, sizeof(fst));
        NTSTATUS st = FrpcAdspIoctl(f->adspHandle, TB710_IOCTL_FRPC_STATE, NULL, 0, &fst, sizeof(fst));
        if (NT_SUCCESS(st) && fst.Ready) {
            TbSnsLogFmt("[FRPC] channel READY (tx=%u rx=%u)\r\n", fst.TxPackets, fst.RxPackets);
            break;
        }
        FrpcSleepMs(500);
    }
    if (!f->adspHandle) {
        TbSnsLogFmt("[FRPC] could not open \\??\\TB710ADSP\r\n");
        return;
    }

    /* 2. Allocate contiguous <4GB non-cached DMA buffer + map APPS-SMMU compute-cb@3 */
    PHYSICAL_ADDRESS lo, hi, bnd;
    lo.QuadPart = 0; hi.QuadPart = 0xFFFFFFFFLL; bnd.QuadPart = 0;
    f->dmaBuf = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(FRPC_DMA_BUF_SIZE, lo, hi, bnd, MmNonCached);
    if (!f->dmaBuf) {
        TbSnsLogFmt("[FRPC] contiguous DMA alloc failed\r\n");
        goto cleanup;
    }
    f->dmaPhys = (uint64_t)MmGetPhysicalAddress(f->dmaBuf).QuadPart;
    TbSnsLogFmt("[FRPC] DMA buf pa=0x%llx size=%u\r\n", f->dmaPhys, FRPC_DMA_BUF_SIZE);

    /* Any stage failure below returns here after 3 s instead of dying for good: a device
     * restart re-attaches against an ADSP that still holds the previous sensors_pd client,
     * so the first attempt after a driver update fails and only a retry (or reboot) fixes it. */
retry:
    if (f->stopping && InterlockedCompareExchange(f->stopping, 0, 0) != 0) goto cleanup;

    if (!f->smmu.active && !FrpcSmmuMap(&f->smmu)) {
        FrpcSleepMs(3000);
        goto retry;
    }

#define FRPC_STAGE_RETRY() do { \
        FrpcCloseAllFds(f); \
        FrpcReleasePd(f); \
        FrpcSmmuUnmap(&f->smmu); \
        TbSnsLogFmt("[FRPC] sensors_pd stage failed; retry in 3 s\r\n"); \
        FrpcSleepMs(3000); \
        goto retry; \
    } while (0)

    /* 3. INIT_ATTACH_SNS */
    {
        int32_t cid = FRPC_CLIENT_ID;
        FRPC_IOBUF b[1] = { { (uint8_t *)&cid, sizeof(cid) } };
        int32_t rv = -1;
        NTSTATUS st = FrpcInvoke(f, TRUE, FRPC_INIT_HANDLE, FRPC_SCALARS(0, 1, 0), b, 1, &rv, 4000);
        TbSnsLogFmt("[FRPC] INIT_ATTACH_SNS st=0x%08x rv=%d\r\n", st, rv);
        if (!NT_SUCCESS(st) || rv != 0) FRPC_STAGE_RETRY();
        f->attached = TRUE;
    }

    /* 4. remotectl_open("adsp_default_listener") -> register() -> close() */
    {
        static const char kName[] = "adsp_default_listener";
        uint32_t primIn[2] = { (uint32_t)sizeof(kName), 128U };
        uint32_t primOut[2] = { 0, 0 };
        char errStr[128];
        RtlZeroMemory(errStr, sizeof(errStr));
        FRPC_IOBUF b[4] = {
            { (uint8_t *)primIn,  sizeof(primIn) },
            { (uint8_t *)kName,   sizeof(kName) },
            { (uint8_t *)primOut, sizeof(primOut) },
            { (uint8_t *)errStr,  sizeof(errStr) },
        };
        int32_t rv = -1;
        NTSTATUS st = FrpcInvoke(f, FALSE, 0U, FRPC_SCALARS(0, 2, 2), b, 4, &rv, 4000);
        TbSnsLogFmt("[FRPC] open(adsp_default_listener) st=0x%08x rv=%d hdl=%u dlerr=%u\r\n",
                    st, rv, primOut[0], primOut[1]);
        if (!NT_SUCCESS(st) || rv != 0 || primOut[1] != 0) FRPC_STAGE_RETRY();
        uint32_t defHdl = primOut[0];

        rv = -1;
        st = FrpcInvoke(f, FALSE, defHdl, FRPC_SCALARS(0, 0, 0), NULL, 0, &rv, 4000);
        TbSnsLogFmt("[FRPC] adsp_default_listener_register st=0x%08x rv=%d\r\n", st, rv);
        if (!NT_SUCCESS(st) || rv != 0) FRPC_STAGE_RETRY();

        uint32_t cIn[2] = { defHdl, 0U };
        uint32_t cOut[1] = { 0U };
        FRPC_IOBUF cb[3] = {
            { (uint8_t *)cIn, sizeof(cIn) },
            { (uint8_t *)cOut, sizeof(cOut) },
            { NULL, 0U },
        };
        (void)FrpcInvoke(f, FALSE, 0U, FRPC_SCALARS(1, 1, 2), cb, 3, &rv, 2000);
    }

    /* 5. adsp_listener_init2() */
    {
        int32_t rv = -1;
        NTSTATUS st = FrpcInvoke(f, FALSE, FRPC_LISTENER_HANDLE, FRPC_SCALARS(3, 0, 0), NULL, 0, &rv, 4000);
        TbSnsLogFmt("[FRPC] adsp_listener_init2 st=0x%08x rv=%d\r\n", st, rv);
        if (!NT_SUCCESS(st) || rv != 0) FRPC_STAGE_RETRY();
        f->listenerReady = TRUE;
    }

    /* 6. Reverse-tunnel loop: adsp_listener_next2 */
    {
        const uint32_t kInCap = 65536U;
        const uint32_t kOutCap = 65536U;
        const uint32_t kScratchCap = 65536U;
        uint8_t *inEnc = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, kInCap, FRPC_POOL_TAG);
        uint8_t *outEnc = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, kOutCap, FRPC_POOL_TAG);
        uint8_t *scratch = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, kScratchCap, FRPC_POOL_TAG);
        if (!inEnc || !outEnc || !scratch) {
            if (inEnc) ExFreePoolWithTag(inEnc, FRPC_POOL_TAG);
            if (outEnc) ExFreePoolWithTag(outEnc, FRPC_POOL_TAG);
            if (scratch) ExFreePoolWithTag(scratch, FRPC_POOL_TAG);
            goto cleanup;
        }

        uint32_t prevCtx = 0U;
        uint32_t prevRes = 0xFFFFFFFFU;
        uint32_t outEncLen = 0U;
        BOOLEAN  requeried = FALSE;

        while (!f->stopping || InterlockedCompareExchange(f->stopping, 0, 0) == 0) {
            uint32_t pIn[4] = { prevCtx, prevRes, outEncLen, kInCap };
            uint32_t pOut[4] = { 0, 0, 0, 0 }; /* rctx, handle, sc, inbufs_len */
            FRPC_IOBUF b[4] = {
                { (uint8_t *)pIn,  sizeof(pIn) },
                { outEnc,          outEncLen },
                { (uint8_t *)pOut, sizeof(pOut) },
                { inEnc,           kInCap },
            };
            int32_t rv = -1;
            /* Wait up to 2s per call so Stopping is checked promptly; once idle after burst, requery SUIDs. */
            NTSTATUS st = FrpcInvoke(f, FALSE, FRPC_LISTENER_HANDLE, FRPC_SCALARS(4, 2, 2), b, 4, &rv, 2000);
            if (st == STATUS_IO_TIMEOUT) {
                /* Requery on the first idle of every attach, even with rpcCount==0: when the PD was
                 * already initialised by a previous driver instance it asks for no files at all,
                 * and without the requery the SNS streams stay dead (WinRT returns null readings). */
                if (!requeried) {
                    requeried = TRUE;
                    TbSnsLogFmt("[FRPC] idle after %u RPCs (%u opens); triggering IMU SUID requery\r\n",
                                f->rpcCount, f->openOkCount);
                    (void)FrpcAdspIoctl(f->adspHandle, TB710_IOCTL_IMU_REQUERY, NULL, 0, NULL, 0);
                }
                /* Note: next2 is still pending on DSP; wait for its reply instead of re-sending */
                while (!f->stopping || InterlockedCompareExchange(f->stopping, 0, 0) == 0) {
                    if (f->displayOff && f->wakeEvent && InterlockedCompareExchange(f->displayOff, 0, 0) != 0) {
                        KeClearEvent(f->wakeEvent);
                        if (f->stopping && InterlockedCompareExchange(f->stopping, 0, 0) != 0) break;
                        if (InterlockedCompareExchange(f->displayOff, 0, 0) != 0) {
                            KeWaitForSingleObject(f->wakeEvent, Executive, KernelMode, FALSE, NULL);
                        }
                        continue;
                    }
                    TB710_FRPC_RECV_REQ rreq = { 2000U, 0U };
                    TB710_FRPC_RECV_RSP rrsp;
                    st = FrpcAdspIoctl(f->adspHandle, TB710_IOCTL_FRPC_RECV, &rreq, sizeof(rreq), &rrsp, sizeof(rrsp));
                    if (!NT_SUCCESS(st)) break;
                    if (rrsp.HasMsg && rrsp.Len >= sizeof(FRPC_RSP)) {
                        FRPC_RSP rsp;
                        RtlCopyMemory(&rsp, rrsp.Data, sizeof(rsp));
                        rv = rsp.retval;
                        KeMemoryBarrier();
                        /* Copy back pOut & inEnc from DMA buffer */
                        FRPC_REMOTE_BUF *rpra = (FRPC_REMOTE_BUF *)f->dmaBuf;
                        if (rpra[2].pv && rpra[2].len >= sizeof(pOut)) {
                            RtlCopyMemory(pOut, (const void *)(uintptr_t)rpra[2].pv, sizeof(pOut));
                        }
                        if (rpra[3].pv && rpra[3].len > 0) {
                            uint32_t cp = (uint32_t)rpra[3].len;
                            if (cp > kInCap) cp = kInCap;
                            RtlCopyMemory(inEnc, (const void *)(uintptr_t)rpra[3].pv, cp);
                        }
                        st = STATUS_SUCCESS;
                        break;
                    }
                }
            }
            if (!NT_SUCCESS(st) || rv != 0) {
                TbSnsLogFmt("[FRPC] next2 ended st=0x%08x rv=%d (rpcs=%u)\r\n", st, rv, f->rpcCount);
                break;
            }

            uint32_t rctx = pOut[0];
            uint32_t rhandle = pOut[1];
            uint32_t rsc = pOut[2];
            uint32_t rlen = pOut[3];
            if (rlen > kInCap) rlen = kInCap;

            FRPC_IOBUF decIn[FRPC_MAX_IOBUFS];
            FRPC_IOBUF retOut[FRPC_MAX_IOBUFS];
            uint32_t nIn = FRPC_SC_INBUFS(rsc);
            uint32_t nOut = 0;
            RtlZeroMemory(decIn, sizeof(decIn));
            RtlZeroMemory(retOut, sizeof(retOut));

            if (!FrpcDecodeInbufs(inEnc, rlen, nIn, decIn, FRPC_MAX_IOBUFS)) {
                prevRes = FRPC_AEE_EBADPARM;
                outEncLen = 0;
            } else {
                prevRes = FrpcHandleReverseCall(f, rhandle, rsc, decIn, nIn, retOut, &nOut, scratch, kScratchCap);
                outEncLen = (nOut > 0) ? FrpcEncodeOutbufs(retOut, nOut, outEnc, kOutCap) : 0U;
            }
            prevCtx = rctx;
        }

        ExFreePoolWithTag(inEnc, FRPC_POOL_TAG);
        ExFreePoolWithTag(outEnc, FRPC_POOL_TAG);
        ExFreePoolWithTag(scratch, FRPC_POOL_TAG);
    }

    /* Listener loop ended (ADSP reset or listener error): re-attach instead of dying. */
    TbSnsLogFmt("[FRPC] listener loop ended; re-attach in 3 s\r\n");
    FRPC_STAGE_RETRY();

#undef FRPC_STAGE_RETRY

cleanup:
    FrpcCloseAllFds(f);
    FrpcReleasePd(f);
    FrpcSmmuUnmap(&f->smmu);
    if (f->dmaBuf) {
        MmFreeContiguousMemorySpecifyCache(f->dmaBuf, FRPC_DMA_BUF_SIZE, MmNonCached);
        f->dmaBuf = NULL;
    }
    if (f->adspHandle) {
        ZwClose(f->adspHandle);
        f->adspHandle = NULL;
    }
}
