#include <Library/MemoryMapLib.h>

//
// tb710fu (Lenovo, SM8650) memory map.
//
// DDR reserved regions are taken 1:1 from the live device tree
// (sm8650-lenovo-tb710fu.dtb, reserved-memory node) and cross-checked
// against work/woa-winpe/p1/captures/p1-memmap.log.
// UEFI internal regions (FD / stack / heaps) follow the giulia layout
// (same SoC, FD_BASE = 0xA7100000; FD_SIZE = 0x400000 since dbg22).
//
STATIC
EFI_MEMORY_REGION_DESCRIPTOR
gMemoryDescriptor[] = {
  // Name, Address, Length, HobOption, ResourceType, ResourceAttribute, MemoryType, ArmAttribute

  // DDR Reserved Regions (from tb710fu live DTB)
  {"Hyp_Reserved",       0x80000000, 0x00E00000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"CpuSys_Vm",          0x80E00000, 0x00400000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"XBL_DT",             0x81A00000, 0x00040000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"XBL_Ramdump",        0x81A40000, 0x00220000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"AOP_CmdDb",          0x81C60000, 0x00020000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"AOP_TME_UEFI",       0x81C80000, 0x00075000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"SMEM",               0x81D00000, 0x00200000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"ADSP_MHI",           0x81F00000, 0x00020000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"PvmFw",              0x824A0000, 0x00100000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Global_Sync",        0x82600000, 0x00100000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"TZ_Stat",            0x82700000, 0x00100000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"QDSS",               0x82800000, 0x02000000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"QLink_Logging",      0x84800000, 0x00200000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"MPSS_DSM",           0x86B00000, 0x04900000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"MPSS_DSM_2",         0x8B400000, 0x00800000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"MPSS",               0x8BC00000, 0x0F400000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Q6_MPSS_DTB",        0x9B000000, 0x00080000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"IPA_FW",             0x9B080000, 0x00010000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"IPA_GSI",            0x9B090000, 0x0000A000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"GPU_MicroCode",      0x9B09A000, 0x00002000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Lost_Reg_Mem",       0x9B09C000, 0x00004000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"SPSS",               0x9B0A0000, 0x001E0000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"SPU_TZ_Shared",      0x9B280000, 0x00060000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"SPU_Modem_Shared",   0x9B2E0000, 0x00020000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Camera_Reserved",    0x9B300000, 0x00800000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Video_Reserved",     0x9BB00000, 0x00800000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"CVP_Reserved",       0x9C300000, 0x00700000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"CDSP",               0x9CA00000, 0x01400000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Q6_CDSP_DTB",        0x9DE00000, 0x00080000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Q6_ADSP_DTB",        0x9DE80000, 0x00080000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"ADSP_SLPI",          0x9DF00000, 0x04080000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},

  // [P1DBG dbg17] Persistent debug-log slab in the high DRAM bank.
  // Must be in the memory map or the DXE-stage page tables leave it
  // unmapped and every MemLog()/DEBUG() write above 4 GB data-aborts
  // once the MMU is on. Grown from 64 KiB to 128 KiB in dbg17 so the
  // serial/DEBUG text log gets 64 KiB (the old 16 KiB ring kept
  // truncating the DXE driver-load log mid-boot). Layout:
  //   +0x0000          SEC main RAM log (Sec.c MemLog, end-pointer at +0x7FF0)
  //   +0xC000          serial text-log write-pointer sentinel
  //   +0x10000..+0x1FFFF  serial/DEBUG DRAM text log (FrameBufferSerialPortLib)
  // Does not collide with the UEFI image itself (BootShim is loaded at
  // 0x980100000, well above the 0x980020000 slab end). Reserved type
  // keeps it away from the DXE pool allocator so it survives to be read
  // back after a reset.
  {"P1DBG_Log",          0x980000000, 0x00020000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},

  //
  // Plan B (2026-12-10): Dynamic RAM probing via EnvDxeEnhanced (EFI_RAMPARTITION_PROTOCOL)
  // + SiliciumPkg/Drivers/RamManagerDxe.
  // Hardcoded DRAM_High_1..4 entries are removed so both 8 GiB and 12 GiB TB710FU
  // hardware variants automatically expose their full XBL RAM partition table.
  // P1DBG_Log above stays Reserved so RamManagerDxe skips it.
  //

  // XBL carveout between DXE_Heap end (0xD4E00000) and Display_Reserved (0xD5100000)
  // (p1-memmap.log: 0xD4E23000..0xD6A00000 reserved). Guarded explicitly so
  // RamManagerDxe never exposes it as Conventional memory.
  {"XBL_Reserved",       0xD4E00000, 0x00300000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},

  {"Ramoops",            0xAC300000, 0x00100000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"TB_Blackbox_A",      0xB0000000, 0x00100000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
  {"RMTFS",              0xD7C00000, 0x00400000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"TZ_Merged",          0xD8000000, 0x00800000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"HWFence_ShBuf",      0xE6440000, 0x002DD000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"TrustUI_VM",         0xF3800000, 0x04400000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"OEM_VM",             0xF7C00000, 0x04C00000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"LLCC_LPI",           0xFF800000, 0x00600000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},

  // Display / Splash (tb710fu DTB framebuffer@d5100000, 3200x2000x4 = 0x1900000)
  {"Display_Reserved",   0xD5100000, 0x01900000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},
  {"TB_Blackbox_B",      0xD6A00000, 0x00100000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},

  // UEFI Internal Regions (giulia layout, FD_BASE = 0xA7100000)
  {"FD_Reserved",        0xA7000000, 0x00100000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  // dbg22: FD grown 3 MiB -> 4 MiB (FVMAIN uncompressed); UEFI_FD_Reserved
  // shrunk 2 MiB -> 1 MiB so it still ends at 0xA7600000 (Info_Blk untouched).
  {"UEFI_FD",            0xA7100000, 0x00400000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"UEFI_FD_Reserved",   0xA7500000, 0x00100000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"Info_Blk",           0xA7601000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN},
  {"MMU_PageTables",     0xA7602000, 0x00003000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"Log_Buffer",         0xA7605000, 0x00008000, AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN},
  {"UEFI_Stack",         0xA760D000, 0x00040000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"SEC_Heap",           0xA764D000, 0x0008C000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"Sched_Heap",         0xA76D9000, 0x00400000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"FV_Region",          0xA7AD9000, 0x00400000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"UEFI_RESV",          0xA7ED9000, 0x00127000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},

  // Free DDR (explicitly declared; everything not listed here is left untouched)
  // dbg16: split around the Ramoops hole (0xAC300000..0xAC400000 is
  // Ramoops on this board — verified in p1-memmap.log: reserved on both
  // log sides). The old single 0xA8000000+0x10000000 entry swallowed it
  // and EDK2 aborted with "Kernel and Ramoops Overlap!".
  //
  // dbg74: the three entries below used to be "Reserv" (Kernel, Kernel_High,
  // TB_Blackbox_A). Nothing looks them up by name -- only "DXE_Heap" is
  // (Sec.c LocateMemoryRegionByName) -- so we can hand them to DXE as
  // Conventional memory.
  //
  // Why it matters: bootmgfw.efi sums RAM to decide whether it can build the
  // boot.wim ramdisk, but it ABORTS with 0xc0000017 unless a single free run
  // is large enough. FreeMem_1 (0xB0100000) and DXE_Heap (0xB8000000) were
  // contiguous, but 0xA8000000..0xB0100000 above them was EfiReservedMemory,
  // so the largest run was only 589 MiB -- short of the 661 MiB wim.
  // Converting these three turns 0xA8000000..0xD4E00000 into one 716 MiB
  // Conventional run (and with FreeMem_1 contiguous above, ~840 MiB).
  //
  {"Kernel",             0xA8000000, 0x04300000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
  {"Kernel_High",        0xAC400000, 0x03C00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
  {"FreeMem_1",          0xB0100000, 0x07F00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
  // dbg38: XBL reserves 0xD4E23000..0xD6A00000 (verified in p1-memmap.log and
  // U-Boot page tables). Cap DXE_Heap at 0xD4E00000 (length 0x1CE00000) so
  // DxeCore and top-down DXE allocations never land in XBL's carveout.
  {"DXE_Heap",           0xB8000000, 0x1CE00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},

  //
  // dbg73: hand the remaining regular RAM to UEFI.
  //
  // bootmgfw.efi has to map Boot\boot.wim (670 MiB) into memory as a RAMDISK
  // and aborted with 0xc0000017 STATUS_NO_MEMORY because the map above only
  // described ~589 MiB of Conventional memory (FreeMem_1 127 MiB + DXE_Heap
  // 462 MiB). The tb710fu DTB reserved-memory tree lists NEITHER of the two
  // spans below, so Linux treats them as plain System RAM; describing them as
  // Conventional here is consistent, and takes the usable total to ~870 MiB.
  //
  {"FreeMem_2",          0xE1BB0000, 0x04890000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
  {"FreeMem_3",          0xE671D000, 0x0D0E3000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},

  // TZ Apps carve. dbg16: shrunk from 0x1B000000 (ended 0xF3800000) —
  // that swallowed HWFence_ShBuf (0xE6440000..0xE671D000, verified in
  // p1-memmap.log) and EDK2 aborted with
  // "TZApps_Reserved and HWFence_ShBuf Overlap!". Now ends at
  // 0xE1BB0000, where the log shows conventional memory begins
  // (0xE1BB0000..0xE6440000 is regular RAM, left untouched).
  {"TZApps_Reserved",    0xD8800000, 0x093B0000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},

  // Other Memory Regions
  {"IMEM_Base",          0x14680000, 0x0002A000, NoHob,  MMAP_IO, INITIALIZED, Conv,   NS_DEVICE},
  {"IMEM_Cookie_Base",   0x146AA000, 0x00016000, AddDev, MMAP_IO, INITIALIZED, Conv,   NS_DEVICE},

  // Register Regions (SM8650, same as giulia)
  {"IPC_ROUTER_TOP",     0x00400000, 0x00100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"SECURITY_CONTROL",   0x00780000, 0x00007000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"QUP",                0x00800000, 0x00300000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"PRNG_CFG_PRNG",      0x010C0000, 0x0000C000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"CRYPTO0_CRYPTO",     0x01DC0000, 0x00040000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"CLK_TCSR_TCSR_REGS", 0x01F00000, 0x00100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"PERIPH_SS",          0x08800000, 0x00100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"USB",                0x0A600000, 0x00200000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"AOSS",               0x0B000000, 0x04000000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"TLMM",               0x0F000000, 0x01000000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"SMMU",               0x15000000, 0x00200000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"APSS_HM",            0x17000000, 0x02000000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE}
};

VOID
GetMemoryMap (
  OUT EFI_MEMORY_REGION_DESCRIPTOR **MemoryDescriptor,
  OUT UINT8                         *MemoryDescriptorCount)
{
  // Pass Data
  *MemoryDescriptor      = gMemoryDescriptor;
  *MemoryDescriptorCount = ARRAY_SIZE (gMemoryDescriptor);
}
