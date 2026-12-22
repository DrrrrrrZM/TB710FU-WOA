/*
 * Small compatibility layer for the reused T2d hardware/protocol sources.
 *
 * The old WDM/HID-miniport build was freestanding and used work/T2d/.../
 * wdm_arm64.h.  This KMDF/VHF build uses the real WDK headers instead; only
 * the two MMIO helpers need spelling differences (READ/WRITE_REGISTER_ULONG
 * instead of a local volatile load/store plus barrier).
 */
#ifndef POGO_COMPAT_H
#define POGO_COMPAT_H

#ifdef POGO_HOST_TEST
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint8_t UCHAR, BOOLEAN;
typedef uint16_t USHORT;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int32_t NTSTATUS;
typedef void VOID, *PVOID;
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#define STATUS_SUCCESS ((NTSTATUS)0x00000000L)
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#define STATUS_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023L)
#define STATUS_INVALID_BUFFER_SIZE ((NTSTATUS)0xC0000206L)
#else
#include <ntddk.h>

static __forceinline ULONG ReadReg32(volatile ULONG *Addr)
{
    return READ_REGISTER_ULONG((PVOID)Addr);
}

static __forceinline VOID WriteReg32(volatile ULONG *Addr, ULONG Val)
{
    WRITE_REGISTER_ULONG((PVOID)Addr, Val);
}
#endif /* POGO_HOST_TEST */

#endif /* POGO_COMPAT_H */
