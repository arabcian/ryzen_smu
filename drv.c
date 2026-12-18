/* SPDX-License-Identifier: GPL-2.0 */
/* Copyright (C) 2020 Leonardo Gates <leogatesx9r@protonmail.com> */
/* Ryzen SMU Command Driver */

#include <linux/types.h>
#include <linux/capability.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/init.h>
#include <linux/kobject.h>
#include <linux/mutex.h>
#include <linux/jiffies.h>
#include <linux/slab.h>
#include <linux/sysfs.h>
#include <linux/kernfs.h>
#include <linux/seq_file.h>
#include <uapi/linux/stat.h>
#include <linux/version.h>
#include <linux/compat.h>
#include <linux/miscdevice.h>
#include <linux/pid.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/security.h>
#include <linux/uaccess.h>
#if defined(__KERNEL__)
#include <linux/kconfig.h>
#if IS_REACHABLE(CONFIG_ACPI_WMI)
#include <linux/acpi.h>
#endif
#endif
#include <linux/capability.h>

#include "smu.h"
#include "ryzen_smu_ioctl.h"

#ifndef KBUILD_MODNAME
    #define KBUILD_MODNAME "ryzen_smu"
#endif

MODULE_AUTHOR("Leonardo Gates <leogatesx9r@protonmail.com>");
MODULE_DESCRIPTION("AMD Ryzen SMU Command Driver");
MODULE_VERSION("0.4.2");
MODULE_LICENSE("GPL");

#define PCI_DEVICE_ID_AMD_17H_ROOT          0x1450
#define PCI_DEVICE_ID_AMD_17H_M10H_ROOT     0x15d0
#define PCI_DEVICE_ID_AMD_17H_M47H_ROOT     0x13e0
#define PCI_DEVICE_ID_AMD_17H_M60H_ROOT     0x1630
#define PCI_DEVICE_ID_AMD_17H_M30H_ROOT     0x1480

// https://github.com/torvalds/linux/blob/master/arch/x86/kernel/amd_nb.c
#define PCI_DEVICE_ID_AMD_1AH_M00H_ROOT     0x153a
#define PCI_DEVICE_ID_AMD_1AH_M20H_ROOT     0x1507
#define PCI_DEVICE_ID_AMD_1AH_M60H_ROOT     0x1122
#define PCI_DEVICE_ID_AMD_17H_MA0H_ROOT     0x14b5
#define PCI_DEVICE_ID_AMD_19H_M10H_ROOT     0x14a4
#define PCI_DEVICE_ID_AMD_19H_M40H_ROOT     0x14b5
#define PCI_DEVICE_ID_AMD_19H_M60H_ROOT     0x14d8
#define PCI_DEVICE_ID_AMD_19H_M70H_ROOT     0x14e8
#define PCI_DEVICE_ID_AMD_MI200_ROOT        0x14bb
#define PCI_DEVICE_ID_AMD_MI300_ROOT        0x14f8

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 19, 0)
    #error "Unsupported kernel version. Minimum: v4.19"
#endif

/* bin_attribute read callbacks take a const attribute pointer from v6.16. */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 16, 0)
    #define BIN_ATTR_CONST const
#else
    #define BIN_ATTR_CONST
#endif

#define __RO_ATTR(attr) \
    static struct kobj_attribute dev_attr_##attr = \
        __ATTR(attr, S_IRUSR | S_IRGRP | S_IROTH, attr##_show, NULL)

/* Check the current caller on each read, including reads at nonzero offsets. */
#define __RAW_ATTR(attr, show) \
    static struct kobj_attribute dev_attr_##attr = \
        __ATTR_PREALLOC(attr, 0600, show, attr##_store);

static struct ryzen_smu_data {
    struct pci_dev*         device;
    struct kobject*         drv_kobj;

    char                    smu_version[64];
    bool                    rsmu_available;

    u8*                     pm_table;
    u32                     pm_table_version;
    size_t                  pm_table_read_size;
    bool                    pm_table_file;
} g_driver = {
    .device               = NULL,

    .drv_kobj             = NULL,

    .smu_version          = { 0 },

    .pm_table             = NULL,
    .pm_table_version     = 0,
    .pm_table_read_size   = PM_TABLE_MAX_SIZE,
};

/* SMU Command Parameters. */
uint smu_timeout_attempts = 8192;

static int lockdown_check(void) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 4, 0)
    return security_locked_down(LOCKDOWN_PCI_ACCESS);
#else
    return 0;
#endif
}

static int raw_access_check(void) {
    if (!capable(CAP_SYS_RAWIO))
        return -EPERM;
    return lockdown_check();
}

/* Serialize transactions with device removal. */
static DEFINE_MUTEX(transaction_mutex);
static unsigned long transaction_generation;
static bool transaction_ready;

/* Serialize legacy multi-file sysfs mailbox state (smu_args + smu_rsp). */
static DEFINE_MUTEX(sysfs_cmd_mutex);

static int transaction_open(struct inode *inode, struct file *file) {
    int ret = 0;

    mutex_lock(&transaction_mutex);
    if (transaction_ready)
        file->private_data = (void *)transaction_generation;
    else
        ret = -ENODEV;
    mutex_unlock(&transaction_mutex);
    return ret;
}

/* Allowlist of verified, strictly read-only SMU getter opcodes per codename
 * and read-only DRAM UMC configuration/timing SMN registers permitted on an
 * O_RDONLY /dev/ryzen_smu descriptor without CAP_SYS_ADMIN. */
static bool smu_is_umc_readonly_addr(u32 addr) {
    u32 ch = addr >> 20;
    u32 reg = addr & 0x000FFFFFU;

    if (ch >= 12)
        return false;
    return (reg >= 0x50000U && reg <= 0x505FFU) ||
           reg == 0x50D6CU || reg == 0x50DF0U || reg == 0x50DF4U;
}
static bool smu_is_readonly_transaction(enum smu_processor_codename codename,
                                        const struct ryzen_smu_transaction *tx) {
    u32 op = tx->selector;

    if (codename <= CODENAME_UNDEFINED || codename >= CODENAME_COUNT)
        return false;

    if (tx->kind == RYZEN_SMU_SMN_READ)
        return smu_is_umc_readonly_addr(op);

    if (tx->kind == RYZEN_SMU_RSMU) {
        if (op == 0x01 || op == 0x02) /* TestMessage, GetSmuVersion */
            return true;
        switch (codename) {
        case CODENAME_GRANITERIDGE:
            if (op == 0x84) /* GetCurveShaperMargin (Zen 5 desktop only) */
                return true;
            fallthrough;
        case CODENAME_RAPHAEL:
        case CODENAME_STORMPEAK:
            return op == 0xD5 || op == 0xD7 || op == 0x6D || op == 0x6E ||
                   op == 0x6F || op == 0x35 || op == 0xDD || op == 0x5C ||
                   op == 0xD9 || op == 0xDA || op == 0xDB || op == 0xDC;
        case CODENAME_SHIMADAPEAK:
            return op == 0xA3 || op == 0x6D || op == 0x6F || op == 0xA6 ||
                   op == 0x5C;
        case CODENAME_VERMEER:
        case CODENAME_CHAGALL:
            return op == 0x7C || op == 0x6C || op == 0x6E || op == 0x6F;
        case CODENAME_MATISSE:
        case CODENAME_CASTLEPEAK:
            return op == 0x6C || op == 0x6E || op == 0x6F;
        case CODENAME_SUMMITRIDGE:
        case CODENAME_THREADRIPPER:
            return op == 0x5F;
        case CODENAME_PINNACLERIDGE:
            return op == 0x6F;
        case CODENAME_COLFAX:
            return op == 0x70;
        case CODENAME_RAVENRIDGE:
        case CODENAME_RAVENRIDGE2:
        case CODENAME_DALI:
            return op == 0x62 || op == 0x4C;
        case CODENAME_PICASSO:
            return op == 0x62 || op == 0x87 || op == 0x86 ||
                   (op >= 0x7F && op <= 0x84);
        case CODENAME_RENOIR:
        case CODENAME_LUCIENNE:
        case CODENAME_VANGOGH:
            return op == 0x0F || op == 0x42 || op == 0x82 ||
                   (op >= 0x11 && op <= 0x16);
        case CODENAME_CEZANNE:
            return op == 0xC3 || op == 0xC6 || op == 0x0F || op == 0x42 ||
                   op == 0x82 || (op >= 0x11 && op <= 0x16);
        case CODENAME_PHOENIX:
        case CODENAME_HAWKPOINT:
            return op == 0xE1 || op == 0x20 || op == 0x0F || op == 0x42 ||
                   op == 0x82 || op == 0xDB || op == 0xC4 || op == 0x0B ||
                   (op >= 0x11 && op <= 0x16);
        case CODENAME_REMBRANDT:
            return op == 0x2F || op == 0x30 || op == 0x0F || op == 0x42 ||
                   op == 0x82 || op == 0xDB || op == 0xC4 || op == 0x0B ||
                   (op >= 0x11 && op <= 0x16);
        case CODENAME_STRIXPOINT:
        case CODENAME_STRIXHALO:
            return op == 0x20 || op == 0x0F || op == 0x42 || op == 0x82 ||
                   op == 0xDB || op == 0xC4 || op == 0x0B ||
                   (op >= 0x11 && op <= 0x16);
        case CODENAME_CYANSKILLFISH:
            return op == 0x36 || op == 0x37 || op == 0x3B || op == 0x40 ||
                   op == 0x42 || op == 0x43 || op == 0x7F || op == 0x80 ||
                   op == 0x8D;
        default:
            return false;
        }
    }

    if (tx->kind == RYZEN_SMU_MP1) {
        if (codename == CODENAME_SHIMADAPEAK ||
            codename == CODENAME_CYANSKILLFISH)
            return false;
        if (op == 0x01 || op == 0x02) /* TestMessage, GetSmuVersion */
            return true;
        switch (codename) {
        case CODENAME_GRANITERIDGE:
        case CODENAME_RAPHAEL:
        case CODENAME_STORMPEAK:
        case CODENAME_VERMEER:
        case CODENAME_CHAGALL:
        case CODENAME_MATISSE:
        case CODENAME_CASTLEPEAK:
            return op == 0x23; /* GetSustainedPowerAndThmLimit */
        case CODENAME_RAVENRIDGE:
        case CODENAME_RAVENRIDGE2:
        case CODENAME_DALI:
        case CODENAME_PICASSO:
            return op == 0x43;
        case CODENAME_RENOIR:
        case CODENAME_LUCIENNE:
        case CODENAME_CEZANNE:
            return op == 0x5B;
        case CODENAME_VANGOGH:
            return op == 0x54;
        case CODENAME_PHOENIX:
        case CODENAME_HAWKPOINT:
        case CODENAME_REMBRANDT:
        case CODENAME_STRIXPOINT:
        case CODENAME_STRIXHALO:
            return op == 0x5F;
        default:
            return false;
        }
    }

    return false;
}

/* Serialize ACPI AOD WMI calls independently of PCI SMN transactions. */
static DEFINE_MUTEX(aod_wmi_mutex);

#define RYZEN_SMU_AOD_WMI_GUID "ABBC0F6A-8EA1-11D1-00A0-C90629100000"

static int ryzen_smu_aod_eval_ioctl(struct file *file, unsigned long arg) {
#ifdef __KERNEL__
#if IS_REACHABLE(CONFIG_ACPI_WMI)
    struct ryzen_smu_aod_eval *req;
    void __user *user = (void __user *)arg;
    u8 in_bytes[8];
    struct acpi_buffer in_buf;
    struct acpi_buffer out_buf = { ACPI_ALLOCATE_BUFFER, NULL };
    union acpi_object *obj;
    acpi_status st;
    bool privileged, is_readonly;
    int ret = 0;

    /* Respect the fork's kernel lockdown policy for firmware access. */
    ret = lockdown_check();
    if (ret)
        return ret;

    if (!wmi_has_guid(RYZEN_SMU_AOD_WMI_GUID))
        return -ENOENT;

    privileged = (file->f_mode & FMODE_WRITE) && capable(CAP_SYS_ADMIN);
    if (!privileged && !(file->f_mode & FMODE_READ))
        return -EBADF;

    req = kmalloc(sizeof(*req), GFP_KERNEL);
    if (!req)
        return -ENOMEM;

    if (copy_from_user(req, user, sizeof(*req))) {
        ret = -EFAULT;
        goto out_free_req;
    }

    /* Only the eight known AOD methods (1 GetVer .. 8 OBIE); anything else is
     * an undocumented firmware entry point and is refused for everyone. */
    if (req->method_id < 1 || req->method_id > 8) {
        ret = -EINVAL;
        goto out_free_req;
    }

    is_readonly = req->method_id != 2 && req->method_id != 5;
    if (!privileged && !is_readonly) {
        ret = -EPERM;
        goto out_free_req;
    }
    /* Writes (SetParam, CommandBuffer) need the same CAP_SYS_RAWIO as raw SMU access. */
    if (!is_readonly) {
        ret = raw_access_check();
        if (ret)
            goto out_free_req;
    }

    in_bytes[0] = req->arg0 & 0xff;
    in_bytes[1] = (req->arg0 >> 8) & 0xff;
    in_bytes[2] = (req->arg0 >> 16) & 0xff;
    in_bytes[3] = (req->arg0 >> 24) & 0xff;
    in_bytes[4] = req->arg1 & 0xff;
    in_bytes[5] = (req->arg1 >> 8) & 0xff;
    in_bytes[6] = (req->arg1 >> 16) & 0xff;
    in_bytes[7] = (req->arg1 >> 24) & 0xff;
    /* AM02 (SetParam) and AM05 (CommandBuffer) both consume (arg0, arg1) = 8 bytes. */
    in_buf.length = (req->method_id == 2 || req->method_id == 5 || req->arg1 != 0) ? 8 : 4;
    in_buf.pointer = in_bytes;

    memset(req->data, 0, sizeof(req->data));
    req->out_type = RYZEN_SMU_AOD_OUT_NONE;
    req->out_len = 0;

    mutex_lock(&aod_wmi_mutex);
    st = wmi_evaluate_method(RYZEN_SMU_AOD_WMI_GUID, 0, req->method_id,
                             &in_buf, &out_buf);
    mutex_unlock(&aod_wmi_mutex);

    req->status = (u32)st;
    if (ACPI_FAILURE(st)) {
        ret = -EIO;
        goto out_copy;
    }

    obj = out_buf.pointer;
    if (obj) {
        if (obj->type == ACPI_TYPE_INTEGER) {
            u64 v = obj->integer.value;
            req->out_type = RYZEN_SMU_AOD_OUT_INT;
            req->out_len = sizeof(u64);
            memcpy(req->data, &v, sizeof(u64));
        } else if (obj->type == ACPI_TYPE_BUFFER) {
            u32 n = min_t(u32, obj->buffer.length, RYZEN_SMU_AOD_DATA_MAX);
            req->out_type = RYZEN_SMU_AOD_OUT_BUFFER;
            req->out_len = n;
            if (n)
                memcpy(req->data, obj->buffer.pointer, n);
        } else if (obj->type == ACPI_TYPE_PACKAGE) {
            u32 i, pos = 0;

            req->out_type = RYZEN_SMU_AOD_OUT_PACKAGE;
            for (i = 0; i < obj->package.count; i++) {
                const union acpi_object *el = &obj->package.elements[i];
                u8 etype = 0;
                u16 elen = 0;
                const void *epayload = NULL;
                u64 iv = 0;

                if (el->type == ACPI_TYPE_INTEGER) {
                    etype = 1;
                    elen = sizeof(u64);
                    iv = el->integer.value;
                    epayload = &iv;
                } else if (el->type == ACPI_TYPE_STRING && el->string.pointer) {
                    etype = 2;
                    elen = (u16)min_t(u32, el->string.length, U16_MAX);
                    epayload = el->string.pointer;
                } else if (el->type == ACPI_TYPE_BUFFER && el->buffer.pointer) {
                    etype = 3;
                    elen = (u16)min_t(u32, el->buffer.length, U16_MAX);
                    epayload = el->buffer.pointer;
                }

                if (pos + 3U + elen > RYZEN_SMU_AOD_DATA_MAX) {
                    ret = -ENOSPC;
                    break;
                }
                req->data[pos++] = etype;
                req->data[pos++] = elen & 0xff;
                req->data[pos++] = (elen >> 8) & 0xff;
                if (elen && epayload) {
                    memcpy(req->data + pos, epayload, elen);
                    pos += elen;
                }
            }
            req->out_len = pos;
        }
        kfree(out_buf.pointer);
    }

out_copy:
    if (copy_to_user(user, req, sizeof(*req)))
        ret = -EFAULT;
out_free_req:
    kfree(req);
    return ret;
#else
    (void)file;
    (void)arg;
    return -ENOTTY;
#endif
#else
    (void)file;
    (void)arg;
    return -ENOTTY;
#endif
}


static long transaction_ioctl(struct file *file, unsigned int command, unsigned long arg) {
    struct ryzen_smu_transaction tx;
    smu_req_args_t args;
    void __user *user = (void __user *)arg;
    bool privileged;
    int ret = 0;

    if (command == RYZEN_SMU_AOD_EVAL)
        return ryzen_smu_aod_eval_ioctl(file, arg);
    if (command != RYZEN_SMU_TRANSACTION)
        return -ENOTTY;
    privileged = (file->f_mode & FMODE_WRITE) && capable(CAP_SYS_ADMIN);
    if (!privileged && !(file->f_mode & FMODE_READ))
        return -EBADF;
    /* Unprivileged callers are limited to the read-only getter allowlist but still honour lockdown. */
    ret = privileged ? raw_access_check() : lockdown_check();
    if (ret)
        return ret;
    if (copy_from_user(&tx, user, sizeof(tx)))
        return -EFAULT;
    if (!privileged && !smu_is_readonly_transaction(smu_get_codename(), &tx))
        return -EPERM;
    smu_lock_hardware();
    mutex_lock(&transaction_mutex);
    if (!transaction_ready || (unsigned long)file->private_data != transaction_generation) {
        ret = -ENODEV;
        goto out;
    }
    switch (tx.kind) {
    case RYZEN_SMU_RSMU:
    case RYZEN_SMU_MP1:
    case RYZEN_SMU_HSMP:
        memcpy(args.args, tx.args, sizeof(args.args));
        tx.status = smu_send_command(g_driver.device, tx.selector, &args, tx.kind);
        if (tx.status == SMU_Return_OK)
            memcpy(tx.args, args.args, sizeof(tx.args));
        break;
    case RYZEN_SMU_SMN_READ:
        tx.status = smu_read_address(g_driver.device, tx.selector, &tx.args[0]);
        break;
    case RYZEN_SMU_SMN_WRITE:
        tx.status = smu_write_address(g_driver.device, tx.selector, tx.args[0]);
        break;
    default:
        ret = -EINVAL;
        break;
    }
out:
    mutex_unlock(&transaction_mutex);
    smu_unlock_hardware();
    if (!ret && copy_to_user(user, &tx, sizeof(tx)))
        ret = -EFAULT;
    return ret;
}

#ifdef CONFIG_COMPAT
static long transaction_compat_ioctl(struct file *file, unsigned int command, unsigned long arg) {
    return transaction_ioctl(file, command, (unsigned long)compat_ptr(arg));
}
#endif

static const struct file_operations transaction_fops = {
    .owner = THIS_MODULE,
    .open = transaction_open,
    .unlocked_ioctl = transaction_ioctl,
#ifdef CONFIG_COMPAT
    .compat_ioctl = transaction_compat_ioctl,
#endif
};

static struct miscdevice transaction_device = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "ryzen_smu",
    .fops = &transaction_fops,
    .mode = 0644,
};

static ssize_t drv_version_show(struct kobject *kobj, struct kobj_attribute *attr, char *buff) {
    return sprintf(buff, "%s\n", THIS_MODULE->version);
}

static ssize_t version_show(struct kobject *kobj, struct kobj_attribute *attr, char *buff) {
    return sprintf(buff, "%s\n", g_driver.smu_version);
}

static ssize_t mp1_if_version_show(struct kobject *kobj, struct kobj_attribute *attr, char *buff) {
    return sprintf(buff, "%d\n", smu_get_mp1_if_version());
}

static ssize_t codename_show(struct kobject *kobj, struct kobj_attribute *attr, char *buff) {
    return sprintf(buff, "%02d\n", smu_get_codename());
}

/* Serialises readers of the shared table buffer. */
static DEFINE_MUTEX(pm_table_mutex);
static bool pm_snapshot_valid;
static unsigned long pm_last_refresh;    /* jiffies of the last refresh */
static unsigned long pm_generation = 1;
static bool pm_table_stale;              /* location, size and version must be re-checked */

/* After resume the firmware may have moved or resized the table, and the sysfs file already
 * advertises the size seen at probe. The next refresh therefore resolves the base address, the
 * version and the size again and serves the table only if they still match the probe. A failed
 * check is not repeated for a second, so readers can't hammer the SMU while it is unsettled. */
static unsigned long pm_revalidate_after;

static int pm_table_revalidate(void) {
    u32 version;
    size_t len = PM_TABLE_MAX_SIZE;

    smu_pm_invalidate();
    if (g_driver.pm_table_version &&
        (smu_get_pm_table_version(g_driver.device, &version) != SMU_Return_OK ||
         version != g_driver.pm_table_version))
        goto changed;
    if (smu_read_pm_table(g_driver.device, g_driver.pm_table, &len) != SMU_Return_OK ||
        len != g_driver.pm_table_read_size)
        goto changed;
    return 0;
changed:
    smu_pm_invalidate();
    return -EIO;
}

static int pm_table_refresh(void) {
    size_t len = PM_TABLE_MAX_SIZE;
    int err;

    if (!pm_table_stale)
        return smu_read_pm_table(g_driver.device, g_driver.pm_table, &len) == SMU_Return_OK ?
               0 : -EIO;
    if (time_before(jiffies, pm_revalidate_after))
        return -EIO;
    err = pm_table_revalidate();
    if (err)
        pm_revalidate_after = jiffies + HZ;
    else
        pm_table_stale = false;
    return err;
}

/* PM tables can exceed a page (Storm Peak 0x1E3C), so the table is a binary attribute: the kernel
 * serves it in page-sized chunks and, because .size is set before the file is created, clamps every
 * read to the table. Readers start at offset 0 and read until they have pm_table_size bytes (see
 * lib/libsmu.c): the read at offset 0 refreshes the table from the SMU, the following chunks of the
 * same pass serve that snapshot. Readers starting within one firmware refresh interval share a snapshot.
 * A continuation after replacement returns -EAGAIN so the reader can restart at offset 0. */
static ssize_t pm_table_read(struct file *filp, struct kobject *kobj, BIN_ATTR_CONST struct bin_attribute *attr,
                             char *buf, loff_t off, size_t count) {
    struct seq_file *seq = filp->private_data;
    struct kernfs_open_file *of = seq->private;
    size_t size;
    unsigned long reader_generation;
    int err;

    if (off < 0 || !count)
        return 0;

    mutex_lock(&pm_table_mutex);
    size = g_driver.pm_table_read_size;
    if ((size_t)off >= size) {
        mutex_unlock(&pm_table_mutex);
        return 0;
    }
    if (count > size - off)
        count = size - off;

    reader_generation = (unsigned long)of->priv;
    /* A read that does not continue a pass of this file starts one, wherever it begins, so a
     * nonzero first offset can't be served from a snapshot nobody refreshed. */
    if (off == 0 || !reader_generation) {
        of->priv = NULL;

        if (!pm_snapshot_valid || pm_table_stale ||
            time_after_eq(jiffies, pm_last_refresh + msecs_to_jiffies(PM_REFRESH_MIN_MS))) {
            smu_lock_hardware();
            err = pm_table_refresh();
            smu_unlock_hardware();
            if (err) {
                mutex_unlock(&pm_table_mutex);
                return err;
            }
            pm_last_refresh = jiffies;
            pm_snapshot_valid = true;
            if (++pm_generation == 0)
                pm_generation = 1;
        }
    } else if (reader_generation != pm_generation) {
        mutex_unlock(&pm_table_mutex);
        return -EAGAIN;
    }

    memcpy(buf, g_driver.pm_table + off, count);
    of->priv = off + count == size ? NULL : (void *)pm_generation;
    mutex_unlock(&pm_table_mutex);
    return count;
}

static struct bin_attribute dev_battr_pm_table = {
    .attr = { .name = "pm_table", .mode = S_IRUSR | S_IRGRP | S_IROTH },
    .read = pm_table_read,
    /* .size is assigned from the probe's first successful read, before sysfs_create_bin_file(). */
};

static ssize_t pm_table_version_show(struct kobject *kobj, struct kobj_attribute *attr, char *buff) {
    ssize_t sz = sizeof(g_driver.pm_table_version);

    memcpy(buff, &g_driver.pm_table_version, sz);
    return sz;
}

static ssize_t pm_table_size_show(struct kobject *kobj, struct kobj_attribute *attr, char *buff) {
    ssize_t sz = sizeof(g_driver.pm_table_read_size);

    memcpy(buff, &g_driver.pm_table_read_size, sz);
    return sz;
}

static DEFINE_MUTEX(legacy_command_mutex);

struct legacy_client {
    struct legacy_client *next;
    struct pid *pid;
    smu_req_args_t smu_args;
    u32 smu_rsp;
    bool smu_args_valid;
    bool smu_args_pending;
    s64 smn_result;
    bool smn_result_valid;
};

static struct legacy_client *legacy_clients;

/* Called with legacy_command_mutex held, or after the sysfs callbacks drain. */
static void free_legacy_client(struct legacy_client **link) {
    struct legacy_client *client = *link;

    *link = client->next;
    put_pid(client->pid);
    kfree(client);
}

static struct legacy_client *find_legacy_client(bool create) {
    struct pid *pid = task_pid(current);
    struct legacy_client **link;
    struct legacy_client *client;
    bool alive;

    for (client = legacy_clients; client; client = client->next)
        if (client->pid == pid)
            return client;

    if (!create)
        return NULL;

    /* Drop exited clients when a new thread first uses the legacy interface.
     * A referenced struct pid keeps identity distinct across PID reuse. */
    link = &legacy_clients;
    while (*link) {
        rcu_read_lock();
        alive = pid_task((*link)->pid, PIDTYPE_PID) != NULL;
        rcu_read_unlock();
        if (alive)
            link = &(*link)->next;
        else
            free_legacy_client(link);
    }

    client = kzalloc(sizeof(*client), GFP_KERNEL);
    if (!client)
        return NULL;
    client->pid = get_pid(pid);
    client->next = legacy_clients;
    legacy_clients = client;
    return client;
}

static void clear_legacy_clients(void) {
    while (legacy_clients)
        free_legacy_client(&legacy_clients);
}

static ssize_t legacy_command_show(struct kobject *kobj, struct kobj_attribute *attr, char *buff) {
    struct legacy_client *client;
    ssize_t ret = raw_access_check();

    if (ret)
        return ret;
    mutex_lock(&legacy_command_mutex);
    client = find_legacy_client(false);
    if (!client || !client->smu_args_valid || client->smu_args_pending)
        ret = -ENODATA;
    else {
        memcpy(buff, &client->smu_rsp, sizeof(client->smu_rsp));
        ret = sizeof(client->smu_rsp);
    }
    mutex_unlock(&legacy_command_mutex);
    return ret;
}

static ssize_t legacy_command_store(const char *buff, size_t count, enum smu_mailbox mailbox) {
    struct legacy_client *client;
    u32 op;
    ssize_t ret = raw_access_check();

    if (ret)
        return ret;
    if (count == sizeof(op))
        memcpy(&op, buff, sizeof(op));
    else if (count == sizeof(u8))
        op = (u8)buff[0];
    else
        return -EINVAL;

    smu_lock_hardware();
    mutex_lock(&legacy_command_mutex);
    client = find_legacy_client(false);
    if (!client || !client->smu_args_pending)
        ret = -ENODATA;
    else {
        client->smu_args_pending = false;
        client->smu_rsp = smu_send_command(g_driver.device, op, &client->smu_args, mailbox);
        ret = count;
    }
    mutex_unlock(&legacy_command_mutex);
    smu_unlock_hardware();
    return ret;
}

static ssize_t rsmu_cmd_store(struct kobject *kobj, struct kobj_attribute *attr, const char *buff, size_t count) {
    return legacy_command_store(buff, count, MAILBOX_TYPE_RSMU);
}

static ssize_t mp1_smu_cmd_store(struct kobject *kobj, struct kobj_attribute *attr, const char *buff, size_t count) {
    return legacy_command_store(buff, count, MAILBOX_TYPE_MP1);
}

static ssize_t hsmp_smu_cmd_store(struct kobject *kobj, struct kobj_attribute *attr, const char *buff, size_t count) {
    return legacy_command_store(buff, count, MAILBOX_TYPE_HSMP);
}

static ssize_t smu_args_show(struct kobject *kobj, struct kobj_attribute *attr, char *buff) {
    struct legacy_client *client;
    ssize_t ret = raw_access_check();

    if (ret)
        return ret;
    mutex_lock(&legacy_command_mutex);
    client = find_legacy_client(false);
    if (!client || !client->smu_args_valid)
        ret = -ENODATA;
    else {
        memcpy(buff, client->smu_args.args, sizeof(client->smu_args.args));
        ret = sizeof(client->smu_args.args);
    }
    mutex_unlock(&legacy_command_mutex);
    return ret;
}

static ssize_t smu_args_store(struct kobject *kobj, struct kobj_attribute *attr, const char *buff, size_t count) {
    struct legacy_client *client;
    int ret = raw_access_check();

    if (ret)
        return ret;
    if (count != sizeof(client->smu_args.args))
        return -EINVAL;

    mutex_lock(&legacy_command_mutex);
    client = find_legacy_client(true);
    if (client) {
        client->smu_args_valid = true;
        client->smu_args_pending = true;
        memcpy(client->smu_args.args, buff, count);
    }
    mutex_unlock(&legacy_command_mutex);
    return client ? (ssize_t)count : -ENOMEM;
}

static ssize_t smn_show(struct kobject *kobj, struct kobj_attribute *attr, char *buff) {
    struct legacy_client *client;
    u32 value;
    ssize_t ret = raw_access_check();

    if (ret)
        return ret;
    mutex_lock(&legacy_command_mutex);
    client = find_legacy_client(false);
    if (!client || !client->smn_result_valid)
        ret = -ENODATA;
    else if (client->smn_result < 0)
        ret = client->smn_result;
    else {
        value = client->smn_result;
        memcpy(buff, &value, sizeof(value));
        ret = sizeof(value);
    }
    mutex_unlock(&legacy_command_mutex);
    return ret;
}

static ssize_t smn_store(struct kobject *kobj, struct kobj_attribute *attr, const char *buff,
                         size_t count) {
    struct legacy_client *client;
    u32 address, value;
    enum smu_return_val status;
    bool write;
    int ret = raw_access_check();

    if (ret)
        return ret;
    if (count != sizeof(address) && count != sizeof(address) + sizeof(value))
        return -EINVAL;
    memcpy(&address, buff, sizeof(address));
    write = count != sizeof(address);
    smu_lock_hardware();
    mutex_lock(&legacy_command_mutex);
    client = find_legacy_client(true);
    if (!client) {
        ret = -ENOMEM;
        goto out;
    }
    if (!write) {
        status = smu_read_address(g_driver.device, address, &value);
    } else {
        memcpy(&value, buff + sizeof(address), sizeof(value));
        status = smu_write_address(g_driver.device, address, value);
        value = status;
    }
    client->smn_result = status == SMU_Return_OK ? (s64)value : -EIO;
    client->smn_result_valid = true;
    ret = status == SMU_Return_OK ? (ssize_t)count : -EIO;
out:
    mutex_unlock(&legacy_command_mutex);
    smu_unlock_hardware();
    return ret;
}

__RO_ATTR(drv_version);
__RO_ATTR(version);
__RO_ATTR(mp1_if_version);
__RO_ATTR(codename);
__RO_ATTR(pm_table_size);
__RO_ATTR(pm_table_version);

__RAW_ATTR (rsmu_cmd, legacy_command_show);
__RAW_ATTR (mp1_smu_cmd, legacy_command_show);
__RAW_ATTR (hsmp_smu_cmd, legacy_command_show);
__RAW_ATTR (smu_args, smu_args_show);
__RAW_ATTR (smn, smn_show);

static struct attribute *drv_attrs[] = {
    &dev_attr_drv_version.attr,
    &dev_attr_version.attr,
    &dev_attr_mp1_if_version.attr,
    &dev_attr_codename.attr,
    &dev_attr_smu_args.attr,
    &dev_attr_mp1_smu_cmd.attr,
    &dev_attr_hsmp_smu_cmd.attr,
    &dev_attr_smn.attr,
    &dev_attr_rsmu_cmd.attr,
    &dev_attr_pm_table_size.attr,
    &dev_attr_pm_table_version.attr,
    NULL,
};

static umode_t drv_attr_is_visible(struct kobject *kobj, struct attribute *attr, int index) {
    if (attr == &dev_attr_rsmu_cmd.attr)
        return g_driver.rsmu_available ? attr->mode : 0;
    if (attr == &dev_attr_pm_table_size.attr)
        return g_driver.pm_table_file ? attr->mode : 0;
    if (attr == &dev_attr_pm_table_version.attr)
        return (g_driver.pm_table_file && g_driver.pm_table_version) ? attr->mode : 0;
    return attr->mode;
}

static struct attribute_group drv_attr_group = {
    .attrs = drv_attrs,
    .is_visible = drv_attr_is_visible,
};

/* Forget the PM table's per-device state so a rebind or a later probe starts clean. */
static void reset_pm_state(void) {
    mutex_lock(&pm_table_mutex);
    g_driver.pm_table_version = 0;
    g_driver.pm_table_read_size = PM_TABLE_MAX_SIZE;
    pm_snapshot_valid = false;
    pm_last_refresh = 0;
    pm_table_stale = false;
    pm_revalidate_after = 0;
    mutex_unlock(&pm_table_mutex);
}

static int ryzen_smu_get_version(enum smu_mailbox mb, int show) {
    u32 ver;

    ver = smu_get_version(g_driver.device, mb);
    if ((ver >= 0xF0 && ver <= 0xFF) || ver == 0xFFFFFFFF) {
        pr_err("Failed to query the %sSMU version: %d",
               mb == MAILBOX_TYPE_RSMU ? "R" : "MP1 ", ver);
        return -EINVAL;
    }

    if (show) {
        if (ver <= 0x0F)
            sprintf(g_driver.smu_version, "%d", ver);
        else if (ver & 0xFF000000)
            sprintf(g_driver.smu_version, "%d.%d.%d.%d",
                    (ver >> 24) & 0xff, (ver >> 16) & 0xff,
                    (ver >> 8) & 0xff, ver & 0xff);
        else
            sprintf(g_driver.smu_version, "%d.%d.%d",
                    (ver >> 16) & 0xff, (ver >> 8) & 0xff, ver & 0xff);

        pr_info("SMU v%s", g_driver.smu_version);
    }

    return 0;
}

static int ryzen_smu_probe(struct pci_dev *dev, const struct pci_device_id *id) {
    enum smu_return_val ret;
    int err;

    /* Singleton driver: first root complex to claim state owns it. */
    if (cmpxchg(&g_driver.device, NULL, dev) != NULL)
        return -ENODEV;

    g_driver.rsmu_available = false;
    g_driver.pm_table_file = false;
    g_driver.pm_table_version = 0;
    g_driver.pm_table_read_size = PM_TABLE_MAX_SIZE;
    dev_battr_pm_table.size = 0;

    pr_info("loading version: %s", THIS_MODULE->version);

    if (smu_init(g_driver.device) != 0) {
        pr_err("Failed to initialize the SMU for use");
        g_driver.device = NULL;
        return -ENODEV;
    }

    if (smu_mp1_available()) {
        if (ryzen_smu_get_version(MAILBOX_TYPE_MP1, 1) != 0) {
            pr_err("Failed to obtain the SMU version");
            smu_cleanup();
            g_driver.device = NULL;
            return -EINVAL;
        }
    } else {
        pr_info("MP1 mailbox unknown on this platform, disabled");
    }

    if (ryzen_smu_get_version(MAILBOX_TYPE_RSMU, !smu_mp1_available()) == 0) {
        g_driver.rsmu_available = true;
    } else {
        pr_info("RSMU Mailbox: Disabled or not responding to commands.");
        goto _CONTINUE_SETUP;
    }

    /* Probe PM table support cleanly in base-first order. */
    ret = smu_get_pm_table_version(g_driver.device, &g_driver.pm_table_version);
    if (ret == SMU_Return_OK || ret == SMU_Return_Unsupported) {
        g_driver.pm_table = kzalloc(PM_TABLE_MAX_SIZE, GFP_KERNEL);
        if (!g_driver.pm_table) {
            pr_err("Unable to allocate kernel buffer for PM table mapping -- disabling PM table feature");
            goto _CONTINUE_SETUP;
        }

        pr_debug("Probing the PM table for state changes");
        smu_lock_hardware();
        ret = smu_read_pm_table(dev, g_driver.pm_table, &g_driver.pm_table_read_size);
        smu_unlock_hardware();
        if (ret == SMU_Return_OK) {
            pr_debug("Probe succeeded: read %zu bytes", g_driver.pm_table_read_size);
            dev_battr_pm_table.size = g_driver.pm_table_read_size;
        } else {
            if (ret == SMU_Return_Unsupported)
                pr_debug("Notice: PM tables are not supported for the current platform (%d)", ret);
            else
                pr_err("Failed to probe the PM table -- disabling feature (%d)", ret);
            kfree(g_driver.pm_table);
            g_driver.pm_table = NULL;
            g_driver.pm_table_version = 0;
        }
    } else {
        pr_debug("Notice: PM tables are not supported for the current platform (%d)", ret);
    }

_CONTINUE_SETUP:
    g_driver.drv_kobj = kobject_create_and_add("ryzen_smu_drv", kernel_kobj);
    if (!g_driver.drv_kobj) {
        pr_err("Unable to create sysfs interface");
        err = -ENOMEM;
        goto FAIL;
    }

    /* Create pm_table bin_attribute first so drv_attr_is_visible() sees pm_table_file. */
    if (dev_battr_pm_table.size) {
        if (sysfs_create_bin_file(g_driver.drv_kobj, &dev_battr_pm_table)) {
            pr_err("Unable to create the pm_table attribute -- disabling feature");
            dev_battr_pm_table.size = 0;
        } else {
            g_driver.pm_table_file = true;
        }
    }

    err = sysfs_create_group(g_driver.drv_kobj, &drv_attr_group);
    if (err) {
        pr_err("Unable to create sysfs attribute group (%d)", err);
        if (g_driver.pm_table_file) {
            sysfs_remove_bin_file(g_driver.drv_kobj, &dev_battr_pm_table);
            g_driver.pm_table_file = false;
        }
        kobject_put(g_driver.drv_kobj);
        g_driver.drv_kobj = NULL;
        goto FAIL;
    }

    mutex_lock(&transaction_mutex);
    transaction_generation++;
    transaction_ready = true;
    mutex_unlock(&transaction_mutex);
    err = misc_register(&transaction_device);
    if (!err)
        return 0;

    mutex_lock(&transaction_mutex);
    transaction_ready = false;
    mutex_unlock(&transaction_mutex);
    sysfs_remove_group(g_driver.drv_kobj, &drv_attr_group);
    if (g_driver.pm_table_file) {
        sysfs_remove_bin_file(g_driver.drv_kobj, &dev_battr_pm_table);
        g_driver.pm_table_file = false;
    }
    kobject_put(g_driver.drv_kobj);
    g_driver.drv_kobj = NULL;
FAIL:
    clear_legacy_clients();
    if (g_driver.pm_table) {
        kfree(g_driver.pm_table);
        g_driver.pm_table = NULL;
    }
    dev_battr_pm_table.size = 0;
    reset_pm_state();
    smu_cleanup();
    g_driver.device = NULL;
    return err;
}

static void ryzen_smu_remove(struct pci_dev *dev) {
    mutex_lock(&transaction_mutex);
    transaction_ready = false;
    mutex_unlock(&transaction_mutex);
    misc_deregister(&transaction_device);

    // Drain the sysfs callbacks before releasing the driver's resources.
    sysfs_remove_group(g_driver.drv_kobj, &drv_attr_group);
    clear_legacy_clients();
    if (g_driver.pm_table_file) {
        sysfs_remove_bin_file(g_driver.drv_kobj, &dev_battr_pm_table);
        g_driver.pm_table_file = false;
    }
    dev_battr_pm_table.size = 0;

    if (g_driver.pm_table) {
        kfree(g_driver.pm_table);
        g_driver.pm_table = NULL;
    }

    if (g_driver.drv_kobj) {
        kobject_put(g_driver.drv_kobj);
        g_driver.drv_kobj = NULL;
    }

    reset_pm_state();

    smu_cleanup();
    g_driver.device = NULL;
}

/* The firmware may have moved or resized the PM table while the system slept. Nothing is asked of
 * the SMU here, it may not be answering yet: the next read re-checks the table before serving it. */
static int ryzen_smu_resume(struct device *dev) {
    mutex_lock(&pm_table_mutex);
    pm_table_stale = true;
    pm_revalidate_after = 0;
    pm_snapshot_valid = false;
    if (++pm_generation == 0)
        pm_generation = 1;
    mutex_unlock(&pm_table_mutex);
    return 0;
}

static const struct dev_pm_ops ryzen_smu_pm_ops = {
    .resume = ryzen_smu_resume,
    .restore = ryzen_smu_resume,
};

static struct pci_device_id ryzen_smu_id_table[] = {
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_17H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_17H_M10H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_17H_M30H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_17H_M47H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_17H_M60H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_1AH_M00H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_1AH_M20H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_1AH_M60H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_17H_MA0H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_19H_M10H_ROOT) },
    /* 19H_M40H_ROOT is the same 0x14b5 id as 17H_MA0H_ROOT above: listed once. */
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_19H_M60H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_19H_M70H_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_MI200_ROOT) },
    { PCI_DEVICE(PCI_VENDOR_ID_AMD, PCI_DEVICE_ID_AMD_MI300_ROOT) },
    { }
};
MODULE_DEVICE_TABLE(pci, ryzen_smu_id_table);

static struct pci_driver ryzen_smu_driver = {
    .id_table = ryzen_smu_id_table,
    .remove = ryzen_smu_remove,
    .probe = ryzen_smu_probe,
    .name = KBUILD_MODNAME,
    .driver.pm = &ryzen_smu_pm_ops,
};

static int __init ryzen_smu_driver_init(void) {
    // By default the driver will not be used to communicate with the
    //  northbridge so we forcefully tell the system to use it.
    int err = pci_register_driver(&ryzen_smu_driver);

    if (err < 0) {
        pr_err("Failed to register the PCI driver (%d).", err);
        return err;
    }

    return 0;
}

static void ryzen_smu_driver_exit(void) {
    pci_unregister_driver(&ryzen_smu_driver);
}

module_init(ryzen_smu_driver_init);
module_exit(ryzen_smu_driver_exit);

static int set_timeout_attempts(const char *value, const struct kernel_param *param) {
    unsigned int attempts;
    int err = kstrtouint(value, 0, &attempts);

    if (err)
        return err;
    WRITE_ONCE(*(unsigned int *)param->arg, clamp(attempts, (unsigned int)SMU_RETRIES_MIN,
                                                (unsigned int)SMU_RETRIES_MAX));
    return 0;
}

static const struct kernel_param_ops timeout_ops = {
    .set = set_timeout_attempts,
    .get = param_get_uint,
};

module_param_cb(smu_timeout_attempts, &timeout_ops, &smu_timeout_attempts, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
MODULE_PARM_DESC(smu_timeout_attempts, "When executing an SMU command, the driver will retry this many times before considering a command to have timed out. Default: 8192");
