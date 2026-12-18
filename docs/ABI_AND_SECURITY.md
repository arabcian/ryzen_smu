# ABI, Security Model & Userspace Integration

Complete technical reference for the `/dev/ryzen_smu` transaction `ioctl`, the `/sys/kernel/ryzen_smu_drv/` sysfs interface, unprivileged access controls, module parameters, and the `libsmu` C library.

---

## Security & Permission Model

`ryzen_smu` separates unprivileged telemetry/status reading from privileged hardware mutation at the kernel boundary:

| Interface / Path | Mode | Unprivileged Access | Privileged (`root` / `CAP_SYS_ADMIN`) |
| :--- | :---: | :--- | :--- |
| `/dev/ryzen_smu` (`RYZEN_SMU_TRANSACTION`) | `0644` | `O_RDONLY`: verified read-only SMU getters and allowlisted UMC SMN reads (`-EPERM` for everything else) | `O_RDWR` + `CAP_SYS_ADMIN`: full RSMU / MP1 / HSMP / SMN read & write access |
| `/sys/kernel/ryzen_smu_drv/{drv_version,version,codename,mp1_if_version}` | `0444` | Read-only | Read-only |
| `/sys/kernel/ryzen_smu_drv/{pm_table,pm_table_size,pm_table_version}` | `0444` | Read-only live PM table snapshots | Read-only |
| `/sys/kernel/ryzen_smu_drv/{smu_args,rsmu_cmd,mp1_smu_cmd,hsmp_smu_cmd,smn}` | `0644` | Read-only (writes fail `-EACCES`) | Read & write (legacy multi-file ABI) |

### Unprivileged `O_RDONLY` Getter Allowlist (`drv.c`)

When a process opens `/dev/ryzen_smu` without both `FMODE_WRITE` and `CAP_SYS_ADMIN`, `smu_is_readonly_transaction()` ([`drv.c`](../drv.c)) denies:
- All `RYZEN_SMU_SMN_WRITE` and `RYZEN_SMU_HSMP` transactions; SMN reads outside the verified DRAM UMC register allowlist
- Any unrecognized codename (`CODENAME_UNDEFINED` or out of range)
- All MP1 calls on platforms without an MP1 mailbox (`Shimada Peak`, `Cyan Skillfish`)
- Every mutating or unverified opcode (`-EPERM`)

Only the following verified, strictly read-only getters are permitted unprivileged. SMN reads are additionally permitted for channels 0–11 at offsets `0x50000`–`0x505FF`, `0x50D6C`, `0x50DF0` and `0x50DF4` (all other SMN reads remain denied):

| Codename(s) | Allowed `RYZEN_SMU_RSMU` Opcodes | Allowed `RYZEN_SMU_MP1` Opcodes |
| :--- | :--- | :--- |
| **All recognized codenames** | `0x01` (`TestMessage`), `0x02` (`GetSmuVersion`) | `0x01`, `0x02` *(except Shimada Peak & Cyan Skillfish)* |
| **Granite Ridge** | `0x84` (`GetCurveShaperMargin`), `0xD5`, `0xD7`, `0x6D`, `0x6E`, `0x6F`, `0x35`, `0xDD`, `0x5C`, `0xD9`–`0xDC` | `0x23` (`GetSustainedPowerAndThmLimit`) |
| **Raphael, Storm Peak** | `0xD5`, `0xD7`, `0x6D`, `0x6E`, `0x6F`, `0x35`, `0xDD`, `0x5C`, `0xD9`–`0xDC` | `0x23` |
| **Shimada Peak** | `0xA3`, `0x6D`, `0x6F`, `0xA6`, `0x5C` | *(MP1 disabled)* |
| **Vermeer, Chagall** | `0x7C`, `0x6C`, `0x6E`, `0x6F` | `0x23` |
| **Matisse, Castle Peak** | `0x6C`, `0x6E`, `0x6F` | `0x23` |
| **Summit Ridge, ThreadRipper** | `0x5F` | — |
| **Pinnacle Ridge** | `0x6F` | — |
| **Colfax** | `0x70` | — |
| **Raven Ridge, Raven Ridge 2, Dali** | `0x62`, `0x4C` | `0x43` |
| **Picasso** | `0x62`, `0x87`, `0x86`, `0x7F`–`0x84` | `0x43` |
| **Renoir, Lucienne, Van Gogh** | `0x0F`, `0x42`, `0x82`, `0x11`–`0x16` | `0x5B` (Renoir/Lucienne), `0x54` (Van Gogh) |
| **Cezanne** | `0xC3`, `0xC6`, `0x0F`, `0x42`, `0x82`, `0x11`–`0x16` | `0x5B` |
| **Phoenix, Hawk Point** | `0xE1`, `0x20`, `0x0F`, `0x42`, `0x82`, `0xDB`, `0xC4`, `0x0B`, `0x11`–`0x16` | `0x5F` |
| **Rembrandt** | `0x2F`, `0x30`, `0x0F`, `0x42`, `0x82`, `0xDB`, `0xC4`, `0x0B`, `0x11`–`0x16` | `0x5F` |
| **Strix Point, Strix Halo** | `0x20`, `0x0F`, `0x42`, `0x82`, `0xDB`, `0xC4`, `0x0B`, `0x11`–`0x16` | `0x5F` |
| **Cyan Skillfish (BC-250)** | `0x36`, `0x37`, `0x3B`, `0x40`, `0x42`, `0x43`, `0x7F`, `0x80`, `0x8D` | *(MP1 disabled)* |

---

## Atomic Transaction IOCTL (`/dev/ryzen_smu`)

Defined in [`ryzen_smu_ioctl.h`](../ryzen_smu_ioctl.h) (`GPL-2.0 WITH Linux-syscall-note`, identical layout for 32- and 64-bit clients via `compat_ioctl`):

```c
enum ryzen_smu_transaction_kind {
    RYZEN_SMU_RSMU      = 0,
    RYZEN_SMU_MP1       = 1,
    RYZEN_SMU_HSMP      = 2,
    RYZEN_SMU_SMN_READ  = 3,
    RYZEN_SMU_SMN_WRITE = 4,
};

struct ryzen_smu_transaction {
    __u32 kind;
    __u32 selector; /* mailbox opcode or 32-bit SMN address */
    __u32 status;   /* output: enum smu_return_val (0x01 == OK) */
    __u32 args[6];  /* SMN read/write uses args[0] */
};

#define RYZEN_SMU_TRANSACTION _IOWR(0xb7, 0, struct ryzen_smu_transaction)
```

### ACPI AOD WMI IOCTL (v0.4.2)

`RYZEN_SMU_AOD_EVAL` accepts `struct ryzen_smu_aod_eval` (defined in `ryzen_smu_ioctl.h`) for ACPI AOD WMI methods 1–8 when the platform provides GUID `ABBC0F6A-8EA1-11D1-00A0-C90629100000`; any other method id is rejected with `EINVAL`. Methods 2 and 5 require an `O_RDWR` descriptor, `CAP_SYS_ADMIN` and `CAP_SYS_RAWIO`; the remaining methods follow the upstream read-only policy. This fork additionally enforces kernel lockdown for all AOD WMI requests. Return data is bounded by `RYZEN_SMU_AOD_DATA_MAX` (4096 bytes).

### Usage Rules
1. Populate `kind`, `selector`, and `args[0..5]`.
2. Call `ioctl(fd, RYZEN_SMU_TRANSACTION, &tx)`.
3. Check **both** `ioctl() == 0` **and** `tx.status == 0x01` (`SMU_Return_OK`) before reading output `tx.args`.
4. **Never replay a failed `ioctl` over legacy sysfs:** an `ioctl` error such as `-EFAULT` can occur after the SMU command was already submitted.
5. Descriptors opened before a driver unload/rebind fail with `-ENODEV` via `transaction_generation` checking.

### Minimal C Example (Unprivileged `GetSmuVersion` via `ioctl`)

```c
#define _POSIX_C_SOURCE 200809L

#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "ryzen_smu_ioctl.h"

int main(void) {
    int fd = open("/dev/ryzen_smu", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        perror("open /dev/ryzen_smu");
        return 1;
    }

    struct ryzen_smu_transaction tx = {
        .kind = RYZEN_SMU_RSMU,
        .selector = 0x02, /* GetSmuVersion (allowlisted O_RDONLY) */
        .args = { 1, 0, 0, 0, 0, 0 },
    };

    if (ioctl(fd, RYZEN_SMU_TRANSACTION, &tx) != 0) {
        perror("ioctl RYZEN_SMU_TRANSACTION");
        close(fd);
        return 1;
    }
    close(fd);

    if (tx.status != 0x01) {
        fprintf(stderr, "SMU returned status 0x%02x\n", tx.status);
        return 1;
    }

    printf("SMU version raw: 0x%08x\n", tx.args[0]);
    return 0;
}
```

---

## Sysfs Interface (`/sys/kernel/ryzen_smu_drv/`)

All binary files use **host (little-endian)** byte order.

| Attribute | Mode | Encoding | Description |
| :--- | :---: | :--- | :--- |
| `drv_version` | `0444` | ASCII (`"0.4.2\n"`) | Kernel module version string. |
| `version` | `0444` | ASCII (`"98.79.0\n"`) | SMU firmware version (queried from MP1, or RSMU when `mp1_if_version == 5`). No `"SMU v"` prefix. |
| `mp1_if_version` | `0444` | ASCII (`"0\n"`–`"5\n"`) | MP1 interface version: `0`=v9, `1`=v10, `2`=v11, `3`=v12, `4`=v13, `5`=disabled/undefined (`IF_VERSION_COUNT`). |
| `codename` | `0444` | ASCII (`"00\n"`–`"28\n"`) | Zero-padded 2-digit decimal index into `enum smu_processor_codename` ([Hardware Matrix](HARDWARE_MATRIX.md)). |
| `smu_args` | `0644` | Binary: 24 B (`u32[6]`) | Legacy sysfs mailbox arguments (`args[0]`..`args[5]`, 0-indexed). Holds input args before a command and output args after. |
| `rsmu_cmd` *(optional)* | `0644` | Write: 1 B (`u8`) or 4 B (`u32`)<br>Read: 4 B (`u32`) | Legacy RSMU mailbox trigger & last `smu_return_val`. Omitted on platforms without RSMU (e.g. Van Gogh). |
| `mp1_smu_cmd` | `0644` | Same as `rsmu_cmd` | Legacy MP1 mailbox trigger & last status. Returns `SMU_Return_Unsupported` (`0xF9`) when `mp1_if_version == 5`. |
| `hsmp_smu_cmd` | `0644` | Same as `rsmu_cmd` | Legacy HSMP mailbox trigger & last status. |
| `smn` | `0644` | Write 4 B (`addr`) = read<br>Write 8 B (`addr`, `val`) = write<br>Read: 4 B (`u32`) | Legacy 32-bit SMN access. On PCI error, both `smn_store` and subsequent `smn_show` return `-EIO`. |
| `pm_table_size` *(optional)* | `0444` | Binary: `sizeof(size_t)` (8 B on x86_64) | Byte size of `pm_table` (present only when PM tables are supported). |
| `pm_table_version` *(optional)* | `0444` | Binary: 4 B (`u32`) | Firmware PM table layout version (omitted when firmware has no table version ID). |
| `pm_table` *(optional)* | `0444` | Binary `bin_attribute` (`float32[]`) | Live SMU Power Monitoring table snapshot (up to `0x2D74` bytes). |

### Chunked `pm_table` Snapshot Semantics

Because PM tables on modern CPUs exceed `PAGE_SIZE` (4096 B), `pm_table` is exposed as a kernel `bin_attribute` served in page-sized chunks:

1. Start reading at offset `0` and loop until `pm_table_size` bytes are received (or EOF).
2. A read at offset `0` refreshes the kernel buffer from the SMU (unless another reader is mid-pass within a 1-second hold window, in which case both readers share the coherent snapshot).
3. If the snapshot generation advances while your pass is still incomplete, subsequent chunk reads return **`-EAGAIN`**. Discard partial bytes, seek back to `0` (or reopen), and retry from offset `0`.

---

## Return Codes (`enum smu_return_val`)

| Hex | Dec | Symbol | Meaning |
| :-: | :-: | :--- | :--- |
| `0x00` | `0` | *(Hardware Waiting)* | SMU still processing command (internal mailbox state) |
| `0x01` | `1` | `SMU_Return_OK` | Command succeeded |
| `0xFF` | `255` | `SMU_Return_Failed` | SMU rejected/failed command |
| `0xFE` | `254` | `SMU_Return_UnknownCmd` | Unknown or firmware-locked opcode |
| `0xFD` | `253` | `SMU_Return_CmdRejectedPrereq` | Prerequisite not met (or transfer cooldown) |
| `0xFC` | `252` | `SMU_Return_CmdRejectedBusy` | SMU busy |
| `0xFB` | `251` | `SMU_Return_CommandTimeout` | Driver poll exceeded `smu_timeout_attempts` |
| `0xFA` | `250` | `SMU_Return_InvalidArgument` | Invalid argument / unexpected DRAM base |
| `0xF9` | `249` | `SMU_Return_Unsupported` | Mailbox or feature unsupported on this CPU |
| `0xF8` | `248` | `SMU_Return_InsufficientSize` | Output buffer smaller than `pm_table_size` |
| `0xF7` | `247` | `SMU_Return_MappedError` | `ioremap_cache` failed mapping PM table DRAM |
| `0xF6` | `246` | `SMU_Return_PCIFailed` | PCI config read/write error on Root Complex |
| `0xF0` | `240` | `SMU_Return_DriverNotPresent` | *(libsmu)* Driver sysfs path unavailable |
| `0xE9` | `233` | `SMU_Return_RWError` | *(libsmu)* Read/write I/O error (check `errno`) |
| `0xE8` | `232` | `SMU_Return_DriverVersion` | *(libsmu)* Incompatible `drv_version` |

---

## Module Parameters

| Parameter | Type | Default | Range | Description |
| :--- | :---: | :---: | :---: | :--- |
| `smu_timeout_attempts` | `uint` | `8192` | `500`–`32768` | Maximum poll iterations waiting for SMU mailbox readiness/completion (`udelay(1)` + SMN read per poll). Out-of-range writes are clamped automatically. |

Runtime adjustment example:

```bash
echo 16384 | sudo tee /sys/module/ryzen_smu/parameters/smu_timeout_attempts
```

---

## Userspace C Library (`libsmu`)

[`lib/libsmu.h`](../lib/libsmu.h) and [`lib/libsmu.c`](../lib/libsmu.c) (`GPL-3.0`) provide a thread-safe C wrapper supporting driver ABIs `0.1.7` and `0.2.x`–`0.4.x`. When `/dev/ryzen_smu` is present, `libsmu` uses `RYZEN_SMU_TRANSACTION` automatically (falling back to `O_RDONLY` on `EACCES`/`EPERM`) and handles chunked `pm_table` reads and `-EAGAIN` restarts.

```c
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "libsmu.h"

#define TEST_SMN_ADDR 0x50200U

int main(void) {
    smu_obj_t obj;
    unsigned int result = 0;

    if (geteuid() != 0) {
        fprintf(stderr, "Privileged SMN read requires root (CAP_SYS_ADMIN).\n");
        return 1;
    }

    if (smu_init(&obj) != SMU_Return_OK) {
        fprintf(stderr, "Failed to initialize libsmu.\n");
        return 2;
    }

    printf("Processor Codename: %s\n", smu_codename_to_str(&obj));
    printf("SMU FW: %s\n", smu_get_fw_version(&obj));

    if (smu_read_smn_addr(&obj, TEST_SMN_ADDR, &result) != SMU_Return_OK) {
        fprintf(stderr, "Error reading SMN 0x%08x\n", TEST_SMN_ADDR);
        smu_free(&obj);
        return 3;
    }
    printf("SMN [0x%08x]: 0x%08x\n", TEST_SMN_ADDR, result);

    smu_free(&obj);
    return 0;
}
```

Compile with:

```bash
cc -std=c11 -pthread -Ilib example.c lib/libsmu.c -o example
```
