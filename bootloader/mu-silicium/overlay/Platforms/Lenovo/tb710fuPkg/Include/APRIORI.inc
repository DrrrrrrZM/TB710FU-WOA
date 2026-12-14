##
# tb710fu Phase 2A — APRIORI order (matching giuliaPkg SM8650 up through UFS + FAT + BDS)
##

APRIORI DXE {
  INF MdeModulePkg/Core/Dxe/DxeMain.inf
  INF MdeModulePkg/Universal/PCD/Dxe/Pcd.inf
  INF QcomPkg/Drivers/IortDtDxe/IortDtDxe.inf

  # dbg59: re-enable EnvDxeEnhanced (provides DTBExtnProtocol for HALIOMMU & UFSDxe)
  INF Binaries/tb710fu/EnvDxeEnhanced/EnvDxeEnhanced.inf

  INF MdeModulePkg/Universal/ReportStatusCodeRouter/RuntimeDxe/ReportStatusCodeRouterRuntimeDxe.inf
  INF MdeModulePkg/Universal/StatusCodeHandler/RuntimeDxe/StatusCodeHandlerRuntimeDxe.inf
  INF MdeModulePkg/Core/RuntimeDxe/RuntimeDxe.inf
  INF ArmPkg/Drivers/CpuDxe/CpuDxe.inf
  INF ArmPkg/Drivers/ArmGicDxe/ArmGicDxe.inf
  INF EmbeddedPkg/MetronomeDxe/MetronomeDxe.inf
  INF ArmPkg/Drivers/TimerDxe/TimerDxe.inf

  INF Binaries/tb710fu/SmemDxe/SmemDxe.inf
  INF Binaries/tb710fu/DALSys/DALSys.inf
  INF Binaries/tb710fu/HWIODxeDriver/HWIODxeDriver.inf
  INF Binaries/tb710fu/ChipInfo/ChipInfo.inf
  INF Binaries/tb710fu/PlatformInfoDxeDriver/PlatformInfoDxeDriver.inf
  INF Binaries/tb710fu/HALIOMMU/HALIOMMU.inf
  INF Binaries/tb710fu/ULogDxe/ULogDxe.inf
  # dbg47: drop non-UFS Qcom DXEs
  INF Binaries/tb710fu/IPCCDxe/IPCCDxe.inf  # dbg61: restore dbg46 working UFS stack
  INF Binaries/tb710fu/Smp2pDxe/Smp2pDxe.inf  # dbg61: restore dbg46 working UFS stack
  INF Binaries/tb710fu/SSRDxe/SSRDxe.inf  # dbg61: restore dbg46 working UFS stack
  # dbg67: disable VcsDxe (manages mmcx.lvl /vcs/vdd_mm; neither ClockDxe nor UFSDxe hard-requires VcsDxe)
  INF Binaries/tb710fu/CmdDbDxe/CmdDbDxe.inf
  INF Binaries/tb710fu/PwrUtilsDxe/PwrUtilsDxe.inf
  INF Binaries/tb710fu/NpaDxe/NpaDxe.inf
  INF Binaries/tb710fu/RpmhDxe/RpmhDxe.inf
  # INF Binaries/tb710fu/VcsDxe/VcsDxe.inf
  INF Binaries/tb710fu/ClockDxe/ClockDxe.inf
  INF SiliciumPkg/Drivers/SimpleFbDxe/SimpleFbDxe.inf
  # INF Binaries/tb710fu/ICBDxe/ICBDxe.inf
  # dbg47: drop non-UFS Qcom DXEs
  INF Binaries/tb710fu/ShmBridgeDxeLA/ShmBridgeDxeLA.inf  # dbg56: re-enabled (storage, no Group B)
  INF Binaries/tb710fu/ScmDxeCompat/ScmDxeCompat.inf  # dbg56: re-enabled (storage, no Group B)
  INF Binaries/tb710fu/DALTLMM/DALTLMM.inf  # dbg60: UFS GPIO/reset support
  INF Binaries/tb710fu/I2C/I2C.inf  # dbg61: restore dbg46 working UFS stack
  INF Binaries/tb710fu/SPMI/SPMI.inf  # dbg61: restore dbg46 working UFS stack

  INF MdeModulePkg/Universal/ResetSystemRuntimeDxe/ResetSystemRuntimeDxe.inf

  # dbg43: PmicDxe disabled (SPMI 0x0C77C008 external abort)
  # INF Binaries/tb710fu/PmicDxe/PmicDxe.inf
  INF Binaries/tb710fu/DiskIoDxe/DiskIoDxe.inf
  INF Binaries/tb710fu/PartitionDxe/PartitionDxe.inf

  INF MdeModulePkg/Universal/Disk/UnicodeCollation/EnglishDxe/EnglishDxe.inf

  # dbg48: UFSDxe disabled while bisecting Group A vs Group B
  INF Binaries/tb710fu/UFSDxe/UFSDxe.inf  # dbg56: re-enabled (storage, no Group B)

  INF FatPkg/EnhancedFatDxe/Fat.inf

  INF MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf

  # Plan B (2026-12-10): re-enable DDRInfoDxe in APRIORI (matches giuliaPkg)
  INF Binaries/tb710fu/DDRInfoDxe/DDRInfoDxe.inf

  INF MdeModulePkg/Universal/WatchdogTimerDxe/WatchdogTimer.inf
  INF MdeModulePkg/Universal/SecurityStubDxe/SecurityStubDxe.inf
  INF EmbeddedPkg/EmbeddedMonotonicCounter/EmbeddedMonotonicCounter.inf
  INF EmbeddedPkg/RealTimeClockRuntimeDxe/RealTimeClockRuntimeDxe.inf
  INF MdeModulePkg/Universal/PrintDxe/PrintDxe.inf
  INF MdeModulePkg/Universal/DevicePathDxe/DevicePathDxe.inf
  INF MdeModulePkg/Universal/CapsuleRuntimeDxe/CapsuleRuntimeDxe.inf
  INF MdeModulePkg/Universal/HiiDatabaseDxe/HiiDatabaseDxe.inf

  # dbg83: USB Host stack deliberately NOT in APRIORI — let DXE Core
  # schedule by DEPEX. dbg82 force-order here caused 900e. See DXE.inc.

  # Physical volume/power buttons -> SimpleTextInput for the Mu menu/Shell.
  INF Platforms/Lenovo/tb710fuPkg/Drivers/Tb710KeysDxe/Tb710KeysDxe.inf

  INF MdeModulePkg/Universal/BdsDxe/BdsDxe.inf

  # dbg65: SimpleFbDxe moved right after ClockDxe above

  INF EmbeddedPkg/SimpleTextInOutSerial/SimpleTextInOutSerial.inf
  INF MdeModulePkg/Universal/Console/ConPlatformDxe/ConPlatformDxe.inf
  INF MdeModulePkg/Universal/Console/ConSplitterDxe/ConSplitterDxe.inf
  INF MdeModulePkg/Universal/Console/GraphicsConsoleDxe/GraphicsConsoleDxe.inf

  # dbg44: RscDxe disabled
  # INF Binaries/tb710fu/RscDxe/RscDxe.inf
}
