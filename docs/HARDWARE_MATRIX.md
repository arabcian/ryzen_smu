# Supported AMD Ryzen Hardware Matrix

This document is the authoritative hardware reference for `ryzen_smu`, derived directly from [`drv.c`](../drv.c), [`smu.c`](../smu.c), [`smu_platforms.h`](../smu_platforms.h), and [`smu.h`](../smu.h). Unrecognized CPUID family/model pairs are rejected cleanly (`-ENODEV`) rather than guessing mailbox register addresses.

> **Looking for high-level Curve Optimizer, Curve Shaper, or PBO tuning support?** See [`zensmu`'s Hardware Matrix](https://github.com/brauliobo/zensmu/blob/main/docs/HARDWARE_MATRIX.md).

---

## PCI Root Complex Device IDs

The PCI driver binds to the first matching AMD Root Complex (`vendor 0x1022`) listed in `ryzen_smu_id_table` ([`drv.c`](../drv.c)):

| PCI Device ID | Platform / Family |
| :---: | :--- |
| `1022:1450` | Family `0x17` (Zen / Zen+ Desktop, Threadripper, EPYC Naples) |
| `1022:15d0` | Family `0x17` Model `0x10`–`0x20` (Raven Ridge, Raven Ridge 2, Picasso, Dali) |
| `1022:1480` | Family `0x17` Model `0x30`–`0x71` & Family `0x19` Model `0x01`–`0x21` (Matisse, Castle Peak, Vermeer, Chagall, Milan) |
| `1022:13e0` | Family `0x17` Model `0x47` (Cyan Skillfish / Oberon — e.g. AMD BC-250) |
| `1022:1630` | Family `0x17` Model `0x60`–`0x68` & Family `0x19` Model `0x50` (Renoir, Lucienne, Cezanne) |
| `1022:14b5` | Family `0x17` Model `0xA0` / Family `0x19` Model `0x40`–`0x44` (Van Gogh, Rembrandt) |
| `1022:14a4` | Family `0x19` Model `0x18` (Storm Peak / Threadripper 7000) |
| `1022:14d8` | Family `0x19` Model `0x61` & Family `0x1A` Model `0x44`/`0x47` (Raphael, Granite Ridge, Fire Range) |
| `1022:14e8` | Family `0x19` Model `0x74`–`0x7C` (Phoenix, Phoenix 2, Hawk Point) |
| `1022:153a` | Family `0x1A` Model `0x08` (Shimada Peak / Threadripper 9000) |
| `1022:1507` | Family `0x1A` Model `0x24`/`0x60` (Strix Point, Krackan / Gorgon Point) |
| `1022:1122` | Family `0x1A` Model `0x70` (Strix Halo) |
| `1022:14bb` / `1022:14f8` | AMD MI200 / MI300 Root Complex IDs (registered in PCI table; CPUID-gated) |

---

## Processor Codenames & Mailbox Register Map

`/sys/kernel/ryzen_smu_drv/codename` outputs the 2-digit decimal index (`%02d\n`) matching `enum smu_processor_codename` in [`smu.h`](../smu.h).

| Dec | Hex | Codename (`getCodeName`) | CPUID (Fam / Model / PkgType) | RSMU (`cmd` / `rsp` / `args`) | MP1 IF (`cmd` / `rsp` / `args`) | HSMP (`cmd` / `rsp` / `args`) |
| :-: | :-: | :--- | :---: | :---: | :---: | :---: |
| `00` | `0x00` | Undefined | — | — | — | — |
| `01` | `0x01` | Colfax | `0x17` / `0x08` (`pkg 4,7`) | `0x3B1051C` / `0x3B10568` / `0x3B10590` | `0` v9 (`0x3B10528` / `0x3B10564` / `0x3B10598`) | — |
| `02` | `0x02` | Renoir | `0x17` / `0x60` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `3` v12 (`0x3B10528` / `0x3B10564` / `0x3B10998`) | — |
| `03` | `0x03` | Picasso | `0x17` / `0x18` (`pkg != 2`) | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `1` v10 (`0x3B10528` / `0x3B10564` / `0x3B10998`) | — |
| `04` | `0x04` | Matisse | `0x17` / `0x71` | `0x3B10524` / `0x3B10570` / `0x3B10A40` | `2` v11 (`0x3B10530` / `0x3B1057C` / `0x3B109C4`) | `0x3B10534` / `0x3B10980` / `0x3B109E0` |
| `05` | `0x05` | ThreadRipper | `0x17` / `0x01` (`pkg 7`) | `0x3B1051C` / `0x3B10568` / `0x3B10590` | `0` v9 (`0x3B10528` / `0x3B10564` / `0x3B10598`) | — |
| `06` | `0x06` | Castle Peak (`CastlePeak`) | `0x17` / `0x31` | `0x3B10524` / `0x3B10570` / `0x3B10A40` | `2` v11 (`0x3B10530` / `0x3B1057C` / `0x3B109C4`) | `0x3B10534` / `0x3B10980` / `0x3B109E0` |
| `07` | `0x07` | Raven Ridge (`RavenRidge`) | `0x17` / `0x11` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `1` v10 (`0x3B10528` / `0x3B10564` / `0x3B10998`) | — |
| `08` | `0x08` | Raven Ridge 2 (`RavenRidge2`) | `0x17` / `0x18` (`pkg 2`) | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `1` v10 (`0x3B10528` / `0x3B10564` / `0x3B10998`) | — |
| `09` | `0x09` | Summit Ridge (`SummitRidge`) | `0x17` / `0x01` (other) | `0x3B1051C` / `0x3B10568` / `0x3B10590` | `0` v9 (`0x3B10528` / `0x3B10564` / `0x3B10598`) | — |
| `10` | `0x0A` | Pinnacle Ridge (`PinnacleRidge`) | `0x17` / `0x08` (other) | `0x3B1051C` / `0x3B10568` / `0x3B10590` | `0` v9 (`0x3B10528` / `0x3B10564` / `0x3B10598`) | — |
| `11` | `0x0B` | Rembrandt | `0x19` / `0x40`, `0x44` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `4` v13 (`0x3B10528` / `0x3B10578` / `0x3B10998`) | — |
| `12` | `0x0C` | Vermeer | `0x19` / `0x20`, `0x21` | `0x3B10524` / `0x3B10570` / `0x3B10A40` | `2` v11 (`0x3B10530` / `0x3B1057C` / `0x3B109C4`) | `0x3B10534` / `0x3B10980` / `0x3B109E0` |
| `13` | `0x0D` | Van Gogh (`VanGogh`) | `0x17` / `0x90` | Disabled | `4` v13 (`0x3B10528` / `0x3B10578` / `0x3B10998`) | — |
| `14` | `0x0E` | Cezanne | `0x19` / `0x50` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `3` v12 (`0x3B10528` / `0x3B10564` / `0x3B10998`) | — |
| `15` | `0x0F` | Milan | `0x19` / `0x01` | `0x3B10524` / `0x3B10570` / `0x3B10A40` | `2` v11 (`0x3B10530` / `0x3B1057C` / `0x3B109C4`) | `0x3B10534` / `0x3B10980` / `0x3B109E0` |
| `16` | `0x10` | Dali | `0x17` / `0x20` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `1` v10 (`0x3B10528` / `0x3B10564` / `0x3B10998`) | — |
| `17` | `0x11` | Lucienne | `0x17` / `0x68` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `3` v12 (`0x3B10528` / `0x3B10564` / `0x3B10998`) | — |
| `18` | `0x12` | Naples | `0x17` / `0x01` (`pkg 4`) | `0x3B1051C` / `0x3B10568` / `0x3B10590` | `0` v9 (`0x3B10528` / `0x3B10564` / `0x3B10598`) | — |
| `19` | `0x13` | Chagall | `0x19` / `0x08` | `0x3B10524` / `0x3B10570` / `0x3B10A40` | `2` v11 (`0x3B10530` / `0x3B1057C` / `0x3B109C4`) | `0x3B10534` / `0x3B10980` / `0x3B109E0` |
| `20` | `0x14` | Raphael | `0x19` / `0x61` | `0x3B10524` / `0x3B10570` / `0x3B10A40` | `2` v11 (`0x3B10530` / `0x3B1057C` / `0x3B109C4`) | `0x3B10534` / `0x3B10980` / `0x3B109E0` |
| `21` | `0x15` | Phoenix | `0x19` / `0x74`, `0x78` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `4` v13 (`0x3B10528` / `0x3B10578` / `0x3B10998`) | — |
| `22` | `0x16` | Strix Point *(+ Krackan / Gorgon)* | `0x1A` / `0x24`, `0x60` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `4` v13 (`0x3B10928` / `0x3B10978` / `0x3B10998`) | — |
| `23` | `0x17` | Granite Ridge *(+ Fire Range)* | `0x1A` / `0x44`, `0x47` | `0x3B10524` / `0x3B10570` / `0x3B10A40` | `2` v11 (`0x3B10530` / `0x3B1057C` / `0x3B109C4`) | `0x3B10534` / `0x3B10980` / `0x3B109E0` |
| `24` | `0x18` | Hawk Point | `0x19` / `0x75`, `0x7C` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `4` v13 (`0x3B10528` / `0x3B10578` / `0x3B10998`) | — |
| `25` | `0x19` | Storm Peak | `0x19` / `0x18` | `0x3B10524` / `0x3B10570` / `0x3B10A40` | `2` v11 (`0x3B10530` / `0x3B1057C` / `0x3B109C4`) | `0x3B10534` / `0x3B10980` / `0x3B109E0` |
| `26` | `0x1A` | Strix Halo | `0x1A` / `0x70` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `4` v13 (`0x3B10928` / `0x3B10978` / `0x3B10998`) | — |
| `27` | `0x1B` | Shimada Peak | `0x1A` / `0x08` | `0x3B10924` / `0x3B10970` / `0x3B10A40` | `5` Disabled | — |
| `28` | `0x1C` | Cyan Skillfish | `0x17` / `0x47` | `0x3B10A20` / `0x3B10A80` / `0x3B10A88` | `5` Disabled | — |

### Platform-Specific Notes

- **Shimada Peak (`27`, Threadripper 9000 / PRO 9000WX):** MP1 mailbox addresses are unpublished, so `mp1_if_version` reports `5` (`IF_VERSION_COUNT`) and `version` is queried from RSMU instead. PM table probing uses base-first ordering with backoff retry on transient `0xFD` (`CmdRejectedPrereq`).
- **Cyan Skillfish (`28`, AMD BC-250 / Oberon):** MP1 is intentionally disabled (`mp1_if_version = 5`) so `ryzen_smu` never collides with `amdgpu`'s `smu_v11_0_0` Queue 0 mailbox; RSMU targets the separate Queue 3 mailbox (`0x3B10A20`/`0x3B10A80`/`0x3B10A88`). Live telemetry on BC-250 comes from `amdgpu`'s `/sys/class/drm/card*/device/gpu_metrics` rather than a `ryzen_smu` PM table.
- **Van Gogh (`13`, Steam Deck):** RSMU is disabled (`rsmu_cmd` and PM table files are not created); MP1 (`IF_VERSION_13`) is active.
- **Picasso / Raven Ridge / Raven Ridge 2 (`3`, `7`, `8`):** Expose a fixed concatenated dual PM table (`0x608` primary + `0xA4` secondary = `0x6AC` = 1,708 bytes).

---

## Supported PM Table Versions & Sizes

Maximum driver buffer size: `PM_TABLE_MAX_SIZE = 0x2D74` (11,636 bytes).

| Codename(s) | RSMU Opcodes (`Base` / `Xfer` / `Ver`) | Supported `pm_table_version` → Byte Size |
| :--- | :---: | :--- |
| **Matisse / Castle Peak** | `0x06` / `0x05` / `0x08` | `0x240003` (`0x18AC`), `0x240503` (`0xD7C`), `0x240603` (`0xAB0`), `0x240703` (`0x7E4`), `0x240802` (`0x7E0`), `0x240803` (`0x7E4`), `0x240902` (`0x514`), `0x240903` (`0x518`) |
| **Vermeer / Chagall** | `0x06` / `0x05` / `0x08` | `0x2D0803` (`0x894`), `0x2D0903` (`0x594`), `0x380005` (`0x1BB0`), `0x380505` (`0xF30`), `0x380605` (`0xC10`), `0x380705` (`0x8F0`), `0x380804` (`0x8A4`), `0x380805` (`0x8F0`), `0x380904` (`0x5A4`), `0x380905` (`0x5D0`) |
| **Milan** | `0x06` / `0x05` / `0x08` | `0x2D0008` (`0x1AB0`) |
| **Renoir / Lucienne** | `0x66` / `0x65` (`arg0=3`) / `0x06` | `0x370000` (`0x794`), `0x370001` (`0x884`), `0x370002` (`0x88C`), `0x370003`–`0x370004` (`0x8AC`), `0x370005` (`0x8C8`) |
| **Cezanne** | `0x66` / `0x65` (`arg0=0`) / `0x06` | `0x400001` (`0x910`), `0x400002` (`0x928`), `0x400003` (`0x94C`), `0x400004`–`0x400005` (`0x944`) |
| **Rembrandt** | `0x66` / `0x65` (`arg0=3`) / `0x06` | `0x450004` (`0xAA4`), `0x450005` (`0xAB0`) |
| **Picasso / Raven Ridge / Raven Ridge 2** | `0x0A,0x3D,0x0B` / `0x3D` (`3`,`5`) / `0x0C` | Fixed dual table: `0x608 + 0xA4 = 0x6AC` (1,708 B) |
| **Raphael** | `0x04` / `0x03` / `0x05` | `0x000400` (`0x948`), `0x540000` (`0x828`), `0x540001` (`0x82C`), `0x540002` (`0x87C`), `0x540003` (`0x89C`), `0x540004` (`0x8BC`), `0x540005` (`0x8C8`), `0x540100` (`0x618`), `0x540101` (`0x61C`), `0x540102` (`0x66C`), `0x540103` (`0x68C`), `0x540104` (`0x6A8`), `0x540105` (`0x6B4`), `0x540108` (`0x6BC`), `0x540208` (`0x8D0`) |
| **Granite Ridge / Fire Range** | `0x04` / `0x03` / `0x05` | 1-CCD: `0x620105`, `0x621101`, `0x621102` (`0x724`); 2-CCD: `0x620205`, `0x621201`, `0x621202` (`0x994`) |
| **Phoenix / Hawk Point** | `0x66` / `0x65` (`arg0=3`) / `0x06` | `0x4C0003` (`0xB18`), `0x4C0004` (`0xB1C`), `0x4C0005` (`0xAF8`), `0x4C0006` (`0xAFC`), `0x4C0007` (`0xB00`), `0x4C0008` (`0xAF0`), `0x4C0009` (`0xB00`) |
| **Strix Point / Krackan / Gorgon** | `0x66` / `0x65` (`arg0=3`) / `0x06` | Strix: `0x5D0008`, `0x5D0009`, `0x5D000B` (`0xD54`); Krackan/Gorgon: `0x650005`, `0x650007`, `0x650008` (`0xD54`) |
| **Strix Halo** | `0x66` / `0x65` (`arg0=3`) / `0x06` | `0x64010C`, `0x64020C` (`0xE50`) |
| **Storm Peak** | `0x04` / `0x03` / `0x05` | `0x5C0002` (`0x1E3C`), `0x5C0003` (`0x1E48`), `0x5C0102` (`0x1A14`), `0x5C0103` (`0x1A20`), `0x5C0202` (`0x15EC`), `0x5C0203` (`0x15F8`), `0x5C0302` (`0xD9C`), `0x5C0303` (`0xDA8`), `0x5C0402` (`0x974`), `0x5C0403` (`0x980`) |
| **Shimada Peak** | `0x04` / `0x03` / `0x05` | `0x730204` (`0xB1C`), `0x730404` (`0x1004`), `0x730604` (`0x14EC`), `0x730804` (`0x19D4`), `0x730A04` (`0x1EBC`), `0x730C04` (`0x23A4`), `0x730E04` (`0x288C`), `0x731004` (`0x2D74`) |
