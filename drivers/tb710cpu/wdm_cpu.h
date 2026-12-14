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

#define TRUE  1
#define FALSE 0
#ifndef NULL
#define NULL  ((void *)0)
#endif

#define FORCEINLINE static inline __attribute__((always_inline))
#define NTKERNELAPI __declspec(dllimport)
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)

#define STATUS_SUCCESS                   ((NTSTATUS)0x00000000L)
#define STATUS_WAIT_0                    ((NTSTATUS)0x00000000L)
#define STATUS_TIMEOUT                   ((NTSTATUS)0x00000102L)
#define STATUS_UNSUCCESSFUL              ((NTSTATUS)0xC0000001L)
#define STATUS_DEVICE_CONFIGURATION_ERROR ((NTSTATUS)0xC0000182L)

#define ALL_PROCESSOR_GROUPS 0xFFFFu

#define PAGE_READWRITE  0x04u
#define PAGE_NOCACHE    0x200u

#define KernelMode           0
#define Executive            0
#define WaitAny              1
#define NotificationEvent    0
#define SynchronizationEvent 1
#define IO_NO_INCREMENT      0

#define KEY_READ                      0x00020019u
#define KeyValuePartialInformation    2u
#define REG_DWORD                     4u

#define GENERIC_WRITE                 0x40000000u
#define SYNCHRONIZE                   0x00100000u
#define THREAD_ALL_ACCESS             0x001FFFFFu
#define FILE_SHARE_READ               0x00000001u
#define FILE_OVERWRITE_IF             0x00000005u
#define FILE_WRITE_THROUGH            0x00000002u
#define FILE_SYNCHRONOUS_IO_NONALERT  0x00000020u
#define FILE_NON_DIRECTORY_FILE       0x00000040u
#define FILE_ATTRIBUTE_NORMAL         0x00000080u
#define OBJ_CASE_INSENSITIVE          0x00000040u
#define OBJ_KERNEL_HANDLE             0x00000200u

#define SystemProcessorPerformanceInformation 8u

typedef struct _GUID {
    ULONG  Data1;
    USHORT Data2;
    USHORT Data3;
    UCHAR  Data4[8];
} GUID, *PGUID;
typedef const GUID *LPCGUID;
_Static_assert(sizeof(GUID) == 16, "GUID size");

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

typedef struct _KEY_VALUE_PARTIAL_INFORMATION {
    ULONG TitleIndex;
    ULONG Type;
    ULONG DataLength;
    UCHAR Data[1];
} KEY_VALUE_PARTIAL_INFORMATION, *PKEY_VALUE_PARTIAL_INFORMATION;

typedef struct _SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION {
    LARGE_INTEGER IdleTime;
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER DpcTime;
    LARGE_INTEGER InterruptTime;
    ULONG         InterruptCount;
    ULONG         Reserved;
} SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION, *PSYSTEM_PROCESSOR_PERFORMANCE_INFORMATION;
_Static_assert(sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION) == 48, "SPPI size");

typedef struct _KEVENT {
    UCHAR Opaque[32];
} KEVENT, *PKEVENT;

struct _DRIVER_OBJECT;
struct _DEVICE_OBJECT;
typedef VOID (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *DriverObject);
typedef VOID (*PKSTART_ROUTINE)(PVOID StartContext);
typedef NTSTATUS (*PPOWER_SETTING_CALLBACK)(LPCGUID SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context);

typedef struct _DRIVER_OBJECT {
    SHORT          Type;                /* +0x00 */
    SHORT          Size;                /* +0x02 */
    ULONG          _pad0;               /* +0x04 */
    PVOID          DeviceObject;        /* +0x08 */
    ULONG          Flags;               /* +0x10 */
    ULONG          _pad1;               /* +0x14 */
    PVOID          DriverStart;         /* +0x18 */
    ULONG          DriverSize;          /* +0x20 */
    ULONG          _pad2;               /* +0x24 */
    PVOID          DriverSection;       /* +0x28 */
    PVOID          DriverExtension;     /* +0x30 */
    UNICODE_STRING DriverName;          /* +0x38 */
    PUNICODE_STRING HardwareDatabase;   /* +0x48 */
    PVOID          FastIoDispatch;      /* +0x50 */
    PVOID          DriverInit;          /* +0x58 */
    PVOID          DriverStartIo;       /* +0x60 */
    PDRIVER_UNLOAD DriverUnload;        /* +0x68 */
    PVOID          MajorFunction[28];   /* +0x70..+0x148 */
} DRIVER_OBJECT, *PDRIVER_OBJECT;
_Static_assert(offsetof(DRIVER_OBJECT, DriverUnload) == 0x68, "DRIVER_OBJECT.DriverUnload");

/* ---- Kernel Imports (ntoskrnl.exe) ---- */
NTKERNELAPI VOID      RtlInitUnicodeString(PUNICODE_STRING Dest, PCWSTR Src);
NTKERNELAPI PVOID     MmMapIoSpaceEx(PHYSICAL_ADDRESS PhysicalAddress, SIZE_T NumberOfBytes, ULONG Protect);
NTKERNELAPI VOID      MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
NTKERNELAPI VOID      KeStallExecutionProcessor(ULONG MicroSeconds);

NTKERNELAPI ULONG     KeQueryActiveProcessorCountEx(USHORT GroupNumber);
NTKERNELAPI KAFFINITY KeSetSystemAffinityThreadEx(KAFFINITY Affinity);
NTKERNELAPI VOID      KeRevertToUserAffinityThreadEx(KAFFINITY Affinity);
NTKERNELAPI NTSTATUS  ZwQuerySystemInformation(ULONG InfoClass, PVOID Buffer, ULONG Length, PULONG ReturnLength);

NTKERNELAPI NTSTATUS  ZwOpenKey(HANDLE *KeyHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes);
NTKERNELAPI NTSTATUS  ZwQueryValueKey(HANDLE KeyHandle, PUNICODE_STRING ValueName, ULONG InfoClass, PVOID Buffer, ULONG Length, PULONG ResultLength);
NTKERNELAPI NTSTATUS  ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, PIO_STATUS_BLOCK IoStatusBlock, PLARGE_INTEGER AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
NTKERNELAPI NTSTATUS  ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PIO_STATUS_BLOCK IoStatusBlock, PVOID Buffer, ULONG Length, PLARGE_INTEGER ByteOffset, PULONG Key);
NTKERNELAPI NTSTATUS  ZwFlushBuffersFile(HANDLE FileHandle, PIO_STATUS_BLOCK IoStatusBlock);
NTKERNELAPI NTSTATUS  ZwClose(HANDLE Handle);

NTKERNELAPI VOID      KeInitializeEvent(PKEVENT Event, ULONG Type, BOOLEAN State);
NTKERNELAPI LONG      KeSetEvent(PKEVENT Event, LONG Increment, BOOLEAN Wait);
NTKERNELAPI VOID      KeClearEvent(PKEVENT Event);
NTKERNELAPI NTSTATUS  KeWaitForSingleObject(PVOID Object, ULONG WaitReason, CCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout);
NTKERNELAPI NTSTATUS  KeWaitForMultipleObjects(ULONG Count, PVOID Object[], ULONG WaitType, ULONG WaitReason, CCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout, PVOID WaitBlockArray);

NTKERNELAPI NTSTATUS  PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, PKSTART_ROUTINE StartRoutine, PVOID StartContext);
NTKERNELAPI NTSTATUS  PsTerminateSystemThread(NTSTATUS ExitStatus);
NTKERNELAPI NTSTATUS  ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, CCHAR AccessMode, PVOID *Object, PVOID HandleInfo);
NTKERNELAPI VOID      ObfDereferenceObject(PVOID Object);
NTKERNELAPI PVOID     KeGetCurrentThread(VOID);
NTKERNELAPI LONG      KeSetPriorityThread(PVOID Thread, LONG Priority);
NTKERNELAPI NTSTATUS  PoRegisterPowerSettingCallback(PVOID DeviceObject, LPCGUID SettingGuid, PPOWER_SETTING_CALLBACK Callback, PVOID Context, PVOID *Handle);
NTKERNELAPI NTSTATUS  PoUnregisterPowerSettingCallback(PVOID Handle);

extern NTKERNELAPI PVOID *PsThreadType;

/* ---- ARM64 Helpers ---- */
FORCEINLINE VOID InitObjAttr(POBJECT_ATTRIBUTES oa, PUNICODE_STRING name, ULONG attrs, HANDLE root) {
    oa->Length = sizeof(OBJECT_ATTRIBUTES);
    oa->_pad0 = 0;
    oa->RootDirectory = root;
    oa->ObjectName = name;
    oa->Attributes = attrs;
    oa->_pad1 = 0;
    oa->SecurityDescriptor = NULL;
    oa->SecurityQualityOfService = NULL;
}

FORCEINLINE ULONG ReadReg32(volatile ULONG *addr) {
    ULONG v;
    __asm__ volatile("ldr %w0, [%1]\n\tdsb ld" : "=r"(v) : "r"(addr) : "memory");
    return v;
}

FORCEINLINE VOID WriteReg32(volatile ULONG *addr, ULONG val) {
    __asm__ volatile("dsb st\n\tstr %w0, [%1]\n\tdsb st" :: "r"(val), "r"(addr) : "memory");
}

FORCEINLINE ULONGLONG ReadMpidrEl1(VOID) {
    ULONGLONG v;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(v));
    return v;
}
