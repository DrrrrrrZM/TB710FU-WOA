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

#define NTAPI
#define WINAPI
#define CALLBACK
#define FORCEINLINE static inline __attribute__((always_inline))
#define NTKERNELAPI __declspec(dllimport)

#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)

#define STATUS_SUCCESS                   ((NTSTATUS)0x00000000L)
#define STATUS_WAIT_0                    ((NTSTATUS)0x00000000L)
#define STATUS_WAIT_1                    ((NTSTATUS)0x00000001L)
#define STATUS_PENDING                   ((NTSTATUS)0x00000103L)
#define STATUS_UNSUCCESSFUL              ((NTSTATUS)0xC0000001L)
#define STATUS_NOT_IMPLEMENTED           ((NTSTATUS)0xC0000002L)
#define STATUS_INVALID_PARAMETER         ((NTSTATUS)0xC000000DL)
#define STATUS_NO_SUCH_DEVICE            ((NTSTATUS)0xC000000EL)
#define STATUS_INVALID_DEVICE_REQUEST    ((NTSTATUS)0xC0000010L)
#define STATUS_MORE_PROCESSING_REQUIRED  ((NTSTATUS)0xC0000016L)
#define STATUS_BUFFER_TOO_SMALL          ((NTSTATUS)0xC0000023L)
#define STATUS_INSUFFICIENT_RESOURCES    ((NTSTATUS)0xC000009AL)
#define STATUS_NOT_SUPPORTED             ((NTSTATUS)0xC00000BBL)
#define STATUS_CANCELLED                 ((NTSTATUS)0xC0000120L)
#define STATUS_DEVICE_NOT_CONNECTED      ((NTSTATUS)0xC000009DL)
#define STATUS_INVALID_BUFFER_SIZE       ((NTSTATUS)0xC0000206L)
#define STATUS_TIMEOUT                   ((NTSTATUS)0x00000102L)

#define PASSIVE_LEVEL  0
#define APC_LEVEL      1
#define DISPATCH_LEVEL 2

#define IO_NO_INCREMENT    0
#define IO_MOUSE_INCREMENT 6

#define PAGE_READWRITE  0x04
#define PAGE_NOCACHE    0x200

#define MmNonCached     0

#define KernelMode      0
#define Executive       0
#define WaitAny         1
#define NotificationEvent    0
#define SynchronizationEvent 1

#define EX_TIMER_HIGH_RESOLUTION 0x4u

#define THREAD_ALL_ACCESS 0x001FFFFFu
#define GENERIC_WRITE     0x40000000u
#define SYNCHRONIZE       0x00100000u
#define FILE_SHARE_READ   0x00000001u
#define FILE_OVERWRITE_IF 0x00000005u
#define FILE_SYNCHRONOUS_IO_NONALERT 0x00000020u
#define FILE_ATTRIBUTE_NORMAL        0x00000080u
#define OBJ_PERMANENT                0x00000010u
#define OBJ_CASE_INSENSITIVE         0x00000040u
#define OBJ_KERNEL_HANDLE            0x00000200u

#define DPFLTR_IHVDRIVER_ID 77
#define DPFLTR_ERROR_LEVEL  0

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
#define IRP_MN_QUERY_CAPABILITIES      0x09

#define SL_PENDING_RETURNED            0x01
#define SL_INVOKE_ON_CANCEL            0x20
#define SL_INVOKE_ON_SUCCESS           0x40
#define SL_INVOKE_ON_ERROR             0x80

/* HID minidriver internal IOCTLs (verified from Windows 11 26300 ARM64 hidusb.sys) */
#define IOCTL_HID_GET_DEVICE_DESCRIPTOR           0x000B0003u
#define IOCTL_HID_GET_REPORT_DESCRIPTOR           0x000B0007u
#define IOCTL_HID_READ_REPORT                     0x000B000Bu
#define IOCTL_HID_WRITE_REPORT                    0x000B000Fu
#define IOCTL_HID_GET_STRING                      0x000B0013u
#define IOCTL_HID_ACTIVATE_DEVICE                 0x000B001Fu
#define IOCTL_HID_DEACTIVATE_DEVICE               0x000B0023u
#define IOCTL_HID_GET_DEVICE_ATTRIBUTES           0x000B0027u
#define IOCTL_HID_SEND_IDLE_NOTIFICATION_REQUEST  0x000B002Bu
#define IOCTL_HID_SET_FEATURE                     0x000B0191u
#define IOCTL_HID_GET_FEATURE                     0x000B0192u
#define IOCTL_HID_SET_OUTPUT_REPORT               0x000B0195u
#define IOCTL_HID_GET_INPUT_REPORT                0x000B01A2u

#define HID_REVISION 1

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
    UCHAR Opaque[32]; /* actual 64-bit KEVENT is 24 bytes; padded to 32 */
} KEVENT, *PKEVENT;

typedef PVOID PEX_TIMER;
typedef VOID (*PEXT_CALLBACK)(PEX_TIMER Timer, PVOID Context);

typedef struct _EXT_SET_PARAMETERS {
    ULONG    Version;
    ULONG    Reserved;
    LONGLONG NoWakeTolerance;
} EXT_SET_PARAMETERS, *PEXT_SET_PARAMETERS;
_Static_assert(sizeof(EXT_SET_PARAMETERS) == 16, "EXT_SET_PARAMETERS size");

struct _DRIVER_OBJECT;
struct _DEVICE_OBJECT;
struct _IRP;

typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(struct _DRIVER_OBJECT *DriverObject, struct _DEVICE_OBJECT *PhysicalDeviceObject);
typedef VOID     (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *DriverObject);
typedef NTSTATUS (*PDRIVER_DISPATCH)(struct _DEVICE_OBJECT *DeviceObject, struct _IRP *Irp);
typedef VOID     (*PDRIVER_CANCEL)(struct _DEVICE_OBJECT *DeviceObject, struct _IRP *Irp);
typedef NTSTATUS (*PIO_COMPLETION_ROUTINE)(struct _DEVICE_OBJECT *DeviceObject, struct _IRP *Irp, PVOID Context);
typedef VOID     (*PKSTART_ROUTINE)(PVOID StartContext);

typedef struct _DRIVER_EXTENSION {
    struct _DRIVER_OBJECT *DriverObject;
    PDRIVER_ADD_DEVICE     AddDevice;
    ULONG                  Count;
    ULONG                  _pad;
    UNICODE_STRING         ServiceKeyName;
} DRIVER_EXTENSION, *PDRIVER_EXTENSION;
_Static_assert(offsetof(DRIVER_EXTENSION, AddDevice) == 0x08, "DRIVER_EXTENSION.AddDevice");

/* Verified directly from Windows 11 26300 ARM64 hidusb.sys DriverEntry */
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

/* Verified from hidusb.sys: DeviceExtension at +0x40 */
typedef struct _DEVICE_OBJECT {
    UCHAR  _pad0[0x30];
    ULONG  Flags;                                   /* +0x30 */
    ULONG  Characteristics;                         /* +0x34 */
    PVOID  Vpb;                                     /* +0x38 */
    PVOID  DeviceExtension;                         /* +0x40 */
} DEVICE_OBJECT, *PDEVICE_OBJECT;
_Static_assert(offsetof(DEVICE_OBJECT, DeviceExtension) == 0x40, "DEVICE_OBJECT.DeviceExtension");

/* Verified from hidusb.sys: sizeof = 0x48, OutputBufferLength=+0x08, IoControlCode=+0x18, CompletionRoutine=+0x38 */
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
_Static_assert(offsetof(IO_STACK_LOCATION, Parameters.DeviceIoControl.OutputBufferLength) == 0x08, "OutputBufferLength");
_Static_assert(offsetof(IO_STACK_LOCATION, Parameters.DeviceIoControl.IoControlCode)      == 0x18, "IoControlCode");
_Static_assert(offsetof(IO_STACK_LOCATION, CompletionRoutine)                             == 0x38, "CompletionRoutine");

/* Verified from hidusb.sys: IoStatus=+0x30, Cancel=+0x44, CancelIrql=+0x45, CancelRoutine=+0x68, UserBuffer=+0x70, CurrentStackLocation=+0xB8 */
typedef struct _IRP {
    UCHAR              _pad0[0x18];                 /* +0x00..+0x17 */
    PVOID              SystemBuffer;                /* +0x18 AssociatedIrp.SystemBuffer */
    UCHAR              _pad1[0x10];                 /* +0x20..+0x2F */
    IO_STATUS_BLOCK    IoStatus;                    /* +0x30..+0x3F */
    CHAR               RequestorMode;               /* +0x40 */
    BOOLEAN            PendingReturned;             /* +0x41 */
    CHAR               StackCount;                  /* +0x42 */
    CHAR               CurrentLocation;             /* +0x43 */
    BOOLEAN            Cancel;                      /* +0x44 */
    KIRQL              CancelIrql;                  /* +0x45 */
    UCHAR              _pad2[0x22];                 /* +0x46..+0x67 */
    PDRIVER_CANCEL     CancelRoutine;               /* +0x68 */
    PVOID              UserBuffer;                  /* +0x70 */
    UCHAR              _pad3[0x40];                 /* +0x78..+0xB7 */
    PIO_STACK_LOCATION CurrentStackLocation;        /* +0xB8 */
} IRP, *PIRP;
_Static_assert(offsetof(IRP, IoStatus)             == 0x30, "IRP.IoStatus");
_Static_assert(offsetof(IRP, Cancel)               == 0x44, "IRP.Cancel");
_Static_assert(offsetof(IRP, CancelIrql)           == 0x45, "IRP.CancelIrql");
_Static_assert(offsetof(IRP, CancelRoutine)        == 0x68, "IRP.CancelRoutine");
_Static_assert(offsetof(IRP, UserBuffer)           == 0x70, "IRP.UserBuffer");
_Static_assert(offsetof(IRP, CurrentStackLocation) == 0xB8, "IRP.CurrentStackLocation");

/* Verified from hidusb.sys DriverEntry (sp+0x18..0x34) */
typedef struct _HID_MINIDRIVER_REGISTRATION {
    ULONG           Revision;                       /* +0x00 */
    ULONG           _pad0;                          /* +0x04 */
    PDRIVER_OBJECT  DriverObject;                   /* +0x08 */
    PUNICODE_STRING RegistryPath;                   /* +0x10 */
    ULONG           DeviceExtensionSize;            /* +0x18 */
    BOOLEAN         DevicesArePolled;               /* +0x1C */
    UCHAR           Reserved[3];                    /* +0x1D */
} HID_MINIDRIVER_REGISTRATION, *PHID_MINIDRIVER_REGISTRATION;
_Static_assert(sizeof(HID_MINIDRIVER_REGISTRATION) == 0x20, "HID_MINIDRIVER_REGISTRATION size");
_Static_assert(offsetof(HID_MINIDRIVER_REGISTRATION, DeviceExtensionSize) == 0x18, "DeviceExtensionSize");
_Static_assert(offsetof(HID_MINIDRIVER_REGISTRATION, DevicesArePolled)    == 0x1C, "DevicesArePolled");

/* Verified from hidusb.sys: NextDeviceObject=+0x08, MiniDeviceExtension=+0x10 */
typedef struct _HID_DEVICE_EXTENSION {
    PDEVICE_OBJECT PhysicalDeviceObject;            /* +0x00 */
    PDEVICE_OBJECT NextDeviceObject;                /* +0x08 */
    PVOID          MiniDeviceExtension;             /* +0x10 */
} HID_DEVICE_EXTENSION, *PHID_DEVICE_EXTENSION;

#pragma pack(push, 1)
typedef struct _HID_DESCRIPTOR {
    UCHAR  bLength;
    UCHAR  bDescriptorType;
    USHORT bcdHID;
    UCHAR  bCountry;
    UCHAR  bNumDescriptors;
    struct {
        UCHAR  bReportType;
        USHORT wReportLength;
    } DescriptorList[1];
} HID_DESCRIPTOR, *PHID_DESCRIPTOR;
#pragma pack(pop)
_Static_assert(sizeof(HID_DESCRIPTOR) == 9, "HID_DESCRIPTOR size");

/* Verified from hidusb.sys 0x14000f0dc..0x14000f114 */
typedef struct _HID_DEVICE_ATTRIBUTES {
    ULONG  Size;
    USHORT VendorID;
    USHORT ProductID;
    USHORT VersionNumber;
    USHORT Reserved[11];
} HID_DEVICE_ATTRIBUTES, *PHID_DEVICE_ATTRIBUTES;
_Static_assert(sizeof(HID_DEVICE_ATTRIBUTES) == 0x20, "HID_DEVICE_ATTRIBUTES size");

/* Verified from hidusb.sys 0x1400026e8..0x14000271c */
typedef struct _HID_XFER_PACKET {
    PUCHAR reportBuffer;                            /* +0x00 */
    ULONG  reportBufferLen;                         /* +0x08 */
    UCHAR  reportId;                                /* +0x0C */
    UCHAR  _pad[3];
} HID_XFER_PACKET, *PHID_XFER_PACKET;
_Static_assert(offsetof(HID_XFER_PACKET, reportBufferLen) == 0x08, "HID_XFER_PACKET.reportBufferLen");
_Static_assert(offsetof(HID_XFER_PACKET, reportId)        == 0x0C, "HID_XFER_PACKET.reportId");

/* Kernel imports from ntoskrnl.exe */
NTKERNELAPI PVOID    MmMapIoSpaceEx(PHYSICAL_ADDRESS PhysicalAddress, SIZE_T NumberOfBytes, ULONG Protect);
NTKERNELAPI VOID     MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
NTKERNELAPI PVOID    MmAllocateContiguousMemorySpecifyCache(SIZE_T NumberOfBytes, PHYSICAL_ADDRESS LowestAcceptableAddress, PHYSICAL_ADDRESS HighestAcceptableAddress, PHYSICAL_ADDRESS BoundaryAddressMultiple, ULONG CacheType);
NTKERNELAPI VOID     MmFreeContiguousMemory(PVOID BaseAddress);
NTKERNELAPI VOID     MmFreeContiguousMemorySpecifyCache(PVOID BaseAddress, SIZE_T NumberOfBytes, ULONG CacheType);
NTKERNELAPI PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID BaseAddress);

NTKERNELAPI VOID     KeStallExecutionProcessor(ULONG MicroSeconds);
NTKERNELAPI NTSTATUS KeDelayExecutionThread(CCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Interval);
NTKERNELAPI VOID     KeInitializeSpinLock(PKSPIN_LOCK SpinLock);
NTKERNELAPI KIRQL    KeAcquireSpinLockRaiseToDpc(PKSPIN_LOCK SpinLock);
NTKERNELAPI VOID     KeReleaseSpinLock(PKSPIN_LOCK SpinLock, KIRQL NewIrql);
typedef struct _GUID {
    ULONG  Data1;
    USHORT Data2;
    USHORT Data3;
    UCHAR  Data4[8];
} GUID, *PGUID;
typedef const GUID *LPCGUID;
typedef NTSTATUS (*PPOWER_SETTING_CALLBACK)(LPCGUID SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context);

NTKERNELAPI VOID     KeInitializeEvent(PKEVENT Event, ULONG Type, BOOLEAN State);
NTKERNELAPI LONG     KeSetEvent(PKEVENT Event, LONG Increment, BOOLEAN Wait);
NTKERNELAPI VOID     KeClearEvent(PKEVENT Event);
NTKERNELAPI NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG WaitReason, CCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout);
NTKERNELAPI NTSTATUS KeWaitForMultipleObjects(ULONG Count, PVOID Object[], ULONG WaitType, ULONG WaitReason, CCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout, PVOID WaitBlockArray);
NTKERNELAPI LARGE_INTEGER KeQueryPerformanceCounter(PLARGE_INTEGER PerformanceFrequency);
NTKERNELAPI PVOID    KeGetCurrentThread(VOID);
NTKERNELAPI LONG     KeSetPriorityThread(PVOID Thread, LONG Priority);
NTKERNELAPI PEX_TIMER ExAllocateTimer(PEXT_CALLBACK Callback, PVOID CallbackContext, ULONG Attributes);
NTKERNELAPI BOOLEAN  ExSetTimer(PEX_TIMER Timer, LONGLONG DueTime, LONGLONG Period, PEXT_SET_PARAMETERS Parameters);
NTKERNELAPI BOOLEAN  ExCancelTimer(PEX_TIMER Timer, PVOID Parameters);
NTKERNELAPI BOOLEAN  ExDeleteTimer(PEX_TIMER Timer, BOOLEAN Cancel, BOOLEAN Wait, PVOID Parameters);
NTKERNELAPI NTSTATUS PoRegisterPowerSettingCallback(PDEVICE_OBJECT DeviceObject, LPCGUID SettingGuid, PPOWER_SETTING_CALLBACK Callback, PVOID Context, PVOID *Handle);
NTKERNELAPI NTSTATUS PoUnregisterPowerSettingCallback(PVOID Handle);
NTKERNELAPI NTSTATUS ExCreateCallback(PVOID *CallbackObject, POBJECT_ATTRIBUTES ObjectAttributes, BOOLEAN Create, BOOLEAN AllowMultipleCallbacks);
NTKERNELAPI VOID     ExNotifyCallback(PVOID CallbackObject, PVOID Argument1, PVOID Argument2);

NTKERNELAPI ULONG    ExSetTimerResolution(ULONG DesiredTime, BOOLEAN SetResolution);
NTKERNELAPI NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, PKSTART_ROUTINE StartRoutine, PVOID StartContext);
NTKERNELAPI NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
NTKERNELAPI NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, CCHAR AccessMode, PVOID *Object, PVOID HandleInformation);
NTKERNELAPI VOID     ObfDereferenceObject(PVOID Object);
NTKERNELAPI NTSTATUS ZwClose(HANDLE Handle);
NTKERNELAPI NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, PIO_STATUS_BLOCK IoStatusBlock, PLARGE_INTEGER AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
NTKERNELAPI NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PIO_STATUS_BLOCK IoStatusBlock, PVOID Buffer, ULONG Length, PLARGE_INTEGER ByteOffset, PULONG Key);

NTKERNELAPI VOID     IofCompleteRequest(PIRP Irp, CCHAR PriorityBoost);
NTKERNELAPI NTSTATUS IofCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp);
NTKERNELAPI VOID     IoReleaseCancelSpinLock(KIRQL Irql);
NTKERNELAPI VOID     PoStartNextPowerIrp(PIRP Irp);
NTKERNELAPI NTSTATUS PoCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp);

NTKERNELAPI VOID     RtlInitUnicodeString(PUNICODE_STRING DestinationString, PCWSTR SourceString);
NTKERNELAPI ULONG    DbgPrintEx(ULONG ComponentId, ULONG Level, PCSTR Format, ...);

/* hidclass.sys import */
NTKERNELAPI NTSTATUS HidRegisterMinidriver(PHID_MINIDRIVER_REGISTRATION MinidriverRegistration);

/* Inline helpers (verified against hidusb.sys disassembly) */
FORCEINLINE PIO_STACK_LOCATION IoGetCurrentIrpStackLocation(PIRP Irp) {
    return Irp->CurrentStackLocation;
}

FORCEINLINE PIO_STACK_LOCATION IoGetNextIrpStackLocation(PIRP Irp) {
    return Irp->CurrentStackLocation - 1;
}

FORCEINLINE VOID IoMarkIrpPending(PIRP Irp) {
    Irp->CurrentStackLocation->Control |= SL_PENDING_RETURNED;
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

FORCEINLINE PDRIVER_CANCEL IoSetCancelRoutine(PIRP Irp, PDRIVER_CANCEL CancelRoutine) {
    return (PDRIVER_CANCEL)__atomic_exchange_n((void **)&Irp->CancelRoutine, (void *)CancelRoutine, __ATOMIC_SEQ_CST);
}

FORCEINLINE VOID KeMemoryBarrier(VOID) {
    __asm__ __volatile__("dmb sy" ::: "memory");
}

FORCEINLINE ULONG ReadReg32(volatile ULONG *Addr) {
    ULONG v = *Addr;
    __asm__ __volatile__("dmb ld" ::: "memory");
    return v;
}

FORCEINLINE VOID WriteReg32(volatile ULONG *Addr, ULONG Val) {
    __asm__ __volatile__("dmb st" ::: "memory");
    *Addr = Val;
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
