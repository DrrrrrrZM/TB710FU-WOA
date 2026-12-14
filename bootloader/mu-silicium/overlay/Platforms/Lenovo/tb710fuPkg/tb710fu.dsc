##
#
#  Lenovo tb710fu (SM8650) — Project Silicium platform package (Phase 1, pure open source)
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
#
##

################################################################################
#
# Defines Section - statements that will be processed to create a Makefile.
#
################################################################################
[Defines]
  PLATFORM_NAME                  = tb710fu
  PLATFORM_GUID                  = 03567E11-6F56-4A5D-BC7A-10716350E9DD
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/tb710fuPkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = tb710fuPkg/tb710fu.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 0
  ENABLE_ACPI                    = 1
  ENABLE_UEFI_SHELL              = 1

  #
  # 0 = SM8650-AA
  # 1 = SM8650-Q-AA
  # 2 = SM8650-AB
  # 3 = SM8650-Q-AB
  # 4 = SM8650-AC
  #
  SOC_TYPE                       = 2

!include LanaiPkg/LanaiPkg.dsc.inc

[PcdsFixedAtBuild]
  #
  # dbg37: headless tablet has no hardware keyboard — timeout=0 bypasses BdsWait
  # countdown loop entirely and boots registered boot option / Shell immediately.
  # dbg39: restored to 3 — timer IRQ is proven working (dbg36-r1: 10.001ms
  # precision) and dbg38 removed the WFI/CpuSleep APSS-collapse path, so the
  # BdsWait loop's BdsWaitForSingleEvent(1s) is now a real timer wait.
  # WaitCallback(3->2->1->0) on screen directly validates
  # WaitForEvent/CoreTimerTick; a hang there pins the fault to the event
  # machinery instead of MsBootPolicy's USB retry path.
  #
  gEfiMdePkgTokenSpaceGuid.PcdPlatformBootTimeOut|0

  #
  # DDR Memory
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000

  #
  # UEFI Stack
  #
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xA760D000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  #
  # SMBIOS
  #
  # Override LanaiPkg's 8 to match the 6 active cores exposed in APIC.aml/DSDT.dsl
  gArmPlatformTokenSpaceGuid.PcdCoreCount|6
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Lenovo"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"tb710fu"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"TB710FU"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"TB710FU"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"TB710FU"

  #
  # Simple Frame Buffer (tb710fu: 3200x2000x32)
  #
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|3200
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2000
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  #
  # Platform PEI
  #
  gQcomPkgTokenSpaceGuid.PcdPlatformType|"LA"

!if $(ENABLE_ACPI) == 1
  #
  # ACPI tables installed by AcpiPlatformDxe from this FFS file (see tb710fu.fdf)
  # GUID: 64C6FC75-1B71-41F6-9711-66CE60EE8ED8
  #
  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiTableStorageFile|{ 0x75, 0xFC, 0xC6, 0x64, 0x71, 0x1B, 0xF6, 0x41, 0x97, 0x11, 0x66, 0xCE, 0x60, 0xEE, 0x8E, 0xD8 }
!endif

[LibraryClasses]
  #
  # Quiet boot logo: suppress top SecureBoot/DeviceState color banner
  #
  DisplayDeviceStateLib|MsGraphicsPkg/Library/DisplayDeviceStateLibNull/DisplayDeviceStateLibNull.inf

  #
  # UEFI Shell
  #
  ShellCommandLib|ShellPkg/Library/UefiShellCommandLib/UefiShellCommandLib.inf
  HandleParsingLib|ShellPkg/Library/UefiHandleParsingLib/UefiHandleParsingLib.inf
  ShellLib|ShellPkg/Library/UefiShellLib/UefiShellLib.inf

  #
  # Phase 2.0: register UEFI Shell as an active boot option so BDS boots it
  # on timeout (overrides the QcomPkg "Mass Storage"-only list)
  #
  PlatformBootOptionsLib|tb710fuPkg/Library/PlatformBootOptionsLib/PlatformBootOptionsLib.inf

  #
  # Memory Libraries
  #
  MemoryMapLib|tb710fuPkg/Library/MemoryMapLib/MemoryMapLib.inf

  #
  # QCOM Libraries
  #
  ConfigurationMapLib|tb710fuPkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf

  #
  # dbg69: Ext4Dxe libraries (read WinPE directly from /dev/sda14 userdata ext4)
  #
  OrderedCollectionLib|MdePkg/Library/BaseOrderedCollectionRedBlackTreeLib/BaseOrderedCollectionRedBlackTreeLib.inf
  BaseUcs2Utf8Lib|Ext4Pkg/Library/BaseUcs2Utf8Lib/BaseUcs2Utf8Lib.inf

[Components]
  Ext4Pkg/Ext4Dxe/Ext4Dxe.inf
  Platforms/Lenovo/tb710fuPkg/Drivers/Tb710KeysDxe/Tb710KeysDxe.inf

!if $(ENABLE_UEFI_SHELL) == 1
  #
  # UEFI Shell (P1 smoke test entry point)
  # PcdShellLibAutoInitialize MUST be FALSE for Shell.inf itself, otherwise
  # ShellLibConstructor looks for gEfiShellProtocol before Shell installs it
  # and trips ASSERT_EFI_ERROR (Status = Not Found).
  #
  ShellPkg/Application/Shell/Shell.inf {
    <PcdsFixedAtBuild>
      gEfiShellPkgTokenSpaceGuid.PcdShellLibAutoInitialize|FALSE
    <LibraryClasses>
      BcfgCommandLib|ShellPkg/Library/UefiShellBcfgCommandLib/UefiShellBcfgCommandLib.inf
      NULL|ShellPkg/Library/UefiShellLevel2CommandsLib/UefiShellLevel2CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellLevel1CommandsLib/UefiShellLevel1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellLevel3CommandsLib/UefiShellLevel3CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellDriver1CommandsLib/UefiShellDriver1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellInstall1CommandsLib/UefiShellInstall1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellDebug1CommandsLib/UefiShellDebug1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellAcpiViewCommandLib/UefiShellAcpiViewCommandLib.inf
  }
!endif
!if $(ENABLE_ACPI) == 1
  #
  # ACPI Tables (raw FFS, installed by AcpiPlatformDxe)
  #
  #tb710fu/AcpiTables.inf
!endif
