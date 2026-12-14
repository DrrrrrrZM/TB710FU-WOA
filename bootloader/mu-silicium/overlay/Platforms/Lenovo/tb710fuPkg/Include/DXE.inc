##
# tb710fu Phase 2A — open source core + stock TB710FU Qcom UFS storage stack
# (following giuliaPkg SM8650 reference order).
##

  INF MdeModulePkg/Core/Dxe/DxeMain.inf
  INF MdeModulePkg/Universal/PCD/Dxe/Pcd.inf

  # dbg59: re-enable EnvDxeEnhanced (provides DTBExtnProtocol for HALIOMMU & UFSDxe)
  INF Binaries/tb710fu/EnvDxeEnhanced/EnvDxeEnhanced.inf

  INF MdeModulePkg/Universal/ReportStatusCodeRouter/RuntimeDxe/ReportStatusCodeRouterRuntimeDxe.inf
  INF MdeModulePkg/Universal/StatusCodeHandler/RuntimeDxe/StatusCodeHandlerRuntimeDxe.inf
  INF ArmPkg/Drivers/CpuDxe/CpuDxe.inf
  INF MdeModulePkg/Core/RuntimeDxe/RuntimeDxe.inf
  INF MdeModulePkg/Universal/SecurityStubDxe/SecurityStubDxe.inf

  # dbg47: bisect +20-30s 900e reset — drop non-UFS Qcom DXEs
  INF Binaries/tb710fu/ShmBridgeDxeLA/ShmBridgeDxeLA.inf  # dbg56: re-enabled (storage, no Group B)
  INF Binaries/tb710fu/ScmDxeCompat/ScmDxeCompat.inf  # dbg56: re-enabled (storage, no Group B)

  INF MdeModulePkg/Universal/WatchdogTimerDxe/WatchdogTimer.inf
  INF MdeModulePkg/Universal/CapsuleRuntimeDxe/CapsuleRuntimeDxe.inf
  INF MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf
  INF EmbeddedPkg/EmbeddedMonotonicCounter/EmbeddedMonotonicCounter.inf
  INF MdeModulePkg/Universal/ResetSystemRuntimeDxe/ResetSystemRuntimeDxe.inf
  INF EmbeddedPkg/RealTimeClockRuntimeDxe/RealTimeClockRuntimeDxe.inf
  INF EmbeddedPkg/MetronomeDxe/MetronomeDxe.inf
  INF MdeModulePkg/Universal/HiiDatabaseDxe/HiiDatabaseDxe.inf
  INF ArmPkg/Drivers/ArmGicDxe/ArmGicDxe.inf
  INF ArmPkg/Drivers/TimerDxe/TimerDxe.inf

  INF Binaries/tb710fu/ChipInfo/ChipInfo.inf
  INF Binaries/tb710fu/PlatformInfoDxeDriver/PlatformInfoDxeDriver.inf
  INF Binaries/tb710fu/DALSys/DALSys.inf
  INF Binaries/tb710fu/HALIOMMU/HALIOMMU.inf
  INF Binaries/tb710fu/HWIODxeDriver/HWIODxeDriver.inf
  # dbg47: drop non-UFS Qcom DXE
  INF Binaries/tb710fu/DALTLMM/DALTLMM.inf  # dbg60: UFS GPIO/reset support
  # dbg43: PmicDxe triggers Synchronous External Abort on SPMI 0x0C77C008;
  # UFSDxe uses Clock + NPA/RPMh and does not require PmicDxe.
  # INF Binaries/tb710fu/PmicDxe/PmicDxe.inf

  INF MdeModulePkg/Universal/DevicePathDxe/DevicePathDxe.inf

  INF Binaries/tb710fu/DiskIoDxe/DiskIoDxe.inf
  INF Binaries/tb710fu/PartitionDxe/PartitionDxe.inf

  INF FatPkg/EnhancedFatDxe/Fat.inf
  INF Ext4Pkg/Ext4Dxe/Ext4Dxe.inf
  INF MdeModulePkg/Universal/Disk/UnicodeCollation/EnglishDxe/EnglishDxe.inf

  # dbg94: re-enable VcsDxe + ICBDxe (NOT in APRIORI) so PILProxyDxe has
  # /vcs/vdd_lpi_mx & /icb/arbiter votes for FULL_ADSP while preserving
  # dbg92 APRIORI init order for ClockDxe/SimpleFbDxe/UFSDxe.
  INF Binaries/tb710fu/UFSDxe/UFSDxe.inf
  INF Binaries/tb710fu/CmdDbDxe/CmdDbDxe.inf
  INF Binaries/tb710fu/PwrUtilsDxe/PwrUtilsDxe.inf
  INF Binaries/tb710fu/RpmhDxe/RpmhDxe.inf
  INF Binaries/tb710fu/NpaDxe/NpaDxe.inf
  INF Binaries/tb710fu/ULogDxe/ULogDxe.inf
  INF Binaries/tb710fu/VcsDxe/VcsDxe.inf
  INF Binaries/tb710fu/ClockDxe/ClockDxe.inf
  # dbg47: drop non-UFS Qcom DXE
  INF Binaries/tb710fu/SPMI/SPMI.inf  # dbg61: restore dbg46 working UFS stack
  INF Binaries/tb710fu/ICBDxe/ICBDxe.inf
  INF Binaries/tb710fu/SmemDxe/SmemDxe.inf

  # Physical volume/power buttons -> SimpleTextInput for the Mu menu/Shell.
  INF Platforms/Lenovo/tb710fuPkg/Drivers/Tb710KeysDxe/Tb710KeysDxe.inf

  INF MdeModulePkg/Universal/BdsDxe/BdsDxe.inf

  # dbg87: clean baseline restored (inert UsbInitDxe/XhciDxe/UsbBusDxe/UsbKbDxe
  # from dbg85 removed; MemoryMapLib.c DRAM_High_1..4 & Shell/MassStorage restored).

  # dbg44: RscDxe disabled to prevent idle/WFI watchdog reset
  # INF Binaries/tb710fu/RscDxe/RscDxe.inf

  INF EmbeddedPkg/SimpleTextInOutSerial/SimpleTextInOutSerial.inf
  INF MdeModulePkg/Universal/PrintDxe/PrintDxe.inf
  INF MdeModulePkg/Universal/Console/ConPlatformDxe/ConPlatformDxe.inf
  INF MdeModulePkg/Universal/Console/ConSplitterDxe/ConSplitterDxe.inf
  INF MdeModulePkg/Universal/Console/GraphicsConsoleDxe/GraphicsConsoleDxe.inf

  # dbg47: drop non-UFS Qcom DXEs
  INF Binaries/tb710fu/I2C/I2C.inf  # dbg61: restore dbg46 working UFS stack
  INF Binaries/tb710fu/IPCCDxe/IPCCDxe.inf  # dbg61: restore dbg46 working UFS stack
  INF Binaries/tb710fu/Smp2pDxe/Smp2pDxe.inf  # dbg61: restore dbg46 working UFS stack
  INF Binaries/tb710fu/SSRDxe/SSRDxe.inf  # dbg61: restore dbg46 working UFS stack
  # dbg93: PIL stack for loading FULL_ADSP (EE3) to unlock PM8550B 5V OTG VBUS
  INF Binaries/tb710fu/PILProxyDxe/PILProxyDxe.inf
  INF Binaries/tb710fu/PILDxe/PILDxe.inf
  # Plan B (2026-12-10): re-enable DDRInfoDxe for SMBIOS DDR type/speed/manufacturer
  INF Binaries/tb710fu/DDRInfoDxe/DDRInfoDxe.inf

  INF SiliciumPkg/Drivers/SimpleFbDxe/SimpleFbDxe.inf

!if $(ENABLE_ACPI) == 1
  INF MdeModulePkg/Universal/Acpi/AcpiTableDxe/AcpiTableDxe.inf
  INF MdeModulePkg/Universal/Acpi/AcpiPlatformDxe/AcpiPlatformDxe.inf
!endif

!if $(ENABLE_UEFI_SHELL) == 1
  INF ShellPkg/Application/Shell/Shell.inf
!endif
