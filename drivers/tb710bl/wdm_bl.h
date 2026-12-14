#pragma once

#include <stddef.h>
#include <stdint.h>

typedef uint8_t   UCHAR, BOOLEAN, BYTE, KIRQL;
typedef int8_t    CHAR, CCHAR;
typedef uint16_t  USHORT, WCHAR, WORD;
typedef int16_t   SHORT;
typedef uint32_t  ULONG, DWORD;
typedef int32_t   LONG, NTSTATUS;
typedef uint64_t  ULONGLONG, ULONG_PTR, SIZE_T, KAFFINITY, KSPIN_LOCK;
typedef int64_t   LONGLONG, LONG_PTR;
typedef void      VOID, *PVOID;
typedef PVOID     HANDLE;
typedef UCHAR    *PUCHAR;
typedef ULONG    *PULONG;
typedef USHORT   *PUSHORT;
typedef WCHAR    *PWSTR;
typedef const WCHAR *PCWSTR;
typedef const char  *PCSTR;
typedef KIRQL    *PKIRQL;
typedef KSPIN_LOCK *PKSPIN_LOCK;

#define TRUE  1
#define FALSE 0
#ifndef NULL
#define NULL  ((void *)0)
#endif

#define FORCEINLINE static inline __attribute__((always_inline))
#define NTKERNELAPI __declspec(dllimport)
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)

#define STATUS_SUCCESS                   ((NTSTATUS)0x00000000L)
#define STATUS_PENDING                   ((NTSTATUS)0x00000103L)
#define STATUS_UNSUCCESSFUL              ((NTSTATUS)0xC0000001L)
#define STATUS_INVALID_PARAMETER         ((NTSTATUS)0xC000000DL)
#define STATUS_NO_SUCH_DEVICE            ((NTSTATUS)0xC000000EL)
#define STATUS_INVALID_DEVICE_REQUEST    ((NTSTATUS)0xC0000010L)
#define STATUS_MORE_PROCESSING_REQUIRED  ((NTSTATUS)0xC0000016L)
#define STATUS_BUFFER_TOO_SMALL          ((NTSTATUS)0xC0000023L)
#define STATUS_INSUFFICIENT_RESOURCES    ((NTSTATUS)0xC000009AL)
#define STATUS_NOT_SUPPORTED             ((NTSTATUS)0xC00000BBL)

#define IO_NO_INCREMENT 0

#define PAGE_READWRITE  0x04u
#define PAGE_NOCACHE    0x200u

#define FILE_DEVICE_UNKNOWN       0x00000022u
#define FILE_DEVICE_VIDEO         0x00000023u
#define FILE_DEVICE_SECURE_OPEN   0x00000100u
#define DO_BUFFERED_IO            0x00000004u
#define DO_DIRECT_IO              0x00000010u
#define DO_DEVICE_INITIALIZING    0x00000080u
#define DO_POWER_PAGABLE          0x00002000u

#define KernelMode      0
#define Executive       0
#define NotificationEvent    0
#define SynchronizationEvent 1

#define GENERIC_WRITE     0x40000000u
#define SYNCHRONIZE       0x00100000u
#define FILE_SHARE_READ   0x00000001u
#define FILE_OVERWRITE_IF 0x00000005u
#define FILE_SYNCHRONOUS_IO_NONALERT 0x00000020u
#define FILE_ATTRIBUTE_NORMAL        0x00000080u
#define OBJ_CASE_INSENSITIVE         0x00000040u
#define OBJ_KERNEL_HANDLE            0x00000200u

#define IRP_MJ_CREATE                  0x00
#define IRP_MJ_CLOSE                   0x02
#define IRP_MJ_DEVICE_CONTROL          0x0E
#define IRP_MJ_INTERNAL_DEVICE_CONTROL 0x0F
#define IRP_MJ_POWER                   0x16
#define IRP_MJ_SYSTEM_CONTROL          0x17
#define IRP_MJ_PNP                     0x1B
#define IRP_MJ_MAXIMUM_FUNCTION        0x1B

#define IRP_MN_START_DEVICE            0x00
#define IRP_MN_QUERY_REMOVE_DEVICE     0x01
#define IRP_MN_REMOVE_DEVICE           0x02
#define IRP_MN_CANCEL_REMOVE_DEVICE    0x03
#define IRP_MN_STOP_DEVICE             0x04
#define IRP_MN_QUERY_STOP_DEVICE       0x05
#define IRP_MN_CANCEL_STOP_DEVICE      0x06
#define IRP_MN_SURPRISE_REMOVAL        0x17

#define IRP_MN_SET_POWER               0x02
#define IRP_MN_QUERY_POWER             0x03

#define SystemPowerState               0u
#define DevicePowerState               1u
#define PowerDeviceUnspecified         0u
#define PowerDeviceD0                  1u
#define PowerDeviceD1                  2u
#define PowerDeviceD2                  3u
#define PowerDeviceD3                  4u

#define SL_PENDING_RETURNED            0x01
#define SL_INVOKE_ON_CANCEL            0x20
#define SL_INVOKE_ON_SUCCESS           0x40
#define SL_INVOKE_ON_ERROR             0x80

typedef union _LARGE_INTEGER {
    struct {
        ULONG LowPart;
        LONG  HighPart;
    };
    LONGLONG QuadPart;
} LARGE_INTEGER, *PLARGE_INTEGER;

typedef LARGE_INTEGER PHYSICAL_ADDRESS;

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    USHORT _pad[2];
    PWSTR  Buffer;
} UNICODE_STRING, *PUNICODE_STRING;
_Static_assert(sizeof(UNICODE_STRING) == 16, "UNICODE_STRING size");

typedef struct _OBJECT_ATTRIBUTES {
    ULONG           Length;
    ULONG           _pad0;
    HANDLE          RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG           Attributes;
    ULONG           _pad1;
    PVOID           SecurityDescriptor;
    PVOID           SecurityQualityOfService;
} OBJECT_ATTRIBUTES, *POBJECT_ATTRIBUTES;
_Static_assert(sizeof(OBJECT_ATTRIBUTES) == 0x30, "OBJECT_ATTRIBUTES size");

typedef struct _IO_STATUS_BLOCK {
    union {
        NTSTATUS Status;
        PVOID    Pointer;
    };
    ULONG_PTR Information;
} IO_STATUS_BLOCK, *PIO_STATUS_BLOCK;
_Static_assert(sizeof(IO_STATUS_BLOCK) == 0x10, "IO_STATUS_BLOCK size");

typedef struct _KEVENT {
    UCHAR Opaque[32];
} KEVENT, *PKEVENT;

struct _DRIVER_OBJECT;
struct _DEVICE_OBJECT;
struct _IRP;

typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(struct _DRIVER_OBJECT *DriverObject, struct _DEVICE_OBJECT *PhysicalDeviceObject);
typedef VOID     (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *DriverObject);
typedef NTSTATUS (*PDRIVER_DISPATCH)(struct _DEVICE_OBJECT *DeviceObject, struct _IRP *Irp);
typedef NTSTATUS (*PIO_COMPLETION_ROUTINE)(struct _DEVICE_OBJECT *DeviceObject, struct _IRP *Irp, PVOID Context);

typedef struct _DRIVER_EXTENSION {
    struct _DRIVER_OBJECT *DriverObject;
    PDRIVER_ADD_DEVICE     AddDevice;
    ULONG                  Count;
    ULONG                  _pad;
    UNICODE_STRING         ServiceKeyName;
} DRIVER_EXTENSION, *PDRIVER_EXTENSION;
_Static_assert(offsetof(DRIVER_EXTENSION, AddDevice) == 0x08, "DRIVER_EXTENSION.AddDevice");

typedef struct _DRIVER_OBJECT {
    SHORT                  Type;                    /* +0x00 */
    SHORT                  Size;                    /* +0x02 */
    ULONG                  _pad0;                   /* +0x04 */
    struct _DEVICE_OBJECT *DeviceObject;            /* +0x08 */
    ULONG                  Flags;                   /* +0x10 */
    ULONG                  _pad1;                   /* +0x14 */
    PVOID                  DriverStart;             /* +0x18 */
    ULONG                  DriverSize;              /* +0x20 */
    ULONG                  _pad2;                   /* +0x24 */
    PVOID                  DriverSection;           /* +0x28 */
    PDRIVER_EXTENSION      DriverExtension;         /* +0x30 */
    UNICODE_STRING         DriverName;              /* +0x38 */
    PUNICODE_STRING        HardwareDatabase;        /* +0x48 */
    PVOID                  FastIoDispatch;          /* +0x50 */
    PVOID                  DriverInit;              /* +0x58 */
    PVOID                  DriverStartIo;           /* +0x60 */
    PDRIVER_UNLOAD         DriverUnload;            /* +0x68 */
    PDRIVER_DISPATCH       MajorFunction[28];       /* +0x70..+0x148 */
} DRIVER_OBJECT, *PDRIVER_OBJECT;
_Static_assert(offsetof(DRIVER_OBJECT, DriverExtension) == 0x30, "DRIVER_OBJECT.DriverExtension");
_Static_assert(offsetof(DRIVER_OBJECT, DriverUnload)    == 0x68, "DRIVER_OBJECT.DriverUnload");
_Static_assert(offsetof(DRIVER_OBJECT, MajorFunction)   == 0x70, "DRIVER_OBJECT.MajorFunction");

typedef struct _DEVICE_OBJECT {
    UCHAR  _pad0[0x30];
    ULONG  Flags;                                   /* +0x30 */
    ULONG  Characteristics;                         /* +0x34 */
    PVOID  Vpb;                                     /* +0x38 */
    PVOID  DeviceExtension;                         /* +0x40 */
    ULONG  DeviceType;                              /* +0x48 */
} DEVICE_OBJECT, *PDEVICE_OBJECT;
_Static_assert(offsetof(DEVICE_OBJECT, Flags)           == 0x30, "DEVICE_OBJECT.Flags");
_Static_assert(offsetof(DEVICE_OBJECT, DeviceExtension) == 0x40, "DEVICE_OBJECT.DeviceExtension");
_Static_assert(offsetof(DEVICE_OBJECT, DeviceType)      == 0x48, "DEVICE_OBJECT.DeviceType");

typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction;                            /* +0x00 */
    UCHAR MinorFunction;                            /* +0x01 */
    UCHAR Flags;                                    /* +0x02 */
    UCHAR Control;                                  /* +0x03 */
    ULONG _pad0;                                    /* +0x04 */
    union {
        struct {
            ULONG OutputBufferLength;               /* +0x08 */
            ULONG _padA;                            /* +0x0C */
            ULONG InputBufferLength;                /* +0x10 */
            ULONG _padB;                            /* +0x14 */
            ULONG IoControlCode;                    /* +0x18 */
            ULONG _padC;                            /* +0x1C */
            PVOID Type3InputBuffer;                 /* +0x20 */
        } DeviceIoControl;
        struct {
            ULONG SystemContext;                    /* +0x08 */
            ULONG _padA;                            /* +0x0C */
            ULONG Type;                             /* +0x10 */
            ULONG _padB;                            /* +0x14 */
            ULONG State;                            /* +0x18 */
            ULONG _padC;                            /* +0x1C */
            ULONG ShutdownType;                     /* +0x20 */
            ULONG _padD;                            /* +0x24 */
        } Power;
        struct {
            PVOID Argument1;
            PVOID Argument2;
            PVOID Argument3;
            PVOID Argument4;
        } Others;
    } Parameters;                                   /* +0x08..+0x27 */
    PDEVICE_OBJECT         DeviceObject;            /* +0x28 */
    PVOID                  FileObject;              /* +0x30 */
    PIO_COMPLETION_ROUTINE CompletionRoutine;       /* +0x38 */
    PVOID                  Context;                 /* +0x40 */
} IO_STACK_LOCATION, *PIO_STACK_LOCATION;
_Static_assert(sizeof(IO_STACK_LOCATION) == 0x48, "IO_STACK_LOCATION size");
_Static_assert(offsetof(IO_STACK_LOCATION, Parameters.DeviceIoControl.IoControlCode) == 0x18, "IoControlCode");
_Static_assert(offsetof(IO_STACK_LOCATION, Parameters.Power.Type)  == 0x10, "Power.Type");
_Static_assert(offsetof(IO_STACK_LOCATION, Parameters.Power.State) == 0x18, "Power.State");

typedef struct _IRP {
    UCHAR              _pad0[0x18];                 /* +0x00..+0x17 */
    PVOID              SystemBuffer;                /* +0x18 */
    UCHAR              _pad1[0x10];                 /* +0x20..+0x2F */
    IO_STATUS_BLOCK    IoStatus;                    /* +0x30..+0x3F */
    CHAR               RequestorMode;               /* +0x40 */
    BOOLEAN            PendingReturned;             /* +0x41 */
    CHAR               StackCount;                  /* +0x42 */
    CHAR               CurrentLocation;             /* +0x43 */
    BOOLEAN            Cancel;                      /* +0x44 */
    KIRQL              CancelIrql;                  /* +0x45 */
    UCHAR              _pad2[0x22];                 /* +0x46..+0x67 */
    PVOID              CancelRoutine;               /* +0x68 */
    PVOID              UserBuffer;                  /* +0x70 */
    UCHAR              _pad3[0x40];                 /* +0x78..+0xB7 */
    PIO_STACK_LOCATION CurrentStackLocation;        /* +0xB8 */
} IRP, *PIRP;
_Static_assert(offsetof(IRP, SystemBuffer)         == 0x18, "IRP.SystemBuffer");
_Static_assert(offsetof(IRP, IoStatus)             == 0x30, "IRP.IoStatus");
_Static_assert(offsetof(IRP, CurrentLocation)      == 0x43, "IRP.CurrentLocation");
_Static_assert(offsetof(IRP, CurrentStackLocation) == 0xB8, "IRP.CurrentStackLocation");

/* ---- Kernel Imports (ntoskrnl.exe) ---- */
NTKERNELAPI NTSTATUS IoCreateDevice(PDRIVER_OBJECT DriverObject, ULONG DeviceExtensionSize, PUNICODE_STRING DeviceName, ULONG DeviceType, ULONG DeviceCharacteristics, BOOLEAN Exclusive, PDEVICE_OBJECT *DeviceObject);
NTKERNELAPI VOID     IoDeleteDevice(PDEVICE_OBJECT DeviceObject);
NTKERNELAPI PDEVICE_OBJECT IoAttachDeviceToDeviceStack(PDEVICE_OBJECT SourceDevice, PDEVICE_OBJECT TargetDevice);
NTKERNELAPI VOID     IoDetachDevice(PDEVICE_OBJECT TargetDevice);
NTKERNELAPI VOID     IofCompleteRequest(PIRP Irp, CCHAR PriorityBoost);
NTKERNELAPI NTSTATUS IofCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp);
NTKERNELAPI VOID     PoStartNextPowerIrp(PIRP Irp);
NTKERNELAPI NTSTATUS PoCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp);

NTKERNELAPI PVOID    MmMapIoSpaceEx(PHYSICAL_ADDRESS PhysicalAddress, SIZE_T NumberOfBytes, ULONG Protect);
NTKERNELAPI VOID     MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
#define MmNonCached 0u
NTKERNELAPI PVOID    MmAllocateContiguousMemorySpecifyCache(SIZE_T NumberOfBytes, PHYSICAL_ADDRESS LowestAcceptableAddress, PHYSICAL_ADDRESS HighestAcceptableAddress, PHYSICAL_ADDRESS BoundaryAddressMultiple, ULONG CacheType);
NTKERNELAPI VOID     MmFreeContiguousMemory(PVOID BaseAddress);
NTKERNELAPI PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID BaseAddress);

NTKERNELAPI VOID     KeStallExecutionProcessor(ULONG MicroSeconds);
NTKERNELAPI VOID     KeInitializeSpinLock(PKSPIN_LOCK SpinLock);
NTKERNELAPI KIRQL    KeAcquireSpinLockRaiseToDpc(PKSPIN_LOCK SpinLock);
NTKERNELAPI VOID     KeReleaseSpinLock(PKSPIN_LOCK SpinLock, KIRQL NewIrql);
NTKERNELAPI VOID     KeInitializeEvent(PKEVENT Event, ULONG Type, BOOLEAN State);
NTKERNELAPI LONG     KeSetEvent(PKEVENT Event, LONG Increment, BOOLEAN Wait);
NTKERNELAPI NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG WaitReason, CCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout);

NTKERNELAPI NTSTATUS ZwClose(HANDLE Handle);
NTKERNELAPI NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, PIO_STATUS_BLOCK IoStatusBlock, PLARGE_INTEGER AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
NTKERNELAPI NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PIO_STATUS_BLOCK IoStatusBlock, PVOID Buffer, ULONG Length, PLARGE_INTEGER ByteOffset, PULONG Key);
NTKERNELAPI VOID     RtlInitUnicodeString(PUNICODE_STRING DestinationString, PCWSTR SourceString);

/* ---- Inline Helpers ---- */
FORCEINLINE PIO_STACK_LOCATION IoGetCurrentIrpStackLocation(PIRP Irp) {
    return Irp->CurrentStackLocation;
}

FORCEINLINE VOID IoSkipCurrentIrpStackLocation(PIRP Irp) {
    Irp->CurrentLocation++;
    Irp->CurrentStackLocation++;
}

FORCEINLINE VOID IoCopyCurrentIrpStackLocationToNext(PIRP Irp) {
    PIO_STACK_LOCATION cur = Irp->CurrentStackLocation;
    PIO_STACK_LOCATION nxt = cur - 1;
    const UCHAR *s = (const UCHAR *)cur;
    UCHAR *d = (UCHAR *)nxt;
    for (SIZE_T i = 0; i < 0x38; i++) d[i] = s[i];
    nxt->Control = 0;
}

FORCEINLINE VOID IoSetCompletionRoutine(PIRP Irp, PIO_COMPLETION_ROUTINE Fn, PVOID Ctx) {
    PIO_STACK_LOCATION nxt = Irp->CurrentStackLocation - 1;
    nxt->CompletionRoutine = Fn;
    nxt->Context = Ctx;
    nxt->Control = SL_INVOKE_ON_SUCCESS | SL_INVOKE_ON_ERROR | SL_INVOKE_ON_CANCEL;
}

FORCEINLINE VOID KeMemoryBarrier(VOID) {
    __asm__ __volatile__("dmb sy" ::: "memory");
}

FORCEINLINE ULONG ReadReg32(volatile ULONG *p) {
    ULONG v = *p;
    __asm__ __volatile__("dmb ld" ::: "memory");
    return v;
}

FORCEINLINE VOID WriteReg32(volatile ULONG *p, ULONG v) {
    __asm__ __volatile__("dmb st" ::: "memory");
    *p = v;
}

FORCEINLINE VOID InitObjAttr(POBJECT_ATTRIBUTES oa, PUNICODE_STRING name, ULONG attrs) {
    oa->Length = sizeof(OBJECT_ATTRIBUTES);
    oa->_pad0 = 0;
    oa->RootDirectory = NULL;
    oa->ObjectName = name;
    oa->Attributes = attrs;
    oa->_pad1 = 0;
    oa->SecurityDescriptor = NULL;
    oa->SecurityQualityOfService = NULL;
}
