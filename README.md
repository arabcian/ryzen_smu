# ryzen_smu

[![CI](https://img.shields.io/github/actions/workflow/status/brauliobo/ryzen_smu/ci.yml?branch=main&label=CI)](https://github.com/brauliobo/ryzen_smu/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/brauliobo/ryzen_smu?label=release)](https://github.com/brauliobo/ryzen_smu/releases)
[![Kernel](https://img.shields.io/badge/Linux-%3E%3D%204.19-blue.svg)](drv.c)
[![License: GPL-2.0](https://img.shields.io/badge/license-GPL--2.0-blue.svg)](LICENSE)

**Linux DKMS kernel driver exposing AMD Ryzen System Management Unit (SMU) mailboxes, SMN access, and Power Monitoring (PM) tables via `/dev/ryzen_smu` and `/sys/kernel/ryzen_smu_drv`.**

Maintained hard fork for [`zensmu`](https://github.com/brauliobo/zensmu) (forked from [`amkillam/ryzen_smu`](https://github.com/amkillam/ryzen_smu), originally by Leonardo Gates [`leogx9r/ryzen_smu`](https://gitlab.com/leogx9r/ryzen_smu)).

> [!WARNING]
> **Disclaimer:** Raw SMU and SMN writes can alter CPU voltage, frequency, power, and thermal limits and carry risk of crashes, data loss, or hardware damage. For safe, verified tuning with rollback and crash guards, use [`zensmu`](https://github.com/brauliobo/zensmu). Use at your own risk.

---

## Highlights

- **Atomic `/dev/ryzen_smu` `ioctl` (`RYZEN_SMU_TRANSACTION`):** single-call mailbox/SMN transactions (`CONFIG_COMPAT`-safe, generation-guarded) with an `O_RDONLY` per-codename allowlist for verified read-only getters; writes, SMN, and HSMP require `CAP_SYS_ADMIN`.
- **Legacy sysfs compatibility:** `/sys/kernel/ryzen_smu_drv/` stays compatible with older `zensmu` and `libsmu` (`0.1.7`–`0.4.x`) while adding mutex serialization, `-EINVAL` validation, and chunked `bin_attribute` PM tables up to `0x2D74` bytes (16-CCD Threadripper PRO).
- **Hardened mailbox & probe path:** fixed retry-wrap & false-OK bugs, `cmpxchg` singleton probing, Zen 4/5 `0xFD` PM-table retries, Linux `4.19`–`6.19+` support, and automatic `LLVM=1` Clang kernel detection.
- **Full Zen 1–5 & APU coverage:** desktop, HEDT (Storm Peak, Shimada Peak), mobile/Halo APUs (Strix Point, Krackan/Gorgon, Strix Halo), and semi-custom Cyan Skillfish (AMD BC-250).

---

## Install

> [!NOTE]
> Every [`zensmu`](https://github.com/brauliobo/zensmu) package bundles and manages this driver automatically (`sudo zensmu driver install`). Install standalone only when using `ryzen_smu` directly.

### Prebuilt DKMS Packages (`.deb` / `.rpm`)

Download the latest package and `ryzen-smu-dkms.SHA256SUMS.txt` from [GitHub Releases](https://github.com/brauliobo/ryzen_smu/releases) (builds via DKMS and installs `/etc/modules-load.d/ryzen_smu.conf`):

```bash
sha256sum -c --ignore-missing ryzen-smu-dkms.SHA256SUMS.txt

# Debian / Ubuntu / Proxmox
sudo apt install linux-headers-$(uname -r) ./ryzen-smu-dkms_*_all.deb

# Fedora / RHEL / Rocky / Alma
sudo dnf install kernel-devel-$(uname -r) ./ryzen-smu-dkms-*.noarch.rpm
```

### Build from Source (DKMS or Standalone)

Requires kernel headers, `dkms`, `make`, and your kernel's compiler (`LLVM=1` is auto-detected for Clang kernels like CachyOS; Proxmox uses `proxmox-default-headers`).

```bash
git clone https://github.com/brauliobo/ryzen_smu.git && cd ryzen_smu

# DKMS (persists across kernel updates)
sudo make dkms-install
sudo modprobe ryzen_smu
echo "ryzen_smu" | sudo tee /etc/modules-load.d/ryzen_smu.conf   # optional boot auto-load

# Or ephemeral load without DKMS
make && sudo insmod ryzen_smu.ko

# Uninstall DKMS
sudo modprobe -r ryzen_smu && sudo make dkms-uninstall
```

> **Secure Boot / Lockdown:** Enroll your DKMS MOK (`sudo mokutil --import /var/lib/dkms/mok.pub` and reboot) or disable Secure Boot; unsigned modules cannot load under kernel lockdown.

---

## Verify

```bash
sudo dmesg | grep ryzen_smu
cat /sys/kernel/ryzen_smu_drv/{drv_version,version,codename,mp1_if_version}
sudo python3 scripts/test.py
```

---

## Supported Processors

Unrecognized CPUIDs are refused cleanly (`-ENODEV`). See [`docs/HARDWARE_MATRIX.md`](docs/HARDWARE_MATRIX.md) for codename IDs (`00`–`28`), CPUID/PCI mappings, mailbox SMN addresses, and all PM table versions/sizes.

| Generation | Codenames (ID) | Mailboxes | PM Table |
| :--- | :--- | :--- | :--- |
| **Zen 5 Desktop / Chiplet** | Granite Ridge / Fire Range (`23`) | RSMU, MP1 (v11), HSMP | `0x724` / `0x994` B |
| **Zen 5 HEDT** | Shimada Peak (`27`) | RSMU only | `0xB1C`–`0x2D74` B |
| **Zen 5 Mobile / Halo APUs** | Strix Point / Krackan / Gorgon (`22`), Strix Halo (`26`) | RSMU, MP1 (v13) | `0xD54` / `0xE50` B |
| **Zen 4 Desktop / HEDT** | Raphael (`20`), Storm Peak (`25`) | RSMU, MP1 (v11), HSMP | `0x618`–`0x1E48` B |
| **Zen 4 Mobile / Desktop APUs** | Phoenix (`21`), Hawk Point (`24`) | RSMU, MP1 (v13) | `0xAF0`–`0xB1C` B |
| **Zen 3+ Mobile APUs** | Rembrandt (`11`) | RSMU, MP1 (v13) | `0xAA4`–`0xAB0` B |
| **Zen 3 Desktop / HEDT / Server** | Vermeer (`12`), Chagall (`19`), Milan (`15`) | RSMU, MP1 (v11), HSMP | `0x594`–`0x1BB0` B |
| **Zen 3 Mobile / Desktop APUs** | Cezanne (`14`) | RSMU, MP1 (v12) | `0x910`–`0x94C` B |
| **Zen 2 Desktop / HEDT** | Matisse (`4`), Castle Peak (`6`) | RSMU, MP1 (v11), HSMP | `0x514`–`0x18AC` B |
| **Zen 2 Mobile / Handheld APUs** | Renoir (`2`), Lucienne (`17`), Van Gogh (`13`) | RSMU + MP1 (Van Gogh: MP1 only) | `0x794`–`0x8C8` B (none on Van Gogh) |
| **Zen 2 Semi-Custom APU** | Cyan Skillfish / AMD BC-250 (`28`) | RSMU Queue 3 only | None (`amdgpu` `gpu_metrics`) |
| **Zen / Zen+ Desktop / HEDT / Server** | Summit Ridge (`9`), ThreadRipper (`5`), Naples (`18`), Pinnacle Ridge (`10`), Colfax (`1`) | RSMU, MP1 (v9) | None |
| **Zen / Zen+ APUs** | Raven Ridge (`7`), Raven Ridge 2 (`8`), Picasso (`3`), Dali (`16`) | RSMU, MP1 (v10) | Fixed `0x6AC` B (except Dali) |

---

## Documentation & Tools

- [`docs/HARDWARE_MATRIX.md`](docs/HARDWARE_MATRIX.md) — Codename IDs (`00`–`28`), CPUID/PCI tables, mailbox SMN registers, and PM table versions/sizes.
- [`docs/ABI_AND_SECURITY.md`](docs/ABI_AND_SECURITY.md) — `/dev/ryzen_smu` `ioctl` ABI, `O_RDONLY` getter allowlist, `/sys/kernel/ryzen_smu_drv/` sysfs reference, return codes, `smu_timeout_attempts`, and `libsmu` C API.
- [`docs/rsmu_commands.md`](docs/rsmu_commands.md) — Generation-specific RSMU opcode notes and argument packing.
- **Bundled tools & offline tests:** `lib/libsmu.h`, `make -C userspace` (`monitor_cpu`), `scripts/{test,monitor_cpu,dump_pm_table,read_dump}.py`, and:

```bash
python3 -m unittest discover -s tests -v
CC="clang -fsanitize=address,undefined -fno-omit-frame-pointer" python3 -m unittest discover -s tests -v
```

---

## Access control

The raw sysfs files (`smu_args`, the command files, and `smn`) and the privileged `/dev/ryzen_smu` ioctl are root-only and also require `CAP_SYS_RAWIO`. On Linux 5.4 and later, kernel lockdown denies these operations (including the unprivileged read-only getters) when it restricts PCI access. This applies to tools such as RyzenAdj and Centurion when they use these interfaces.

---

## License

Kernel driver (`drv.c`, `smu.c`, `smu.h`): [GPL-2.0](LICENSE) · UAPI header ([`ryzen_smu_ioctl.h`](ryzen_smu_ioctl.h)): `GPL-2.0 WITH Linux-syscall-note` · Userspace library (`lib/`): [GPL-3.0](lib/LICENSE).
