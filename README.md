# ryzen_smu (`brauliobo/ryzen_smu`)

[![CI](https://img.shields.io/github/actions/workflow/status/brauliobo/ryzen_smu/ci.yml?branch=main&label=CI)](https://github.com/brauliobo/ryzen_smu/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/brauliobo/ryzen_smu?label=release)](https://github.com/brauliobo/ryzen_smu/releases)
[![Kernel](https://img.shields.io/badge/Linux-%3E%3D%204.19-blue.svg)](drv.c)
[![License: GPL-2.0](https://img.shields.io/badge/license-GPL--2.0-blue.svg)](LICENSE)

**Linux DKMS kernel driver exposing AMD Ryzen System Management Unit (SMU) mailboxes, SMN access, and Power Monitoring (PM) tables via `/dev/ryzen_smu` and `/sys/kernel/ryzen_smu_drv`.**

Maintained hard fork built for [`zensmu`](https://github.com/brauliobo/zensmu) (forked from [`amkillam/ryzen_smu`](https://github.com/amkillam/ryzen_smu), originally by Leonardo Gates [`leogx9r/ryzen_smu`](https://gitlab.com/leogx9r/ryzen_smu)).

> [!WARNING]
> **Disclaimer:** Writing directly to SMU mailboxes or SMN registers can alter CPU voltage, frequency, power, and thermal limits and carries inherent risk of system instability, crashes, data loss, or hardware damage. If you want safe, verified tuning with read-after-write verification, rollback, and crash guards, use [`zensmu`](https://github.com/brauliobo/zensmu) instead of issuing raw SMU commands manually. Use at your own risk.

---

## Highlights (`v0.2.x` – `v0.3.x`)

- **Atomic `/dev/ryzen_smu` transaction `ioctl` (`RYZEN_SMU_TRANSACTION`):** submits a single mailbox or SMN request and returns its response atomically to the caller (`CONFIG_COMPAT`-safe for 32/64-bit clients, generation-guarded across device removal), eliminating multi-file sysfs race conditions.
- **Unprivileged read-only telemetry & getter allowlist:** `/dev/ryzen_smu` (`0644`) permits `O_RDONLY` `ioctl` calls **only** for a per-codename kernel allowlist of verified read-only SMU getters, while mutating opcodes, SMN reads/writes, HSMP, unknown codenames, and disabled mailboxes strictly require `FMODE_WRITE` + `CAP_SYS_ADMIN` (`-EPERM` otherwise).
- **Large chunked PM tables (`> 4096 B`):** `pm_table` is a thread-safe `bin_attribute` supporting tables up to `0x2D74` bytes (11,636 B, 16-CCD Threadripper PRO) with coherent generation-tracked snapshots and `-EAGAIN` restart semantics.
- **Critical mailbox & probe reliability fixes:** fixed retry-counter underflow wraparound, silent command rejection (`smu.c` false-OK bug), unchecked SMN write failures, multi-root-complex concurrent probing (`cmpxchg`), and Zen 4/5 transient `0xFD` PM-table transfer cooldown retries.
- **Modern kernel & Clang/LLVM support:** Linux `4.19` through `6.19+` (`const bin_attribute` on 6.16+, `<asm/cpuid/api.h>` on 6.19+) with automatic `LLVM=1` detection for Clang-built kernels (e.g., CachyOS).
- **Expanded Zen 5 & semi-custom APU coverage:** Granite Ridge, Fire Range, Shimada Peak (Threadripper 9000 / PRO 9000WX), Strix Point, Krackan / Gorgon Point, Strix Halo, Phoenix 2 / Hawk Point, and Cyan Skillfish (AMD BC-250).
- **Official `.deb` / `.rpm` DKMS packages & offline CI test suite:** automated GCC + Clang ASan/UBSan unit tests exercising kernel callbacks, `pm_table` chunking, `O_RDONLY` access control, `libsmu`, and Python tools.

---

## Install

> [!NOTE]
> **Using `zensmu`?** Every [`zensmu`](https://github.com/brauliobo/zensmu) package bundles this driver and installs/loads it automatically (or run `sudo zensmu driver install`). You only need to install `ryzen_smu` standalone if you are using it independently.

### Prebuilt DKMS Packages (`.deb` / `.rpm`)

Download the latest `ryzen-smu-dkms` package and `ryzen-smu-dkms.SHA256SUMS.txt` from [GitHub Releases](https://github.com/brauliobo/ryzen_smu/releases). Both packages install DKMS sources to `/usr/src/ryzen_smu-<version>`, build/load the module via DKMS, configure `/etc/modules-load.d/ryzen_smu.conf` for boot auto-load, and cleanly unregister older DKMS versions on upgrade.

```bash
# Verify checksums after downloading from GitHub Releases
sha256sum -c --ignore-missing ryzen-smu-dkms.SHA256SUMS.txt

# Debian / Ubuntu / Proxmox
sudo apt install linux-headers-$(uname -r) ./ryzen-smu-dkms_*_all.deb

# Fedora / RHEL / Rocky / Alma
sudo dnf install kernel-devel-$(uname -r) ./ryzen-smu-dkms-*.noarch.rpm
```

### Build & Install from Source (DKMS)

Install your distro's kernel headers, `dkms`, and build toolchain (`build-essential` on Debian/Ubuntu, `kernel-devel gcc make dkms` on Fedora/RHEL, or `linux-headers base-devel dkms` on Arch/CachyOS — Proxmox uses `proxmox-default-headers`). Clang-built kernels automatically select `LLVM=1`.

```bash
git clone https://github.com/brauliobo/ryzen_smu.git
cd ryzen_smu
sudo make dkms-install
sudo modprobe ryzen_smu
```

To auto-load on every boot with `systemd`, create `/etc/modules-load.d/ryzen_smu.conf` (see [`modules-load.d(5)`](https://www.freedesktop.org/software/systemd/man/latest/modules-load.d.html)):

```bash
echo "ryzen_smu" | sudo tee /etc/modules-load.d/ryzen_smu.conf
```

To remove a DKMS installation:

```bash
sudo modprobe -r ryzen_smu
sudo make dkms-uninstall
```

### Standalone / Ephemeral Load (No DKMS)

```bash
make
sudo insmod ryzen_smu.ko
```

> [!IMPORTANT]
> **Secure Boot & Kernel Lockdown:** Out-of-tree DKMS modules cannot load unsigned when UEFI Secure Boot or `/sys/kernel/security/lockdown` (`integrity`/`confidentiality`) is enabled. Enroll your DKMS Machine Owner Key (`sudo mokutil --import /var/lib/dkms/mok.pub` and reboot) or disable Secure Boot in UEFI firmware.

---

## Verify Installation

Check kernel logs (`dmesg`) after loading the module:

```bash
sudo dmesg | grep ryzen_smu
# ryzen_smu: loading version: 0.3.5
# ryzen_smu: CPUID: family 0x1A, model 0x44, stepping 0x0, package 0x0
# ryzen_smu: Family Codename: GraniteRidge
# ryzen_smu: SMU v98.79.0
```

Inspect the exposed sysfs attributes and character device:

```bash
ls -la /dev/ryzen_smu /sys/kernel/ryzen_smu_drv
cat /sys/kernel/ryzen_smu_drv/drv_version     # e.g. 0.3.5
cat /sys/kernel/ryzen_smu_drv/version         # e.g. 98.79.0
cat /sys/kernel/ryzen_smu_drv/codename        # e.g. 23
cat /sys/kernel/ryzen_smu_drv/mp1_if_version  # 0..4 (v9..v13), or 5 when MP1 is disabled
```

Run the bundled smoke test (requires root for SMN verification):

```bash
sudo python3 scripts/test.py
```

---

## Supported Processors

Unrecognized CPUID family/model pairs are rejected cleanly at probe time (`-ENODEV`) rather than guessing mailbox addresses. See [`docs/HARDWARE_MATRIX.md`](docs/HARDWARE_MATRIX.md) for the complete table of codename IDs (`0`–`28`), CPUID mappings, Root Complex PCI IDs, RSMU/MP1/HSMP mailbox SMN addresses, and all supported PM table versions/sizes.

| Generation | Codenames (Driver ID) | Mailboxes | PM Table Support |
| :--- | :--- | :--- | :--- |
| **Zen 5 Desktop / Chiplet** | Granite Ridge / Fire Range (`23`) | RSMU, MP1 (v11), HSMP | 1-CCD (`0x724` B) & 2-CCD (`0x994` B) |
| **Zen 5 HEDT** | Shimada Peak (`27`) | RSMU only (MP1 disabled) | 2–16 CCD (`0xB1C`–`0x2D74` B) |
| **Zen 5 Mobile / Halo APUs** | Strix Point / Krackan / Gorgon (`22`), Strix Halo (`26`) | RSMU, MP1 (v13) | `0xD54` B (Strix/Krackan), `0xE50` B (Halo) |
| **Zen 4 Desktop / HEDT** | Raphael (`20`), Storm Peak (`25`) | RSMU, MP1 (v11), HSMP | `0x618`–`0x948` B (Raphael), `0x974`–`0x1E48` B (Storm Peak) |
| **Zen 4 Mobile / Desktop APUs** | Phoenix (`21`), Hawk Point (`24`) | RSMU, MP1 (v13) | `0xAF0`–`0xB1C` B |
| **Zen 3+ Mobile APUs** | Rembrandt (`11`) | RSMU, MP1 (v13) | `0xAA4`–`0xAB0` B |
| **Zen 3 Desktop / HEDT / Server** | Vermeer (`12`), Chagall (`19`), Milan (`15`) | RSMU, MP1 (v11), HSMP | `0x594`–`0x1BB0` B |
| **Zen 3 Mobile / Desktop APUs** | Cezanne (`14`) | RSMU, MP1 (v12) | `0x910`–`0x94C` B |
| **Zen 2 Desktop / HEDT** | Matisse (`4`), Castle Peak (`6`) | RSMU, MP1 (v11), HSMP | `0x514`–`0x18AC` B |
| **Zen 2 Mobile / Handheld APUs** | Renoir (`2`), Lucienne (`17`), Van Gogh (`13`) | RSMU + MP1 (v12); Van Gogh: MP1 (v13) only | `0x794`–`0x8C8` B (Renoir/Lucienne); none on Van Gogh |
| **Zen 2 Semi-Custom APU** | Cyan Skillfish / AMD BC-250 (`28`) | RSMU Queue 3 only (MP1 disabled for `amdgpu`) | None (telemetry via `amdgpu` `gpu_metrics`) |
| **Zen / Zen+ Desktop / HEDT / Server** | Summit Ridge (`9`), ThreadRipper (`5`), Naples (`18`), Pinnacle Ridge (`10`), Colfax (`1`) | RSMU, MP1 (v9) | None |
| **Zen / Zen+ Mobile / Desktop APUs** | Raven Ridge (`7`), Raven Ridge 2 (`8`), Picasso (`3`), Dali (`16`) | RSMU, MP1 (v10) | Dual fixed `0x608 + 0xA4` (`0x6AC` B, except Dali) |

---

## Interfaces & Security Model

The driver exposes two userspace interfaces (fully documented in [`docs/ABI_AND_SECURITY.md`](docs/ABI_AND_SECURITY.md)):

1. **`/dev/ryzen_smu` (`0644`, recommended):** single atomic `RYZEN_SMU_TRANSACTION` `ioctl` defined in [`ryzen_smu_ioctl.h`](ryzen_smu_ioctl.h).
   - Opening `O_RDONLY` permits **only** the kernel's per-codename allowlist of verified read-only SMU getters (`TestMessage`, `GetSmuVersion`, CO/Shaper/PBO/factory getters, Cyan Skillfish Queue 3 read-only getters).
   - All mutating opcodes, SMN reads/writes, HSMP, unknown codenames, and disabled mailboxes require `O_RDWR` **and** `CAP_SYS_ADMIN` (otherwise rejected with `-EPERM`).
2. **`/sys/kernel/ryzen_smu_drv/` (`0444` metadata & `pm_table`, `0644` command files):**
   - World-readable metadata (`drv_version`, `version`, `codename`, `mp1_if_version`, `pm_table_version`, `pm_table_size`, `pm_table`) so monitoring tools run unprivileged.
   - Legacy root-writable mailbox/SMN attributes (`smu_args`, `rsmu_cmd`, `mp1_smu_cmd`, `hsmp_smu_cmd`, `smn`) retained for backwards compatibility. New clients should prefer `/dev/ryzen_smu`.

**Module parameter:** `smu_timeout_attempts` (default `8192`, clamped to `500..32768`) controls the maximum poll iterations per mailbox wait and can be adjusted at load time (`modprobe ryzen_smu smu_timeout_attempts=16384`) or runtime via `/sys/module/ryzen_smu/parameters/smu_timeout_attempts`.

---

## Userspace Library, Tools & Development

- **C Library (`lib/libsmu.h`, `lib/libsmu.c`):** supports driver ABIs `0.1.7`, `0.2.x`, and `0.3.x`, prefers `/dev/ryzen_smu` `ioctl` with legacy sysfs fallback, and handles chunked `pm_table` reads + `-EAGAIN` retries automatically. See [`docs/ABI_AND_SECURITY.md`](docs/ABI_AND_SECURITY.md#userspace-c-library-libsmu).
- **C Monitor (`userspace/monitor_cpu`):** build with `make -C userspace` and run with `sudo ./userspace/monitor_cpu`.
- **Python Utilities (`scripts/`):**
  - `sudo python3 scripts/test.py` — verify SMU firmware version, codename, PM table presence, and SMN read.
  - `sudo python3 scripts/monitor_cpu.py` — live PM-table monitor for legacy Matisse/Renoir layouts.
  - `sudo python3 scripts/dump_pm_table.py` — capture 15 idle + 15 load PM table snapshots under `./pm_dumps/` for reverse engineering.
  - `python3 scripts/read_dump.py` — print a `dump.bin` file as `offset -> float32` entries.
- **Offline Test Suite (no hardware or root required):**

```bash
# Run all C and Python regression tests
python3 -m unittest discover -s tests -v

# Run with Clang ASan + UBSan (matches GitHub Actions CI)
CC="clang -fsanitize=address,undefined -fno-omit-frame-pointer" \
  python3 -m unittest discover -s tests -v
```

---

## Documentation

- [`docs/HARDWARE_MATRIX.md`](docs/HARDWARE_MATRIX.md) — Codename IDs (`0`–`28`), CPUID & PCI Root Complex IDs, mailbox SMN addresses, and complete PM table version/size matrix.
- [`docs/ABI_AND_SECURITY.md`](docs/ABI_AND_SECURITY.md) — `/dev/ryzen_smu` ioctl struct & security allowlist, `/sys/kernel/ryzen_smu_drv/` sysfs ABI, chunked `pm_table` semantics, return codes, module parameters, and `libsmu` C examples.
- [`docs/rsmu_commands.md`](docs/rsmu_commands.md) — Generation-specific RSMU opcode reference, argument packing, and safety notes.

---

## License

- **Kernel driver (`drv.c`, `smu.c`, `smu.h`):** GNU General Public License v2.0 — see [`LICENSE`](LICENSE).
- **UAPI header (`ryzen_smu_ioctl.h`):** `GPL-2.0 WITH Linux-syscall-note`.
- **Userspace library (`lib/`):** GNU General Public License v3.0 — see [`lib/LICENSE`](lib/LICENSE).
