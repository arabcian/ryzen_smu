# RSMU Command Reference

> [!CAUTION]
> **SMU opcodes are strictly CPU-generation-specific.** Sending a Matisse/Vermeer opcode (e.g. `0x53`–`0x58`) to a Zen 4/5 CPU or an APU invokes a completely different firmware handler and can hang or damage hardware.
>
> For verified, bounds-checked tuning across Zen 1–5 desktop, HEDT, and mobile APUs (with read-after-write verification, `--dry-run`, rollback, and crash guards), use [`zensmu`](https://github.com/brauliobo/zensmu).

---

## Glossary

| Mnemonic | Description |
| :---: | :--- |
| **PBO** | Precision Boost Overdrive |
| **PPT** | Package Power Tracking limit (milliwatts, `mW`) |
| **TDC** | Thermal Design Current limit (milliamps, `mA`) |
| **EDC** | Electrical Design Current limit (milliamps, `mA`) |
| **Tctl / cHTC** | Thermal throttle temperature limit (`°C`) |
| **Arg0–Arg5** | 0-indexed 32-bit request arguments (`args[0]`..`args[5]`) |
| **Res0–Res5** | 0-indexed 32-bit response arguments (`args[0]`..`args[5]`) |
| **SVI2 VID** | Zen 1–3 Voltage ID: `Voltage (V) = 1.55 - (VID * 0.00625)` |
| **SVI3 VID** | Zen 4/5 Voltage ID (used by `SetOverclockCPUVID` on Raphael): `Voltage (V) = 0.00625 * VID` |

---

## Global Commands (All Supported Mailboxes)

Supported on all platforms exposing an active RSMU or MP1 mailbox (and allowlisted unprivileged on `/dev/ryzen_smu`):

| Function | Opcode | Arguments / Response |
| :--- | :---: | :--- |
| `TestMessage` | `0x01` | `Arg0`: `X` → `Res0`: `X + 1` |
| `GetSmuVersion` | `0x02` | `Arg0`: `1` → `Res0`: packed firmware version (`u32`) |

---

## Generation Overview

Opcode layouts differ significantly across AMD families — always verify against your exact codename:

| Family / Generation | Example Codenames | Notes |
| :--- | :--- | :--- |
| **Zen 2 / Zen 3 Desktop & HEDT** | Matisse, Castle Peak, Vermeer, Chagall | Documented in the table below (`PPT=0x53`, `TDC=0x54`, `EDC=0x55`, `Tctl=0x56`, `Scalar=0x58`). Vermeer adds Curve Optimizer (`RSMU 0x7C` read, `MP1 0x35`/`0x36` or `RSMU 0x0A`/`0x0B` write). |
| **Zen 4 / Zen 5 Desktop & HEDT** | Raphael, Storm Peak, Granite Ridge, Shimada Peak | Shifted PBO opcodes (`PPT=0x56`, `TDC=0x57`, `EDC=0x58`, `Tctl=0x59`, `Scalar=0x5B`, `Fmax=0x70`). Curve Optimizer read is `0xD5` on Raphael/Granite Ridge/Storm Peak, **`0xA3` on Shimada Peak**. `0xA6` is Curve Shaper write on Granite Ridge, but `GetLN2Mode` on Shimada Peak. |
| **Mobile / Desktop APUs** | Renoir, Lucienne, Cezanne, Rembrandt, Phoenix, Hawk Point, Strix Point, Strix Halo | Use APU DPTC opcodes (`STAPM`, `Fast`/`Slow` PPT, `SoC TDC/EDC`, skin temp) primarily over MP1 with RSMU fallbacks. |
| **Semi-Custom APU** | Cyan Skillfish (AMD BC-250, FW `88.6.0`) | Queue 3 RSMU uses its own opcode map (`0x36`/`0x37` CPU/GPU mV, `0x40` Tctl max, `0x50` F/VID curve scale, `0x77` CPU max current, `0x8B` Tctl max set). Avoid uncapped boost OC (`0x8F`) and direct VID overrides. |

---

## Matisse & Vermeer (Zen 2 / Zen 3 Desktop) Reference

*Commands observed in AMD Ryzen Master for Matisse (`codename 04`) and Vermeer (`codename 12`):*

| Function | Opcode | Arguments / Response |
| :--- | :---: | :--- |
| `TransferTableSmu2Dram` | `0x05` | Triggers PM table refresh into mapped DRAM |
| `GetDramBaseAddress` | `0x06` | `Arg0=1, Arg1=1` → `Res0 \| (Res1 << 32)`: 64-bit physical DRAM address |
| `GetPMTableVersion` | `0x08` | `Res0`: PM table layout version (`u32`) |
| `SetVDDCRSoC` | `0x14` | `Arg0`: SVI2 VID |
| `SetPPTLimit` | `0x53` | `Arg0`: milliwatts (`mW`) |
| `SetTDCLimit` | `0x54` | `Arg0`: milliamps (`mA`) |
| `SetEDCLimit` | `0x55` | `Arg0`: milliamps (`mA`) |
| `SetcHTCLimit` | `0x56` | `Arg0`: degrees Celsius (`°C`) |
| `SetPBOScalar` | `0x58` | `Arg0`: `scalar * 100` (e.g. `200` for `2x`) |
| `GetFastestCoreOfSocket` | `0x59` | `Res0`: `16 * BYTE2(Res0) + ((Res0 + 4 * BYTE1(Res0)) & 0xF)` |
| `EnableOverclocking` | `0x5A` | `Arg0`: `0` (also controls PROCHOT status on some firmware) |
| `DisableOverclocking` | `0x5B` | `Arg0`: `0` |
| `SetOverclockFreqAllCores` | `0x5C` | `Arg0`: frequency (`MHz`) |
| `SetOverclockFreqPerCore` | `0x5D` | `Arg0`: packed core/CCX/CCD + frequency mask (see below) |
| `SetOverclockCPUVID` | `0x61` | `Arg0`: SVI2 VID |
| `GetPBOScalar` | `0x6C` | `Res0`: PBO scalar (`float32` bits, `1.0`–`10.0`) |
| `GetMaxFrequency` | `0x6E` | `Res0`: boost ceiling (`MHz`) |
| `GetProcessorParameters` | `0x6F` | `Res0`: bitfield — bit `0`: `IsOverclockable`, bit `1`: `FusedMOCStatus` / PBO support |

### Raphael (Zen 4 Desktop) OC Opcode Differences

On Raphael (`codename 20`), manual OC commands are shifted relative to Matisse/Vermeer:
- `EnableOverclocking`: `0x5D`
- `DisableOverclocking`: `0x5E`
- `SetOverclockFreqAllCores`: `0x5F`
- `SetOverclockFreqPerCore`: `0x60`
- SVI3 voltage encoding: `Voltage (V) = 0.00625 * VID`

---

## Submitting Arguments Safely

### Recommended: `/dev/ryzen_smu` Atomic `ioctl` (Python)

Prefer `RYZEN_SMU_TRANSACTION` over the legacy two-file sysfs interface so concurrent callers cannot clobber `smu_args`. See [`scripts/transaction.py`](../scripts/transaction.py) for a reusable helper:

```python
import fcntl, os, struct

RYZEN_SMU_TRANSACTION = 0xC024B700  # _IOWR(0xb7, 0, struct ryzen_smu_transaction)
PACKET = struct.Struct("=9I")       # kind, selector, status, args[0..5]

# Example (unprivileged): read-only RSMU GetSmuVersion (opcode 0x02, arg0=1)
buf = bytearray(PACKET.pack(0, 0x02, 0, 1, 0, 0, 0, 0, 0))
fd = os.open("/dev/ryzen_smu", os.O_RDONLY | os.O_CLOEXEC)
try:
    fcntl.ioctl(fd, RYZEN_SMU_TRANSACTION, buf)
finally:
    os.close(fd)

kind, op, status, *args = PACKET.unpack(buf)
assert status == 0x01, f"SMU error 0x{status:02x}"
print(f"SMU version raw: 0x{args[0]:08x}")
```

### Legacy Sysfs Encoding (`smu_args`)

`/sys/kernel/ryzen_smu_drv/smu_args` expects **24 raw bytes (192 bits)** formatted as six little-endian 32-bit unsigned integers (`args[0]`..`args[5]`):

```bash
# Pack args[0]=142000 (142 W in mW), args[1..5]=0 as 24 little-endian bytes:
python3 -c 'import struct, sys; sys.stdout.buffer.write(struct.pack("<6I", 142000, 0, 0, 0, 0, 0))' \
  | sudo tee /sys/kernel/ryzen_smu_drv/smu_args >/dev/null
```

---

## `SetOverclockFreqPerCore` Core Mask Encoding

Each core belongs to a CCX within a CCD. Setting cores in the same CCX to different static frequencies can result in unpredictable effective clocks.

```c
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* Example limits for a 2-CCD, 1-CCX/CCD, 8-core/CCX CPU (e.g. Ryzen 9 7950X).
 * All counts are 0-indexed maximum valid indices. */
#define MAX_CORE_FREQ      8000U
#define MAX_CORE_IN_CCX    7U
#define MAX_CCX_IN_CCD     0U
#define MAX_CCD_IN_CPU     1U

static uint32_t mask_core_freq(uint16_t freq_mhz, uint8_t core_id,
                               uint8_t ccx_id, uint8_t ccd_id) {
    if (freq_mhz > MAX_CORE_FREQ || core_id > MAX_CORE_IN_CCX ||
        ccx_id > MAX_CCX_IN_CCD || ccd_id > MAX_CCD_IN_CPU) {
        fprintf(stderr, "mask_core_freq: argument out of bounds\n");
        exit(EXIT_FAILURE);
    }

    uint32_t target = (uint32_t)(core_id & 0xFU)
                    | (((uint32_t)(ccx_id & 0xFU) | ((uint32_t)ccd_id << 4)) << 4);
    return ((uint32_t)freq_mhz & 0xFFFFFU) | (target << 20);
}

int main(void) {
    uint32_t core0  = mask_core_freq(5250, 0, 0, 0); /* CCD 0, CCX 0, Core 0 */
    uint32_t core8  = mask_core_freq(5250, 0, 0, 1); /* CCD 1, CCX 0, Core 0 */
    uint32_t core15 = mask_core_freq(5250, 7, 0, 1); /* CCD 1, CCX 0, Core 7 */

    printf("core0=0x%08x core8=0x%08x core15=0x%08x\n", core0, core8, core15);
    return 0;
}
```

---

## Advanced Note: Load-Line V<sub>droop</sub> Under Manual Static VID

> [!WARNING]
> Manual static VID overclocking (`SetOverclockCPUVID`) bypasses dynamic Precision Boost voltage/thermal protections. Overcompensating for V<sub>droop</sub> can produce unsafe idle voltages. For daily use, prefer Curve Optimizer + PBO limits instead of static VID overrides.

`SetOverclockCPUVID` sets the requested idle VID; under load, actual voltage drops according to motherboard Load-Line Calibration (LLC) and current draw. If you are calibrating a static OC manually, measure idle vs. all-core load voltage across several conservative frequencies first and keep idle voltage strictly within safe silicon limits for your CPU generation.
