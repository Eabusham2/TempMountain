# PawnIO modules

`IntelMSR.bin` and `AMDFamily17.bin` are the unmodified, signed builds from the official
[PawnIO.Modules 0.2.11 release](https://github.com/namazso/PawnIO.Modules/releases/tag/0.2.11)
by namazso, licensed under LGPL-2.1-or-later (see `COPYING`). Their source code is in the
[PawnIO.Modules repository](https://github.com/namazso/PawnIO.Modules).

TempMountain hands these files to the PawnIO driver, which checks their signature and runs
them. The app only calls their read functions; it never writes to the hardware.

| File | SHA-256 |
| --- | --- |
| `IntelMSR.bin` | `d6ed85d65ab17a22f813ef98207d6d537155ee2ded5976a21cb48413c9b92e5f` |
| `AMDFamily17.bin` | `dae74615761b78bdf064dfb3e136252ddcc6fc727d88f14738d0e5800d427a91` |
