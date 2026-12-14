/* SPDX-License-Identifier: MIT
 * tb710lid.c — Lenovo TB710FU (SM8650) Native Windows Lid Switch Driver (WDM)
 *
 * Exposes GUID_DEVICE_SYS_BUTTON + GUID_DEVICE_LID (IOCTL_GET_SYS_BUTTON_CAPS /
 * IOCTL_GET_SYS_BUTTON_EVENT / IOCTL_QUERY_LID) backed by read-only polling of
 * TLMM GPIO66 (active-low = closed) with 15 ms+ debounce, enabling Windows
 * Power Manager SUB_BUTTONS/LIDACTION.
 */
#include <ntifs.h>
#include <initguid.h>
#include <poclass.h>
#include <ntstrsafe.h>
#include <stdarg.h>
#include <stdint.h>

#define TLMM_BASE_PA         0x0F100000ULL
#define DEFAULT_HALL_GPIO    66U
#define POLL_INTERVAL_MS     20U
#define POLL_AWAKE_MS        50U
#define POLL_IDLE_MS         250U
#define POLL_OPEN_SLEEP_MS   500U
#define HALL_DEBOUNCE_SAMPLES 5U
#define MAX_PENDING_IRPS     4U

static const GUID kLidGuidConsoleDisplayState = {
    0x6FE69556u, 0x704Au, 0x47A0u, { 0x8Fu, 0x24u, 0xC2u, 0x8Du, 0x93u, 0x6Fu, 0xDAu, 0x47u }
};

typedef struct _LID_EXT {
    PDEVICE_OBJECT  Fdo;
    PDEVICE_OBJECT  Pdo;
    PDEVICE_OBJECT  LowerDo;
    UNICODE_STRING  IfaceName;
    BOOLEAN         IfaceRegistered;
    BOOLEAN         IfaceEnabled;
    UNICODE_STRING  SysBtnIfaceName;
    BOOLEAN         SysBtnRegistered;
    BOOLEAN         SysBtnEnabled;

    KSPIN_LOCK      Lock;
    PIRP            PendingIrps[MAX_PENDING_IRPS];
    ULONG           PendingCount;

    ULONG           HallGpio;
    volatile UCHAR *HallMmio;
    UCHAR           HallRawLevel;
    UCHAR           HallPendingRaw;
    UCHAR           HallDebounceCnt;
    BOOLEAN         HallClosed;
    BOOLEAN         LidInitialSent;
    BOOLEAN         LidChangePending;

    PVOID           PowerCbReg;
    KEVENT          WakeEvent;
    volatile LONG   DisplayOff;

    volatile LONG   Stopping;
    PKTHREAD        PollThreadObj;
} LID_EXT, *PLID_EXT;

/* ---- Passive-level File Logger (\??\C:\Windows\tb710lid.log) ----
 * Uses KMUTEX (PASSIVE_LEVEL), never FAST_MUTEX (APC_LEVEL deadlocks ZwCreateFile). */
static KMUTEX  g_LogMutex;
static BOOLEAN g_LogReady = FALSE;

static VOID LidLogFmt(const char *fmt, ...) {
    if (!g_LogReady || KeGetCurrentIrql() != PASSIVE_LEVEL || KeAreAllApcsDisabled()) return;
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    NTSTATUS st = RtlStringCbVPrintfA(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (!NT_SUCCESS(st)) return;

    SIZE_T len = 0;
    while (len < sizeof(line) && line[len] != '\0') len++;
    if (len == 0) return;

    KeWaitForSingleObject(&g_LogMutex, Executive, KernelMode, FALSE, NULL);
    UNICODE_STRING u;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    RtlInitUnicodeString(&u, L"\\??\\C:\\Windows\\tb710lid.log");
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                      FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (NT_SUCCESS(st) && h) {
        LARGE_INTEGER eof;
        eof.LowPart = FILE_WRITE_TO_END_OF_FILE;
        eof.HighPart = -1;
        ZwWriteFile(h, NULL, NULL, NULL, &iosb, line, (ULONG)len, &eof, NULL);
        ZwClose(h);
    }
    KeReleaseMutex(&g_LogMutex, FALSE);
}

static ULONG ReadRegDword(PCWSTR valName, ULONG defVal) {
    UNICODE_STRING keyPath, vName;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    ULONG out = defVal;
    RtlInitUnicodeString(&keyPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\tb710lid\\Parameters");
    InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&hKey, KEY_READ, &oa))) {
        UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
        ULONG rlen = 0;
        RtlInitUnicodeString(&vName, valName);
        if (NT_SUCCESS(ZwQueryValueKey(hKey, &vName, KeyValuePartialInformation, buf, sizeof(buf), &rlen))) {
            PKEY_VALUE_PARTIAL_INFORMATION pi = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
            if (pi->Type == REG_DWORD && pi->DataLength == sizeof(ULONG)) {
                out = *(const ULONG *)pi->Data;
            }
        }
        ZwClose(hKey);
    }
    return out;
}

static NTSTATUS LidPowerSettingCb(LPCGUID SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    UNREFERENCED_PARAMETER(SettingGuid);
    PLID_EXT c = (PLID_EXT)Context;
    if (c && Value && ValueLength >= sizeof(ULONG)) {
        ULONG st = *(const ULONG *)Value;
        LONG off = (st == 0U) ? 1 : 0;
        if (InterlockedExchange(&c->DisplayOff, off) != off) {
            KeSetEvent(&c->WakeEvent, IO_NO_INCREMENT, FALSE);
        }
    }
    return STATUS_SUCCESS;
}

static UCHAR ReadHallRaw(const LID_EXT *c) {
    if (!c->HallMmio) return 1U;
    return (UCHAR)(READ_REGISTER_ULONG((volatile ULONG *)(c->HallMmio + 0x04U)) & 1U);
}

/* ---- Pending IOCTL_GET_SYS_BUTTON_EVENT Cancel / Flush / Notify ---- */
static VOID LidCancelEventIrp(PDEVICE_OBJECT DevObj, PIRP Irp) {
    PLID_EXT c = (PLID_EXT)DevObj->DeviceExtension;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&c->Lock);
    for (ULONG i = 0; i < c->PendingCount; i++) {
        if (c->PendingIrps[i] == Irp) {
            for (ULONG j = i + 1; j < c->PendingCount; j++) {
                c->PendingIrps[j - 1] = c->PendingIrps[j];
            }
            c->PendingCount--;
            break;
        }
    }
    KeReleaseSpinLock(&c->Lock, irql);
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

static VOID LidFlushPendingIrps(PLID_EXT c) {
    PIRP toCancel[MAX_PENDING_IRPS];
    ULONG n = 0;
    KIRQL cancelIrql, lockIrql;
    IoAcquireCancelSpinLock(&cancelIrql);
    lockIrql = KeAcquireSpinLockRaiseToDpc(&c->Lock);
    while (c->PendingCount > 0 && n < MAX_PENDING_IRPS) {
        PIRP irp = c->PendingIrps[--c->PendingCount];
        if (IoSetCancelRoutine(irp, NULL) != NULL) {
            toCancel[n++] = irp;
        }
    }
    KeReleaseSpinLock(&c->Lock, lockIrql);
    IoReleaseCancelSpinLock(cancelIrql);
    for (ULONG i = 0; i < n; i++) {
        toCancel[i]->IoStatus.Status = STATUS_DEVICE_NOT_CONNECTED;
        toCancel[i]->IoStatus.Information = 0;
        IoCompleteRequest(toCancel[i], IO_NO_INCREMENT);
    }
}

static VOID LidNotifyChange(PLID_EXT c, BOOLEAN closed) {
    ULONG ev = SYS_BUTTON_LID | SYS_BUTTON_LID_CHANGED |
               (closed ? SYS_BUTTON_LID_CLOSED : SYS_BUTTON_LID_OPEN);
    PIRP toComplete[MAX_PENDING_IRPS];
    ULONG n = 0;
    KIRQL cancelIrql, lockIrql;

    IoAcquireCancelSpinLock(&cancelIrql);
    lockIrql = KeAcquireSpinLockRaiseToDpc(&c->Lock);
    while (c->PendingCount > 0 && n < MAX_PENDING_IRPS) {
        PIRP irp = c->PendingIrps[0];
        for (ULONG i = 1; i < c->PendingCount; i++) {
            c->PendingIrps[i - 1] = c->PendingIrps[i];
        }
        c->PendingCount--;
        if (IoSetCancelRoutine(irp, NULL) != NULL) {
            toComplete[n++] = irp;
        }
    }
    if (n == 0) {
        c->LidChangePending = TRUE;
    }
    KeReleaseSpinLock(&c->Lock, lockIrql);
    IoReleaseCancelSpinLock(cancelIrql);

    for (ULONG i = 0; i < n; i++) {
        PIRP irp = toComplete[i];
        PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
        if (irp->AssociatedIrp.SystemBuffer &&
            sp->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(ULONG)) {
            *(ULONG *)irp->AssociatedIrp.SystemBuffer = ev;
            irp->IoStatus.Status = STATUS_SUCCESS;
            irp->IoStatus.Information = sizeof(ULONG);
        } else {
            irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            irp->IoStatus.Information = 0;
        }
        IoCompleteRequest(irp, IO_NO_INCREMENT);
    }
}

/* ---- GPIO66 Poll Thread ---- */
static VOID LidPollThread(PVOID Ctx) {
    PLID_EXT c = (PLID_EXT)Ctx;
    LidLogFmt("[LID] poll thread started gpio=%u raw=%u lid=%s\r\n",
              c->HallGpio, c->HallRawLevel, c->HallClosed ? "CLOSED" : "OPEN");
    while (InterlockedCompareExchange(&c->Stopping, 0, 0) == 0) {
        UCHAR lvl = ReadHallRaw(c);
        if (lvl != c->HallRawLevel) {
            if (lvl == c->HallPendingRaw) {
                c->HallDebounceCnt++;
            } else {
                c->HallPendingRaw = lvl;
                c->HallDebounceCnt = 1U;
            }
            if (c->HallDebounceCnt >= HALL_DEBOUNCE_SAMPLES) {
                c->HallRawLevel = lvl;
                c->HallDebounceCnt = 0U;
                BOOLEAN closed = (lvl == 0U) ? TRUE : FALSE;
                if (closed != c->HallClosed) {
                    c->HallClosed = closed;
                    LidLogFmt("[LID] gpio%u raw=%u -> %s\r\n",
                              c->HallGpio, lvl, closed ? "CLOSED" : "OPEN");
                    LidNotifyChange(c, closed);
                }
            }
        } else {
            c->HallDebounceCnt = 0U;
        }
        KeClearEvent(&c->WakeEvent);
        if (InterlockedCompareExchange(&c->Stopping, 0, 0) != 0) break;
        ULONG ms;
        if (c->HallDebounceCnt != 0U) {
            ms = POLL_INTERVAL_MS;
        } else if (InterlockedCompareExchange(&c->DisplayOff, 0, 0) != 0) {
            ms = c->HallClosed ? POLL_IDLE_MS : POLL_OPEN_SLEEP_MS;
        } else {
            ms = POLL_AWAKE_MS;
        }
        LARGE_INTEGER d;
        d.QuadPart = -((LONGLONG)ms * 10000LL);
        KeWaitForSingleObject(&c->WakeEvent, Executive, KernelMode, FALSE, &d);
    }
    LidLogFmt("[LID] poll thread stopped\r\n");
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- Create / Close / DeviceControl ---- */
static NTSTATUS LidCreateClose(PDEVICE_OBJECT DevObj, PIRP Irp) {
    UNREFERENCED_PARAMETER(DevObj);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS LidDeviceControl(PDEVICE_OBJECT DevObj, PIRP Irp) {
    PLID_EXT c = (PLID_EXT)DevObj->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;

    switch (code) {
    case IOCTL_GET_SYS_BUTTON_CAPS:
        if (Irp->AssociatedIrp.SystemBuffer && outLen >= sizeof(ULONG)) {
            *(ULONG *)Irp->AssociatedIrp.SystemBuffer = SYS_BUTTON_LID;
            info = sizeof(ULONG);
            st = STATUS_SUCCESS;
            LidLogFmt("[LID] IOCTL_GET_SYS_BUTTON_CAPS -> SYS_BUTTON_LID\r\n");
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;

    case IOCTL_QUERY_LID:
        if (Irp->AssociatedIrp.SystemBuffer && outLen >= sizeof(BOOLEAN)) {
            *(BOOLEAN *)Irp->AssociatedIrp.SystemBuffer = c->HallClosed ? FALSE : TRUE;
            info = sizeof(BOOLEAN);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;

    case IOCTL_GET_SYS_BUTTON_EVENT: {
        if (!Irp->AssociatedIrp.SystemBuffer || outLen < sizeof(ULONG)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        if (InterlockedCompareExchange(&c->Stopping, 0, 0) != 0) {
            st = STATUS_DEVICE_NOT_CONNECTED;
            break;
        }
        KIRQL cancelIrql, lockIrql;
        IoAcquireCancelSpinLock(&cancelIrql);
        lockIrql = KeAcquireSpinLockRaiseToDpc(&c->Lock);
        if (InterlockedCompareExchange(&c->Stopping, 0, 0) != 0) {
            KeReleaseSpinLock(&c->Lock, lockIrql);
            IoReleaseCancelSpinLock(cancelIrql);
            st = STATUS_DEVICE_NOT_CONNECTED;
            break;
        }
        if (!c->LidInitialSent) {
            c->LidInitialSent = TRUE;
            ULONG val = SYS_BUTTON_LID | SYS_BUTTON_LID_INITIAL |
                        (c->HallClosed ? SYS_BUTTON_LID_CLOSED : SYS_BUTTON_LID_OPEN);
            KeReleaseSpinLock(&c->Lock, lockIrql);
            IoReleaseCancelSpinLock(cancelIrql);
            *(ULONG *)Irp->AssociatedIrp.SystemBuffer = val;
            info = sizeof(ULONG);
            st = STATUS_SUCCESS;
            LidLogFmt("[LID] IOCTL_GET_SYS_BUTTON_EVENT initial=0x%08x\r\n", val);
            break;
        }
        if (c->LidChangePending) {
            c->LidChangePending = FALSE;
            ULONG val = SYS_BUTTON_LID | SYS_BUTTON_LID_CHANGED |
                        (c->HallClosed ? SYS_BUTTON_LID_CLOSED : SYS_BUTTON_LID_OPEN);
            KeReleaseSpinLock(&c->Lock, lockIrql);
            IoReleaseCancelSpinLock(cancelIrql);
            *(ULONG *)Irp->AssociatedIrp.SystemBuffer = val;
            info = sizeof(ULONG);
            st = STATUS_SUCCESS;
            break;
        }
        if (Irp->Cancel) {
            KeReleaseSpinLock(&c->Lock, lockIrql);
            IoReleaseCancelSpinLock(cancelIrql);
            st = STATUS_CANCELLED;
            break;
        }
        if (c->PendingCount < MAX_PENDING_IRPS) {
            IoSetCancelRoutine(Irp, LidCancelEventIrp);
            IoMarkIrpPending(Irp);
            c->PendingIrps[c->PendingCount++] = Irp;
            KeReleaseSpinLock(&c->Lock, lockIrql);
            IoReleaseCancelSpinLock(cancelIrql);
            return STATUS_PENDING;
        }
        KeReleaseSpinLock(&c->Lock, lockIrql);
        IoReleaseCancelSpinLock(cancelIrql);
        st = STATUS_INSUFFICIENT_RESOURCES;
        break;
    }

    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

/* ---- PnP / Power / WMI ---- */
static NTSTATUS LidSyncCompletion(PDEVICE_OBJECT DevObj, PIRP Irp, PVOID Ctx) {
    UNREFERENCED_PARAMETER(DevObj);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static VOID LidStopHw(PLID_EXT c) {
    if (c->PowerCbReg) {
        (VOID)PoUnregisterPowerSettingCallback(c->PowerCbReg);
        c->PowerCbReg = NULL;
    }
    InterlockedExchange(&c->Stopping, 1);
    KeSetEvent(&c->WakeEvent, IO_NO_INCREMENT, FALSE);
    if (c->SysBtnEnabled) {
        IoSetDeviceInterfaceState(&c->SysBtnIfaceName, FALSE);
        c->SysBtnEnabled = FALSE;
    }
    if (c->IfaceEnabled) {
        IoSetDeviceInterfaceState(&c->IfaceName, FALSE);
        c->IfaceEnabled = FALSE;
    }
    LidFlushPendingIrps(c);
    if (c->PollThreadObj) {
        KeWaitForSingleObject(c->PollThreadObj, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(c->PollThreadObj);
        c->PollThreadObj = NULL;
    }
    if (c->HallMmio) {
        MmUnmapIoSpace((PVOID)c->HallMmio, 0x1000);
        c->HallMmio = NULL;
    }
}

static NTSTATUS LidStartHw(PLID_EXT c) {
    InterlockedExchange(&c->Stopping, 0);
    c->HallGpio = ReadRegDword(L"HallGpio", DEFAULT_HALL_GPIO);
    if (!c->HallMmio) {
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)(TLMM_BASE_PA + (uint64_t)c->HallGpio * 0x1000ULL);
        c->HallMmio = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    }
    c->HallRawLevel     = ReadHallRaw(c);
    c->HallPendingRaw   = c->HallRawLevel;
    c->HallDebounceCnt  = 0;
    c->HallClosed       = (c->HallRawLevel == 0U) ? TRUE : FALSE;
    c->LidInitialSent   = FALSE;
    c->LidChangePending = FALSE;

    if (!c->PollThreadObj) {
        HANDLE th = NULL;
        NTSTATUS st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, LidPollThread, c);
        if (NT_SUCCESS(st) && th) {
            ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&c->PollThreadObj, NULL);
            ZwClose(th);
        }
    }
    if (!c->PowerCbReg) {
        (VOID)PoRegisterPowerSettingCallback(NULL, &kLidGuidConsoleDisplayState, LidPowerSettingCb, c, &c->PowerCbReg);
    }
    if (c->IfaceRegistered && !c->IfaceEnabled) {
        NTSTATUS st = IoSetDeviceInterfaceState(&c->IfaceName, TRUE);
        c->IfaceEnabled = NT_SUCCESS(st);
        LidLogFmt("[LID] IoSetDeviceInterfaceState(LID, TRUE) st=0x%08x\r\n", st);
    }
    if (c->SysBtnRegistered && !c->SysBtnEnabled) {
        NTSTATUS st = IoSetDeviceInterfaceState(&c->SysBtnIfaceName, TRUE);
        c->SysBtnEnabled = NT_SUCCESS(st);
        LidLogFmt("[LID] IoSetDeviceInterfaceState(SYS_BUTTON, TRUE) st=0x%08x\r\n", st);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS LidPnp(PDEVICE_OBJECT Fdo, PIRP Irp) {
    PLID_EXT c = (PLID_EXT)Fdo->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    UCHAR mn = sp->MinorFunction;

    if (mn == IRP_MN_START_DEVICE) {
        KEVENT ev;
        KeInitializeEvent(&ev, NotificationEvent, FALSE);
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, LidSyncCompletion, &ev, TRUE, TRUE, TRUE);
        NTSTATUS st = IoCallDriver(c->LowerDo, Irp);
        if (st == STATUS_PENDING) {
            KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
            st = Irp->IoStatus.Status;
        }
        if (NT_SUCCESS(st)) {
            st = LidStartHw(c);
        }
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }

    if (mn == IRP_MN_STOP_DEVICE || mn == IRP_MN_SURPRISE_REMOVAL) {
        LidStopHw(c);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(c->LowerDo, Irp);
    }

    if (mn == IRP_MN_REMOVE_DEVICE) {
        LidStopHw(c);
        if (c->SysBtnRegistered) {
            RtlFreeUnicodeString(&c->SysBtnIfaceName);
            c->SysBtnRegistered = FALSE;
        }
        if (c->IfaceRegistered) {
            RtlFreeUnicodeString(&c->IfaceName);
            c->IfaceRegistered = FALSE;
        }
        PDEVICE_OBJECT lower = c->LowerDo;
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        NTSTATUS st = IoCallDriver(lower, Irp);
        IoDetachDevice(lower);
        IoDeleteDevice(Fdo);
        return st;
    }

    if (mn == IRP_MN_QUERY_STOP_DEVICE || mn == IRP_MN_QUERY_REMOVE_DEVICE ||
        mn == IRP_MN_CANCEL_STOP_DEVICE || mn == IRP_MN_CANCEL_REMOVE_DEVICE) {
        Irp->IoStatus.Status = STATUS_SUCCESS;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(c->LowerDo, Irp);
}

static NTSTATUS LidPower(PDEVICE_OBJECT Fdo, PIRP Irp) {
    PLID_EXT c = (PLID_EXT)Fdo->DeviceExtension;
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(c->LowerDo, Irp);
}

static NTSTATUS LidSysCtrl(PDEVICE_OBJECT Fdo, PIRP Irp) {
    PLID_EXT c = (PLID_EXT)Fdo->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(c->LowerDo, Irp);
}

static NTSTATUS LidAddDevice(PDRIVER_OBJECT Drv, PDEVICE_OBJECT Pdo) {
    PDEVICE_OBJECT fdo = NULL;
    NTSTATUS st = IoCreateDevice(Drv, sizeof(LID_EXT), NULL, FILE_DEVICE_BATTERY,
                                 FILE_DEVICE_SECURE_OPEN, FALSE, &fdo);
    if (!NT_SUCCESS(st)) return st;

    PLID_EXT c = (PLID_EXT)fdo->DeviceExtension;
    RtlZeroMemory(c, sizeof(*c));
    c->Fdo = fdo;
    c->Pdo = Pdo;
    KeInitializeSpinLock(&c->Lock);
    KeInitializeEvent(&c->WakeEvent, NotificationEvent, FALSE);

    c->LowerDo = IoAttachDeviceToDeviceStack(fdo, Pdo);
    if (!c->LowerDo) {
        IoDeleteDevice(fdo);
        return STATUS_NO_SUCH_DEVICE;
    }

    st = IoRegisterDeviceInterface(Pdo, &GUID_DEVICE_LID, NULL, &c->IfaceName);
    if (NT_SUCCESS(st)) {
        c->IfaceRegistered = TRUE;
    }
    NTSTATUS stBtn = IoRegisterDeviceInterface(Pdo, &GUID_DEVICE_SYS_BUTTON, NULL, &c->SysBtnIfaceName);
    if (NT_SUCCESS(stBtn)) {
        c->SysBtnRegistered = TRUE;
    }
    LidLogFmt("[LID] tb710lid v1.0.0.3 AddDevice lidIface=0x%08x sysBtnIface=0x%08x\r\n", st, stBtn);

    fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID LidUnload(PDRIVER_OBJECT Drv) {
    UNREFERENCED_PARAMETER(Drv);
    LidLogFmt("[LID] tb710lid Unload\r\n");
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    UNREFERENCED_PARAMETER(RegistryPath);
    KeInitializeMutex(&g_LogMutex, 0);
    g_LogReady = TRUE;
    LidLogFmt("[LID] tb710lid v1.0.0.3 DriverEntry\r\n");

    DriverObject->DriverExtension->AddDevice          = LidAddDevice;
    DriverObject->DriverUnload                        = LidUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE]        = LidCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]         = LidCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP]       = LidCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL]= LidDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP]           = LidPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]         = LidPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL]= LidSysCtrl;
    return STATUS_SUCCESS;
}
