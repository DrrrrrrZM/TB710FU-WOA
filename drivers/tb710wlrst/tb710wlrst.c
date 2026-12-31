/*
 * tb710wlrst.c - TB710FU WLAN_EN (TLMM GPIO16) reset helper
 *
 * Target: Lenovo TB710FU (SM8650 + WCN7850), Windows 11 ARM64.
 *
 * The qcwlanhmt8380 Wi-Fi driver cannot recover from a firmware stall on this
 * board because the DSDT has no PLDR / _PR0 / _PR3 for the WCN7850.  The
 * firmware stall leaves the PCIe function dead (phantom device) until the
 * whole tablet is rebooted.
 *
 * The Linux board DTS defines WL_EN on TLMM GPIO16 (active high):
 *   wcn7850-pmu { wlan-enable-gpios = <&tlmm 16 GPIO_ACTIVE_HIGH>; ... }
 *   wlan_en: wlan-en-state { pins = "gpio16"; function = "gpio";
 *                            drive-strength = <8>; bias-pull-down; }
 * BT_EN is GPIO17 and is owned by tb710bt.sys; this driver only touches
 * GPIO16.
 *
 * This is a plain software-only control driver (no PnP / INF).  Load as a
 * kernel service and talk to \\.\Tb710WlanReset:
 *
 *   IOCTL_TB710_WLRST_PULSE  (in ULONG low_ms, out TB710_WLRST_RESULT)
 *       configure GPIO16 as output, drive it low for low_ms (1..500,
 *       0 means default 100), then drive it high and leave it high.
 *   IOCTL_TB710_WLRST_STATUS (out TB710_WLRST_RESULT)
 *       read-only snapshot of GPIO16 CTL/OUT.
 *
 * Register layout (verified in tb710bt.sys on this board):
 *   TLMM 0x0F100000, GPIO16 CTL at +0x10000, OUT at +0x10004.
 *   OUT bit0 = output enable, bit1 = output value (read back 0x3 = high).
 */
#include "wdm_arm64.h"

/* ---- extra WDM definitions (same style as tb710bt.c / tb710wcn.c) ---- */
#ifndef FILE_DEVICE_UNKNOWN
#define FILE_DEVICE_UNKNOWN             0x00000022u
#endif
#ifndef FILE_DEVICE_SECURE_OPEN
#define FILE_DEVICE_SECURE_OPEN         0x00000100u
#endif
#ifndef DO_BUFFERED_IO
#define DO_BUFFERED_IO                  0x00000004u
#endif
#ifndef DO_DEVICE_INITIALIZING
#define DO_DEVICE_INITIALIZING          0x00000080u
#endif
#ifndef METHOD_BUFFERED
#define METHOD_BUFFERED                 0u
#endif
#ifndef FILE_ANY_ACCESS
#define FILE_ANY_ACCESS                 0u
#endif
#ifndef CTL_CODE
#define CTL_CODE(DeviceType, Function, Method, Access) \
    ((((ULONG)(DeviceType)) << 16) | (((ULONG)(Access)) << 14) | \
     (((ULONG)(Function)) << 2) | ((ULONG)(Method)))
#endif

#define TB710_WLRST_DEVICE_NAME         L"\\Device\\Tb710WlanReset"
#define TB710_WLRST_DOS_NAME            L"\\DosDevices\\Tb710WlanReset"

#define IOCTL_TB710_WLRST_PULSE         CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_TB710_WLRST_STATUS        CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)

NTKERNELAPI NTSTATUS IoCreateDevice(PDRIVER_OBJECT DriverObject, ULONG DeviceExtensionSize,
                                    PUNICODE_STRING DeviceName, ULONG DeviceType,
                                    ULONG DeviceCharacteristics, BOOLEAN Exclusive,
                                    PDEVICE_OBJECT *DeviceObject);
NTKERNELAPI NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING SymbolicLinkName, PUNICODE_STRING DeviceName);
NTKERNELAPI NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING SymbolicLinkName);
NTKERNELAPI VOID     IoDeleteDevice(PDEVICE_OBJECT DeviceObject);

/* ---- TLMM GPIO16 (WL_EN) register definitions ---- */
#define TLMM_PA                         0x0F100000ULL
#define TLMM_SIZE                       0x100000u
#define TLMM_GPIO_STRIDE                0x1000u
#define GPIO_WLAN_EN                    16u
#define TLMM_GPIO_CTL                   0x00u
#define TLMM_GPIO_OUT                   0x04u

#define TLMM_MUX_SHFT                   2
#define TLMM_MUX_MSK                    0xFu
#define TLMM_DRV_SHFT                   6
#define TLMM_DRV_MSK                    0x7u
#define TLMM_PULL_MSK                   0x3u
#define TLMM_PULL_DOWN                  1u
#define TLMM_OE                         0x00000200u
#define DRV_8MA_REGVAL                  3u      /* 8 mA -> reg 3 (mA/2 - 1) */
#define OUT_OE_BIT                      0x00000001u
#define OUT_VAL_BIT                     0x00000002u
#define WLRST_MAX_LOW_MS                500u
#define WLRST_DEFAULT_LOW_MS            100u

#define TB710_WLRST_RESULT_MAGIC        0x57524C46u  /* 'WRLF' */

typedef struct _TB710_WLRST_RESULT {
    ULONG Version;      /* 1 */
    ULONG LowMs;        /* actual low duration used; 0 for status */
    ULONG CtlBefore;
    ULONG OutBefore;
    ULONG CtlAfter;
    ULONG OutAfter;
    ULONG ReadCtl;      /* re-read after writing */
    ULONG ReadOut;
    ULONG Status;       /* driver-side status of the reset step (0 = OK) */
    ULONG Magic;
} TB710_WLRST_RESULT;

static PDEVICE_OBJECT g_Device;

static VOID TbWlrDelayMs(ULONG ms)
{
    LARGE_INTEGER iv;
    iv.QuadPart = -((LONGLONG)ms * 10000LL);
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &iv);
}

/* do_pulse == 0: read-only status.  Returns NTSTATUS; fills *res. */
static NTSTATUS TbWlrGpio16(ULONG lowMs, BOOLEAN doPulse, TB710_WLRST_RESULT *res)
{
    PHYSICAL_ADDRESS pa;
    PUCHAR tlmm;
    volatile ULONG *gpio;
    volatile ULONG *ctl;
    volatile ULONG *out;
    ULONG ctlBefore;
    ULONG outBefore;
    ULONG want;
    ULONG high;
    ULONG low;

    pa.QuadPart = (LONGLONG)TLMM_PA;
    tlmm = (PUCHAR)MmMapIoSpaceEx(pa, TLMM_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (!tlmm) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    gpio = (volatile ULONG *)(tlmm + (SIZE_T)GPIO_WLAN_EN * TLMM_GPIO_STRIDE);
    ctl  = (volatile ULONG *)((PUCHAR)gpio + TLMM_GPIO_CTL);
    out  = (volatile ULONG *)((PUCHAR)gpio + TLMM_GPIO_OUT);

    ctlBefore = ReadReg32(ctl);
    outBefore = ReadReg32(out);
    res->Version    = 1u;
    res->LowMs      = doPulse ? lowMs : 0u;
    res->CtlBefore  = ctlBefore;
    res->OutBefore  = outBefore;
    res->CtlAfter   = ctlBefore;
    res->OutAfter   = outBefore;
    res->ReadCtl    = ctlBefore;
    res->ReadOut    = outBefore;
    res->Status     = 0u;
    res->Magic      = TB710_WLRST_RESULT_MAGIC;

    if (doPulse) {
        /* Match the board DTS wlan_en state: mux=gpio, 8 mA, pull-down. */
        want = ctlBefore;
        want &= ~((ULONG)TLMM_MUX_MSK << TLMM_MUX_SHFT);
        want &= ~((ULONG)TLMM_DRV_MSK << TLMM_DRV_SHFT);
        want |= ((DRV_8MA_REGVAL & TLMM_DRV_MSK) << TLMM_DRV_SHFT);
        want &= ~TLMM_PULL_MSK;
        want |= TLMM_PULL_DOWN;
        want |= TLMM_OE;

        /* Keep the pin high while enabling the output driver (no glitch). */
        high = outBefore | (OUT_OE_BIT | OUT_VAL_BIT);
        low  = (outBefore | OUT_OE_BIT) & ~OUT_VAL_BIT;

        WriteReg32(out, high);
        WriteReg32(ctl, want);
        KeMemoryBarrier();

        WriteReg32(out, low);
        KeMemoryBarrier();
        TbWlrDelayMs(lowMs);

        WriteReg32(out, high);
        KeMemoryBarrier();
        TbWlrDelayMs(5u);

        res->CtlAfter = ReadReg32(ctl);
        res->OutAfter = ReadReg32(out);
        res->ReadCtl  = res->CtlAfter;
        res->ReadOut  = res->OutAfter;
        if (((res->CtlAfter & TLMM_OE) == 0u) ||
            ((res->OutAfter & OUT_VAL_BIT) == 0u)) {
            res->Status = (ULONG)STATUS_UNSUCCESSFUL;
        }
    }

    MmUnmapIoSpace(tlmm, TLMM_SIZE);
    return STATUS_SUCCESS;
}

static NTSTATUS TbWlrCreateClose(PDEVICE_OBJECT DevObj, PIRP Irp)
{
    (void)DevObj;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0u;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS TbWlrDefault(PDEVICE_OBJECT DevObj, PIRP Irp)
{
    (void)DevObj;
    Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    Irp->IoStatus.Information = 0u;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS TbWlrIoctl(PDEVICE_OBJECT DevObj, PIRP Irp)
{
    PIO_STACK_LOCATION sp;
    NTSTATUS st;
    TB710_WLRST_RESULT res;
    ULONG outInfo;
    ULONG lowMs;
    BOOLEAN doPulse;
    SIZE_T i;

    (void)DevObj;
    sp = IoGetCurrentIrpStackLocation(Irp);
    st = STATUS_INVALID_DEVICE_REQUEST;
    outInfo = 0u;
    lowMs = 0u;
    doPulse = FALSE;
    for (i = 0; i < sizeof(res); i++) {
        ((UCHAR *)&res)[i] = 0;
    }

    if (sp != NULL) {
        ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
        if (code == IOCTL_TB710_WLRST_PULSE || code == IOCTL_TB710_WLRST_STATUS) {
            if (sp->Parameters.DeviceIoControl.OutputBufferLength < sizeof(TB710_WLRST_RESULT)) {
                st = STATUS_BUFFER_TOO_SMALL;
            } else if (Irp->SystemBuffer == NULL) {
                st = STATUS_INVALID_PARAMETER;
            } else {
                if (code == IOCTL_TB710_WLRST_PULSE) {
                    if (sp->Parameters.DeviceIoControl.InputBufferLength < sizeof(ULONG)) {
                        st = STATUS_INVALID_PARAMETER;
                    } else {
                        lowMs = *(ULONG *)Irp->SystemBuffer;
                        if (lowMs == 0u) {
                            lowMs = WLRST_DEFAULT_LOW_MS;
                        }
                        if (lowMs > WLRST_MAX_LOW_MS) {
                            lowMs = WLRST_MAX_LOW_MS;
                        }
                        doPulse = TRUE;
                        st = STATUS_SUCCESS;
                    }
                } else {
                    st = STATUS_SUCCESS;
                }
            }
        }
    }

    if (NT_SUCCESS(st)) {
        NTSTATUS gst = TbWlrGpio16(lowMs, doPulse, &res);
        if (!NT_SUCCESS(gst)) {
            st = gst;
        } else {
            SIZE_T n = sizeof(res);
            if (n > sp->Parameters.DeviceIoControl.OutputBufferLength) {
                n = sp->Parameters.DeviceIoControl.OutputBufferLength;
            }
            for (i = 0; i < n; i++) {
                ((UCHAR *)Irp->SystemBuffer)[i] = ((UCHAR *)&res)[i];
            }
            outInfo = (ULONG)n;
        }
    }

    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = outInfo;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static VOID TbWlrUnload(PDRIVER_OBJECT DriverObject)
{
    UNICODE_STRING dosName;

    (void)DriverObject;
    RtlInitUnicodeString(&dosName, TB710_WLRST_DOS_NAME);
    (VOID)IoDeleteSymbolicLink(&dosName);
    if (g_Device != NULL) {
        IoDeleteDevice(g_Device);
        g_Device = NULL;
    }
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING devName;
    UNICODE_STRING dosName;
    NTSTATUS st;
    ULONG i;

    (void)RegistryPath;
    RtlInitUnicodeString(&devName, TB710_WLRST_DEVICE_NAME);
    RtlInitUnicodeString(&dosName, TB710_WLRST_DOS_NAME);

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
        DriverObject->MajorFunction[i] = TbWlrDefault;
    }
    DriverObject->MajorFunction[IRP_MJ_CREATE]         = TbWlrCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = TbWlrCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = TbWlrIoctl;

    st = IoCreateDevice(DriverObject, 0u, &devName, FILE_DEVICE_UNKNOWN,
                        FILE_DEVICE_SECURE_OPEN, FALSE, &g_Device);
    if (!NT_SUCCESS(st)) {
        return st;
    }
    g_Device->Flags |= DO_BUFFERED_IO;
    g_Device->Flags &= ~DO_DEVICE_INITIALIZING;

    st = IoCreateSymbolicLink(&dosName, &devName);
    if (!NT_SUCCESS(st)) {
        IoDeleteDevice(g_Device);
        g_Device = NULL;
        return st;
    }

    DriverObject->DriverUnload = TbWlrUnload;
    return STATUS_SUCCESS;
}
