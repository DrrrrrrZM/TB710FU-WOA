/** @file
  TB710FU (Lenovo Xiaoxin Pad Pro GT, SM8650) UEFI hardware bring-up helpers
  for Windows 11 ARM64:
    1. Touch SPI4 (GENI QUPv3 Wrap1 SE4 @ 0x00A90000 + SMMU SID 0xA3 + TLMM)
    2. Flag-gated PCIe0 / WCN7850 bring-up (\PCIE_PROBE.TXT or \PCIE_KEEP.TXT
       on the WOA ESP, logging diagnostics to \PCIE_PROBE.LOG).
**/

#ifndef TB710_BRINGUP_H_
#define TB710_BRINGUP_H_

#include <Pi/PiDxeCis.h>
#include <Library/DxeServicesTableLib.h>

#define TB_MMR(a)        (*(volatile UINT32 *)(UINTN)(a))
#define TB_MMW(a, v)     (*(volatile UINT32 *)(UINTN)(a) = (UINT32)(v))

#define TB_GCC_B         0x00100000ULL
#define TB_GCC_QUP_EN    (TB_GCC_B + 0x52008ULL)
#define TB_SE4_B         0x00A90000ULL
#define TB_QUP1_B        0x00AC0000ULL
#define TB_PARF_B        0x01C00000ULL
#define TB_PHY_B         0x01C06000ULL
#define TB_PCIE_CRM_B    0x01D01000ULL
#define TB_PCIE_SM_B     0x01D07000ULL
#define TB_TCSR_CLKREF   0x01FF1100ULL
#define TB_IPCC_B        0x00406000ULL
#define TB_QMP_B         0x0C300000ULL
#define TB_SPMI_CORE     0x0C400000ULL
#define TB_SPMI_CNFG     0x0C42D000ULL
#define TB_SPMI_OBSRVR   0x0C440000ULL
#define TB_SPMI_CHNLS    0x0C500000ULL
#define TB_TLMM_B        0x0F100000ULL
#define TB_SMMU_B        0x15000000ULL
#define TB_SMMU_CB_B     0x15080000ULL
#define TB_RSC_B         0x17A20000ULL
#define TB_RSC_TCS_B     (TB_RSC_B + 0xD00ULL)
#define TB_DBI_B         0x60000000ULL
#define TB_ATU_B         0x60001000ULL
#define TB_CFG_B         0x60100000ULL
#define TB_MEM_B         0x60200000ULL
#define TB_CMDDB_B       0x81C60000ULL

#define TB_SE_R(o)       TB_MMR (TB_SE4_B + (o))
#define TB_SE_W(o, v)    TB_MMW (TB_SE4_B + (o), (v))

#define TB_LOG_CAP       32768U
STATIC CHAR8             *mTbLogBuf = NULL;
STATIC UINTN             mTbLogLen  = 0;
STATIC BOOLEAN           mTbLogQuiet = FALSE;
STATIC UINT64            *mTbSmmuPgd = NULL;
STATIC UINT64            *mTbSmmuPgd64 = NULL;

STATIC
VOID
TbLog (
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Line[256];
  VA_LIST  Args;
  UINTN    Len;

  VA_START (Args, Fmt);
  Len = AsciiVSPrint (Line, sizeof (Line), Fmt, Args);
  VA_END (Args);

  if (!mTbLogQuiet) {
    DEBUG ((DEBUG_ERROR, "%a", Line));
  }
  if ((mTbLogBuf != NULL) && (Len > 0) && (mTbLogLen + Len < TB_LOG_CAP - 1)) {
    CopyMem (mTbLogBuf + mTbLogLen, Line, Len);
    mTbLogLen += Len;
    mTbLogBuf[mTbLogLen] = '\0';
  }
}

STATIC
VOID
TbDcCivac (
  IN VOID   *Addr,
  IN UINTN  Len
  )
{
  UINTN  P   = (UINTN)Addr & ~(UINTN)63;
  UINTN  End = (UINTN)Addr + Len;

  for (; P < End; P += 64) {
    __asm__ __volatile__ ("dc civac, %0" :: "r" (P) : "memory");
  }
  __asm__ __volatile__ ("dsb sy" ::: "memory");
}

STATIC
UINT64
TbNowUs (
  VOID
  )
{
  UINT64  Cnt;

  __asm__ __volatile__ ("mrs %0, cntvct_el0" : "=r" (Cnt));
  return Cnt / 19ULL;
}

STATIC
VOID
TbDelayMs (
  IN UINTN  Ms
  )
{
  while (Ms-- > 0) {
    gBS->Stall (1000);
  }
}

STATIC
BOOLEAN
TbPollMask (
  IN UINT64  Addr,
  IN UINT32  Mask,
  IN UINT32  Want,
  IN UINTN   TimeoutUs
  )
{
  UINTN  I;

  for (I = 0; I < TimeoutUs; I += 10) {
    if ((TB_MMR (Addr) & Mask) == Want) {
      return TRUE;
    }
    gBS->Stall (10);
  }
  return (TB_MMR (Addr) & Mask) == Want;
}

STATIC
BOOLEAN
TbEnsureMmio (
  IN UINT64       Base,
  IN UINT64       Len,
  IN CONST CHAR8  *Name
  )
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Desc;
  EFI_STATUS                       St;
  UINT64                           Cur = Base;
  UINT64                           End = Base + Len;

  while (Cur < End) {
    UINT64  Chunk;

    St = gDS->GetMemorySpaceDescriptor (Cur, &Desc);
    if (EFI_ERROR (St)) {
      TbLog ("[TB-MMIO] %a 0x%lx: GetDesc %r\n", Name, Cur, St);
      return FALSE;
    }
    Chunk = Desc.BaseAddress + Desc.Length - Cur;
    if (Chunk > (End - Cur)) {
      Chunk = End - Cur;
    }
    if (Desc.GcdMemoryType == EfiGcdMemoryTypeMemoryMappedIo) {
      Cur += Chunk;
      continue;
    }
    if (Desc.GcdMemoryType != EfiGcdMemoryTypeNonExistent) {
      TbLog ("[TB-MMIO] %a 0x%lx: unexpected GCD type=%d\n", Name, Cur, (INT32)Desc.GcdMemoryType);
      return FALSE;
    }
    St = gDS->AddMemorySpace (EfiGcdMemoryTypeMemoryMappedIo, Cur, Chunk, EFI_MEMORY_UC | EFI_MEMORY_XP);
    if (EFI_ERROR (St)) {
      TbLog ("[TB-MMIO] %a 0x%lx+0x%lx: Add %r\n", Name, Cur, Chunk, St);
      return FALSE;
    }
    St = gDS->SetMemorySpaceAttributes (Cur, Chunk, EFI_MEMORY_UC | EFI_MEMORY_XP);
    if (EFI_ERROR (St)) {
      TbLog ("[TB-MMIO] %a 0x%lx+0x%lx: SetAttr %r\n", Name, Cur, Chunk, St);
      return FALSE;
    }
    Cur += Chunk;
  }
  return TRUE;
}

STATIC
BOOLEAN
TbEspFileExists (
  IN EFI_HANDLE    EspHandle,
  IN CONST CHAR16  *Path
  )
{
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs  = NULL;
  EFI_FILE_PROTOCOL                *Root = NULL;
  EFI_FILE_PROTOCOL                *File = NULL;
  BOOLEAN                          Found = FALSE;

  if (EspHandle == NULL) {
    return FALSE;
  }
  if (!EFI_ERROR (gBS->HandleProtocol (EspHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs)) &&
      !EFI_ERROR (Sfs->OpenVolume (Sfs, &Root)))
  {
    if (!EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0))) {
      Found = TRUE;
      File->Close (File);
    }
    Root->Close (Root);
  }
  return Found;
}

STATIC
VOID
TbEspWriteFile (
  IN EFI_HANDLE    EspHandle,
  IN CONST CHAR16  *Path,
  IN CONST VOID    *Data,
  IN UINTN         Len
  )
{
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs  = NULL;
  EFI_FILE_PROTOCOL                *Root = NULL;
  EFI_FILE_PROTOCOL                *File = NULL;
  UINTN                            Wr   = Len;

  if ((EspHandle == NULL) || (Data == NULL) || (Len == 0)) {
    return;
  }
  if (!EFI_ERROR (gBS->HandleProtocol (EspHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs)) &&
      !EFI_ERROR (Sfs->OpenVolume (Sfs, &Root)))
  {
    if (!EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) {
      File->Delete (File);
      File = NULL;
    }
    if (!EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0))) {
      File->Write (File, &Wr, (VOID *)Data);
      File->Flush (File);
      File->Close (File);
    }
    Root->Close (Root);
  }
}

STATIC
VOID
TbGpioCfg (
  IN UINT32  Pin,
  IN UINT32  Cfg,
  IN INT32   OutLevel
  )
{
  UINT64  B = TB_TLMM_B + 0x1000ULL * Pin;

  if (OutLevel >= 0) {
    TB_MMW (B + 4, OutLevel ? 2U : 0U);
  }
  TB_MMW (B, Cfg);
}

//
// Apps SMMU v2 (0x15000000): Stage-1 AArch32 long-descriptor 0..4 GB identity
// context bank in EfiReservedMemoryType below 4 GB so Windows DMA works after EBS.
//
STATIC
VOID
TbSmmuForgetSid (
  IN UINT32  Sid
  )
{
  UINT32  Num = TB_MMR (TB_SMMU_B + 0x20) & 0xFFU;
  UINT32  I, Freed = 0;

  for (I = 0; I < Num; I++) {
    UINT32  Smr  = TB_MMR (TB_SMMU_B + 0x800 + 4ULL * I);
    UINT32  S2cr = TB_MMR (TB_SMMU_B + 0xC00 + 4ULL * I);

    if (((Smr & 0x80000000U) != 0) &&
        ((Smr & 0x7FFFU) == (Sid & 0x7FFFU)) &&
        (((Smr >> 16) & 0x7FFFU) == 0))
    {
      if (((S2cr >> 16) & 3U) == 0) {
        UINT32  Cb = S2cr & 0xFFU;
        TB_MMW (TB_SMMU_CB_B + 0x1000ULL * Cb + 0x00, 0);
        TB_MMW (TB_SMMU_CB_B + 0x1000ULL * Cb + 0x58, 0xFFFFFFFFU);
        TB_MMW (TB_SMMU_B + 0x1000 + 4ULL * Cb, 0);
        TB_MMW (TB_SMMU_B + 0x1800 + 4ULL * Cb, 0);
      }
      TB_MMW (TB_SMMU_B + 0x800 + 4ULL * I, 0);
      TB_MMW (TB_SMMU_B + 0xC00 + 4ULL * I, 0x00020000U);
      Freed++;
    }
  }
  TbLog ("[TB-SMMU] sid=0x%x forgot %u stale entries\n", Sid, Freed);
}

STATIC
BOOLEAN
TbSmmuBypassSid (
  IN UINT32  Sid
  )
{
  UINT32  Num   = TB_MMR (TB_SMMU_B + 0x20) & 0xFFU;
  UINT32  NumCb = TB_MMR (TB_SMMU_B + 0x24) & 0xFFU;
  UINT32  I, N = 0xFFFFFFFFU, Cb = 0xFFFFFFFFU, R, T;
  UINT64  CbB;

  for (I = Num; I > 0; I--) {
    UINT32  Smr  = TB_MMR (TB_SMMU_B + 0x800 + 4ULL * (I - 1));
    UINT32  S2cr = TB_MMR (TB_SMMU_B + 0xC00 + 4ULL * (I - 1));
    if (((Smr & 0x80000000U) == 0) && (((S2cr >> 16) & 3U) == 2U)) {
      N = I - 1;
      break;
    }
  }
  for (I = NumCb; I > 0; I--) {
    if (((TB_MMR (TB_SMMU_CB_B + 0x1000ULL * (I - 1)) & 1U) == 0) &&
        ((TB_MMR (TB_SMMU_B + 0x1000 + 4ULL * (I - 1)) & 0x30000U) == 0))
    {
      Cb = I - 1;
      break;
    }
  }
  if ((N == 0xFFFFFFFFU) || (Cb == 0xFFFFFFFFU)) {
    TbLog ("[TB-SMMU] sid=0x%x no free slot (N=%u Cb=%u of %u/%u)\n", Sid, N, Cb, Num, NumCb);
    return FALSE;
  }

  if (mTbSmmuPgd == NULL) {
    EFI_PHYSICAL_ADDRESS  Pg = 0xFFFFFFFFULL;
    EFI_STATUS            St = gBS->AllocatePages (AllocateMaxAddress, EfiReservedMemoryType, 1, &Pg);
    if (EFI_ERROR (St)) {
      TbLog ("[TB-SMMU] AllocatePages(<4GB, Reserved) failed: %r\n", St);
      return FALSE;
    }
    ZeroMem ((VOID *)(UINTN)Pg, 4096);
    mTbSmmuPgd = (UINT64 *)(UINTN)Pg;
    for (I = 0; I < 4; I++) {
      // 0..2 GB: Device-nGnRnE (MAIR attr 1); 2..4 GB: Normal WB IS RW AF (MAIR attr 0)
      mTbSmmuPgd[I] = ((UINT64)I << 30) | (1ULL << 10) | (3ULL << 8) | (1ULL << 6) | ((I < 2) ? (1ULL << 2) : 0ULL) | 1ULL;
    }
    TbDcCivac (mTbSmmuPgd, 4096);
    TbLog ("[TB-SMMU] stage-1 PGD at 0x%lx (Reserved, <4GB)\n", (UINT64)Pg);
  }

  CbB = TB_SMMU_CB_B + 0x1000ULL * Cb;
  TB_MMW (TB_SMMU_B + 0x1800 + 4ULL * Cb, 0);                     // CBA2R: AArch32
  TB_MMW (TB_SMMU_B + 0x1000 + 4ULL * Cb, 0x00010000U);           // CBAR: Stage-1, S2 bypass
  TB_MMW (CbB + 0x30, 0x80803500U);                               // TTBCR: EAE|EPD1|SH0=3|ORGN0=1|IRGN0=1|T0SZ=0
  TB_MMW (CbB + 0x10, 0);                                         // TTBCR2
  TB_MMW (CbB + 0x20, (UINT32)(UINTN)mTbSmmuPgd);                 // TTBR0 lo
  TB_MMW (CbB + 0x24, (UINT32)(((UINT64)(UINTN)mTbSmmuPgd) >> 32));
  TB_MMW (CbB + 0x38, 0x000000FFU);                               // MAIR0: attr0=0xFF WB, attr1=0x00 Dev
  TB_MMW (CbB + 0x618, 0);                                        // TLBIALL
  TB_MMW (CbB + 0x7F0, 0);                                        // TLBSYNC
  for (T = 0; T < 1000 && (TB_MMR (CbB + 0x7F4) & 1U) != 0; T++) {
    gBS->Stall (10);
  }
  TB_MMW (CbB + 0x58, 0xFFFFFFFFU);                               // clear FSR
  TB_MMW (CbB + 0x00, 0x27U);                                     // SCTLR: M|TRE|AFE|CFRE
  TB_MMW (TB_SMMU_B + 0xC00 + 4ULL * N, Cb);                      // S2CR: translate -> Cb
  TB_MMW (TB_SMMU_B + 0x800 + 4ULL * N, 0x80000000U | (Sid & 0x7FFFU));
  __asm__ __volatile__ ("dsb sy" ::: "memory");

  R = TB_MMR (TB_SMMU_B + 0xC00 + 4ULL * N);
  TbLog ("[TB-SMMU] sid=0x%x mapped smr[%u]=0x%08x s2cr=0x%08x cb=%u sctlr=0x%08x\n",
         Sid, N, TB_MMR (TB_SMMU_B + 0x800 + 4ULL * N), R, Cb, TB_MMR (CbB));
  return (((R >> 16) & 3U) == 0) && ((R & 0xFFU) == Cb) && ((TB_MMR (CbB) & 1U) != 0);
}

//
// Apps SMMU v2 (0x15000000): Stage-1 AArch64 39-bit identity mapping (0..64/512 GB)
// in EfiReservedMemoryType (<4 GB) so 64-bit PCIe DMA (WCN7850 SID 0x1401) reaches
// high DRAM (0x880000000..0x9C0600000) AND GICv3 MBI (0x17110040) cleanly!
//
STATIC
BOOLEAN
TbSmmuBypassSid64 (
  IN UINT32  Sid
  )
{
  UINT32  Num   = TB_MMR (TB_SMMU_B + 0x20) & 0xFFU;
  UINT32  NumCb = TB_MMR (TB_SMMU_B + 0x24) & 0xFFU;
  UINT32  Idr2  = TB_MMR (TB_SMMU_B + 0x28);
  UINT32  Oas   = (Idr2 >> 4) & 0x7U;
  UINT32  MaxGb = (Oas == 0U) ? 4U : ((Oas == 1U) ? 64U : 512U);
  UINT32  I, N = 0xFFFFFFFFU, Cb = 0xFFFFFFFFU, R, T, Tcr2, Tcr;
  UINT64  CbB;

  for (I = Num; I > 0; I--) {
    UINT32  Smr  = TB_MMR (TB_SMMU_B + 0x800 + 4ULL * (I - 1));
    UINT32  S2cr = TB_MMR (TB_SMMU_B + 0xC00 + 4ULL * (I - 1));
    if (((Smr & 0x80000000U) == 0) && (((S2cr >> 16) & 3U) == 2U)) {
      N = I - 1;
      break;
    }
  }
  for (I = NumCb; I > 0; I--) {
    if (((TB_MMR (TB_SMMU_CB_B + 0x1000ULL * (I - 1)) & 1U) == 0) &&
        ((TB_MMR (TB_SMMU_B + 0x1000 + 4ULL * (I - 1)) & 0x30000U) == 0))
    {
      Cb = I - 1;
      break;
    }
  }
  if ((N == 0xFFFFFFFFU) || (Cb == 0xFFFFFFFFU)) {
    TbLog ("[TB-SMMU64] sid=0x%x no free slot (N=%u Cb=%u of %u/%u)\n", Sid, N, Cb, Num, NumCb);
    return FALSE;
  }

  if (mTbSmmuPgd64 == NULL) {
    EFI_PHYSICAL_ADDRESS  Pg = 0xFFFFFFFFULL;
    EFI_STATUS            St = gBS->AllocatePages (AllocateMaxAddress, EfiReservedMemoryType, 1, &Pg);
    if (EFI_ERROR (St)) {
      TbLog ("[TB-SMMU64] AllocatePages(<4GB, Reserved) failed: %r\n", St);
      return FALSE;
    }
    ZeroMem ((VOID *)(UINTN)Pg, 4096);
    mTbSmmuPgd64 = (UINT64 *)(UINTN)Pg;
    for (I = 0; I < MaxGb; I++) {
      // 0..2 GB: Device-nGnRnE (MAIR attr 1, covers MBI 0x17110040); 2..MaxGb: Normal WB IS RW AF (MAIR attr 0)
      mTbSmmuPgd64[I] = ((UINT64)I << 30) | (1ULL << 10) | (3ULL << 8) | (1ULL << 6) | ((I < 2U) ? (1ULL << 2) : 0ULL) | 1ULL;
    }
    TbDcCivac (mTbSmmuPgd64, 4096);
    TbLog ("[TB-SMMU64] AArch64 L1 PGD at 0x%lx (Reserved, <4GB, 0..%uGB, idr2=0x%08x oas=%u)\n",
           (UINT64)Pg, MaxGb, Idr2, Oas);
  }

  CbB  = TB_SMMU_CB_B + 0x1000ULL * Cb;
  Tcr2 = (Oas & 0x7U) | (7U << 15);                               // PASIZE=OAS, SEP=7 (UPSTREAM)
  Tcr  = (1U << 23) | (3U << 12) | (1U << 10) | (1U << 8) | 25U;  // EPD1=1, TG0=4KB, SH0=IS, ORGN0/IRGN0=WBWA, T0SZ=25 (39-bit)

  TB_MMW (TB_SMMU_B + 0x1800 + 4ULL * Cb, 1U);                    // CBA2R: VA64 (AArch64)
  TB_MMW (TB_SMMU_B + 0x1000 + 4ULL * Cb, 0x00010000U);           // CBAR: Stage-1, S2 bypass
  TB_MMW (CbB + 0x10, Tcr2);                                      // TCR2
  TB_MMW (CbB + 0x30, Tcr);                                       // TCR
  TB_MMW (CbB + 0x20, (UINT32)(UINTN)mTbSmmuPgd64);               // TTBR0 lo
  TB_MMW (CbB + 0x24, (UINT32)(((UINT64)(UINTN)mTbSmmuPgd64) >> 32));
  TB_MMW (CbB + 0x38, 0x000000FFU);                               // MAIR0: attr0=0xFF WB, attr1=0x00 Dev
  TB_MMW (CbB + 0x3C, 0U);                                        // MAIR1
  TB_MMW (CbB + 0x618, 0);                                        // TLBIALL
  TB_MMW (CbB + 0x7F0, 0);                                        // TLBSYNC
  for (T = 0; T < 1000 && (TB_MMR (CbB + 0x7F4) & 1U) != 0; T++) {
    gBS->Stall (10);
  }
  TB_MMW (CbB + 0x58, 0xFFFFFFFFU);                               // clear FSR
  TB_MMW (CbB + 0x00, 0x27U);                                     // SCTLR: M|TRE|AFE|CFRE
  TB_MMW (TB_SMMU_B + 0xC00 + 4ULL * N, Cb);                      // S2CR: translate -> Cb
  TB_MMW (TB_SMMU_B + 0x800 + 4ULL * N, 0x80000000U | (Sid & 0x7FFFU));
  __asm__ __volatile__ ("dsb sy" ::: "memory");

  R = TB_MMR (TB_SMMU_B + 0xC00 + 4ULL * N);
  TbLog ("[TB-SMMU64] sid=0x%x smr[%u]=0x%08x s2cr=0x%08x cb=%u cba2r=0x%x tcr2=0x%x tcr=0x%x sctlr=0x%x\n",
         Sid, N, TB_MMR (TB_SMMU_B + 0x800 + 4ULL * N), R, Cb,
         TB_MMR (TB_SMMU_B + 0x1800 + 4ULL * Cb), TB_MMR (CbB + 0x10),
         TB_MMR (CbB + 0x30), TB_MMR (CbB));
  return (((R >> 16) & 3U) == 0) && ((R & 0xFFU) == Cb) && ((TB_MMR (CbB) & 1U) != 0);
}

// ============================================================================
// Part 1: Touch SPI4 (GENI QUPv3 Wrap1 SE4 @ 0x00A90000, SMMU SID 0xA3)
// ============================================================================
STATIC
BOOLEAN
TbGeniSpiInit (
  IN UINT32  SclkDiv
  )
{
  UINT32  FwRev = TB_SE_R (0x68);
  UINT32  Proto = (FwRev >> 8) & 0xFFU;
  UINT32  Depth, Ver, Ovs;

  if (Proto != 1U) {
    TbLog ("[TOUCH-UEFI] SE4 fw_rev=0x%08x proto=%u (expected SPI=1)\n", FwRev, Proto);
    return FALSE;
  }
  Ver = TB_MMR (TB_QUP1_B + 0x4);
  Ovs = (((Ver >> 28) == 1U) && (((Ver >> 16) & 0xFFFU) == 0)) ? 2U : 1U;

  TB_SE_W (0xE18, 0);
  TB_SE_W (0x618, 0xFFFFFFFFU);
  TB_SE_W (0x648, 0xFFFFFFFFU);
  TB_SE_W (0xC44, 0xFFFFFFFFU);
  TB_SE_W (0xD44, 0xFFFFFFFFU);
  TB_SE_W (0xE1C, 0xFFFFFFFFU);
  TB_SE_W (0x28, TB_SE_R (0x28) | 0x7FU);
  TB_SE_W (0xE30, TB_SE_R (0xE30) | 0xFU);
  TB_SE_W (0x24, 0x7FU);
  TB_SE_W (0x20, 1U);
  TB_SE_W (0x258, TB_SE_R (0x258) & ~1U);
  TB_SE_W (0xE18, 0);

  Depth = (TB_SE_R (0xE24) >> 16) & 0x3FU;
  if (Depth < 4U) {
    Depth = 16U;
  }
  TB_SE_W (0x810, Depth - 3U);
  TB_SE_W (0x814, Depth - 2U);
  TB_SE_W (0x614, TB_SE_R (0x614) | 0x7FC0007FU);
  TB_SE_W (0x644, TB_SE_R (0x644) | 0x3EU | 0x3E00U | 0x3000000U);

  TB_SE_W (0x22C, 0);
  TB_SE_W (0x250, 0);
  TB_SE_W (0x224, 0);                                             // CPHA=0
  TB_SE_W (0x230, 0);                                             // CPOL=0
  TB_SE_W (0x24C, 0);
  TB_SE_W (0x25C, TB_SE_R (0x25C) & ~2U);
  TB_SE_W (0x260, 0x7F8FEU);
  TB_SE_W (0x264, 0xFFEFEU);
  TB_SE_W (0x284, 0x7F8FEU);
  TB_SE_W (0x288, 0xFFEFEU);
  TB_SE_W (0x254, 0);
  TB_SE_W (0x268, 4U);                                            // 8-bit
  TB_SE_W (0x7C, 0);
  TB_SE_W (0x48, (SclkDiv << 4) | 1U);

  TbLog ("[TOUCH-UEFI] SE4 init ok: fw=0x%08x qup=0x%08x if_dis=0x%x depth=%u ovs=%u sclk=%u Hz\n",
         FwRev, Ver, TB_SE_R (0x64), Depth, Ovs, (UINT32)(19200000U / (Ovs * SclkDiv)));
  return TRUE;
}

STATIC
BOOLEAN
TbGeniSpiDmaXfer (
  IN  UINT64       DmaPhys,
  IN  CONST UINT8  *Tx,
  OUT UINT8        *Rx,
  IN  UINT32       Len
  )
{
  UINT8   *TxBuf = (UINT8 *)(UINTN)DmaPhys;
  UINT8   *RxBuf = (UINT8 *)(UINTN)(DmaPhys + 256ULL);
  UINT32  I, T, Td = 0, Rd = 0, M = 0;

  if ((Len == 0) || (Len > 64)) {
    return FALSE;
  }
  ZeroMem (TxBuf, 128);
  SetMem (RxBuf, 128, 0xEE);
  CopyMem (TxBuf, Tx, Len);
  TbDcCivac (TxBuf, 128);
  TbDcCivac (RxBuf, 128);

  TB_SE_W (0xE18, 0);
  TB_SE_W (0x618, 0xFFFFFFFFU);
  TB_SE_W (0x648, 0xFFFFFFFFU);
  TB_SE_W (0xC44, 0xFFFFFFFFU);
  TB_SE_W (0xD44, 0xFFFFFFFFU);
  TB_SE_W (0xE1C, 0xFFFFFFFFU);
  TB_SE_W (0x614, TB_SE_R (0x614) & ~(0x1U | 0x40000000U | 0x4000000U | 0x8000000U));
  TB_SE_W (0x258, TB_SE_R (0x258) | 1U);

  TB_SE_W (0x26C, Len);
  TB_SE_W (0x270, Len);
  TB_SE_W (0x600, 3U << 27);

  TB_SE_W (0xD4C, 7U);
  TB_SE_W (0xD30, (UINT32)(DmaPhys + 256ULL));
  TB_SE_W (0xD34, (UINT32)((DmaPhys + 256ULL) >> 32));
  TB_SE_W (0xD38, 0);
  TB_SE_W (0xD3C, Len);

  TB_SE_W (0xC4C, 7U);
  TB_SE_W (0xC30, (UINT32)DmaPhys);
  TB_SE_W (0xC34, (UINT32)(DmaPhys >> 32));
  TB_SE_W (0xC38, 1U);
  TB_SE_W (0xC3C, Len);

  for (T = 0; T < 10000; T++) {
    Td |= TB_SE_R (0xC40);
    Rd |= TB_SE_R (0xD40);
    M  |= TB_SE_R (0x610);
    if (((Td & 4U) != 0) || ((Rd & 4U) != 0) || ((M & 0x3300003EU) != 0)) {
      break;
    }
    if (((Td & 1U) != 0) && ((Rd & 1U) != 0)) {
      break;
    }
    gBS->Stall (10);
  }
  if (((Td & 1U) == 0) || ((Rd & 1U) == 0)) {
    TbLog ("[TOUCH-UEFI] DMA fail tx=0x%x rx=0x%x m=0x%x st=0x%x\n", Td, Rd, M, TB_SE_R (0x40));
    TB_SE_W (0x604, 4U);
    gBS->Stall (2000);
    TB_SE_W (0xC58, 1U);
    TB_SE_W (0xD58, 1U);
    gBS->Stall (2000);
    TB_SE_W (0x618, 0xFFFFFFFFU);
    TB_SE_W (0xC44, 0xFFFFFFFFU);
    TB_SE_W (0xD44, 0xFFFFFFFFU);
    return FALSE;
  }
  for (T = 0; T < 1000 && ((TB_SE_R (0x610) & 1U) == 0); T++) {
    gBS->Stall (10);
  }
  TB_SE_W (0x618, 0xFFFFFFFFU);
  TB_SE_W (0xC44, 0xFFFFFFFFU);
  TB_SE_W (0xD44, 0xFFFFFFFFU);
  TbDcCivac (RxBuf, 128);
  for (I = 0; I < Len; I++) {
    Rx[I] = RxBuf[I];
  }
  return TRUE;
}

STATIC
VOID
TbTouchBringUp (
  IN EFI_HANDLE  EspHandle
  )
{
  UINT32                Pin;
  UINT64                Cmd = TB_GCC_B + 0x183C8ULL;
  BOOLEAN               ClkOk;
  BOOLEAN               WantEspLog;
  EFI_PHYSICAL_ADDRESS  DmaPage = 0xFFFFFFFFULL;

  WantEspLog = TbEspFileExists (EspHandle, L"\\TOUCH_LOG.TXT") ||
               TbEspFileExists (EspHandle, L"\\PCIE_PROBE.TXT");
  if (WantEspLog) {
    mTbLogBuf = AllocateZeroPool (TB_LOG_CAP);
    mTbLogLen = 0;
  }

  TbLog ("[TOUCH-UEFI] TB710FU NT36532 / GENI SE4 bring-up start\n");
  if (!TbEnsureMmio (TB_GCC_B, 0x80000, "GCC") ||
      !TbEnsureMmio (TB_SE4_B, 0x4000, "SE4") ||
      !TbEnsureMmio (TB_QUP1_B, 0x4000, "QUP1") ||
      !TbEnsureMmio (TB_TLMM_B, 0x1000000, "TLMM") ||
      !TbEnsureMmio (TB_SMMU_B, 0x100000, "SMMU"))
  {
    TbLog ("[TOUCH-UEFI] MMIO mapping failed, aborting\n");
    goto Done;
  }

  // SPI4 pins (GPIO 48..51): func 1 (qup1_se4), 6 mA (drv=2), bias-disable -> 0x84
  for (Pin = 48; Pin <= 51; Pin++) {
    TB_MMW (TB_TLMM_B + 0x1000ULL * Pin, (2U << 6) | (1U << 2));
  }
  // Touch RESX (GPIO 161): output high; Touch INT (GPIO 162): input, no-pull
  TbGpioCfg (161, 0x200, 1);
  TbGpioCfg (162, 0x0, -1);

  // GCC QUPv3 Wrap1 AHB + SE4 clock @ TCXO 19.2 MHz
  TB_MMW (TB_GCC_QUP_EN, TB_MMR (TB_GCC_QUP_EN) | (1U << 20) | (1U << 21));
  TB_MMW (Cmd + 0x04, 0);
  TB_MMW (Cmd + 0x08, 0);
  TB_MMW (Cmd + 0x0C, 0);
  TB_MMW (Cmd + 0x10, 0);
  TB_MMW (Cmd, TB_MMR (Cmd) | 1U);
  ClkOk = TbPollMask (Cmd, 1U, 0, 20000);
  TB_MMW (Cmd, TB_MMR (Cmd) | 2U);
  TB_MMW (TB_GCC_QUP_EN, TB_MMR (TB_GCC_QUP_EN) | (1U << 26));
  ClkOk = ClkOk && TbPollMask (TB_GCC_B + 0x183BCULL, 0x80000000U, 0, 20000);
  TbLog ("[TOUCH-UEFI] clocks ok=%u qup_en=0x%08x s4_halt=0x%08x ahb=0x%08x/0x%08x\n",
         ClkOk ? 1 : 0, TB_MMR (TB_GCC_QUP_EN), TB_MMR (TB_GCC_B + 0x183BCULL),
         TB_MMR (TB_GCC_B + 0x2313CULL), TB_MMR (TB_GCC_B + 0x23140ULL));
  if (!ClkOk) {
    goto Done;
  }

  TbSmmuForgetSid (0xA3);
  if (!TbSmmuBypassSid (0xA3)) {
    TbLog ("[TOUCH-UEFI] SMMU sid 0xA3 map failed\n");
    goto Done;
  }

  if (!TbGeniSpiInit (2U)) {
    goto Done;
  }

  // Quick non-invasive SPI DMA sanity read of NT36532 chip_ver_trim (0x1FB104)
  if (!EFI_ERROR (gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, 1, &DmaPage))) {
    UINT8  Tx1[4] = { 0xFF, 0x1F, 0xB1, 0x00 };
    UINT8  Rx1[4];
    UINT8  Tx2[9] = { 0x84, 0x00, 0x00, 0, 0, 0, 0, 0, 0 };
    UINT8  Rx2[9];

    if (TbGeniSpiDmaXfer (DmaPage, Tx1, Rx1, 4) && TbGeniSpiDmaXfer (DmaPage, Tx2, Rx2, 9)) {
      TbLog ("[TOUCH-UEFI] SPI DMA sanity ok: 0x1FB104 -> %02x %02x %02x %02x %02x %02x\n",
             Rx2[3], Rx2[4], Rx2[5], Rx2[6], Rx2[7], Rx2[8]);
    }
    gBS->FreePages (DmaPage, 1);
  }
  TbLog ("[TOUCH-UEFI] ready for Windows tb710touch.sys\n");

Done:
  if (mTbLogBuf != NULL) {
    if (WantEspLog && (mTbLogLen > 0)) {
      TbEspWriteFile (EspHandle, L"\\TOUCH_UEFI.LOG", mTbLogBuf, mTbLogLen);
    }
    FreePool (mTbLogBuf);
    mTbLogBuf = NULL;
    mTbLogLen = 0;
  }
}

// ============================================================================
// Part 2: Flag-gated PCIe0 / WCN7850 bring-up (\PCIE_PROBE.TXT / \PCIE_KEEP.TXT)
// ============================================================================
STATIC CONST UINT16  mTbPciePhySeq[][3] = {
  { 0x240, 0x3, 0 }, { 0xC0, 0x1, 0 }, { 0xCC, 0x62, 0 }, { 0xD0, 0x2, 0 }, { 0x60, 0xF8, 0 },
  { 0x64, 0x1, 0 }, { 0x0, 0x93, 0 }, { 0x4, 0x1, 0 }, { 0xE0, 0x90, 0 }, { 0xE4, 0x82, 0 },
  { 0xF4, 0x7, 0 }, { 0x70, 0x2, 0 }, { 0x10, 0x2, 0 }, { 0x74, 0x16, 0 }, { 0x14, 0x16, 0 },
  { 0x78, 0x36, 0 }, { 0x18, 0x36, 0 }, { 0x110, 0x8, 0 }, { 0xBC, 0xA, 0 }, { 0x120, 0x42, 0 },
  { 0x80, 0x4, 0 }, { 0x84, 0xD, 0 }, { 0x20, 0xA, 0 }, { 0x24, 0x1A, 0 }, { 0x88, 0x41, 0 },
  { 0x28, 0x34, 0 }, { 0x90, 0xAB, 0 }, { 0x94, 0xAA, 0 }, { 0x98, 0x1, 0 }, { 0x30, 0x55, 0 },
  { 0x34, 0x55, 0 }, { 0x38, 0x1, 0 }, { 0x140, 0x14, 0 }, { 0x164, 0x34, 0 }, { 0x3C, 0x1, 0 },
  { 0x1C, 0x4, 0 }, { 0x174, 0x16, 0 }, { 0x1BC, 0xF, 0 }, { 0x170, 0xA0, 0 }, { 0x11A4, 0x38, 0 },
  { 0x10DC, 0x11, 0 }, { 0x1160, 0xBF, 0 }, { 0x1164, 0xBF, 0 }, { 0x1168, 0xB7, 0 }, { 0x116C, 0xEA, 0 },
  { 0x115C, 0x3F, 0 }, { 0x1174, 0x5C, 0 }, { 0x1178, 0x9C, 0 }, { 0x117C, 0x1A, 0 }, { 0x1180, 0x89, 0 },
  { 0x1170, 0xDC, 0 }, { 0x1188, 0x94, 0 }, { 0x118C, 0x5B, 0 }, { 0x1190, 0x1A, 0 }, { 0x1194, 0x89, 0 },
  { 0x10CC, 0x0, 0 }, { 0x1008, 0x9, 0 }, { 0x1014, 0x5, 0 }, { 0x104C, 0x8, 0 }, { 0x1050, 0x8, 0 },
  { 0x10D8, 0xF, 0 }, { 0x1118, 0x1C, 0 }, { 0x10F8, 0x7, 0 }, { 0x11F8, 0x8, 0 }, { 0x1600, 0x0, 0 },
  { 0xE84, 0x15, 0 }, { 0xE90, 0x3F, 0 }, { 0xEE4, 0x2, 0 }, { 0xE40, 0x9, 0 }, { 0xE3C, 0x15, 0 },
  { 0x19A4, 0x38, 0 }, { 0x18DC, 0x11, 0 }, { 0x1960, 0xBF, 0 }, { 0x1964, 0xBF, 0 }, { 0x1968, 0xB7, 0 },
  { 0x196C, 0xEA, 0 }, { 0x195C, 0x3F, 0 }, { 0x1974, 0x5C, 0 }, { 0x1978, 0x9C, 0 }, { 0x197C, 0x1A, 0 },
  { 0x1980, 0x89, 0 }, { 0x1970, 0xDC, 0 }, { 0x1988, 0x94, 0 }, { 0x198C, 0x5B, 0 }, { 0x1990, 0x1A, 0 },
  { 0x1994, 0x89, 0 }, { 0x18CC, 0x0, 0 }, { 0x1808, 0x9, 0 }, { 0x1814, 0x5, 0 }, { 0x184C, 0x8, 0 },
  { 0x1850, 0x8, 0 }, { 0x18D8, 0xF, 0 }, { 0x1918, 0x1C, 0 }, { 0x18F8, 0x7, 0 }, { 0x19F8, 0x8, 0 },
  { 0x1684, 0x15, 0 }, { 0x1690, 0x3F, 0 }, { 0x16E4, 0x2, 0 }, { 0x1640, 0x9, 0 }, { 0x163C, 0x15, 0 },
  { 0x2DC, 0x5, 0 }, { 0x388, 0x77, 0 }, { 0x398, 0xB, 0 }, { 0x6A4, 0x1E, 0 }, { 0x6F4, 0x27, 0 },
  { 0x3E0, 0xF, 0 }, { 0x60C, 0x1D, 0 }, { 0x614, 0x7, 0 }, { 0x620, 0xC1, 0 }, { 0x694, 0x0, 0 },
  { 0x3D0, 0x8C, 0 }, { 0x368, 0x17, 0 }, { 0x200, 0x0, 0 }, { 0x244, 0x3, 0 },
};

STATIC CONST UINT32  mTbPcieCrmProbe[18][2] = {
  { 0x1D021E0, 0x00000001 }, { 0x1D021E4, 0x00000001 }, { 0x1D02580, 0x00000001 }, { 0x1D02584, 0x00000001 },
  { 0x1D02588, 0x00000001 }, { 0x1D0258C, 0x00000001 }, { 0x1D02590, 0x00000001 }, { 0x1D02594, 0x00000001 },
  { 0x1D02598, 0x00000001 }, { 0x1D0259C, 0x00000001 }, { 0x1D025A0, 0x00000001 }, { 0x1D025A4, 0x00000001 },
  { 0x1D025A8, 0x00000001 }, { 0x1D025AC, 0x00000001 }, { 0x1D025B0, 0x00000001 }, { 0x1D025B4, 0x00000001 },
  { 0x1D025B8, 0x00000001 }, { 0x1D025BC, 0x00000001 },
};

STATIC CONST UINT32  mTbPcieCrmPwr[182][2] = {
  { 0x1D01200, 0x00000000 }, { 0x1D01240, 0x00000000 }, { 0x1D01280, 0x00000000 }, { 0x1D01800, 0x00000000 },
  { 0x1D01840, 0x00000000 }, { 0x1D01204, 0x00000000 }, { 0x1D01244, 0x00000000 }, { 0x1D01284, 0x00000000 },
  { 0x1D01804, 0x00000000 }, { 0x1D01844, 0x00000000 }, { 0x1D012C0, 0x60004001 }, { 0x1D01340, 0x60004001 },
  { 0x1D01880, 0x60000000 }, { 0x1D01900, 0x60000000 }, { 0x1D01980, 0x60000000 }, { 0x1D012C4, 0x60004001 },
  { 0x1D01344, 0x60004001 }, { 0x1D01884, 0x60000000 }, { 0x1D01904, 0x60000000 }, { 0x1D01984, 0x60000000 },
  { 0x1D012C8, 0x60000001 }, { 0x1D01348, 0x60000001 }, { 0x1D01888, 0x60000000 }, { 0x1D01908, 0x60000000 },
  { 0x1D01988, 0x60000000 }, { 0x1D012CC, 0x60004001 }, { 0x1D0134C, 0x60004001 }, { 0x1D0188C, 0x60000000 },
  { 0x1D0190C, 0x60000000 }, { 0x1D0198C, 0x60000000 }, { 0x1D012D0, 0x00000000 }, { 0x1D01350, 0x00000000 },
  { 0x1D01890, 0x00000000 }, { 0x1D01910, 0x00000000 }, { 0x1D01990, 0x00000000 }, { 0x1D012D4, 0x60000001 },
  { 0x1D01354, 0x60000001 }, { 0x1D01894, 0x60000000 }, { 0x1D01914, 0x60000000 }, { 0x1D01994, 0x60000000 },
  { 0x1D012D8, 0x00000000 }, { 0x1D01358, 0x00000000 }, { 0x1D01898, 0x00000000 }, { 0x1D01918, 0x00000000 },
  { 0x1D01998, 0x00000000 }, { 0x1D012DC, 0x00000000 }, { 0x1D0135C, 0x00000000 }, { 0x1D0189C, 0x00000000 },
  { 0x1D0191C, 0x00000000 }, { 0x1D0199C, 0x00000000 }, { 0x1D012E0, 0x00000000 }, { 0x1D01360, 0x00000000 },
  { 0x1D018A0, 0x00000000 }, { 0x1D01920, 0x00000000 }, { 0x1D019A0, 0x00000000 }, { 0x1D012E4, 0x00000000 },
  { 0x1D01364, 0x00000000 }, { 0x1D018A4, 0x00000000 }, { 0x1D01924, 0x00000000 }, { 0x1D019A4, 0x00000000 },
  { 0x1D012E8, 0x00000000 }, { 0x1D01368, 0x00000000 }, { 0x1D018A8, 0x00000000 }, { 0x1D01928, 0x00000000 },
  { 0x1D019A8, 0x00000000 }, { 0x1D012EC, 0x00000000 }, { 0x1D0136C, 0x00000000 }, { 0x1D018AC, 0x00000000 },
  { 0x1D0192C, 0x00000000 }, { 0x1D019AC, 0x00000000 }, { 0x1D012F0, 0x00000000 }, { 0x1D01370, 0x00000000 },
  { 0x1D018B0, 0x00000000 }, { 0x1D01930, 0x00000000 }, { 0x1D019B0, 0x00000000 }, { 0x1D012F4, 0x00000000 },
  { 0x1D01374, 0x00000000 }, { 0x1D018B4, 0x00000000 }, { 0x1D01934, 0x00000000 }, { 0x1D019B4, 0x00000000 },
  { 0x1D012F8, 0x00000000 }, { 0x1D01378, 0x00000000 }, { 0x1D018B8, 0x00000000 }, { 0x1D01938, 0x00000000 },
  { 0x1D019B8, 0x00000000 }, { 0x1D012FC, 0x00000000 }, { 0x1D0137C, 0x00000000 }, { 0x1D018BC, 0x00000000 },
  { 0x1D0193C, 0x00000000 }, { 0x1D019BC, 0x00000000 }, { 0x1D02020, 0x00000001 }, { 0x1D01208, 0x00000004 },
  { 0x1D01248, 0x00000004 }, { 0x1D01288, 0x00000000 }, { 0x1D01808, 0x00000000 }, { 0x1D01848, 0x00000000 },
  { 0x1D0120C, 0x00000000 }, { 0x1D0124C, 0x00000000 }, { 0x1D0128C, 0x00000000 }, { 0x1D0180C, 0x00000000 },
  { 0x1D0184C, 0x00000000 }, { 0x1D01300, 0x60004001 }, { 0x1D01380, 0x60004001 }, { 0x1D018C0, 0x60000000 },
  { 0x1D01940, 0x60000000 }, { 0x1D019C0, 0x60000000 }, { 0x1D01304, 0x60004001 }, { 0x1D01384, 0x60004001 },
  { 0x1D018C4, 0x60000000 }, { 0x1D01944, 0x60000000 }, { 0x1D019C4, 0x60000000 }, { 0x1D01308, 0x60000001 },
  { 0x1D01388, 0x60000001 }, { 0x1D018C8, 0x60000000 }, { 0x1D01948, 0x60000000 }, { 0x1D019C8, 0x60000000 },
  { 0x1D0130C, 0x60004001 }, { 0x1D0138C, 0x60004001 }, { 0x1D018CC, 0x60000000 }, { 0x1D0194C, 0x60000000 },
  { 0x1D019CC, 0x60000000 }, { 0x1D01310, 0x00000000 }, { 0x1D01390, 0x00000000 }, { 0x1D018D0, 0x00000000 },
  { 0x1D01950, 0x00000000 }, { 0x1D019D0, 0x00000000 }, { 0x1D01314, 0x60000001 }, { 0x1D01394, 0x60000001 },
  { 0x1D018D4, 0x60000000 }, { 0x1D01954, 0x60000000 }, { 0x1D019D4, 0x60000000 }, { 0x1D01318, 0x00000000 },
  { 0x1D01398, 0x00000000 }, { 0x1D018D8, 0x00000000 }, { 0x1D01958, 0x00000000 }, { 0x1D019D8, 0x00000000 },
  { 0x1D0131C, 0x00000000 }, { 0x1D0139C, 0x00000000 }, { 0x1D018DC, 0x00000000 }, { 0x1D0195C, 0x00000000 },
  { 0x1D019DC, 0x00000000 }, { 0x1D01320, 0x00000000 }, { 0x1D013A0, 0x00000000 }, { 0x1D018E0, 0x00000000 },
  { 0x1D01960, 0x00000000 }, { 0x1D019E0, 0x00000000 }, { 0x1D01324, 0x00000000 }, { 0x1D013A4, 0x00000000 },
  { 0x1D018E4, 0x00000000 }, { 0x1D01964, 0x00000000 }, { 0x1D019E4, 0x00000000 }, { 0x1D01328, 0x00000000 },
  { 0x1D013A8, 0x00000000 }, { 0x1D018E8, 0x00000000 }, { 0x1D01968, 0x00000000 }, { 0x1D019E8, 0x00000000 },
  { 0x1D0132C, 0x00000000 }, { 0x1D013AC, 0x00000000 }, { 0x1D018EC, 0x00000000 }, { 0x1D0196C, 0x00000000 },
  { 0x1D019EC, 0x00000000 }, { 0x1D01330, 0x00000000 }, { 0x1D013B0, 0x00000000 }, { 0x1D018F0, 0x00000000 },
  { 0x1D01970, 0x00000000 }, { 0x1D019F0, 0x00000000 }, { 0x1D01334, 0x00000000 }, { 0x1D013B4, 0x00000000 },
  { 0x1D018F4, 0x00000000 }, { 0x1D01974, 0x00000000 }, { 0x1D019F4, 0x00000000 }, { 0x1D01338, 0x00000000 },
  { 0x1D013B8, 0x00000000 }, { 0x1D018F8, 0x00000000 }, { 0x1D01978, 0x00000000 }, { 0x1D019F8, 0x00000000 },
  { 0x1D0133C, 0x00000000 }, { 0x1D013BC, 0x00000000 }, { 0x1D018FC, 0x00000000 }, { 0x1D0197C, 0x00000000 },
  { 0x1D019FC, 0x00000000 }, { 0x1D02020, 0x00000002 },
};

STATIC
UINT32
TbCmdDbAddr (
  IN CONST CHAR8  *Name
  )
{
  CONST UINT8  *H = (CONST UINT8 *)(UINTN)TB_CMDDB_B;
  UINT32       I, J, K;
  UINTN        NameLen = AsciiStrLen (Name);

  if ((H[4] != 0xDB) || (H[5] != 0x30) || (H[6] != 0x03) || (H[7] != 0x0C)) {
    return 0;
  }
  for (I = 0; I < 8; I++) {
    CONST UINT8  *R     = H + 8 + 16 * I;
    UINT16       SlvId  = *(CONST UINT16 *)(R + 0);
    UINT16       HdrOff = *(CONST UINT16 *)(R + 2);
    UINT16       Cnt    = *(CONST UINT16 *)(R + 6);
    CONST UINT8  *E;

    if (SlvId == 0) {
      break;
    }
    E = H + 144 + HdrOff;
    for (J = 0; J < Cnt; J++, E += 24) {
      BOOLEAN  Match = TRUE;
      for (K = 0; K < 8; K++) {
        CHAR8  Ch = (K < NameLen) ? Name[K] : '\0';
        if (E[K] != (UINT8)Ch) {
          Match = FALSE;
          break;
        }
      }
      if (Match) {
        return *(CONST UINT32 *)(E + 16);
      }
    }
  }
  return 0;
}

#define TB_TCS_REG(id, r)         (TB_RSC_TCS_B + 672ULL * (id) + (r))
#define TB_TCS_CMD(id, cmd, r)    (TB_TCS_REG (id, r) + 24ULL * (cmd))

STATIC
BOOLEAN
TbRpmhWrite (
  IN UINT32  Addr,
  IN UINT32  Data
  )
{
  CONST UINT32  Id = 0;
  UINT32        I, St = 0, En;
  UINT32        SvCmdEn, SvMsg[4], SvAddr[4], SvData[4];

  SvCmdEn = TB_MMR (TB_TCS_REG (Id, 0x2C));
  for (I = 0; I < 4; I++) {
    SvMsg[I]  = TB_MMR (TB_TCS_CMD (Id, I, 0x34));
    SvAddr[I] = TB_MMR (TB_TCS_CMD (Id, I, 0x38));
    SvData[I] = TB_MMR (TB_TCS_CMD (Id, I, 0x3C));
  }

  TB_MMW (TB_RSC_TCS_B + 0x08, 1U << Id);
  TB_MMW (TB_TCS_REG (Id, 0x2C), 0);
  TB_MMW (TB_TCS_REG (Id, 0x34), 8U | 0x100U | 0x10000U);
  TB_MMW (TB_TCS_REG (Id, 0x38), Addr);
  TB_MMW (TB_TCS_REG (Id, 0x3C), Data);
  TB_MMW (TB_TCS_REG (Id, 0x2C), 1U);

  En = TB_MMR (TB_TCS_REG (Id, 0x24));
  En &= ~(1U << 24); TB_MMW (TB_TCS_REG (Id, 0x24), En); (VOID)TB_MMR (TB_TCS_REG (Id, 0x24));
  En &= ~(1U << 16); TB_MMW (TB_TCS_REG (Id, 0x24), En); (VOID)TB_MMR (TB_TCS_REG (Id, 0x24));
  En |=  (1U << 16); TB_MMW (TB_TCS_REG (Id, 0x24), En); (VOID)TB_MMR (TB_TCS_REG (Id, 0x24));
  En |=  (1U << 24); TB_MMW (TB_TCS_REG (Id, 0x24), En);

  for (I = 0; I < 200000; I++) {
    St = TB_MMR (TB_RSC_TCS_B + 0x04);
    if ((St & (1U << Id)) != 0) {
      break;
    }
    gBS->Stall (1);
  }

  TB_MMW (TB_TCS_REG (Id, 0x2C), SvCmdEn);
  for (I = 0; I < 4; I++) {
    TB_MMW (TB_TCS_CMD (Id, I, 0x34), SvMsg[I]);
    TB_MMW (TB_TCS_CMD (Id, I, 0x38), SvAddr[I]);
    TB_MMW (TB_TCS_CMD (Id, I, 0x3C), SvData[I]);
  }
  TB_MMW (TB_RSC_TCS_B + 0x08, 1U << Id);
  return (St & (1U << Id)) != 0;
}

STATIC
VOID
TbRailSet (
  IN CONST CHAR8  *Name,
  IN UINT32       Uv,
  IN INT32        Mode
  )
{
  UINT32   Addr = TbCmdDbAddr (Name);
  BOOLEAN  Ok1, Ok2 = TRUE, Ok3;

  if (Addr == 0) {
    TbLog ("[PCIE] rail %a: not in cmd-db\n", Name);
    return;
  }
  Ok1 = TbRpmhWrite (Addr + 0x0, Uv / 1000U);
  if (Mode >= 0) {
    Ok2 = TbRpmhWrite (Addr + 0x8, (UINT32)Mode);
  }
  Ok3 = TbRpmhWrite (Addr + 0x4, 1U);
  TbLog ("[PCIE] rail %a (0x%05x) -> %u mV mode=%d ok=%u/%u/%u\n",
         Name, Addr, Uv / 1000U, Mode, Ok1 ? 1 : 0, Ok2 ? 1 : 0, Ok3 ? 1 : 0);
}

STATIC UINT32  mTbQmpOff = 0;

STATIC
BOOLEAN
TbQmpWait (
  IN UINT64  Reg,
  IN UINT32  Want,
  IN UINT32  Ms
  )
{
  UINT32  I;

  for (I = 0; I < Ms * 10U; I++) {
    if (TB_MMR (Reg) == Want) {
      return TRUE;
    }
    gBS->Stall (100);
  }
  return TB_MMR (Reg) == Want;
}

STATIC
BOOLEAN
TbQmpOpen (
  VOID
  )
{
  BOOLEAN  A, B, C;

  if ((TB_MMR (TB_QMP_B) != 0x4D41494CU) || (TB_MMR (TB_QMP_B + 0x4) != 1U) || (TB_MMR (TB_QMP_B + 0x34) < 0x44U)) {
    TbLog ("[PCIE] qmp: bad desc magic=0x%08x ver=%u\n", TB_MMR (TB_QMP_B), TB_MMR (TB_QMP_B + 0x4));
    return FALSE;
  }
  mTbQmpOff = TB_MMR (TB_QMP_B + 0x38);
  if ((TB_MMR (TB_QMP_B + 0x24) == 0xFFFFU) &&
      (TB_MMR (TB_QMP_B + 0x30) == 0xFFFFU) &&
      (TB_MMR (TB_QMP_B + 0x14) == 0xFFFFU))
  {
    TbLog ("[PCIE] qmp: already open (off=0x%x)\n", mTbQmpOff);
    return TRUE;
  }
  TB_MMW (TB_QMP_B + 0x10, TB_MMR (TB_QMP_B + 0x0C));
  TB_MMW (TB_QMP_B + 0x24, 0xFFFFU);
  TB_MMW (TB_IPCC_B + 0x0C, 0);
  A = TbQmpWait (TB_QMP_B + 0x28, 0xFFFFU, 1000);
  TB_MMW (TB_QMP_B + 0x2C, 0xFFFFU);
  TB_MMW (TB_IPCC_B + 0x0C, 0);
  B = TbQmpWait (TB_QMP_B + 0x14, 0xFFFFU, 1000);
  TB_MMW (TB_QMP_B + 0x18, 0xFFFFU);
  TB_MMW (TB_IPCC_B + 0x0C, 0);
  C = TbQmpWait (TB_QMP_B + 0x30, 0xFFFFU, 1000);
  TbLog ("[PCIE] qmp open: A=%u B=%u C=%u off=0x%x\n", A ? 1 : 0, B ? 1 : 0, C ? 1 : 0, mTbQmpOff);
  return A && B && C;
}

STATIC
BOOLEAN
TbQmpSend (
  IN CONST CHAR8  *Msg
  )
{
  UINT32   Buf[16];
  UINT32   I;
  BOOLEAN  Ok;

  ZeroMem (Buf, sizeof (Buf));
  CopyMem (Buf, Msg, MIN (AsciiStrLen (Msg), sizeof (Buf) - 1));
  if (!TbQmpWait (TB_QMP_B + mTbQmpOff, 0, 100)) {
    return FALSE;
  }
  for (I = 0; I < 16; I++) {
    TB_MMW (TB_QMP_B + mTbQmpOff + 4 + 4ULL * I, Buf[I]);
  }
  TB_MMW (TB_QMP_B + mTbQmpOff, sizeof (Buf));
  (VOID)TB_MMR (TB_QMP_B + mTbQmpOff);
  TB_MMW (TB_IPCC_B + 0x0C, 0);
  Ok = TbQmpWait (TB_QMP_B + mTbQmpOff, 0, 1000);
  if (!Ok) {
    TB_MMW (TB_QMP_B + mTbQmpOff, 0);
  }
  return Ok;
}

STATIC
BOOLEAN
TbSpmiChWriteByte (
  IN UINT32  Apid,
  IN UINT8   RegOff,
  IN UINT8   Val
  )
{
  UINT64  Off = TB_SPMI_CHNLS + 0x1000ULL * Apid;
  UINT32  I, St = 0;

  TB_MMW (Off + 0x10, Val);
  __asm__ __volatile__ ("dsb sy" ::: "memory");
  TB_MMW (Off + 0x00, ((UINT32)RegOff << 4));                     // EXT_WRITEL, 1 byte
  __asm__ __volatile__ ("dsb sy" ::: "memory");
  for (I = 0; I < 1000; I++) {
    St = TB_MMR (Off + 0x08);
    if ((St & 1U) != 0) {
      break;
    }
    gBS->Stall (1);
  }
  return ((St & 1U) != 0) && ((St & 0xEU) == 0);
}

STATIC
VOID
TbPmk8550SleepClkSetup (
  VOID
  )
{
  UINT32  Ver, Apid, Found = 0xFFFFFFFFU, Owner = 0xFFU;
  UINT8   R40 = 0xEE, R41 = 0xEE, R42 = 0xEE, R44 = 0xEE, R45 = 0xEE, R46 = 0xEE;

  Ver = TB_MMR (TB_SPMI_CORE);
  if ((Ver & 0xF0000000U) != 0x70000000U) {
    TbLog ("[PCIE] pmk8550: SPMI ver=0x%08x unexpected\n", Ver);
    return;
  }
  for (Apid = 0; Apid < 1024; Apid++) {
    UINT32  V = TB_MMR (TB_SPMI_CORE + 0x2000 + 4ULL * Apid);
    if ((V != 0) && (((V >> 8) & 0xFFFU) == 0x0BAU)) {
      Found = Apid;
      Owner = TB_MMR (TB_SPMI_CNFG + 4ULL * Apid) & 7U;
      break;
    }
  }
  if (Found == 0xFFFFFFFFU) {
    TbLog ("[PCIE] pmk8550 gpio3 (0x0BA): not mapped in SPMI\n");
    return;
  }
  ShellSpmiObsReadByte (0x0BA, 0x40, &R40);
  ShellSpmiObsReadByte (0x0BA, 0x41, &R41);
  ShellSpmiObsReadByte (0x0BA, 0x42, &R42);
  ShellSpmiObsReadByte (0x0BA, 0x44, &R44);
  ShellSpmiObsReadByte (0x0BA, 0x45, &R45);
  ShellSpmiObsReadByte (0x0BA, 0x46, &R46);
  TbLog ("[PCIE] pmk8550 gpio3 apid=%u owner=%u pre: 40=%02x 41=%02x 42=%02x 44=%02x 45=%02x 46=%02x\n",
         Found, Owner, R40, R41, R42, R44, R45, R46);

  if (Owner == 0U) {
    BOOLEAN  W1 = TbSpmiChWriteByte (Found, 0x40, 0x01);
    BOOLEAN  W2 = TbSpmiChWriteByte (Found, 0x41, 0x00);
    BOOLEAN  W3 = TbSpmiChWriteByte (Found, 0x42, 0x05);
    BOOLEAN  W4 = TbSpmiChWriteByte (Found, 0x44, 0x02);
    BOOLEAN  W5 = TbSpmiChWriteByte (Found, 0x45, 0x03);
    BOOLEAN  W6 = TbSpmiChWriteByte (Found, 0x46, 0x80);
    TbDelayMs (5);
    ShellSpmiObsReadByte (0x0BA, 0x44, &R44);
    ShellSpmiObsReadByte (0x0BA, 0x46, &R46);
    TbLog ("[PCIE] pmk8550 gpio3 wr=%u%u%u%u%u%u post: 44=%02x 46=%02x\n",
           W1 ? 1 : 0, W2 ? 1 : 0, W3 ? 1 : 0, W4 ? 1 : 0, W5 ? 1 : 0, W6 ? 1 : 0, R44, R46);
  } else {
    TbLog ("[PCIE] pmk8550 gpio3 owned by EE%u (not writing)\n", Owner);
  }
}

STATIC
VOID
TbPcie0BringUp (
  IN EFI_HANDLE  EspHandle
  )
{
  BOOLEAN  Keep;
  BOOLEAN  Probe;
  BOOLEAN  LinkUp = FALSE;
  UINT32   Pass, I, V, K;
  UINT64   TWlan = 0, TCrm = 0, TPhy = 0, TPerst = 0;
  UINT32   PhyN = (UINT32)(sizeof (mTbPciePhySeq) / sizeof (mTbPciePhySeq[0]));

  // dbg103-wifi: bring up PCIe0 + WCN7850 in KEEP mode by default unless \NO_WIFI.TXT
  // is present (emergency escape hatch) or \PCIE_PROBE.TXT requests probe-and-teardown.
  if (TbEspFileExists (EspHandle, L"\\NO_WIFI.TXT")) {
    return;
  }
  Probe = TbEspFileExists (EspHandle, L"\\PCIE_PROBE.TXT");
  Keep  = !Probe;

  mTbLogBuf   = AllocateZeroPool (TB_LOG_CAP);
  mTbLogLen   = 0;
  mTbLogQuiet = FALSE;

  TbLog ("=== TB710FU PCIe0 / WCN7850 bring-up (mode=%a, phy=%u) ===\n",
         Keep ? "KEEP" : "PROBE_ONLY", PhyN);

  if (!TbEnsureMmio (TB_GCC_B, 0x80000, "GCC") ||
      !TbEnsureMmio (TB_PARF_B, 0x8000, "PARF_PHY") ||
      !TbEnsureMmio (TB_PCIE_CRM_B, 0x6000, "PCIE_CRM") ||
      !TbEnsureMmio (TB_PCIE_SM_B, 0x7000, "PCIE_SM") ||
      !TbEnsureMmio (0x01F00000ULL, 0x100000, "TCSR") ||
      !TbEnsureMmio (TB_QMP_B, 0x1000, "QMP") ||
      !TbEnsureMmio (TB_IPCC_B, 0x1000, "IPCC") ||
      !TbEnsureMmio (TB_TLMM_B, 0x1000000, "TLMM") ||
      !TbEnsureMmio (TB_SMMU_B, 0x100000, "SMMU") ||
      !TbEnsureMmio (TB_DBI_B, 0x200000, "PCIE0_AXI") ||
      !TbEnsureMmio (TB_MEM_B, 0x3E00000, "PCIE0_MEM"))
  {
    TbLog ("[PCIE] MMIO mapping failed, aborting\n");
    goto FinishLog;
  }

  TbLog ("[PCIE] pre: gpll0=0x%08x pcie0_gdsc=0x%08x phy_gdsc=0x%08x tcsr_clkref=0x%08x\n",
         TB_MMR (TB_GCC_B + 0x0), TB_MMR (TB_GCC_B + 0x6B004),
         TB_MMR (TB_GCC_B + 0x6C000), TB_MMR (TB_TCSR_CLKREF));

  // 1. PMK8550 GPIO3 32 kHz sleep clock (safe: writes ONLY if EE0 owns PPID 0x0BA)
  TbPmk8550SleepClkSetup ();

  // 2. Android power-off pin state: PERST# high while WLAN_EN low; CLKREQ/WAKE pull-up
  TbGpioCfg (94, 0x201, 1);
  TbGpioCfg (95, 3, -1);
  TbGpioCfg (96, 3, -1);

  // 3. AOP wlan_pdc QMP table (exact SM8650 WCN7850 rail voltage levels)
  if (TbQmpOpen ()) {
    STATIC CONST CHAR8  *Msgs[] = {
      "{class: wlan_pdc, ss: rf, res: s3c.v, upval: 916}",  "{class: wlan_pdc, ss: rf, res: s3c.v, dwnval: 612}",
      "{class: wlan_pdc, ss: rf, res: s1c.v, upval: 1316}", "{class: wlan_pdc, ss: rf, res: s1c.v, dwnval: 944}",
      "{class: wlan_pdc, ss: rf, res: s6c.v, upval: 1864}", "{class: wlan_pdc, ss: rf, res: s6c.v, dwnval: 1820}",
      "{class: wlan_pdc, ss: rf, res: s3c.v, upval: 916}",  "{class: wlan_pdc, ss: rf, res: s3c.v, dwnval: 612}",
      "{class: wlan_pdc, ss: rf, res: s1c.v, upval: 1316}", "{class: wlan_pdc, ss: rf, res: s1c.v, dwnval: 944}",
      "{class: wlan_pdc, ss: rf, res: s6c.v, upval: 1864}", "{class: wlan_pdc, ss: rf, res: s6c.v, dwnval: 1820}",
      "{class: wlan_pdc, ss: bb, res: s2c.v, upval: 976}",  "{class: wlan_pdc, ss: bb, res: s2c.v, dwnval: 512}",
      "{class: wlan_pdc, ss: bb, res: s4i.v, upval: 940}",  "{class: wlan_pdc, ss: bb, res: s4i.v, dwnval: 420}",
    };
    UINT32  QOk = 0;
    for (K = 0; K < (UINT32)(sizeof (Msgs) / sizeof (Msgs[0])); K++) {
      if (TbQmpSend (Msgs[K])) {
        QOk++;
      }
    }
    TbLog ("[PCIE] qmp wlan_pdc: %u/%u ok\n", QOk, (UINT32)(sizeof (Msgs) / sizeof (Msgs[0])));
  }

  // 4. Route SW_CTRL (GPIO 18/19) + WAKE (GPIO 96) to MPM/PDC so AOP raises WCN rails
  TB_MMW (TB_TLMM_B + 0x1000ULL * 18 + 8, 0x7C2);
  TB_MMW (TB_TLMM_B + 0x1000ULL * 19 + 8, 0x7C2);
  TB_MMW (TB_TLMM_B + 0x1000ULL * 96 + 8, 0x7C2);

  // 5. PCIe CESTA sequencer + CRM probe votes
  {
    STATIC CONST UINT32  SmSeq[13] = {
      0x1C018081, 0x70074002, 0x50028000, 0x28007003, 0x80804002, 0x70021C01, 0x18001802,
      0x70005000, 0x10004000, 0x80814002, 0x18001C01, 0x1C018080, 0x00000100
    };
    STATIC CONST UINT32  SmBranch[7] = { 0x04, 0x1C, 0x24, 0x2C, 0, 0, 0 };

    for (K = 0; K < (UINT32)(sizeof (mTbPcieCrmProbe) / sizeof (mTbPcieCrmProbe[0])); K++) {
      TB_MMW (mTbPcieCrmProbe[K][0], mTbPcieCrmProbe[K][1]);
    }
    TB_MMW (TB_PCIE_SM_B + 0x1040, 0);
    TB_MMW (TB_PCIE_SM_B + 0x1048, 0);
    for (K = 0; K < 13; K++) {
      TB_MMW (TB_PCIE_SM_B + 4ULL * K, SmSeq[K]);
    }
    for (K = 0; K < 7; K++) {
      TB_MMW (TB_PCIE_SM_B + 0x1000 + 4ULL * K, SmBranch[K]);
    }
    TB_MMW (TB_PCIE_SM_B + 0x1090, 1);
    TbDelayMs (1);
  }

  // 6. RPMh rails (TB710FU sm8650-lenovo-tb710fu.dts wcn7850-pmu + pcie0_phy)
  TbRailSet ("ldoi3",  1200000, 7);
  TbRailSet ("ldoi1",   880000, 7);
  TbRailSet ("smpc3",   916000, -1);
  TbRailSet ("smpc2",   976000, -1);
  TbRailSet ("smpi4",   940000, -1);
  TbRailSet ("ldoc3",  1200000, 7);
  TbRailSet ("ldob15", 1800000, 7);
  TbRailSet ("ldok6",  1800000, 7);                               // optional; skipped cleanly if absent
  TbRailSet ("smpc1",  1315000, 7);
  TbRailSet ("smpc6",  1863000, -1);
  {
    UINT32  Ck = TbCmdDbAddr ("clka1");
    if (Ck != 0) {
      BOOLEAN  CkOk = TbRpmhWrite (Ck + 0x4, 1U);                 // DEFINE_CLK_RPMH_VRM -> offset +4
      TbLog ("[PCIE] clka1 (0x%05x+4) -> 1 ok=%u\n", Ck, CkOk ? 1 : 0);
    }
  }
  TbDelayMs (300);

  // Timing-critical WLAN_EN -> CRM -> PHY -> PERST# window (suppress serial printing inside)
  mTbLogQuiet = TRUE;
  TWlan = TbNowUs ();
  TbGpioCfg (17, (7U << 6) | 3U | (1U << 9), 1);                  // BT_EN high
  gBS->Stall (2000);
  TbGpioCfg (16, (7U << 6) | 3U | (1U << 9), 1);                  // WLAN_EN high
  gBS->Stall (1500);
  TbGpioCfg (95, (1U << 2) | 3U, -1);                             // CLKREQ func 1
  TbGpioCfg (96, 3U, -1);                                         // WAKE input pull-up
  TbGpioCfg (94, 0x201, 0);                                       // PERST# asserted (low)

  // 7. CRM power-state tables + channel switches
  for (K = 0; K < (UINT32)(sizeof (mTbPcieCrmPwr) / sizeof (mTbPcieCrmPwr[0])); K++) {
    TB_MMW (mTbPcieCrmPwr[K][0], mTbPcieCrmPwr[K][1]);
    if (mTbPcieCrmPwr[K][0] == 0x1D02020U) {
      UINT32  W, S0 = TB_MMR (0x1D02000ULL), S1 = S0;
      for (W = 0; W < 100 && S1 == S0; W++) {
        gBS->Stall (100);
        S1 = TB_MMR (0x1D02000ULL);
      }
    }
  }
  TCrm = TbNowUs ();

  // 8. Reference clock, PHY GDSC, GCC clocks
  TB_MMW (TB_TCSR_CLKREF, TB_MMR (TB_TCSR_CLKREF) | 1U);
  TB_MMW (TB_GCC_B + 0x5214C, TB_MMR (TB_GCC_B + 0x5214C) & ~(1U << 3));
  TB_MMW (TB_GCC_B + 0x6C000, TB_MMR (TB_GCC_B + 0x6C000) & ~1U);
  TbPollMask (TB_GCC_B + 0x6C000, 0x80000000U, 0x80000000U, 20000);

  // aux RCG (XO)
  TB_MMW (TB_GCC_B + 0x6B078, 0);
  TB_MMW (TB_GCC_B + 0x6B074, TB_MMR (TB_GCC_B + 0x6B074) | 2U);
  TB_MMW (TB_GCC_B + 0x6B074, TB_MMR (TB_GCC_B + 0x6B074) | 1U);
  TbPollMask (TB_GCC_B + 0x6B074, 1U, 0, 2000);

  // phy_rchng RCG (XO div1, Android sequence)
  TB_MMW (TB_GCC_B + 0x6B058, 2U);
  TB_MMW (TB_GCC_B + 0x6B05C, 0x100001U);
  TB_MMW (TB_GCC_B + 0x6B058, 0x13U);
  TbPollMask (TB_GCC_B + 0x6B058, 1U, 0, 2000);
  TB_MMW (TB_GCC_B + 0x6B058, 0);

  TB_MMW (TB_GCC_B + 0x52008, TB_MMR (TB_GCC_B + 0x52008) | 0x6FU);
  TB_MMW (TB_GCC_B + 0x52000, TB_MMR (TB_GCC_B + 0x52000) | (1U << 12) | (1U << 19) | (1U << 22));
  TbDelayMs (1);

  for (Pass = 0; Pass < 2; Pass++) {
    if (Pass > 0) {
      TB_MMW (TB_TLMM_B + 0x1000ULL * 94 + 4, 0);
      TB_MMW (TB_PARF_B + 0x1B0, 0);
      TbDelayMs (100);
    }

    // Core + link-down BCR pulse
    TB_MMW (TB_GCC_B + 0x6B000, 1U);
    TB_MMW (TB_GCC_B + 0x6C014, 1U);
    TbDelayMs (1);
    TB_MMW (TB_GCC_B + 0x6B000, 0);
    TB_MMW (TB_GCC_B + 0x6C014, 0);
    TbDelayMs (1);

    // PARF init
    TB_MMW (TB_PARF_B + 0x1000, 4U);
    TB_MMW (TB_PARF_B + 0x20, 0);
    TB_MMW (TB_PARF_B + 0x40, 0x900U);
    TB_MMW (TB_PARF_B + 0x350, 0);
    TB_MMW (TB_PARF_B + 0x0, 0x365EU);
    TB_MMW (TB_PARF_B + 0x174, 0x13U);
    TB_MMW (TB_PARF_B + 0x22C, 0);
    TB_MMW (TB_PARF_B + 0x22C, 0x7F80D202U);
    TB_MMW (TB_PARF_B + 0x358, 0x4000000U);
    TB_MMW (TB_PARF_B + 0x1A8, 0x80000014U);

    // PHY BCR + pipe clock + 114-entry sequence
    TB_MMW (TB_GCC_B + 0x6C01C, 1U);
    TbDelayMs (1);
    TB_MMW (TB_GCC_B + 0x6C01C, 0);
    TbDelayMs (1);
    TB_MMW (TB_GCC_B + 0x6B070, 0);
    TB_MMW (TB_GCC_B + 0x52008, TB_MMR (TB_GCC_B + 0x52008) | (1U << 4));
    for (I = 0; I < PhyN; I++) {
      TB_MMW (TB_PHY_B + mTbPciePhySeq[I][0], mTbPciePhySeq[I][1]);
      if (mTbPciePhySeq[I][2] != 0) {
        gBS->Stall (mTbPciePhySeq[I][2]);
      }
    }
    TbPollMask (TB_PHY_B + 0x214, 1U << 6, 0, 200000);
    TPhy = TbNowUs ();

    // PERST# release + DBI EQ + LTSSM enable
    TbDelayMs (10);
    TB_MMW (TB_PARF_B + 0x2C4, 0x68U);
    TB_MMW (TB_PARF_B + 0x2C4, 0x168U);
    TB_MMW (TB_DBI_B + 0x714, 0x8000020U);
    TB_MMW (TB_TLMM_B + 0x1000ULL * 94 + 4, 2U);                  // PERST# released
    TPerst = TbNowUs ();
    mTbLogQuiet = FALSE;

    TbDelayMs (1);
    TB_MMW (TB_DBI_B + 0x8BC, TB_MMR (TB_DBI_B + 0x8BC) | 1U);
    TB_MMW (TB_DBI_B + 0x80C, 0x130190U);
    TB_MMW (TB_DBI_B + 0x890, 0x2001U);
    TB_MMW (TB_DBI_B + 0x8A8, 0xC000060U);
    TB_MMW (TB_DBI_B + 0x890, 0x2000U);
    TB_MMW (TB_DBI_B + 0x8AC, 0x155A0U);
    TB_MMW (TB_DBI_B + 0x8BC, 0x5BF41U);
    TB_MMW (TB_DBI_B + 0x154, 0x55555555U);
    TB_MMW (TB_DBI_B + 0x8BC, 0x5BF40U);
    TB_MMW (TB_DBI_B + 0xA0, 0x10041U);
    TB_MMW (TB_DBI_B + 0x78, 0x105810U);
    TB_MMW (TB_PARF_B + 0x1B0, 0x100U);                           // LTSSM enable

    for (I = 0; I < 3; I++) {
      TbDelayMs (100);
      V = TB_MMR (TB_DBI_B + 0x72C);
      LinkUp = ((V & 0x10U) != 0) && ((V & (1U << 29)) == 0);
      TbLog ("[PCIE] pass%u t=%ums ltssm=0x%08x dbg1=0x%08x linkup=%u phy214=0x%x\n",
             Pass, (I + 1) * 100, TB_MMR (TB_PARF_B + 0x1B0), V, LinkUp ? 1 : 0, TB_MMR (TB_PHY_B + 0x214));
      if (LinkUp) {
        break;
      }
    }
    if (LinkUp) {
      break;
    }
  }
  mTbLogQuiet = FALSE;

  TbLog ("[PCIE] timing us: crm=%lu phy=%lu perst=%lu | sw_ctrl g18=%u g19=%u clkreq=%u wake=%u pipe_halt=0x%08x\n",
         TCrm - TWlan, TPhy - TWlan, TPerst - TWlan,
         TB_MMR (TB_TLMM_B + 0x12004) & 1U, TB_MMR (TB_TLMM_B + 0x13004) & 1U,
         TB_MMR (TB_TLMM_B + 0x5F004) & 1U, TB_MMR (TB_TLMM_B + 0x60004) & 1U,
         TB_MMR (TB_GCC_B + 0x6B048));
  TbLog ("[PCIE] RC cfg: id=0x%08x cmd=0x%08x class=0x%08x lnksta=0x%08x\n",
         TB_MMR (TB_DBI_B + 0), TB_MMR (TB_DBI_B + 4), TB_MMR (TB_DBI_B + 8), TB_MMR (TB_DBI_B + 0x80));

  if (LinkUp) {
    TbDelayMs (100);
    TB_MMW (TB_DBI_B + 0x18, 0x00010100U);                        // pri 0, sec 1, sub 1
    TB_MMW (TB_DBI_B + 0x04, TB_MMR (TB_DBI_B + 0x04) | 6U);      // MEM + BME

    // Outbound iATU CFG shift mode (dev 0 -> CFG0, dev 1..31 -> CFG1 bus 0x7F -> UR)
    TB_MMW (TB_ATU_B + 0x00, 4U);
    TB_MMW (TB_ATU_B + 0x08, (UINT32)TB_CFG_B);
    TB_MMW (TB_ATU_B + 0x0C, 0);
    TB_MMW (TB_ATU_B + 0x10, (UINT32)TB_CFG_B + 0x7FFFU);
    TB_MMW (TB_ATU_B + 0x14, 0x01000000U);
    TB_MMW (TB_ATU_B + 0x18, 0);
    TB_MMW (TB_ATU_B + 0x04, 0x90000000U);                        // ENABLE | CFG_SHIFT_MODE

    TB_MMW (TB_ATU_B + 0x200 + 0x00, 5U);
    TB_MMW (TB_ATU_B + 0x200 + 0x08, (UINT32)TB_CFG_B + 0x8000U);
    TB_MMW (TB_ATU_B + 0x200 + 0x0C, 0);
    TB_MMW (TB_ATU_B + 0x200 + 0x10, (UINT32)TB_CFG_B + 0xFFFFFU);
    TB_MMW (TB_ATU_B + 0x200 + 0x14, 0x7F000000U);
    TB_MMW (TB_ATU_B + 0x200 + 0x18, 0);
    TB_MMW (TB_ATU_B + 0x200 + 0x04, 0x80000000U);

    // PARF BDF -> SID 0x1401 for EP (RID 0x100)
    TB_MMW (TB_PARF_B + 0x2C00, 0);
    TB_MMW (TB_PARF_B + 0x2000, 0);
    TB_MMW (TB_PARF_B + 0x2054, 0x01000100U);

    TbLog ("[PCIE] EP cfg: d0f0=0x%08x cmd=0x%08x class=0x%08x bar0=0x%08x d0f1=0x%08x d1f0=0x%08x\n",
           TB_MMR (TB_CFG_B + 0), TB_MMR (TB_CFG_B + 4), TB_MMR (TB_CFG_B + 8),
           TB_MMR (TB_CFG_B + 0x10), TB_MMR (TB_CFG_B + 0x1000), TB_MMR (TB_CFG_B + 0x8000));
  }

  if (Keep && LinkUp) {
    // Prepare Root Port + WCN7850 MSI (GICv3 MBI 0x17110040 / SPI 800..815) + SMMU64 0x1401
    TB_MMW (TB_DBI_B + 0x8BC, TB_MMR (TB_DBI_B + 0x8BC) | 1U);
    TB_MMW (TB_DBI_B + 0x08, (TB_MMR (TB_DBI_B + 0x08) & 0xFFU) | 0x06040000U);
    TB_MMW (TB_DBI_B + 0x40, (TB_MMR (TB_DBI_B + 0x40) & 0xFFFF00FFU) | 0x00007000U);
    TB_MMW (TB_DBI_B + 0x3C, (TB_MMR (TB_DBI_B + 0x3C) & 0xFFFF00FFU) | 0x00000100U);
    TB_MMW (TB_DBI_B + 0x8BC, TB_MMR (TB_DBI_B + 0x8BC) & ~1U);
    TB_MMW (TB_DBI_B + 0x20, 0x0000FFF0U);
    TB_MMW (TB_DBI_B + 0x24, 0x0000FFF0U);
    TB_MMW (TB_ATU_B + 0x400 + 0x04, 0);

    // Pre-program WCN7850 MSI Capability (0x50) -> MBI 0x17110040, base data 800, 16 vectors.
    // Note: WCN7850 MSI cap (0x014B7005) is 32-bit (bit7=0) + Per-Vector Maskable (bit8=1):
    //   0x54=Addr(32b), 0x58=Data(16b), 0x5C=Mask(32b)=0!
    if ((TB_MMR (TB_CFG_B + 0x50) & 0xFFU) == 0x05U) {
      UINT16   MsiCtl = *(volatile UINT16 *)(UINTN)(TB_CFG_B + 0x52);
      BOOLEAN  Is64   = (MsiCtl & 0x0080U) != 0;
      BOOLEAN  HasMsk = (MsiCtl & 0x0100U) != 0;
      UINT32   DatOff = Is64 ? 0x5CU : 0x58U;
      UINT32   MskOff = Is64 ? 0x60U : 0x5CU;

      *(volatile UINT16 *)(UINTN)(TB_CFG_B + 0x52) = (UINT16)((MsiCtl & ~0x0071U) | 0x0040U);
      TB_MMW (TB_CFG_B + 0x54, 0x17110040U);
      if (Is64) {
        TB_MMW (TB_CFG_B + 0x58, 0U);
      }
      *(volatile UINT16 *)(UINTN)(TB_CFG_B + DatOff) = 800U;
      if (HasMsk) {
        TB_MMW (TB_CFG_B + MskOff, 0U);
      }
      *(volatile UINT16 *)(UINTN)(TB_CFG_B + 0x52) = (UINT16)((MsiCtl & ~0x0071U) | 0x0041U);
      TbLog ("[PCIE] EP MSI(%a) pre-armed: cap50=0x%08x lo=0x%08x dat=0x%04x msk=0x%08x\n",
             Is64 ? "64b" : "32b", TB_MMR (TB_CFG_B + 0x50), TB_MMR (TB_CFG_B + 0x54),
             (UINT32)(*(volatile UINT16 *)(UINTN)(TB_CFG_B + DatOff)),
             HasMsk ? TB_MMR (TB_CFG_B + MskOff) : 0U);
    }

    TbSmmuForgetSid (0x1401);
    TbSmmuBypassSid64 (0x1401);
    TbLog ("[PCIE] KEEP: PCIe0 + WCN7850 left UP for Windows (RP class=0x%08x)\n", TB_MMR (TB_DBI_B + 8));
  } else {
    if (LinkUp) {
      // Probe-only BAR0 MMIO verification before clean teardown
      UINT32  Sz0, SzHi;
      TB_MMW (TB_DBI_B + 0x20, 0x60306020U);
      TB_MMW (TB_DBI_B + 0x24, 0x0000FFF0U);
      TB_MMW (TB_CFG_B + 0x10, 0xFFFFFFFFU);
      TB_MMW (TB_CFG_B + 0x14, 0xFFFFFFFFU);
      Sz0  = TB_MMR (TB_CFG_B + 0x10);
      SzHi = TB_MMR (TB_CFG_B + 0x14);
      TB_MMW (TB_CFG_B + 0x10, (UINT32)TB_MEM_B);
      TB_MMW (TB_CFG_B + 0x14, 0);
      TB_MMW (TB_CFG_B + 0x04, TB_MMR (TB_CFG_B + 0x04) | 6U);
      TbLog ("[PCIE] PROBE BAR0 size=0x%08x/%08x bar0[0..3]=%08x %08x %08x %08x\n",
             Sz0, SzHi, TB_MMR (TB_MEM_B + 0), TB_MMR (TB_MEM_B + 4),
             TB_MMR (TB_MEM_B + 8), TB_MMR (TB_MEM_B + 12));
    }

    // Safe teardown: ONLY power off WCN-exclusive pins/rails; NEVER drop shared DSI/UFS/USB rails!
    TB_MMW (TB_PARF_B + 0x1B0, 0);
    TB_MMW (TB_TLMM_B + 0x1000ULL * 94 + 4, 0);
    TB_MMW (TB_TLMM_B + 0x1000ULL * 16 + 4, 0);
    TB_MMW (TB_TLMM_B + 0x1000ULL * 17 + 4, 0);
    {
      STATIC CONST CHAR8  *Excl[] = { "clka1", "ldoc3", "smpi4", "smpc2", "ldok6" };
      for (K = 0; K < (UINT32)(sizeof (Excl) / sizeof (Excl[0])); K++) {
        UINT32  Addr = TbCmdDbAddr (Excl[K]);
        if (Addr != 0) {
          TbRpmhWrite (Addr + 0x4, 0);
        }
      }
    }
    TbLog ("[PCIE] PROBE teardown done (shared DSI/UFS/USB rails untouched)\n");
  }

FinishLog:
  if (mTbLogBuf != NULL) {
    if (mTbLogLen > 0) {
      TbEspWriteFile (EspHandle, L"\\PCIE_PROBE.LOG", mTbLogBuf, mTbLogLen);
    }
    FreePool (mTbLogBuf);
    mTbLogBuf = NULL;
    mTbLogLen = 0;
  }
}

#endif // TB710_BRINGUP_H_
