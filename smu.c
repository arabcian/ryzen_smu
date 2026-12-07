/* SPDX-License-Identifier: GPL-2.0 */
/* Copyright (C) 2020 Leonardo Gates <leogatesx9r@protonmail.com> */
/* Ryzen SMU Root Complex Communication */

#include <asm/io.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/time.h>

#ifdef __has_include
#if __has_include(<asm/cpuid/api.h>)
#include <asm/cpuid/api.h>
#elif __has_include(<asm/cpuid.h>)
#include <asm/cpuid.h>
#else
#include <asm/processor.h>
#endif
#else
#include <asm/processor.h>
#endif

#include "smu.h"
#include "smu_platforms.h"

static struct {
    enum smu_processor_codename codename;

    /* Mailbox SMN addresses populated from smu_platforms[codename]. */
    struct smu_mailbox_addrs rsmu;
    enum smu_if_version mp1_if_ver;
    struct smu_mailbox_addrs mp1;
    struct smu_mailbox_addrs hsmp;

    /* Optional PM table state. */
    u64 pm_dram_base;
    u32 pm_dram_base_alt;
    u32 pm_dram_map_size;
    u32 pm_dram_map_size_alt;
    u32 pm_table_version;
    unsigned long pm_jiffies;
    bool pm_transfer_ok;

    u8 __iomem *pm_table_virt_addr;
    u8 __iomem *pm_table_virt_addr_alt;
} g_smu = {
    .codename = CODENAME_UNDEFINED,
    .mp1_if_ver = IF_VERSION_COUNT,
};

/* Separate mutexes: SMN access can occur independently of SMU transactions,
 * while SMU mailbox commands acquire amd_smu_mutex around SMN accesses. */
static DEFINE_MUTEX(amd_pci_mutex);
static DEFINE_MUTEX(amd_smu_mutex);

int smu_smn_rw_address(struct pci_dev *dev, u32 address, u32 *value, int write) {
    int err;

    mutex_lock(&amd_pci_mutex);
    err = pci_write_config_dword(dev, SMU_PCI_ADDR_REG, address);
    if (!err) {
        err = write ? pci_write_config_dword(dev, SMU_PCI_DATA_REG, *value)
                    : pci_read_config_dword(dev, SMU_PCI_DATA_REG, value);
        if (err)
            pr_warn("Error %s SMN address: 0x%x!\n",
                    write ? "writing" : "reading", address);
    } else {
        pr_warn("Error programming SMN address: 0x%x!\n", address);
    }
    mutex_unlock(&amd_pci_mutex);

    return err;
}

enum smu_return_val smu_read_address(struct pci_dev *dev, u32 address, u32 *value) {
    return !smu_smn_rw_address(dev, address, value, 0) ? SMU_Return_OK
                                                       : SMU_Return_PCIFailed;
}

enum smu_return_val smu_write_address(struct pci_dev *dev, u32 address, u32 value) {
    return !smu_smn_rw_address(dev, address, &value, 1) ? SMU_Return_OK
                                                        : SMU_Return_PCIFailed;
}

void smu_args_init(smu_req_args_t *args, u32 value) {
    u32 i;

    args->args[0] = value;
    for (i = 1; i < SMU_REQ_MAX_ARGS; i++)
        args->args[i] = 0;
}

enum smu_return_val smu_send_command(struct pci_dev *dev, u32 op,
                                     smu_req_args_t *args,
                                     enum smu_mailbox mailbox) {
    const struct smu_mailbox_addrs *mb;
    u32 retries, tmp, i;
    enum smu_return_val ret;
    smu_req_args_t output;

    switch (mailbox) {
    case MAILBOX_TYPE_RSMU:
        mb = &g_smu.rsmu;
        break;
    case MAILBOX_TYPE_MP1:
        mb = &g_smu.mp1;
        break;
    case MAILBOX_TYPE_HSMP:
        mb = &g_smu.hsmp;
        break;
    default:
        return SMU_Return_Unsupported;
    }

    if (!mb->rsp || !mb->cmd || !mb->args)
        return SMU_Return_Unsupported;

    pr_debug("SMU Service Request: ID(0x%x) Args(0x%x, 0x%x, 0x%x, 0x%x, 0x%x, 0x%x)",
             op, args->s.arg0, args->s.arg1, args->s.arg2,
             args->s.arg3, args->s.arg4, args->s.arg5);

    mutex_lock(&amd_smu_mutex);

    /* Step 1: Wait until the RSP register is non-zero (bounded counted loop). */
    tmp = 0;
    for (retries = READ_ONCE(smu_timeout_attempts); retries; retries--) {
        if (smu_read_address(dev, mb->rsp, &tmp) != SMU_Return_OK) {
            mutex_unlock(&amd_smu_mutex);
            pr_warn("Failed to perform initial probe on SMU RSP!\n");
            return SMU_Return_PCIFailed;
        }
        if (tmp)
            break;
        udelay(1);
    }

    if (!tmp) {
        mutex_unlock(&amd_smu_mutex);
        pr_warn("SMU Service Request Failed: Timeout on initial wait for mailbox availability.\n");
        return SMU_Return_CommandTimeout;
    }

    /* Step 2-4: Clear RSP, write 6 arguments, then trigger command ID. */
    ret = smu_write_address(dev, mb->rsp, 0);
    for (i = 0; ret == SMU_Return_OK && i < SMU_REQ_MAX_ARGS; i++)
        ret = smu_write_address(dev, mb->args + (i * 4), args->args[i]);
    if (ret == SMU_Return_OK)
        ret = smu_write_address(dev, mb->cmd, op);

    if (ret != SMU_Return_OK) {
        mutex_unlock(&amd_smu_mutex);
        pr_warn("Failed to write the SMU mailbox for command 0x%x!\n", op);
        return SMU_Return_PCIFailed;
    }

    /* Step 5: Poll until RSP becomes non-zero. */
    tmp = 0;
    for (retries = READ_ONCE(smu_timeout_attempts); retries; retries--) {
        if (smu_read_address(dev, mb->rsp, &tmp) != SMU_Return_OK) {
            mutex_unlock(&amd_smu_mutex);
            pr_warn("Failed to perform probe on SMU RSP!\n");
            return SMU_Return_PCIFailed;
        }
        if (tmp)
            break;
        udelay(1);
    }

    /* Step 6: Any non-OK response is returned verbatim to the caller. */
    if (tmp != SMU_Return_OK) {
        mutex_unlock(&amd_smu_mutex);
        if (!tmp) {
            pr_warn_ratelimited(
                "SMU Service Request Failed: Timeout on command (0x%x) after %d attempts.\n",
                op, smu_timeout_attempts);
            return SMU_Return_CommandTimeout;
        }
        pr_debug("SMU Service Request Failed: Response %Xh was unexpected.\n", tmp);
        return tmp;
    }

    /* Step 7: Read output arguments back into caller buffer. */
    for (i = 0; i < SMU_REQ_MAX_ARGS; i++) {
        if (smu_read_address(dev, mb->args + (i * 4), &output.args[i]) != SMU_Return_OK) {
            mutex_unlock(&amd_smu_mutex);
            return SMU_Return_PCIFailed;
        }
    }
    *args = output;

    mutex_unlock(&amd_smu_mutex);

    pr_debug("SMU Service Response: ID(0x%x) Args(0x%x, 0x%x, 0x%x, 0x%x, 0x%x, 0x%x)",
             op, args->s.arg0, args->s.arg1, args->s.arg2,
             args->s.arg3, args->s.arg4, args->s.arg5);

    return SMU_Return_OK;
}

int smu_resolve_cpu_class(struct pci_dev *dev) {
    u32 cpuid, cpu_family, cpu_model, stepping, pkg_type;

    cpuid = cpuid_eax(0x00000001);
    cpu_family = ((cpuid & 0xf00) >> 8) + ((cpuid & 0xff00000) >> 20);
    cpu_model = ((cpuid & 0xf0000) >> 12) + ((cpuid & 0xf0) >> 4);
    stepping = cpuid & 0xf;
    pkg_type = cpuid_ebx(0x80000001) >> 28;

    pr_info("CPUID: family 0x%X, model 0x%X, stepping 0x%X, package 0x%X",
            cpu_family, cpu_model, stepping, pkg_type);

    if (cpu_family == 0x17) {
        switch (cpu_model) {
        case 0x01:
            if (pkg_type == 7)
                g_smu.codename = CODENAME_THREADRIPPER;
            else if (pkg_type == 4)
                g_smu.codename = CODENAME_NAPLES;
            else
                g_smu.codename = CODENAME_SUMMITRIDGE;
            break;
        case 0x08:
            g_smu.codename = (pkg_type == 7 || pkg_type == 4) ? CODENAME_COLFAX
                                                              : CODENAME_PINNACLERIDGE;
            break;
        case 0x11:
            g_smu.codename = CODENAME_RAVENRIDGE;
            break;
        case 0x18:
            g_smu.codename = (pkg_type == 2) ? CODENAME_RAVENRIDGE2 : CODENAME_PICASSO;
            break;
        case 0x20:
            g_smu.codename = CODENAME_DALI;
            break;
        case 0x31:
            g_smu.codename = CODENAME_CASTLEPEAK;
            break;
        case 0x47: /* Cyan Skillfish / Oberon (e.g. AMD BC-250) */
            g_smu.codename = CODENAME_CYANSKILLFISH;
            break;
        case 0x60:
            g_smu.codename = CODENAME_RENOIR;
            break;
        case 0x68:
            g_smu.codename = CODENAME_LUCIENNE;
            break;
        case 0x71:
            g_smu.codename = CODENAME_MATISSE;
            break;
        case 0x90:
            g_smu.codename = CODENAME_VANGOGH;
            break;
        default:
            pr_err("CPUID: Unknown Zen/Zen+/Zen2 processor model: 0x%X (CPUID: 0x%08X)",
                   cpu_model, cpuid);
            return -2;
        }
        return 0;
    }

    if (cpu_family == 0x19) {
        switch (cpu_model) {
        case 0x01:
            g_smu.codename = CODENAME_MILAN;
            break;
        case 0x08:
            g_smu.codename = CODENAME_CHAGALL;
            break;
        case 0x18:
            g_smu.codename = CODENAME_STORMPEAK;
            break;
        case 0x20:
        case 0x21:
            g_smu.codename = CODENAME_VERMEER;
            break;
        case 0x40:
        case 0x44:
            g_smu.codename = CODENAME_REMBRANDT;
            break;
        case 0x50:
            g_smu.codename = CODENAME_CEZANNE;
            break;
        case 0x61:
            g_smu.codename = CODENAME_RAPHAEL;
            break;
        case 0x74:
        case 0x78: /* Phoenix 2 */
            g_smu.codename = CODENAME_PHOENIX;
            break;
        case 0x75:
        case 0x7c: /* Hawk Point variant */
            g_smu.codename = CODENAME_HAWKPOINT;
            break;
        default:
            pr_err("CPUID: Unknown Zen3/4 processor model: 0x%X (CPUID: 0x%08X)",
                   cpu_model, cpuid);
            return -2;
        }
        return 0;
    }

    if (cpu_family == 0x1a) {
        switch (cpu_model) {
        case 0x08: /* Shimada Peak (Threadripper 9000 / PRO 9000WX, sTR5) */
            g_smu.codename = CODENAME_SHIMADAPEAK;
            break;
        case 0x24: /* Strix Point */
        case 0x60: /* Krackan / Gorgon Point */
            g_smu.codename = CODENAME_STRIXPOINT;
            break;
        case 0x44: /* Granite Ridge & Fire Range */
        case 0x47: /* Fire Range variant */
            g_smu.codename = CODENAME_GRANITERIDGE;
            break;
        case 0x70: /* Strix Halo */
            g_smu.codename = CODENAME_STRIXHALO;
            break;
        default:
            pr_err("CPUID: Unknown Zen5/6 processor model: 0x%X (CPUID: 0x%08X)",
                   cpu_model, cpuid);
            return -2;
        }
        return 0;
    }

    pr_err("CPUID: failed to detect Zen processor family (%Xh).", cpu_family);
    return -1;
}

int smu_init(struct pci_dev *dev) {
    const struct smu_platform_desc *plat;

    if (g_smu.codename != CODENAME_UNDEFINED)
        return 0;

    if (smu_resolve_cpu_class(dev))
        return -ENODEV;

    plat = smu_platform_for(g_smu.codename);
    if (!plat) {
        pr_err("Unknown processor codename: %d", g_smu.codename);
        g_smu.codename = CODENAME_UNDEFINED;
        return -ENODEV;
    }

    g_smu.rsmu = plat->rsmu;
    g_smu.mp1 = plat->mp1;
    g_smu.mp1_if_ver = plat->mp1_if_ver;
    g_smu.hsmp = plat->hsmp;

    if (g_smu.rsmu.cmd)
        pr_debug("RSMU Mailbox: (cmd: 0x%X, rsp: 0x%X, args: 0x%X)",
                 g_smu.rsmu.cmd, g_smu.rsmu.rsp, g_smu.rsmu.args);
    else
        pr_debug("RSMU Mailbox: Not supported or unknown, disabling use.");

    if (g_smu.hsmp.cmd)
        pr_debug("HSMP Mailbox: (cmd: 0x%X, rsp: 0x%X, args: 0x%X)",
                 g_smu.hsmp.cmd, g_smu.hsmp.rsp, g_smu.hsmp.args);

    pr_debug("MP1 Mailbox: (cmd: 0x%X, rsp: 0x%X, args: 0x%X)",
             g_smu.mp1.cmd, g_smu.mp1.rsp, g_smu.mp1.args);
    pr_info("Family Codename: %s", plat->name);

    return 0;
}

const char *getCodeName(enum smu_processor_codename codename) {
    const struct smu_platform_desc *plat = smu_platform_for(codename);

    return plat ? plat->name : "Undefined";
}

void smu_cleanup(void) {
    if (g_smu.pm_table_virt_addr) {
        iounmap(g_smu.pm_table_virt_addr);
        g_smu.pm_table_virt_addr = NULL;
    }
    if (g_smu.pm_table_virt_addr_alt) {
        iounmap(g_smu.pm_table_virt_addr_alt);
        g_smu.pm_table_virt_addr_alt = NULL;
    }

    g_smu.codename = CODENAME_UNDEFINED;
    g_smu.rsmu = (struct smu_mailbox_addrs)MB_NONE;
    g_smu.mp1 = (struct smu_mailbox_addrs)MB_NONE;
    g_smu.mp1_if_ver = IF_VERSION_COUNT;
    g_smu.hsmp = (struct smu_mailbox_addrs)MB_NONE;
    g_smu.pm_dram_base = 0;
    g_smu.pm_dram_base_alt = 0;
    g_smu.pm_dram_map_size = 0;
    g_smu.pm_dram_map_size_alt = 0;
    g_smu.pm_table_version = 0;
    g_smu.pm_jiffies = 0;
    g_smu.pm_transfer_ok = false;
}

enum smu_processor_codename smu_get_codename(void) {
    return g_smu.codename;
}

u32 smu_get_version(struct pci_dev *dev, enum smu_mailbox mb) {
    smu_req_args_t args;
    u32 ret;

    smu_args_init(&args, 1);
    ret = smu_send_command(dev, 0x02, &args, mb);
    return ret != SMU_Return_OK ? ret : args.s.arg0;
}

enum smu_if_version smu_get_mp1_if_version(void) {
    return g_smu.mp1_if_ver;
}

bool smu_mp1_available(void) {
    return g_smu.mp1.cmd != 0;
}

u64 smu_get_dram_base_address(struct pci_dev *dev) {
    const struct smu_platform_desc *plat = smu_platform_for(g_smu.codename);
    smu_req_args_t args;
    u32 ret, parts[2];

    if (!plat)
        return SMU_Return_Unsupported;

    smu_args_init(&args, 0);

    switch (plat->pm.base_class) {
    case PM_BASE_CLASS_1:
        args.s.arg0 = 1;
        args.s.arg1 = 1;
        ret = smu_send_command(dev, plat->pm.base_ops[0], &args, MAILBOX_TYPE_RSMU);
        return ret != SMU_Return_OK ? ret : args.s.arg0 | ((u64)args.s.arg1 << 32);

    case PM_BASE_CLASS_2:
        ret = smu_send_command(dev, plat->pm.base_ops[0], &args, MAILBOX_TYPE_RSMU);
        if (ret != SMU_Return_OK)
            return ret;
        smu_args_init(&args, 0);
        ret = smu_send_command(dev, plat->pm.base_ops[1], &args, MAILBOX_TYPE_RSMU);
        return ret != SMU_Return_OK ? ret : args.s.arg0;

    case PM_BASE_CLASS_3:
        args.s.arg0 = 3;
        ret = smu_send_command(dev, plat->pm.base_ops[0], &args, MAILBOX_TYPE_RSMU);
        if (ret != SMU_Return_OK)
            return ret;
        smu_args_init(&args, 3);
        ret = smu_send_command(dev, plat->pm.base_ops[2], &args, MAILBOX_TYPE_RSMU);
        if (ret != SMU_Return_OK)
            return ret;
        parts[0] = args.s.arg0;

        smu_args_init(&args, 3);
        ret = smu_send_command(dev, plat->pm.base_ops[1], &args, MAILBOX_TYPE_RSMU);
        if (ret != SMU_Return_OK)
            return ret;
        smu_args_init(&args, 5);
        ret = smu_send_command(dev, plat->pm.base_ops[0], &args, MAILBOX_TYPE_RSMU);
        if (ret != SMU_Return_OK)
            return ret;
        smu_args_init(&args, 5);
        ret = smu_send_command(dev, plat->pm.base_ops[2], &args, MAILBOX_TYPE_RSMU);
        if (ret != SMU_Return_OK)
            return ret;
        parts[1] = args.s.arg0;
        return ((u64)parts[1] << 32) | parts[0];

    default:
        return SMU_Return_Unsupported;
    }
}

enum smu_return_val smu_transfer_table_to_dram(struct pci_dev *dev) {
    const struct smu_platform_desc *plat = smu_platform_for(g_smu.codename);
    smu_req_args_t args;

    if (!plat || !plat->pm.xfer_op)
        return SMU_Return_Unsupported;

    smu_args_init(&args, plat->pm.xfer_arg0);
    return smu_send_command(dev, plat->pm.xfer_op, &args, MAILBOX_TYPE_RSMU);
}

enum smu_return_val smu_transfer_2nd_table_to_dram(struct pci_dev *dev) {
    const struct smu_platform_desc *plat = smu_platform_for(g_smu.codename);
    smu_req_args_t args;

    if (!plat || !plat->pm.xfer2_op)
        return SMU_Return_Unsupported;

    smu_args_init(&args, plat->pm.xfer2_arg0);
    return smu_send_command(dev, plat->pm.xfer2_op, &args, MAILBOX_TYPE_RSMU);
}

enum smu_return_val smu_get_pm_table_version(struct pci_dev *dev, u32 *version) {
    const struct smu_platform_desc *plat = smu_platform_for(g_smu.codename);
    enum smu_return_val ret;
    smu_req_args_t args;

    if (!plat || !plat->pm.ver_op)
        return SMU_Return_Unsupported;

    smu_args_init(&args, 0);
    ret = smu_send_command(dev, plat->pm.ver_op, &args, MAILBOX_TYPE_RSMU);
    if (ret == SMU_Return_OK)
        *version = args.s.arg0;
    return ret;
}

u32 smu_update_pmtable_size(u32 version) {
    const struct smu_platform_desc *plat = smu_platform_for(g_smu.codename);
    size_t i;

    if (!plat)
        return SMU_Return_Unsupported;

    if (plat->pm.fixed_size) {
        g_smu.pm_dram_map_size_alt = plat->pm.fixed_size_alt;
        g_smu.pm_dram_map_size = plat->pm.fixed_size + plat->pm.fixed_size_alt;
        if (plat->pm.fixed_size_alt) {
            g_smu.pm_dram_base_alt = g_smu.pm_dram_base >> 32;
            g_smu.pm_dram_base &= 0xFFFFFFFF;
        }
        return SMU_Return_OK;
    }

    for (i = 0; i < plat->pm.num_sizes; i++) {
        if (plat->pm.sizes[i].version == version) {
            g_smu.pm_dram_map_size = plat->pm.sizes[i].size;
            return SMU_Return_OK;
        }
    }

    return SMU_Return_Unsupported;
}

static bool smu_pm_transfer_retryable(enum smu_return_val ret) {
    return ret == SMU_Return_CmdRejectedPrereq ||
           ret == SMU_Return_CmdRejectedBusy ||
           ret == SMU_Return_CommandTimeout;
}

static enum smu_return_val smu_transfer_pm_table_with_retry(
    struct pci_dev *dev,
    enum smu_return_val (*transfer)(struct pci_dev *),
    const char *label) {
    static const unsigned int backoff_ms[] = { 10, 25, 100, 250, 250 };
    enum smu_return_val ret, first_err;
    size_t tries = 0;

    ret = transfer(dev);
    if (ret == SMU_Return_OK)
        return SMU_Return_OK;

    first_err = ret;
    if (smu_pm_transfer_retryable(ret)) {
        do {
            msleep(backoff_ms[tries]);
            ret = transfer(dev);
            tries++;
        } while (smu_pm_transfer_retryable(ret) && tries < ARRAY_SIZE(backoff_ms));

        if (ret == SMU_Return_OK && !g_smu.pm_transfer_ok)
            pr_info("%s refused (0x%X), accepted after %zu retr%s\n",
                    label, first_err, tries, tries == 1 ? "y" : "ies");
        else if (ret != SMU_Return_OK)
            pr_warn_ratelimited("%s failed (0x%X), %zu retries\n",
                                label, ret, tries);
    } else {
        pr_warn_ratelimited("%s failed (0x%X)\n", label, ret);
    }

    return ret;
}

enum smu_return_val smu_read_pm_table(struct pci_dev *dev, unsigned char *dst,
                                      size_t *len) {
    const struct smu_platform_desc *plat = smu_platform_for(g_smu.codename);
    u32 ret, size;

    if (!plat)
        return SMU_Return_Unsupported;

    if (g_smu.pm_dram_base == 0 || g_smu.pm_dram_map_size == 0) {
        u32 version = 0;

        g_smu.pm_dram_base = smu_get_dram_base_address(dev);
        if (g_smu.pm_dram_base == SMU_Return_Unsupported) {
            g_smu.pm_dram_base = 0;
            return SMU_Return_Unsupported;
        }
        if (g_smu.pm_dram_base <= 0xFF) {
            pr_err("Unable to receive the DRAM base address: %llX\n",
                   g_smu.pm_dram_base);
            g_smu.pm_dram_base = 0;
            return SMU_Return_InvalidArgument;
        }

        if (plat->pm.needs_version) {
            ret = smu_get_pm_table_version(dev, &version);
            if (ret != SMU_Return_OK) {
                pr_err("Failed to get PM Table version with error: %X\n", ret);
                return ret;
            }
        }
        g_smu.pm_table_version = version;

        ret = smu_update_pmtable_size(version);
        if (ret != SMU_Return_OK) {
            pr_err("Unknown PM table version: 0x%08X", version);
            return ret;
        }

        pr_debug("Determined PM mapping size as (%xh,%xh) bytes.",
                 g_smu.pm_dram_map_size, g_smu.pm_dram_map_size_alt);
    }

    if (*len < g_smu.pm_dram_map_size) {
        pr_warn("Insufficient buffer size for PM table read: %lu < %u version: 0x%X",
                (unsigned long)*len, g_smu.pm_dram_map_size, g_smu.pm_table_version);
        *len = g_smu.pm_dram_map_size;
        return SMU_Return_InsufficientSize;
    }

    *len = g_smu.pm_dram_map_size;

    if (!g_smu.pm_transfer_ok ||
        time_after(jiffies, g_smu.pm_jiffies + msecs_to_jiffies(1))) {
        ret = smu_transfer_pm_table_with_retry(dev, smu_transfer_table_to_dram,
                                               "PM table transfer");
        if (ret != SMU_Return_OK) {
            g_smu.pm_transfer_ok = false;
            return ret;
        }

        if (g_smu.pm_dram_map_size_alt) {
            ret = smu_transfer_pm_table_with_retry(dev, smu_transfer_2nd_table_to_dram,
                                                   "Secondary PM table transfer");
            if (ret != SMU_Return_OK) {
                g_smu.pm_transfer_ok = false;
                return ret;
            }
        }
        g_smu.pm_jiffies = jiffies;
        g_smu.pm_transfer_ok = true;
    }

    size = g_smu.pm_dram_map_size - g_smu.pm_dram_map_size_alt;

    if (!g_smu.pm_table_virt_addr) {
        g_smu.pm_table_virt_addr = ioremap_cache(g_smu.pm_dram_base, size);
        if (!g_smu.pm_table_virt_addr) {
            pr_err("Failed to map DRAM base: %llX (0x%X B)",
                   g_smu.pm_dram_base, size);
            return SMU_Return_MappedError;
        }

        if (g_smu.pm_dram_map_size_alt) {
            g_smu.pm_table_virt_addr_alt =
                ioremap_cache(g_smu.pm_dram_base_alt, g_smu.pm_dram_map_size_alt);
            if (!g_smu.pm_table_virt_addr_alt) {
                pr_err("Failed to map DRAM alt base: %X (0x%X B)",
                       g_smu.pm_dram_base_alt, g_smu.pm_dram_map_size_alt);
                return SMU_Return_MappedError;
            }
        }
    }

    memcpy_fromio(dst, g_smu.pm_table_virt_addr, size);
    if (g_smu.pm_dram_map_size_alt)
        memcpy_fromio(dst + size, g_smu.pm_table_virt_addr_alt,
                      g_smu.pm_dram_map_size_alt);

    return SMU_Return_OK;
}
