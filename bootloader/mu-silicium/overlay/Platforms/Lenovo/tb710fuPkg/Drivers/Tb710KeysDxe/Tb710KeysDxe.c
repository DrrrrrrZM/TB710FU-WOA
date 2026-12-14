/** @file
  Tb710KeysDxe - TB710FU physical buttons -> UEFI SimpleTextInput.

  Polls the PMK8550 PON (pwrkey/resin) and PM8550 GPIO6 (volume up) through the
  SPMI PMIC arbiter observer (read-only), then injects UEFI keys so the Mu boot
  menu / UEFI Shell can be navigated without an external keyboard.

  PON  (SID0, PPID 0x013, RT_STS 0x10): bit7 = power, bit6 = volume down (1 = pressed)
  PM8550 (SID1, PPID 0x18D, RT_STS 0x10): bit0 = volume up (0 = pressed)

  Copyright (c) 2026 TB710FU WoA bring-up.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/DebugLib.h>
#include <Library/BaseMemoryLib.h>

#include <Protocol/SimpleTextIn.h>
#include <Protocol/DevicePath.h>

#define SPMI_CORE    0x0C400000ULL
#define SPMI_OBSRVR  0x0C440000ULL
#define PPID_PON     0x013U
#define PPID_VOLUP   0x18DU
#define REG_RT_STS   0x10U

#define DEBOUNCE_TICKS 2U
#define KEY_QUEUE_MAX  8U


typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} TB_KEY_DEVPATH;

STATIC CONST EFI_GUID mKeyVendorGuid = {
  0x8f2a6c1d, 0x3b47, 0x4e29, { 0x9a, 0x61, 0x7e, 0x4d, 0x2b, 0x0c, 0x1a, 0x55 }
};

STATIC TB_KEY_DEVPATH mDevPath = {
  { { HARDWARE_DEVICE_PATH, HW_VENDOR_DP,
      { (UINT8)sizeof (VENDOR_DEVICE_PATH), 0 }, }, { 0 } },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE,
    { (UINT8)sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC EFI_HANDLE                            mHandle;
STATIC EFI_EVENT                             mTimerEvent;
STATIC EFI_EVENT                             mWaitEvent;
STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL        mInput;

STATIC UINT32  mPonApid  = 0xFFFFFFFFU;
STATIC UINT32  mVolApid  = 0xFFFFFFFFU;
STATIC UINT8   mStable[3];
STATIC UINT8   mCand[3];
STATIC UINT8   mTicks[3];

STATIC EFI_INPUT_KEY  mQueue[KEY_QUEUE_MAX];
STATIC UINTN          mQueueHead;
STATIC UINTN          mQueueCount;

STATIC
UINT32
SpmiFindApid (
  IN UINT32  Ppid
  )
{
  UINT32  Apid;
  UINT32  Ver;

  Ver = *(volatile UINT32 *)(UINTN)SPMI_CORE;
  if ((Ver & 0xF0000000U) != 0x70000000U) {
    return 0xFFFFFFFFU;
  }
  for (Apid = 0; Apid < 1024U; Apid++) {
    UINT32  V = *(volatile UINT32 *)(UINTN)(SPMI_CORE + 0x2000ULL + 4ULL * Apid);
    if ((V != 0U) && (((V >> 8) & 0xFFFU) == Ppid)) {
      return Apid;
    }
  }
  return 0xFFFFFFFFU;
}

STATIC
BOOLEAN
SpmiObsRead (
  IN  UINT32  Apid,
  IN  UINT8   RegOff,
  OUT UINT8   *OutVal
  )
{
  UINT64  Obs;
  UINT32  St = 0;
  UINT32  i;

  if (Apid == 0xFFFFFFFFU) {
    return FALSE;
  }
  Obs = SPMI_OBSRVR + 0x20ULL * Apid;
  *(volatile UINT32 *)(UINTN)(Obs + 0x04U) = 0;
  __asm__ __volatile__ ("dsb sy" ::: "memory");
  *(volatile UINT32 *)(UINTN)(Obs + 0x00U) = (1U << 27) | ((UINT32)RegOff << 4);
  __asm__ __volatile__ ("dsb sy" ::: "memory");
  for (i = 0; i < 1000U; i++) {
    St = *(volatile UINT32 *)(UINTN)(Obs + 0x08U);
    if ((St & 1U) != 0U) {
      break;
    }
    gBS->Stall (1);
  }
  if (((St & 1U) == 0U) || ((St & 0x0EU) != 0U)) {
    return FALSE;
  }
  *OutVal = (UINT8)(*(volatile UINT32 *)(UINTN)(Obs + 0x18U) & 0xFFU);
  return TRUE;
}

STATIC
VOID
QueueKey (
  IN EFI_INPUT_KEY  *Key
  )
{
  if (mQueueCount >= KEY_QUEUE_MAX) {
    return;
  }
  mQueue[(mQueueHead + mQueueCount) % KEY_QUEUE_MAX] = *Key;
  mQueueCount++;
  if (mWaitEvent != NULL) {
    gBS->SignalEvent (mWaitEvent);
  }
}

STATIC
VOID
ReadRawButtons (
  OUT UINT8  Raw[3]
  )
{
  UINT8    Pon = 0;
  UINT8    Gpio = 0;
  BOOLEAN  OkPon;
  BOOLEAN  OkGpio;

  Raw[0] = mStable[0];
  Raw[1] = mStable[1];
  Raw[2] = mStable[2];

  OkPon  = SpmiObsRead (mPonApid, REG_RT_STS, &Pon);
  OkGpio = SpmiObsRead (mVolApid, REG_RT_STS, &Gpio);
  if (OkGpio) {
    Raw[0] = ((Gpio & 0x01U) == 0U) ? 1U : 0U; /* volume up, active-low */
  }
  if (OkPon) {
    Raw[1] = ((Pon & 0x40U) != 0U) ? 1U : 0U;  /* volume down (resin) */
    Raw[2] = ((Pon & 0x80U) != 0U) ? 1U : 0U;  /* power (pwrkey) */
  }
}

STATIC
VOID
EmitKey (
  IN UINTN  Index
  )
{
  EFI_INPUT_KEY  Key;

  ZeroMem (&Key, sizeof (Key));
  if (Index == 0U) {
    Key.ScanCode = SCAN_UP;
  } else if (Index == 1U) {
    Key.ScanCode = SCAN_DOWN;
  } else {
    Key.UnicodeChar = 0x000D; /* Enter = select */
  }
  QueueKey (&Key);
}

STATIC
VOID
EFIAPI
TbKeyTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT8  Raw[3];
  UINTN  i;

  (void)Event;
  (void)Context;

  ReadRawButtons (Raw);
  for (i = 0; i < 3U; i++) {
    if (Raw[i] == mStable[i]) {
      mCand[i]  = Raw[i];
      mTicks[i] = 0;
      continue;
    }
    if (Raw[i] == mCand[i]) {
      mTicks[i]++;
    } else {
      mCand[i]  = Raw[i];
      mTicks[i] = 1;
    }
    if (mTicks[i] >= DEBOUNCE_TICKS) {
      mStable[i] = Raw[i];
      mTicks[i]  = 0;
      if (mStable[i] != 0U) {
        EmitKey (i);
      }
    }
  }
}

STATIC
EFI_STATUS
EFIAPI
TbInputReset (
  IN EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  )
{
  EFI_TPL  OldTpl;

  (void)This;
  (void)ExtendedVerification;
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  mQueueHead  = 0;
  mQueueCount = 0;
  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
TbInputReadKey (
  IN  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  OUT EFI_INPUT_KEY                   *Key
  )
{
  EFI_TPL  OldTpl;

  (void)This;
  if (Key == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  if (mQueueCount == 0U) {
    gBS->RestoreTPL (OldTpl);
    return EFI_NOT_READY;
  }
  *Key       = mQueue[mQueueHead];
  mQueueHead = (mQueueHead + 1U) % KEY_QUEUE_MAX;
  mQueueCount--;
  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
TbKeyWaitNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  (void)Event;
  (void)Context;
}

EFI_STATUS
EFIAPI
Tb710KeysDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINT8       Raw[3];
  UINTN       i;

  (void)ImageHandle;
  (void)SystemTable;

  mPonApid = SpmiFindApid (PPID_PON);
  mVolApid = SpmiFindApid (PPID_VOLUP);
  DEBUG ((
    DEBUG_ERROR,
    "[TB-KEYS] PON apid=%u volup apid=%u (0xFFFFFFFF = not found)\n",
    mPonApid, mVolApid
    ));
  if ((mPonApid == 0xFFFFFFFFU) && (mVolApid == 0xFFFFFFFFU)) {
    return EFI_SUCCESS;
  }

  CopyMem (&mDevPath.Vendor.Guid, &mKeyVendorGuid, sizeof (EFI_GUID));
  mInput.Reset         = TbInputReset;
  mInput.ReadKeyStroke = TbInputReadKey;
  mInput.WaitForKey    = NULL;

  Status = gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_CALLBACK, TbKeyWaitNotify, NULL, &mWaitEvent);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  mInput.WaitForKey = mWaitEvent;

  /* Initial state without synthetic key edges (the power-on key may be held) */
  ReadRawButtons (Raw);
  for (i = 0; i < 3U; i++) {
    mStable[i] = Raw[i];
    mCand[i]   = Raw[i];
    mTicks[i]  = 0;
  }

  Status = gBS->CreateEvent (EVT_TIMER, TPL_CALLBACK, TbKeyTimer, NULL, &mTimerEvent);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->SetTimer (mTimerEvent, TimerPeriodic, 500000U); /* 50 ms */
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &mHandle,
                  &gEfiDevicePathProtocolGuid, &mDevPath,
                  &gEfiSimpleTextInProtocolGuid, &mInput,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }
  /* Let ConSplitter pick the new console device up immediately. */
  (void)gBS->ConnectController (mHandle, NULL, NULL, TRUE);
  return EFI_SUCCESS;
}
