/*
 * Intel ACPI Component Architecture
 * AML/ASL+ Disassembler version 20260930 (64-bit version)
 * Copyright (c) 2000 - 2026 Intel Corporation
 * 
 * Disassembly of Platforms/Lenovo/tb710fuPkg/AcpiTables/PPTT.aml
 *
 * ACPI Data Table [PPTT]
 *
 * Format: [HexOffset DecimalOffset ByteLength]  FieldName : FieldValue (in hex)
 */

[000h 0000 004h]                   Signature : "PPTT"    [Processor Properties Topology Table]
[004h 0004 004h]                Table Length : 000002AC
[008h 0008 001h]                    Revision : 02
[009h 0009 001h]                    Checksum : 42
[00Ah 0010 006h]                      Oem ID : "TB710F"
[010h 0016 008h]                Oem Table ID : "TB710FUP"
[018h 0024 004h]                Oem Revision : 00000001
[01Ch 0028 004h]             Asl Compiler ID : "ALMA"
[020h 0032 004h]       Asl Compiler Revision : 00000001


[024h 0036 001h]               Subtable Type : 01 [Cache Type]
[025h 0037 001h]                      Length : 18
[026h 0038 002h]                    Reserved : 0000
[028h 0040 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[02Ch 0044 004h]         Next Level of Cache : 00000000
[030h 0048 004h]                        Size : 00C00000
[034h 0052 004h]              Number of Sets : 00004000
[038h 0056 001h]               Associativity : 0C
[039h 0057 001h]                  Attributes : 0A
                             Allocation Type : 2
                                  Cache Type : 2
                                Write Policy : 0
[03Ah 0058 002h]                   Line Size : 0040

[03Ch 0060 001h]               Subtable Type : 00 [Processor Hierarchy Node]
[03Dh 0061 001h]                      Length : 18
[03Eh 0062 002h]                    Reserved : 0000
[040h 0064 004h]       Flags (decoded below) : 00000001
                            Physical package : 1
                     ACPI Processor ID valid : 0
                       Processor is a thread : 0
                              Node is a leaf : 0
                    Identical Implementation : 0
[044h 0068 004h]                      Parent : 00000000
[048h 0072 004h]           ACPI Processor ID : 00000000
[04Ch 0076 004h]     Private Resource Number : 00000001
[050h 0080 004h]            Private Resource : 00000024

[054h 0084 001h]               Subtable Type : 01 [Cache Type]
[055h 0085 001h]                      Length : 18
[056h 0086 002h]                    Reserved : 0000
[058h 0088 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[05Ch 0092 004h]         Next Level of Cache : 00000000
[060h 0096 004h]                        Size : 00080000
[064h 0100 004h]              Number of Sets : 00000400
[068h 0104 001h]               Associativity : 08
[069h 0105 001h]                  Attributes : 0A
                             Allocation Type : 2
                                  Cache Type : 2
                                Write Policy : 0
[06Ah 0106 002h]                   Line Size : 0040

[06Ch 0108 001h]               Subtable Type : 01 [Cache Type]
[06Dh 0109 001h]                      Length : 18
[06Eh 0110 002h]                    Reserved : 0000
[070h 0112 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[074h 0116 004h]         Next Level of Cache : 00000054
[078h 0120 004h]                        Size : 00010000
[07Ch 0124 004h]              Number of Sets : 00000100
[080h 0128 001h]               Associativity : 04
[081h 0129 001h]                  Attributes : 02
                             Allocation Type : 2
                                  Cache Type : 0
                                Write Policy : 0
[082h 0130 002h]                   Line Size : 0040

[084h 0132 001h]               Subtable Type : 01 [Cache Type]
[085h 0133 001h]                      Length : 18
[086h 0134 002h]                    Reserved : 0000
[088h 0136 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[08Ch 0140 004h]         Next Level of Cache : 00000054
[090h 0144 004h]                        Size : 00010000
[094h 0148 004h]              Number of Sets : 00000100
[098h 0152 001h]               Associativity : 04
[099h 0153 001h]                  Attributes : 04
                             Allocation Type : 0
                                  Cache Type : 1
                                Write Policy : 0
[09Ah 0154 002h]                   Line Size : 0040

[09Ch 0156 001h]               Subtable Type : 00 [Processor Hierarchy Node]
[09Dh 0157 001h]                      Length : 1C
[09Eh 0158 002h]                    Reserved : 0000
[0A0h 0160 004h]       Flags (decoded below) : 0000000A
                            Physical package : 0
                     ACPI Processor ID valid : 1
                       Processor is a thread : 0
                              Node is a leaf : 1
                    Identical Implementation : 0
[0A4h 0164 004h]                      Parent : 0000003C
[0A8h 0168 004h]           ACPI Processor ID : 00000000
[0ACh 0172 004h]     Private Resource Number : 00000002
[0B0h 0176 004h]            Private Resource : 0000006C
[0B4h 0180 004h]            Private Resource : 00000084

[0B8h 0184 001h]               Subtable Type : 01 [Cache Type]
[0B9h 0185 001h]                      Length : 18
[0BAh 0186 002h]                    Reserved : 0000
[0BCh 0188 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[0C0h 0192 004h]         Next Level of Cache : 00000000
[0C4h 0196 004h]                        Size : 00080000
[0C8h 0200 004h]              Number of Sets : 00000400
[0CCh 0204 001h]               Associativity : 08
[0CDh 0205 001h]                  Attributes : 0A
                             Allocation Type : 2
                                  Cache Type : 2
                                Write Policy : 0
[0CEh 0206 002h]                   Line Size : 0040

[0D0h 0208 001h]               Subtable Type : 01 [Cache Type]
[0D1h 0209 001h]                      Length : 18
[0D2h 0210 002h]                    Reserved : 0000
[0D4h 0212 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[0D8h 0216 004h]         Next Level of Cache : 000000B8
[0DCh 0220 004h]                        Size : 00010000
[0E0h 0224 004h]              Number of Sets : 00000100
[0E4h 0228 001h]               Associativity : 04
[0E5h 0229 001h]                  Attributes : 02
                             Allocation Type : 2
                                  Cache Type : 0
                                Write Policy : 0
[0E6h 0230 002h]                   Line Size : 0040

[0E8h 0232 001h]               Subtable Type : 01 [Cache Type]
[0E9h 0233 001h]                      Length : 18
[0EAh 0234 002h]                    Reserved : 0000
[0ECh 0236 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[0F0h 0240 004h]         Next Level of Cache : 000000B8
[0F4h 0244 004h]                        Size : 00010000
[0F8h 0248 004h]              Number of Sets : 00000100
[0FCh 0252 001h]               Associativity : 04
[0FDh 0253 001h]                  Attributes : 04
                             Allocation Type : 0
                                  Cache Type : 1
                                Write Policy : 0
[0FEh 0254 002h]                   Line Size : 0040

[100h 0256 001h]               Subtable Type : 00 [Processor Hierarchy Node]
[101h 0257 001h]                      Length : 1C
[102h 0258 002h]                    Reserved : 0000
[104h 0260 004h]       Flags (decoded below) : 0000000A
                            Physical package : 0
                     ACPI Processor ID valid : 1
                       Processor is a thread : 0
                              Node is a leaf : 1
                    Identical Implementation : 0
[108h 0264 004h]                      Parent : 0000003C
[10Ch 0268 004h]           ACPI Processor ID : 00000001
[110h 0272 004h]     Private Resource Number : 00000002
[114h 0276 004h]            Private Resource : 000000D0
[118h 0280 004h]            Private Resource : 000000E8

[11Ch 0284 001h]               Subtable Type : 01 [Cache Type]
[11Dh 0285 001h]                      Length : 18
[11Eh 0286 002h]                    Reserved : 0000
[120h 0288 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[124h 0292 004h]         Next Level of Cache : 00000000
[128h 0296 004h]                        Size : 00080000
[12Ch 0300 004h]              Number of Sets : 00000400
[130h 0304 001h]               Associativity : 08
[131h 0305 001h]                  Attributes : 0A
                             Allocation Type : 2
                                  Cache Type : 2
                                Write Policy : 0
[132h 0306 002h]                   Line Size : 0040

[134h 0308 001h]               Subtable Type : 01 [Cache Type]
[135h 0309 001h]                      Length : 18
[136h 0310 002h]                    Reserved : 0000
[138h 0312 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[13Ch 0316 004h]         Next Level of Cache : 0000011C
[140h 0320 004h]                        Size : 00010000
[144h 0324 004h]              Number of Sets : 00000100
[148h 0328 001h]               Associativity : 04
[149h 0329 001h]                  Attributes : 02
                             Allocation Type : 2
                                  Cache Type : 0
                                Write Policy : 0
[14Ah 0330 002h]                   Line Size : 0040

[14Ch 0332 001h]               Subtable Type : 01 [Cache Type]
[14Dh 0333 001h]                      Length : 18
[14Eh 0334 002h]                    Reserved : 0000
[150h 0336 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[154h 0340 004h]         Next Level of Cache : 0000011C
[158h 0344 004h]                        Size : 00010000
[15Ch 0348 004h]              Number of Sets : 00000100
[160h 0352 001h]               Associativity : 04
[161h 0353 001h]                  Attributes : 04
                             Allocation Type : 0
                                  Cache Type : 1
                                Write Policy : 0
[162h 0354 002h]                   Line Size : 0040

[164h 0356 001h]               Subtable Type : 00 [Processor Hierarchy Node]
[165h 0357 001h]                      Length : 1C
[166h 0358 002h]                    Reserved : 0000
[168h 0360 004h]       Flags (decoded below) : 0000000A
                            Physical package : 0
                     ACPI Processor ID valid : 1
                       Processor is a thread : 0
                              Node is a leaf : 1
                    Identical Implementation : 0
[16Ch 0364 004h]                      Parent : 0000003C
[170h 0368 004h]           ACPI Processor ID : 00000002
[174h 0372 004h]     Private Resource Number : 00000002
[178h 0376 004h]            Private Resource : 00000134
[17Ch 0380 004h]            Private Resource : 0000014C

[180h 0384 001h]               Subtable Type : 01 [Cache Type]
[181h 0385 001h]                      Length : 18
[182h 0386 002h]                    Reserved : 0000
[184h 0388 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[188h 0392 004h]         Next Level of Cache : 00000000
[18Ch 0396 004h]                        Size : 00080000
[190h 0400 004h]              Number of Sets : 00000400
[194h 0404 001h]               Associativity : 08
[195h 0405 001h]                  Attributes : 0A
                             Allocation Type : 2
                                  Cache Type : 2
                                Write Policy : 0
[196h 0406 002h]                   Line Size : 0040

[198h 0408 001h]               Subtable Type : 01 [Cache Type]
[199h 0409 001h]                      Length : 18
[19Ah 0410 002h]                    Reserved : 0000
[19Ch 0412 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[1A0h 0416 004h]         Next Level of Cache : 00000180
[1A4h 0420 004h]                        Size : 00010000
[1A8h 0424 004h]              Number of Sets : 00000100
[1ACh 0428 001h]               Associativity : 04
[1ADh 0429 001h]                  Attributes : 02
                             Allocation Type : 2
                                  Cache Type : 0
                                Write Policy : 0
[1AEh 0430 002h]                   Line Size : 0040

[1B0h 0432 001h]               Subtable Type : 01 [Cache Type]
[1B1h 0433 001h]                      Length : 18
[1B2h 0434 002h]                    Reserved : 0000
[1B4h 0436 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[1B8h 0440 004h]         Next Level of Cache : 00000180
[1BCh 0444 004h]                        Size : 00010000
[1C0h 0448 004h]              Number of Sets : 00000100
[1C4h 0452 001h]               Associativity : 04
[1C5h 0453 001h]                  Attributes : 04
                             Allocation Type : 0
                                  Cache Type : 1
                                Write Policy : 0
[1C6h 0454 002h]                   Line Size : 0040

[1C8h 0456 001h]               Subtable Type : 00 [Processor Hierarchy Node]
[1C9h 0457 001h]                      Length : 1C
[1CAh 0458 002h]                    Reserved : 0000
[1CCh 0460 004h]       Flags (decoded below) : 0000000A
                            Physical package : 0
                     ACPI Processor ID valid : 1
                       Processor is a thread : 0
                              Node is a leaf : 1
                    Identical Implementation : 0
[1D0h 0464 004h]                      Parent : 0000003C
[1D4h 0468 004h]           ACPI Processor ID : 00000003
[1D8h 0472 004h]     Private Resource Number : 00000002
[1DCh 0476 004h]            Private Resource : 00000198
[1E0h 0480 004h]            Private Resource : 000001B0

[1E4h 0484 001h]               Subtable Type : 01 [Cache Type]
[1E5h 0485 001h]                      Length : 18
[1E6h 0486 002h]                    Reserved : 0000
[1E8h 0488 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[1ECh 0492 004h]         Next Level of Cache : 00000000
[1F0h 0496 004h]                        Size : 00080000
[1F4h 0500 004h]              Number of Sets : 00000400
[1F8h 0504 001h]               Associativity : 08
[1F9h 0505 001h]                  Attributes : 0A
                             Allocation Type : 2
                                  Cache Type : 2
                                Write Policy : 0
[1FAh 0506 002h]                   Line Size : 0040

[1FCh 0508 001h]               Subtable Type : 01 [Cache Type]
[1FDh 0509 001h]                      Length : 18
[1FEh 0510 002h]                    Reserved : 0000
[200h 0512 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[204h 0516 004h]         Next Level of Cache : 000001E4
[208h 0520 004h]                        Size : 00010000
[20Ch 0524 004h]              Number of Sets : 00000100
[210h 0528 001h]               Associativity : 04
[211h 0529 001h]                  Attributes : 02
                             Allocation Type : 2
                                  Cache Type : 0
                                Write Policy : 0
[212h 0530 002h]                   Line Size : 0040

[214h 0532 001h]               Subtable Type : 01 [Cache Type]
[215h 0533 001h]                      Length : 18
[216h 0534 002h]                    Reserved : 0000
[218h 0536 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[21Ch 0540 004h]         Next Level of Cache : 000001E4
[220h 0544 004h]                        Size : 00010000
[224h 0548 004h]              Number of Sets : 00000100
[228h 0552 001h]               Associativity : 04
[229h 0553 001h]                  Attributes : 04
                             Allocation Type : 0
                                  Cache Type : 1
                                Write Policy : 0
[22Ah 0554 002h]                   Line Size : 0040

[22Ch 0556 001h]               Subtable Type : 00 [Processor Hierarchy Node]
[22Dh 0557 001h]                      Length : 1C
[22Eh 0558 002h]                    Reserved : 0000
[230h 0560 004h]       Flags (decoded below) : 0000000A
                            Physical package : 0
                     ACPI Processor ID valid : 1
                       Processor is a thread : 0
                              Node is a leaf : 1
                    Identical Implementation : 0
[234h 0564 004h]                      Parent : 0000003C
[238h 0568 004h]           ACPI Processor ID : 00000004
[23Ch 0572 004h]     Private Resource Number : 00000002
[240h 0576 004h]            Private Resource : 000001FC
[244h 0580 004h]            Private Resource : 00000214

[248h 0584 001h]               Subtable Type : 01 [Cache Type]
[249h 0585 001h]                      Length : 18
[24Ah 0586 002h]                    Reserved : 0000
[24Ch 0588 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[250h 0592 004h]         Next Level of Cache : 00000000
[254h 0596 004h]                        Size : 00200000
[258h 0600 004h]              Number of Sets : 00001000
[25Ch 0604 001h]               Associativity : 08
[25Dh 0605 001h]                  Attributes : 0A
                             Allocation Type : 2
                                  Cache Type : 2
                                Write Policy : 0
[25Eh 0606 002h]                   Line Size : 0040

[260h 0608 001h]               Subtable Type : 01 [Cache Type]
[261h 0609 001h]                      Length : 18
[262h 0610 002h]                    Reserved : 0000
[264h 0612 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[268h 0616 004h]         Next Level of Cache : 00000248
[26Ch 0620 004h]                        Size : 00010000
[270h 0624 004h]              Number of Sets : 00000100
[274h 0628 001h]               Associativity : 04
[275h 0629 001h]                  Attributes : 02
                             Allocation Type : 2
                                  Cache Type : 0
                                Write Policy : 0
[276h 0630 002h]                   Line Size : 0040

[278h 0632 001h]               Subtable Type : 01 [Cache Type]
[279h 0633 001h]                      Length : 18
[27Ah 0634 002h]                    Reserved : 0000
[27Ch 0636 004h]       Flags (decoded below) : 0000007F
                                  Size valid : 1
                        Number of Sets valid : 1
                         Associativity valid : 1
                       Allocation Type valid : 1
                            Cache Type valid : 1
                          Write Policy valid : 1
                             Line Size valid : 1
                              Cache ID valid : 0
[280h 0640 004h]         Next Level of Cache : 00000248
[284h 0644 004h]                        Size : 00010000
[288h 0648 004h]              Number of Sets : 00000100
[28Ch 0652 001h]               Associativity : 04
[28Dh 0653 001h]                  Attributes : 04
                             Allocation Type : 0
                                  Cache Type : 1
                                Write Policy : 0
[28Eh 0654 002h]                   Line Size : 0040

[290h 0656 001h]               Subtable Type : 00 [Processor Hierarchy Node]
[291h 0657 001h]                      Length : 1C
[292h 0658 002h]                    Reserved : 0000
[294h 0660 004h]       Flags (decoded below) : 0000000A
                            Physical package : 0
                     ACPI Processor ID valid : 1
                       Processor is a thread : 0
                              Node is a leaf : 1
                    Identical Implementation : 0
[298h 0664 004h]                      Parent : 0000003C
[29Ch 0668 004h]           ACPI Processor ID : 00000005
[2A0h 0672 004h]     Private Resource Number : 00000002
[2A4h 0676 004h]            Private Resource : 00000260
[2A8h 0680 004h]            Private Resource : 00000278

Raw Table Data: Length 684 (0x2AC)

    0000: 50 50 54 54 AC 02 00 00 02 42 54 42 37 31 30 46  // PPTT.....BTB710F
    0010: 54 42 37 31 30 46 55 50 01 00 00 00 41 4C 4D 41  // TB710FUP....ALMA
    0020: 01 00 00 00 01 18 00 00 7F 00 00 00 00 00 00 00  // ................
    0030: 00 00 C0 00 00 40 00 00 0C 0A 40 00 00 18 00 00  // .....@....@.....
    0040: 01 00 00 00 00 00 00 00 00 00 00 00 01 00 00 00  // ................
    0050: 24 00 00 00 01 18 00 00 7F 00 00 00 00 00 00 00  // $...............
    0060: 00 00 08 00 00 04 00 00 08 0A 40 00 01 18 00 00  // ..........@.....
    0070: 7F 00 00 00 54 00 00 00 00 00 01 00 00 01 00 00  // ....T...........
    0080: 04 02 40 00 01 18 00 00 7F 00 00 00 54 00 00 00  // ..@.........T...
    0090: 00 00 01 00 00 01 00 00 04 04 40 00 00 1C 00 00  // ..........@.....
    00A0: 0A 00 00 00 3C 00 00 00 00 00 00 00 02 00 00 00  // ....<...........
    00B0: 6C 00 00 00 84 00 00 00 01 18 00 00 7F 00 00 00  // l...............
    00C0: 00 00 00 00 00 00 08 00 00 04 00 00 08 0A 40 00  // ..............@.
    00D0: 01 18 00 00 7F 00 00 00 B8 00 00 00 00 00 01 00  // ................
    00E0: 00 01 00 00 04 02 40 00 01 18 00 00 7F 00 00 00  // ......@.........
    00F0: B8 00 00 00 00 00 01 00 00 01 00 00 04 04 40 00  // ..............@.
    0100: 00 1C 00 00 0A 00 00 00 3C 00 00 00 01 00 00 00  // ........<.......
    0110: 02 00 00 00 D0 00 00 00 E8 00 00 00 01 18 00 00  // ................
    0120: 7F 00 00 00 00 00 00 00 00 00 08 00 00 04 00 00  // ................
    0130: 08 0A 40 00 01 18 00 00 7F 00 00 00 1C 01 00 00  // ..@.............
    0140: 00 00 01 00 00 01 00 00 04 02 40 00 01 18 00 00  // ..........@.....
    0150: 7F 00 00 00 1C 01 00 00 00 00 01 00 00 01 00 00  // ................
    0160: 04 04 40 00 00 1C 00 00 0A 00 00 00 3C 00 00 00  // ..@.........<...
    0170: 02 00 00 00 02 00 00 00 34 01 00 00 4C 01 00 00  // ........4...L...
    0180: 01 18 00 00 7F 00 00 00 00 00 00 00 00 00 08 00  // ................
    0190: 00 04 00 00 08 0A 40 00 01 18 00 00 7F 00 00 00  // ......@.........
    01A0: 80 01 00 00 00 00 01 00 00 01 00 00 04 02 40 00  // ..............@.
    01B0: 01 18 00 00 7F 00 00 00 80 01 00 00 00 00 01 00  // ................
    01C0: 00 01 00 00 04 04 40 00 00 1C 00 00 0A 00 00 00  // ......@.........
    01D0: 3C 00 00 00 03 00 00 00 02 00 00 00 98 01 00 00  // <...............
    01E0: B0 01 00 00 01 18 00 00 7F 00 00 00 00 00 00 00  // ................
    01F0: 00 00 08 00 00 04 00 00 08 0A 40 00 01 18 00 00  // ..........@.....
    0200: 7F 00 00 00 E4 01 00 00 00 00 01 00 00 01 00 00  // ................
    0210: 04 02 40 00 01 18 00 00 7F 00 00 00 E4 01 00 00  // ..@.............
    0220: 00 00 01 00 00 01 00 00 04 04 40 00 00 1C 00 00  // ..........@.....
    0230: 0A 00 00 00 3C 00 00 00 04 00 00 00 02 00 00 00  // ....<...........
    0240: FC 01 00 00 14 02 00 00 01 18 00 00 7F 00 00 00  // ................
    0250: 00 00 00 00 00 00 20 00 00 10 00 00 08 0A 40 00  // ...... .......@.
    0260: 01 18 00 00 7F 00 00 00 48 02 00 00 00 00 01 00  // ........H.......
    0270: 00 01 00 00 04 02 40 00 01 18 00 00 7F 00 00 00  // ......@.........
    0280: 48 02 00 00 00 00 01 00 00 01 00 00 04 04 40 00  // H.............@.
    0290: 00 1C 00 00 0A 00 00 00 3C 00 00 00 05 00 00 00  // ........<.......
    02A0: 02 00 00 00 60 02 00 00 78 02 00 00              // ....`...x...
