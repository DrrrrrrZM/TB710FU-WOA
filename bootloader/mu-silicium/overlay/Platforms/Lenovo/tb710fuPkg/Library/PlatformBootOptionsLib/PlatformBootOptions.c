/**
  tb710fu (SM8650) — Phase 2.0: keep the platform alive at the UEFI Shell.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/DebugLib.h>
#include <Library/PlatformBootOptionsLib.h>
#include <Library/MemoryAllocationLib.h>

//
// UEFI Shell application GUID (gUefiShellFileGuid, ShellPkg.dec)
//
STATIC EFI_GUID mUefiShellFileGuid = {
  0x7c04a583,
  0x9e3e,
  0x4f1c,
  {
    0xad,
    0x65,
    0xe0,
    0x52,
    0x68,
    0xd0,
    0xb4,
    0xd1
  }
};

VOID
GetPlatformBootOptions (
  OUT EFI_PLATFORM_BOOT_OPTION **BootOption,
  OUT UINT8                     *BootOptionCount)
{
  EFI_PLATFORM_BOOT_OPTION *LocalBootOption      = NULL;
  UINT8                     LocalBootOptionCount = 0;

  // Allocate Memory
  LocalBootOption = AllocateZeroPool (sizeof (EFI_PLATFORM_BOOT_OPTION));
  if (LocalBootOption == NULL) {
    DEBUG ((EFI_D_ERROR, "%a: Failed to Allocate Memory for Boot Options!\n", __FUNCTION__));
    goto exit;
  }

  // Add UEFI Shell Boot Option (visible + active so BDS boots it on timeout)
  LocalBootOption[0].AppName       = L"UEFI Shell";
  LocalBootOption[0].AppGuid       = &mUefiShellFileGuid;
  LocalBootOption[0].LoadAttribute = LOAD_OPTION_ACTIVE;

  // Set Boot Option Count
  LocalBootOptionCount = 1;

exit:
  // Pass Data
  *BootOption      = LocalBootOption;
  *BootOptionCount = LocalBootOptionCount;
}
