/*
 * Intel ACPI Component Architecture
 * AML/ASL+ Disassembler version 20251212 (64-bit version)
 * Copyright (c) 2000 - 2025 Intel Corporation
 * 
 * Disassembling to symbolic ASL+ operators
 *
 * Disassembly of DSDT.aml
 *
 * Original Table Header:
 *     Signature        "DSDT"
 *     Length           0x000000EC (236)
 *     Revision         0x02
 *     Checksum         0x81
 *     OEM ID           "TB710F"
 *     OEM Table ID     "TB710FUP"
 *     OEM Revision     0x00000001 (1)
 *     Compiler ID      "ALMA"
 *     Compiler Version 0x00000001 (1)
 */
DefinitionBlock ("", "DSDT", 2, "TB710F", "TB710FUP", 0x00000001)
{
    Scope (\_SB)
    {
        /*
         * S0ix: ACPI low-power-idle hierarchy (ACPI0010 container + _LPI).
         * PSCI composite states from sm8650.dtsi (WorstCaseWakeupLatency = exit latency):
         *   CPU rail power collapse 0x40000004
         *     silver (A520, MPIDR 0x0)      min 6700 us, exit 750 us
         *     gold   (A720, MPIDR 0x300-600) min 8136 us, exit 1200 us (DTS 1300 us, <=1300.1 us Windows cap)
         *     prime  (X4,   MPIDR 0x700)     min 7480 us, exit 1200 us (DTS 1350 us, <=1300.1 us Windows cap)
         *   platform.DRIPS disabled (Flags=Zero): without qcpep8650 programming APSS RSC/PDC
         *   wakeup timers, both 0x4100C344 and 0x41000044 exit in 2-19 us (168-198 kHz Spurious Wake
         *   spin storm); matches Qualcomm Kailua DSDT PEPI=0 behavior. Per-core 0x40000004 C2 stays
         *   active at 97-100% residency with 0 spurious wakes.
         *   (shortcut: cluster/CX states disabled until qcpep/RSC wake timer is wired.)
         * GICC UID -> core: UID0=cpu0, UID1..4=cpu3..6, UID5=cpu7.
         */
        Device (SYSM)
        {
            Name (_HID, "ACPI0010")
            Name (_UID, 0x00100000)

            Name (_LPI, Package ()
            {
                Zero,       /* Revision */
                0x01000000, /* Level ID (OS-coordinated) */
                One,        /* State count */
                Package ()
                {
                    9144,       /* MinResidency (us) — sm8650.dtsi cluster-sleep-0 */
                    2350,       /* WorstCaseWakeupLatency (exit-latency-us = 0x92e) */
                    Zero,       /* Flags: Disabled (both 0x41000044 & 0x4100C344 spurious-wake at ~198 kHz without RSC wake timer) */
                    Zero,       /* ArchContextLostFlags: Timer/GIC preserved */
                    Zero,       /* ResidencyCounterFrequency */
                    Zero,       /* EnabledParentState */
                    0x00000040, /* EntryMethod: fxppm adds Level ID 0x01000000 + CPU 0x40000004 -> 0x41000044 */
                    ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                    ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                    "platform.DRIPS"
                }
            })

            Name (LPIS, Package ()
                {
                    Zero, Zero, 0x02,
                    Package ()
                    {
                        One, One, One, Zero, Zero, Zero,
                        ResourceTemplate () { Register (FFixedHW, 0x20, 0x00, 0x00000000FFFFFFFF, 0x03,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        "WFI"
                    },
                    Package ()
                    {
                        6700, 750, One, 0x01, Zero, Zero,
                        ResourceTemplate () { Register (FFixedHW, 0x20, 0x00, 0x0000000040000004, 0x03,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        "Silver.PC"
                    }
                })

                Name (LPIG, Package ()
                {
                    Zero, Zero, 0x02,
                    Package ()
                    {
                        One, One, One, Zero, Zero, Zero,
                        ResourceTemplate () { Register (FFixedHW, 0x20, 0x00, 0x00000000FFFFFFFF, 0x03,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        "WFI"
                    },
                    Package ()
                    {
                        8136, 1200, One, 0x01, Zero, Zero,
                        ResourceTemplate () { Register (FFixedHW, 0x20, 0x00, 0x0000000040000004, 0x03,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        "Gold.PC"
                    }
                })

                Name (LPIP, Package ()
                {
                    Zero, Zero, 0x02,
                    Package ()
                    {
                        One, One, One, Zero, Zero, Zero,
                        ResourceTemplate () { Register (FFixedHW, 0x20, 0x00, 0x00000000FFFFFFFF, 0x03,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        "WFI"
                    },
                    Package ()
                    {
                        7480, 1200, One, 0x01, Zero, Zero,
                        ResourceTemplate () { Register (FFixedHW, 0x20, 0x00, 0x0000000040000004, 0x03,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        ResourceTemplate () { Register (SystemMemory, 0x00, 0x00, 0x0000000000000000, ,) },
                        "Prime.PC"
                    }
                })

                Device (CPU0)
                {
                    Name (_HID, "ACPI0007" /* Processor Device */)  // _HID: Hardware ID
                    Name (_UID, 0x00000000)  // _UID: Unique ID
                    Method (_LPI) { Return (LPIS) }
                }

                Device (CPU3)
                {
                    Name (_HID, "ACPI0007" /* Processor Device */)  // _HID: Hardware ID
                    Name (_UID, 0x00000001)  // _UID: Unique ID
                    Method (_LPI) { Return (LPIG) }
                }

                Device (CPU4)
                {
                    Name (_HID, "ACPI0007" /* Processor Device */)  // _HID: Hardware ID
                    Name (_UID, 0x00000002)  // _UID: Unique ID
                    Method (_LPI) { Return (LPIG) }
                }

                Device (CPU5)
                {
                    Name (_HID, "ACPI0007" /* Processor Device */)  // _HID: Hardware ID
                    Name (_UID, 0x00000003)  // _UID: Unique ID
                    Method (_LPI) { Return (LPIG) }
                }

                Device (CPU6)
                {
                    Name (_HID, "ACPI0007" /* Processor Device */)  // _HID: Hardware ID
                    Name (_UID, 0x00000004)  // _UID: Unique ID
                    Method (_LPI) { Return (LPIG) }
                }

                Device (CPU7)
                {
                    Name (_HID, "ACPI0007" /* Processor Device */)  // _HID: Hardware ID
                    Name (_UID, 0x00000005)  // _UID: Unique ID
                    Method (_LPI) { Return (LPIP) }
                }
        }

        /*
         * Physical buttons wake interrupt: GSIV 513 = GIC SPI 481 = PDC pin 1
         * (sm8650.dtsi: spmi@c400000 interrupts-extended = <&pdc 1 LEVEL_HIGH>).
         * tb710keys maps SPMI/PDC itself; this node only supplies the wake IRQ.
         */
        Device (PON0)
        {
            Name (_HID, "TB710001")
            Name (_UID, 0x00)
            Name (_CRS, ResourceTemplate ()
            {
                Interrupt (ResourceConsumer, Level, ActiveHigh, ExclusiveAndWake) { 513 }
            })
        }

        // dbg88/dbg92: minimal xHCI Host controller node (PNP0D10 -> inbox usbxhci.sys).
        // SM8650 usb@a600000: MMIO 0x0A600000 len 0x000FC100, GIC SPI 133 + 32 = GSIV 165 (0xA5).
        // dbg92: _CCA=Zero (matches SM8650 Windows 11 DSDT and CB[4] SCTLR=0x000000e0 non-coherent DMA).
        OperationRegion (UHC0, SystemMemory, 0x01D84000, 0xA0)
        Field (UHC0, DWordAcc, NoLock, Preserve)
        {
            Offset (0x18),
            AHIT,   32,
            Offset (0x20),
            IS__,   32,
            IE__,   32,
            Offset (0x30),
            HCS_,   32,
            HCE_,   32,
            ECPA,   32,
            ECDL,   32,
            Offset (0x4C),
            IACR,   32,
            TRLB,   32,
            TRLU,   32,
            TRDB,   32,
            Offset (0x60),
            TRRS,   32
        }

        OperationRegion (GIC9, SystemMemory, 0x17100124, 0x204)
        Field (GIC9, DWordAcc, NoLock, Preserve)
        {
            GEN9,   32,
            Offset (0x100),
            GPD9,   32,
            Offset (0x200),
            GAC9,   32
        }

        OperationRegion (SNP0, SystemMemory, 0x980009000, 0x410)
        Field (SNP0, DWordAcc, NoLock, Preserve)
        {
            SCLL,   32,
            STOR,   32,
            SMAG,   32,
            SRSV,   32,
            Q000,   32,
            Q001,   32,
            Q002,   32,
            Q003,   32,
            Q004,   32,
            Q005,   32,
            Q006,   32,
            Q007,   32,
            Q008,   32,
            Q009,   32,
            Q00A,   32,
            Q00B,   32,
            Q00C,   32,
            Q00D,   32,
            Q00E,   32,
            Q00F,   32,
            Q100,   32,
            Q101,   32,
            Q102,   32,
            Q103,   32,
            Q104,   32,
            Q105,   32,
            Q106,   32,
            Q107,   32,
            Q108,   32,
            Q109,   32,
            Q10A,   32,
            Q10B,   32,
            Q10C,   32,
            Q10D,   32,
            Q10E,   32,
            Q10F,   32,
            Q200,   32,
            Q201,   32,
            Q202,   32,
            Q203,   32,
            Q204,   32,
            Q205,   32,
            Q206,   32,
            Q207,   32,
            Q208,   32,
            Q209,   32,
            Q20A,   32,
            Q20B,   32,
            Q20C,   32,
            Q20D,   32,
            Q20E,   32,
            Q20F,   32,
            Q300,   32,
            Q301,   32,
            Q302,   32,
            Q303,   32,
            Q304,   32,
            Q305,   32,
            Q306,   32,
            Q307,   32,
            Q308,   32,
            Q309,   32,
            Q30A,   32,
            Q30B,   32,
            Q30C,   32,
            Q30D,   32,
            Q30E,   32,
            Q30F,   32,
            Q400,   32,
            Q401,   32,
            Q402,   32,
            Q403,   32,
            Q404,   32,
            Q405,   32,
            Q406,   32,
            Q407,   32,
            Q408,   32,
            Q409,   32,
            Q40A,   32,
            Q40B,   32,
            Q40C,   32,
            Q40D,   32,
            Q40E,   32,
            Q40F,   32,
            Q500,   32,
            Q501,   32,
            Q502,   32,
            Q503,   32,
            Q504,   32,
            Q505,   32,
            Q506,   32,
            Q507,   32,
            Q508,   32,
            Q509,   32,
            Q50A,   32,
            Q50B,   32,
            Q50C,   32,
            Q50D,   32,
            Q50E,   32,
            Q50F,   32,
            Q600,   32,
            Q601,   32,
            Q602,   32,
            Q603,   32,
            Q604,   32,
            Q605,   32,
            Q606,   32,
            Q607,   32,
            Q608,   32,
            Q609,   32,
            Q60A,   32,
            Q60B,   32,
            Q60C,   32,
            Q60D,   32,
            Q60E,   32,
            Q60F,   32,
            Q700,   32,
            Q701,   32,
            Q702,   32,
            Q703,   32,
            Q704,   32,
            Q705,   32,
            Q706,   32,
            Q707,   32,
            Q708,   32,
            Q709,   32,
            Q70A,   32,
            Q70B,   32,
            Q70C,   32,
            Q70D,   32,
            Q70E,   32,
            Q70F,   32,
            Q800,   32,
            Q801,   32,
            Q802,   32,
            Q803,   32,
            Q804,   32,
            Q805,   32,
            Q806,   32,
            Q807,   32,
            Q808,   32,
            Q809,   32,
            Q80A,   32,
            Q80B,   32,
            Q80C,   32,
            Q80D,   32,
            Q80E,   32,
            Q80F,   32,
            Q900,   32,
            Q901,   32,
            Q902,   32,
            Q903,   32,
            Q904,   32,
            Q905,   32,
            Q906,   32,
            Q907,   32,
            Q908,   32,
            Q909,   32,
            Q90A,   32,
            Q90B,   32,
            Q90C,   32,
            Q90D,   32,
            Q90E,   32,
            Q90F,   32,
            QA00,   32,
            QA01,   32,
            QA02,   32,
            QA03,   32,
            QA04,   32,
            QA05,   32,
            QA06,   32,
            QA07,   32,
            QA08,   32,
            QA09,   32,
            QA0A,   32,
            QA0B,   32,
            QA0C,   32,
            QA0D,   32,
            QA0E,   32,
            QA0F,   32,
            QB00,   32,
            QB01,   32,
            QB02,   32,
            QB03,   32,
            QB04,   32,
            QB05,   32,
            QB06,   32,
            QB07,   32,
            QB08,   32,
            QB09,   32,
            QB0A,   32,
            QB0B,   32,
            QB0C,   32,
            QB0D,   32,
            QB0E,   32,
            QB0F,   32,
            QC00,   32,
            QC01,   32,
            QC02,   32,
            QC03,   32,
            QC04,   32,
            QC05,   32,
            QC06,   32,
            QC07,   32,
            QC08,   32,
            QC09,   32,
            QC0A,   32,
            QC0B,   32,
            QC0C,   32,
            QC0D,   32,
            QC0E,   32,
            QC0F,   32,
            QD00,   32,
            QD01,   32,
            QD02,   32,
            QD03,   32,
            QD04,   32,
            QD05,   32,
            QD06,   32,
            QD07,   32,
            QD08,   32,
            QD09,   32,
            QD0A,   32,
            QD0B,   32,
            QD0C,   32,
            QD0D,   32,
            QD0E,   32,
            QD0F,   32,
            QE00,   32,
            QE01,   32,
            QE02,   32,
            QE03,   32,
            QE04,   32,
            QE05,   32,
            QE06,   32,
            QE07,   32,
            QE08,   32,
            QE09,   32,
            QE0A,   32,
            QE0B,   32,
            QE0C,   32,
            QE0D,   32,
            QE0E,   32,
            QE0F,   32,
            QF00,   32,
            QF01,   32,
            QF02,   32,
            QF03,   32,
            QF04,   32,
            QF05,   32,
            QF06,   32,
            QF07,   32,
            QF08,   32,
            QF09,   32,
            QF0A,   32,
            QF0B,   32,
            QF0C,   32,
            QF0D,   32,
            QF0E,   32,
            QF0F,   32
        }

        Name (V00_, 0xFFFFFFFF)
        Name (V01_, 0xFFFFFFFF)
        Name (V02_, 0xFFFFFFFF)
        Name (V03_, 0xFFFFFFFF)
        Name (V04_, 0xFFFFFFFF)
        Name (V05_, 0xFFFFFFFF)
        Name (V06_, 0xFFFFFFFF)
        Name (V07_, 0xFFFFFFFF)
        Name (V08_, 0xFFFFFFFF)
        Name (V09_, 0xFFFFFFFF)
        Name (V10_, 0xFFFFFFFF)
        Name (V11_, 0xFFFFFFFF)
        Name (V12_, 0xFFFFFFFF)
        Name (V13_, 0xFFFFFFFF)
        Name (V14_, 0xFFFFFFFF)

        Method (UFSS, 0, NotSerialized)
        {
            SMAG = 0x55465353
            SCLL = SCLL + 1
            Local0 = (AHIT ^ V00_) | (IS__ ^ V01_) | (IE__ ^ V02_) | (HCS_ ^ V03_) | (HCE_ ^ V04_) | (ECPA ^ V05_) | (ECDL ^ V06_) | (IACR ^ V07_) | (TRLB ^ V08_) | (TRLU ^ V09_) | (TRDB ^ V10_) | (TRRS ^ V11_) | (GEN9 ^ V12_) | (GPD9 ^ V13_) | (GAC9 ^ V14_)
            If (Local0 != Zero)
            {
                Local2 = Timer & 0xFFFFFFFF
                Local1 = STOR & 0x0F
                If (Local1 == 0x00)
                {
                    Q000 = Local2
                    Q001 = AHIT
                    Q002 = IS__
                    Q003 = IE__
                    Q004 = HCS_
                    Q005 = HCE_
                    Q006 = ECPA
                    Q007 = ECDL
                    Q008 = IACR
                    Q009 = TRLB
                    Q00A = TRLU
                    Q00B = TRDB
                    Q00C = TRRS
                    Q00D = GEN9
                    Q00E = GPD9
                    Q00F = GAC9
                }
                If (Local1 == 0x01)
                {
                    Q100 = Local2
                    Q101 = AHIT
                    Q102 = IS__
                    Q103 = IE__
                    Q104 = HCS_
                    Q105 = HCE_
                    Q106 = ECPA
                    Q107 = ECDL
                    Q108 = IACR
                    Q109 = TRLB
                    Q10A = TRLU
                    Q10B = TRDB
                    Q10C = TRRS
                    Q10D = GEN9
                    Q10E = GPD9
                    Q10F = GAC9
                }
                If (Local1 == 0x02)
                {
                    Q200 = Local2
                    Q201 = AHIT
                    Q202 = IS__
                    Q203 = IE__
                    Q204 = HCS_
                    Q205 = HCE_
                    Q206 = ECPA
                    Q207 = ECDL
                    Q208 = IACR
                    Q209 = TRLB
                    Q20A = TRLU
                    Q20B = TRDB
                    Q20C = TRRS
                    Q20D = GEN9
                    Q20E = GPD9
                    Q20F = GAC9
                }
                If (Local1 == 0x03)
                {
                    Q300 = Local2
                    Q301 = AHIT
                    Q302 = IS__
                    Q303 = IE__
                    Q304 = HCS_
                    Q305 = HCE_
                    Q306 = ECPA
                    Q307 = ECDL
                    Q308 = IACR
                    Q309 = TRLB
                    Q30A = TRLU
                    Q30B = TRDB
                    Q30C = TRRS
                    Q30D = GEN9
                    Q30E = GPD9
                    Q30F = GAC9
                }
                If (Local1 == 0x04)
                {
                    Q400 = Local2
                    Q401 = AHIT
                    Q402 = IS__
                    Q403 = IE__
                    Q404 = HCS_
                    Q405 = HCE_
                    Q406 = ECPA
                    Q407 = ECDL
                    Q408 = IACR
                    Q409 = TRLB
                    Q40A = TRLU
                    Q40B = TRDB
                    Q40C = TRRS
                    Q40D = GEN9
                    Q40E = GPD9
                    Q40F = GAC9
                }
                If (Local1 == 0x05)
                {
                    Q500 = Local2
                    Q501 = AHIT
                    Q502 = IS__
                    Q503 = IE__
                    Q504 = HCS_
                    Q505 = HCE_
                    Q506 = ECPA
                    Q507 = ECDL
                    Q508 = IACR
                    Q509 = TRLB
                    Q50A = TRLU
                    Q50B = TRDB
                    Q50C = TRRS
                    Q50D = GEN9
                    Q50E = GPD9
                    Q50F = GAC9
                }
                If (Local1 == 0x06)
                {
                    Q600 = Local2
                    Q601 = AHIT
                    Q602 = IS__
                    Q603 = IE__
                    Q604 = HCS_
                    Q605 = HCE_
                    Q606 = ECPA
                    Q607 = ECDL
                    Q608 = IACR
                    Q609 = TRLB
                    Q60A = TRLU
                    Q60B = TRDB
                    Q60C = TRRS
                    Q60D = GEN9
                    Q60E = GPD9
                    Q60F = GAC9
                }
                If (Local1 == 0x07)
                {
                    Q700 = Local2
                    Q701 = AHIT
                    Q702 = IS__
                    Q703 = IE__
                    Q704 = HCS_
                    Q705 = HCE_
                    Q706 = ECPA
                    Q707 = ECDL
                    Q708 = IACR
                    Q709 = TRLB
                    Q70A = TRLU
                    Q70B = TRDB
                    Q70C = TRRS
                    Q70D = GEN9
                    Q70E = GPD9
                    Q70F = GAC9
                }
                If (Local1 == 0x08)
                {
                    Q800 = Local2
                    Q801 = AHIT
                    Q802 = IS__
                    Q803 = IE__
                    Q804 = HCS_
                    Q805 = HCE_
                    Q806 = ECPA
                    Q807 = ECDL
                    Q808 = IACR
                    Q809 = TRLB
                    Q80A = TRLU
                    Q80B = TRDB
                    Q80C = TRRS
                    Q80D = GEN9
                    Q80E = GPD9
                    Q80F = GAC9
                }
                If (Local1 == 0x09)
                {
                    Q900 = Local2
                    Q901 = AHIT
                    Q902 = IS__
                    Q903 = IE__
                    Q904 = HCS_
                    Q905 = HCE_
                    Q906 = ECPA
                    Q907 = ECDL
                    Q908 = IACR
                    Q909 = TRLB
                    Q90A = TRLU
                    Q90B = TRDB
                    Q90C = TRRS
                    Q90D = GEN9
                    Q90E = GPD9
                    Q90F = GAC9
                }
                If (Local1 == 0x0A)
                {
                    QA00 = Local2
                    QA01 = AHIT
                    QA02 = IS__
                    QA03 = IE__
                    QA04 = HCS_
                    QA05 = HCE_
                    QA06 = ECPA
                    QA07 = ECDL
                    QA08 = IACR
                    QA09 = TRLB
                    QA0A = TRLU
                    QA0B = TRDB
                    QA0C = TRRS
                    QA0D = GEN9
                    QA0E = GPD9
                    QA0F = GAC9
                }
                If (Local1 == 0x0B)
                {
                    QB00 = Local2
                    QB01 = AHIT
                    QB02 = IS__
                    QB03 = IE__
                    QB04 = HCS_
                    QB05 = HCE_
                    QB06 = ECPA
                    QB07 = ECDL
                    QB08 = IACR
                    QB09 = TRLB
                    QB0A = TRLU
                    QB0B = TRDB
                    QB0C = TRRS
                    QB0D = GEN9
                    QB0E = GPD9
                    QB0F = GAC9
                }
                If (Local1 == 0x0C)
                {
                    QC00 = Local2
                    QC01 = AHIT
                    QC02 = IS__
                    QC03 = IE__
                    QC04 = HCS_
                    QC05 = HCE_
                    QC06 = ECPA
                    QC07 = ECDL
                    QC08 = IACR
                    QC09 = TRLB
                    QC0A = TRLU
                    QC0B = TRDB
                    QC0C = TRRS
                    QC0D = GEN9
                    QC0E = GPD9
                    QC0F = GAC9
                }
                If (Local1 == 0x0D)
                {
                    QD00 = Local2
                    QD01 = AHIT
                    QD02 = IS__
                    QD03 = IE__
                    QD04 = HCS_
                    QD05 = HCE_
                    QD06 = ECPA
                    QD07 = ECDL
                    QD08 = IACR
                    QD09 = TRLB
                    QD0A = TRLU
                    QD0B = TRDB
                    QD0C = TRRS
                    QD0D = GEN9
                    QD0E = GPD9
                    QD0F = GAC9
                }
                If (Local1 == 0x0E)
                {
                    QE00 = Local2
                    QE01 = AHIT
                    QE02 = IS__
                    QE03 = IE__
                    QE04 = HCS_
                    QE05 = HCE_
                    QE06 = ECPA
                    QE07 = ECDL
                    QE08 = IACR
                    QE09 = TRLB
                    QE0A = TRLU
                    QE0B = TRDB
                    QE0C = TRRS
                    QE0D = GEN9
                    QE0E = GPD9
                    QE0F = GAC9
                }
                If (Local1 == 0x0F)
                {
                    QF00 = Local2
                    QF01 = AHIT
                    QF02 = IS__
                    QF03 = IE__
                    QF04 = HCS_
                    QF05 = HCE_
                    QF06 = ECPA
                    QF07 = ECDL
                    QF08 = IACR
                    QF09 = TRLB
                    QF0A = TRLU
                    QF0B = TRDB
                    QF0C = TRRS
                    QF0D = GEN9
                    QF0E = GPD9
                    QF0F = GAC9
                }
                STOR = STOR + 1
                V00_ = AHIT
                V01_ = IS__
                V02_ = IE__
                V03_ = HCS_
                V04_ = HCE_
                V05_ = ECPA
                V06_ = ECDL
                V07_ = IACR
                V08_ = TRLB
                V09_ = TRLU
                V10_ = TRDB
                V11_ = TRRS
                V12_ = GEN9
                V13_ = GPD9
                V14_ = GAC9
            }
        }

        Device (USB0)
        {
            Name (_HID, "PNP0D10")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized)
            {
                UFSS ()
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite,
                    0x0A600000,         // Address Base
                    0x000FC100,         // Address Length
                    )
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, ,, )
                {
                    0x000000A5,
                }
            })
        }

        // dbg95: SM8650 UFS Host Controller (ufshc@1d84000 -> inbox storufs.sys).
        // MMIO 0x01D84000 len 0x00015000, GIC SPI 265 (0x109) + 32 = GSIV 297 (0x129).
        // Verified zero cross-LUN GPT GUID collisions (LUN0..LUN5 backed up) and paired
        // with UEFI fPowerOnWPEn hardware write-protect in Shell.c.
        Device (UFS0)
        {
            Name (_HID, "QCOM24A5")
            Name (_UID, Zero)
            Name (_CCA, One)
            Method (_STA, 0, NotSerialized)
            {
                UFSS ()
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite,
                    0x01D84000,         // Address Base
                    0x00015000,         // Address Length
                    )
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x00000129,
                }
            })

            Device (DEV0)
            {
                Method (_ADR, 0, NotSerialized)
                {
                    Return (0x08)
                }

                Method (_RMV, 0, NotSerialized)
                {
                    Return (Zero)
                }
            }
        }

        // dbg102: Novatek NT36532 SPI touchscreen on GENI QUPv3 Wrap1 SE4 (0x00A90000).
        // Bound to native ARM64 WDM HID minidriver tb710touch.sys (ACPI\NVT36532).
        Device (TS00)
        {
            Name (_HID, "NVT36532")
            Name (_UID, Zero)
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }
        }

        // dbg103-wifi: Reserve PCIe0 ECAM space (Bus 0..1: 0x60000000..0x601FFFFF)
        Device (RES0)
        {
            Name (_HID, EisaId ("PNP0C02"))
            Name (_UID, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite,
                    0x60000000,         // Address Base (PCIe0 DBI/ECAM Bus 0..1)
                    0x00200000,         // Address Length (2 MB)
                    )
            })
        }

        // dbg103-wifi: SM8650 PCIe0 Host Bridge -> WCN7850 (17cb:1107) on Bus 1 Dev 0 Fn 0.
        // Zero-ITS mode: pci.sys assigns 2 MB BAR0 + INTx GSI 181; real MSIs target
        // GICv3 MBI 0x17110040 -> SPIs 800..815 handled by tb710wcn.sys (Device WIRQ).
        Device (PCI0)
        {
            Name (_HID, EisaId ("PNP0A08"))
            Name (_CID, EisaId ("PNP0A03"))
            Name (_SEG, Zero)
            Name (_BBN, Zero)
            Name (_UID, Zero)
            Name (_CCA, One)

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                WordBusNumber (ResourceProducer, MinFixed, MaxFixed, PosDecode,
                    0x0000,             // Granularity
                    0x0000,             // Range Minimum
                    0x0001,             // Range Maximum
                    0x0000,             // Translation Offset
                    0x0002,             // Length (Bus 0..1)
                    ,, )
                DWordMemory (ResourceProducer, PosDecode, MinFixed, MaxFixed, NonCacheable, ReadWrite,
                    0x00000000,         // Granularity
                    0x60200000,         // Range Minimum
                    0x63FFFFFF,         // Range Maximum
                    0x00000000,         // Translation Offset
                    0x03E00000,         // Length (62 MB outbound PCIe0 MEM)
                    ,, , AddressRangeMemory, TypeStatic)
            })

            Name (_PRT, Package ()
            {
                Package () { 0x0000FFFF, 0x00, Zero, 181 }, // INTA: SPI 149 + 32 = GSIV 181
                Package () { 0x0000FFFF, 0x01, Zero, 182 }, // INTB: SPI 150 + 32 = GSIV 182
                Package () { 0x0000FFFF, 0x02, Zero, 183 }, // INTC: SPI 151 + 32 = GSIV 183
                Package () { 0x0000FFFF, 0x03, Zero, 184 }  // INTD: SPI 152 + 32 = GSIV 184
            })

            Device (RP00)
            {
                Name (_ADR, Zero)
                Name (_PRT, Package ()
                {
                    Package () { 0x0000FFFF, 0x00, Zero, 181 },
                    Package () { 0x0000FFFF, 0x01, Zero, 182 },
                    Package () { 0x0000FFFF, 0x02, Zero, 183 },
                    Package () { 0x0000FFFF, 0x03, Zero, 184 }
                })
            }

            Method (_OSC, 4, NotSerialized)
            {
                CreateDWordField (Arg3, 0x00, CDW1)
                If (Arg0 == ToUUID ("33db4d5b-1ff7-401c-9657-7441c03dd766"))
                {
                    CreateDWordField (Arg3, 0x04, CDW2)
                    CreateDWordField (Arg3, 0x08, CDW3)
                    Local0 = CDW3 & 0x1D
                    If (Arg1 != One)
                    {
                        CDW1 |= 0x08
                    }
                    If (CDW3 != Local0)
                    {
                        CDW1 |= 0x10
                    }
                    CDW3 = Local0
                    Return (Arg3)
                }
                Else
                {
                    CDW1 |= 0x04
                    Return (Arg3)
                }
            }

            Method (_DSM, 4, NotSerialized)
            {
                If (Arg0 == ToUUID ("e5c937d0-3553-4d7a-9117-ea4d19c3434d"))
                {
                    If (Arg2 == Zero)
                    {
                        Return (Buffer () { 0x21 }) // Support Function 0 and Function 5
                    }
                    If (Arg2 == 0x05)
                    {
                        Return (One) // Allow OS pci.sys to allocate BARs/windows cleanly
                    }
                }
                Return (Buffer () { 0x00 })
            }
        }

        // dbg103-wifi: SM8650 PCIe0 GICv3-MBI SPIs 800..815 (DT SPI 0x300..0x30F + 32)
        // Bound to native ARM64 WDM driver tb710wcn.sys (ACPI\TBI0001).
        Device (WIRQ)
        {
            Name (_HID, "TBI0001")
            Name (_UID, Zero)
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Interrupt (ResourceConsumer, Edge, ActiveHigh, Exclusive, ,, )
                {
                    800, 801, 802, 803, 804, 805, 806, 807,
                    808, 809, 810, 811, 812, 813, 814, 815
                }
            })
        }

        // dbg104-gpu: Qualcomm Adreno 750 (SM8650 C520v2) + MDSS DPU 10.0 Display Engine.
        // Bound to native ARM64 WDDM 2.7 KMD Adreno750.sys (ACPI\QCOM0750).
        // GIC SPI 300 + 32 = GSIV 332 (0x0000014C) for RBBM_INT_0.
        Device (GPU0)
        {
            Name (_HID, "QCOM0750")
            Name (_CID, "TB710GPU")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Name (_S0W, 0x03)

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite,
                    0x03D00000,         // KGSL 3D0 registers
                    0x00040000,
                    )
                Memory32Fixed (ReadWrite,
                    0x03D6A000,         // GMU Core + AO registers
                    0x00026000,
                    )
                Memory32Fixed (ReadWrite,
                    0x03D90000,         // GPUCC
                    0x0000A000,
                    )
                Memory32Fixed (ReadWrite,
                    0x03D9E000,         // GPU CX_MISC (SW_FUSE_VALUE)
                    0x00002000,
                    )
                Memory32Fixed (ReadWrite,
                    0x03DA0000,         // KGSL SMMU-500
                    0x00040000,
                    )
                Memory32Fixed (ReadWrite,
                    0x0AE00000,         // MDSS + DPU 10.0 + DSI0/1
                    0x000B0000,
                    )
                Memory32Fixed (ReadWrite,
                    0x0AF00000,         // DISP_CC
                    0x00020000,
                    )
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x0000014C,
                }
            })
        }
    }
}

