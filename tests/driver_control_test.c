/* Exercise the driver's actual callbacks against a simulated PCI device. */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include "ryzen_smu_ioctl.h"

typedef uint8_t u8;
typedef uint16_t umode_t;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
#define atomic64_set(p, v) (*(p) = (v))
#define atomic64_read(p) (*(p))
struct pci_dev { int unused; };
struct kobject;
struct attribute { umode_t mode; };
struct kobj_attribute { struct attribute attr; };
struct file { unsigned int f_mode; void *private_data; };
struct kernel_param { void *arg; };
#include "smu.h"

#define __iomem
#define __user
#define FMODE_READ 1
#define FMODE_WRITE 2
#define CAP_SYS_ADMIN 21
#ifndef fallthrough
#define fallthrough do {} while (0)
#endif
static bool is_admin = true;
static bool capable(int cap) { (void)cap; return is_admin; }
#define pr_debug(...)
#define pr_info(...)
#define pr_warn(...)
#define pr_err(...)
#define pr_warn_ratelimited(...)
#define udelay(n) ((void)(n))
#define msleep(n) ((void)(n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define mutex_lock pthread_mutex_lock
#define mutex_unlock pthread_mutex_unlock
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, x) ((v) = (x))
#define clamp(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define msecs_to_jiffies(n) (n)
#define time_after(a, b) ((a) > (b))
#define memcpy_fromio memcpy
#define copy_from_user(dst, src, n) (memcpy(dst, src, n), 0)
#define copy_to_user(dst, src, n) (memcpy(dst, src, n), 0)
#define ioremap_cache(addr, size) (dram)

static unsigned long jiffies = 10;
static unsigned char dram[PM_TABLE_MAX_SIZE];
static unsigned int transfers, secondary_transfers;
static bool fail_secondary;
static enum smu_return_val transfer_status = SMU_Return_OK;
static const enum smu_return_val *transfer_seq;
static size_t transfer_seq_len, transfer_seq_idx;
static bool fail_pci;
static u32 registers[16];
unsigned int smu_timeout_attempts = 8;
static pthread_mutex_t amd_smu_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t transaction_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t sysfs_cmd_mutex = PTHREAD_MUTEX_INITIALIZER;
static unsigned long transaction_generation = 1;
static bool transaction_ready = true;
static struct kobj_attribute dev_attr_rsmu_cmd = { { 0644 } };
static struct kobj_attribute dev_attr_pm_table_size = { { 0444 } };
static struct kobj_attribute dev_attr_pm_table_version = { { 0444 } };
static struct kobj_attribute dev_attr_drv_version = { { 0444 } };
static struct {
    struct pci_dev *device;
    smu_req_args_t smu_args;
    u32 smu_rsp;
    bool rsmu_available;
    s64 smn_result;
    u32 pm_table_version;
    bool pm_table_file;
} g_driver = { .smu_rsp = SMU_Return_OK };

static int kstrtouint(const char *text, int base, unsigned int *out) {
    char *end;
    *out = strtoul(text, &end, base);
    return *end ? -EINVAL : 0;
}

enum smu_return_val smu_read_address(struct pci_dev *dev, u32 addr, u32 *out) {
    (void)dev;
    if (fail_pci && addr == 12)
        return SMU_Return_PCIFailed;
    if (addr / 4 >= sizeof(registers) / sizeof(registers[0])) {
        *out = addr;
        return SMU_Return_OK;
    }
    *out = registers[addr / 4];
    return SMU_Return_OK;
}

enum smu_return_val smu_write_address(struct pci_dev *dev, u32 addr, u32 value) {
    (void)dev;
    if (fail_pci && addr == 40)
        return SMU_Return_PCIFailed;
    if (addr / 4 >= sizeof(registers) / sizeof(registers[0]))
        return SMU_Return_OK;
    registers[addr / 4] = value;
    if (addr == 4) {
        registers[8] = SMU_Return_OK;
        registers[2]++;
    }
    return SMU_Return_OK;
}

u64 smu_get_dram_base_address(struct pci_dev *dev) { (void)dev; return 0x1000; }
enum smu_return_val smu_get_pm_table_version(struct pci_dev *dev, u32 *out) {
    (void)dev;
    *out = 0x240903;
    return SMU_Return_OK;
}
enum smu_return_val smu_transfer_table_to_dram(struct pci_dev *dev) {
    (void)dev;
    transfers++;
    if (transfer_seq && transfer_seq_idx < transfer_seq_len)
        return transfer_seq[transfer_seq_idx++];
    return transfer_status;
}
enum smu_return_val smu_transfer_2nd_table_to_dram(struct pci_dev *dev) {
    (void)dev;
    secondary_transfers++;
    return fail_secondary ? SMU_Return_Failed : SMU_Return_OK;
}

#include "driver_control.inc"

static void *send_transactions(void *arg) {
    struct file file = { FMODE_WRITE, (void *)1 };
    u32 start = (uintptr_t)arg;
    for (u32 i = start; i < start + 40; i++) {
        struct ryzen_smu_transaction tx = {
            .kind = RYZEN_SMU_MP1, .selector = 1, .args = {i},
        };
        assert(!transaction_ioctl(&file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx));
        assert(tx.status == SMU_Return_OK && tx.args[0] == i + 1);
    }
    return NULL;
}

int main(void) {
    unsigned char table[PM_TABLE_MAX_SIZE];
    size_t len = sizeof(table);
    pthread_t workers[2];
    smu_req_args_t args = {.args = {3, 5}};
    unsigned int address = 12, write_pair[] = {40, 2};
    struct kernel_param param = {&smu_timeout_attempts};

    /* Verify every platform descriptor row in smu_platforms.h is complete. */
    assert(strcmp(getCodeName(CODENAME_UNDEFINED), "Undefined") == 0);
    assert(strcmp(getCodeName(CODENAME_COUNT), "Undefined") == 0);
    for (int cn = CODENAME_UNDEFINED + 1; cn < CODENAME_COUNT; cn++) {
        const struct smu_platform_desc *p = smu_platform_for(cn);
        assert(p != NULL);
        assert(p->name != NULL && strcmp(p->name, "Undefined") != 0);
        assert(strcmp(getCodeName(cn), p->name) == 0);
        assert(p->rsmu.cmd != 0 || p->mp1.cmd != 0);
        if (p->mp1.cmd == 0)
            assert(p->mp1_if_ver == IF_VERSION_COUNT);
        else
            assert(p->mp1_if_ver < IF_VERSION_COUNT);
    }
    assert(strcmp(getCodeName(CODENAME_CASTLEPEAK), "CastlePeak") == 0);
    assert(strcmp(getCodeName(CODENAME_CYANSKILLFISH), "Cyan Skillfish") == 0);

    /* Spot-check table-driven PM table size resolution across generations. */
    {
        static const struct {
            enum smu_processor_codename cn;
            u32 ver;
            u32 expected_size;
        } cases[] = {
            { CODENAME_MATISSE, 0x240903, 0x0518 },
            { CODENAME_VERMEER, 0x380805, 0x08F0 },
            { CODENAME_RAPHAEL, 0x540004, 0x08BC },
            { CODENAME_GRANITERIDGE, 0x620205, 0x0994 },
            { CODENAME_STRIXPOINT, 0x650008, 0x0D54 },
            { CODENAME_STRIXHALO, 0x64020C, 0x0E50 },
            { CODENAME_SHIMADAPEAK, 0x731004, 0x2D74 },
            { CODENAME_PICASSO, 0, 0x06AC },
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            g_smu.codename = cases[i].cn;
            g_smu.pm_dram_map_size = 0;
            g_smu.pm_dram_map_size_alt = 0;
            assert(smu_update_pmtable_size(cases[i].ver) == SMU_Return_OK);
            assert(g_smu.pm_dram_map_size == cases[i].expected_size);
        }
        g_smu.codename = CODENAME_CYANSKILLFISH;
        assert(smu_update_pmtable_size(0x00000001) == SMU_Return_Unsupported);
        g_smu.pm_dram_map_size = 0;
        g_smu.pm_dram_map_size_alt = 0;
        g_smu.pm_dram_base = 0;
        g_smu.pm_dram_base_alt = 0;
    }

    /* A failed transfer must not make an immediate retry look fresh. */
    g_smu.codename = CODENAME_CASTLEPEAK;
    transfer_status = SMU_Return_Failed;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_Failed);
    assert(transfers == 1 && len == 0x518);
    /* Undersized buffer returns SMU_Return_InsufficientSize with valid cached pm_table_version. */
    {
        size_t small_len = 16;
        assert(smu_read_pm_table(NULL, table, &small_len) == SMU_Return_InsufficientSize);
        assert(small_len == 0x518 && g_smu.pm_table_version == 0x240903);
    }
    transfer_status = SMU_Return_OK;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK && transfers == 2);
    g_smu.pm_dram_map_size_alt = 4;
    g_smu.pm_table_virt_addr_alt = dram;
    jiffies += 10;
    fail_secondary = true;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_Failed);
    fail_secondary = false;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK && secondary_transfers == 2);

    /* Transient busy (0xFC), timeout (0xFB), and prereq (0xFD) responses retry and recover. */
    {
        static const enum smu_return_val recover_seq[] = {
            SMU_Return_CmdRejectedBusy,
            SMU_Return_CommandTimeout,
            SMU_Return_CmdRejectedPrereq,
            SMU_Return_OK,
        };
        unsigned int before = transfers;
        g_smu.pm_dram_map_size_alt = 0;
        jiffies += 10;
        transfer_seq = recover_seq;
        transfer_seq_len = ARRAY_SIZE(recover_seq);
        transfer_seq_idx = 0;
        assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK);
        assert(transfers - before == 4);

        /* Exhausting all 5 retries returns the final retryable status and invalidates cache. */
        before = transfers;
        jiffies += 10;
        transfer_seq = NULL;
        transfer_status = SMU_Return_CmdRejectedBusy;
        assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_CmdRejectedBusy);
        assert(transfers - before == 6 && !g_smu.pm_transfer_ok);
        transfer_status = SMU_Return_OK;
    }

    g_smu.mp1 = (struct smu_mailbox_addrs){ .cmd = 4, .rsp = 32, .args = 8 };
    g_smu.rsmu = (struct smu_mailbox_addrs){ .cmd = 4, .rsp = 32, .args = 8 };
    registers[8] = SMU_Return_OK;
    fail_pci = true;
    assert(smu_send_command(NULL, 1, &args, MAILBOX_TYPE_MP1) == SMU_Return_PCIFailed);
    assert(args.args[0] == 3 && args.args[1] == 5);
    assert(smn_store(NULL, NULL, (char *)&address, sizeof(address)) == -EIO);
    assert(smn_show(NULL, NULL, (char *)&address) == -EIO);
    assert(smn_store(NULL, NULL, (char *)write_pair, sizeof(write_pair)) == -EIO);
    fail_pci = false;
    assert(pthread_create(&workers[0], NULL, send_transactions, (void *)10) == 0);
    assert(pthread_create(&workers[1], NULL, send_transactions, (void *)400) == 0);
    for (int i = 0; i < 2; i++)
        assert(pthread_join(workers[i], NULL) == 0);

    /* Legacy sysfs compat layer (older zensmu / libsmu): 24-byte args + 1/4-byte cmd, -EINVAL on bad len. */
    {
        u32 in_args[6] = { 0x1337, 0, 0, 0, 0, 0 };
        u32 out_args[6] = { 0 };
        u32 op32 = 0x01, rsp = 0;
        u8 op8 = 0x01;
        char bad[5] = { 0 };

        assert(smu_args_store(NULL, NULL, bad, 4) == -EINVAL);
        assert(smu_args_store(NULL, NULL, (const char *)in_args, sizeof(in_args)) == (ssize_t)sizeof(in_args));
        assert(smu_cmd_store_common(bad, 2, MAILBOX_TYPE_RSMU) == -EINVAL);
        assert(smu_cmd_store_common((const char *)&op8, sizeof(op8), MAILBOX_TYPE_RSMU) == 1);
        assert(smu_cmd_show_common((char *)&rsp) == (ssize_t)sizeof(rsp) && rsp == SMU_Return_OK);
        assert(smu_args_show(NULL, NULL, (char *)out_args) == (ssize_t)sizeof(out_args));
        assert(out_args[0] == 0x1338);

        assert(smu_args_store(NULL, NULL, (const char *)in_args, sizeof(in_args)) == (ssize_t)sizeof(in_args));
        assert(smu_cmd_store_common((const char *)&op32, sizeof(op32), MAILBOX_TYPE_MP1) == 4);
        assert(smu_cmd_show_common((char *)&rsp) == (ssize_t)sizeof(rsp) && rsp == SMU_Return_OK);
        assert(smu_args_show(NULL, NULL, (char *)out_args) == (ssize_t)sizeof(out_args));
        assert(out_args[0] == 0x1338);
    }

    /* Sysfs attribute group .is_visible replaces manual array offset patching cleanly. */
    {
        g_driver.rsmu_available = false;
        g_driver.pm_table_file = false;
        g_driver.pm_table_version = 0;
        assert(drv_attr_is_visible(NULL, &dev_attr_drv_version.attr, 0) == 0444);
        assert(drv_attr_is_visible(NULL, &dev_attr_rsmu_cmd.attr, 0) == 0);
        assert(drv_attr_is_visible(NULL, &dev_attr_pm_table_size.attr, 0) == 0);
        assert(drv_attr_is_visible(NULL, &dev_attr_pm_table_version.attr, 0) == 0);

        g_driver.rsmu_available = true;
        g_driver.pm_table_file = true;
        assert(drv_attr_is_visible(NULL, &dev_attr_rsmu_cmd.attr, 0) == 0644);
        assert(drv_attr_is_visible(NULL, &dev_attr_pm_table_size.attr, 0) == 0444);
        assert(drv_attr_is_visible(NULL, &dev_attr_pm_table_version.attr, 0) == 0);

        g_driver.pm_table_version = 0x620105;
        assert(drv_attr_is_visible(NULL, &dev_attr_pm_table_version.attr, 0) == 0444);
    }

    assert(set_timeout_attempts("0", &param) == 0 && smu_timeout_attempts == SMU_RETRIES_MIN);
    assert(set_timeout_attempts("99999", &param) == 0 && smu_timeout_attempts == SMU_RETRIES_MAX);
    assert(set_timeout_attempts("bad", &param) == -EINVAL);
    assert(smu_timeout_attempts == SMU_RETRIES_MAX);

    /* Unprivileged O_RDONLY ioctl allows only verified per-codename getters. */
    {
        struct file ro_file = { FMODE_READ, (void *)1 };
        struct file rw_file = { FMODE_READ | FMODE_WRITE, (void *)1 };
        struct ryzen_smu_transaction tx;

        is_admin = false;

        g_smu.codename = CODENAME_GRANITERIDGE;
        for (size_t i = 0; i < 6; i++) {
            static const u32 ops[] = { 0x01, 0xD5, 0xD7, 0x84, 0x6D, 0x6E };
            tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = ops[i] };
            assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);
            assert(tx.status == SMU_Return_OK);
        }
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_MP1, .selector = 0x23 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);

        for (size_t i = 0; i < 4; i++) {
            static const u32 writes[] = { 0x06, 0x07, 0x56, 0xA6 };
            tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = writes[i] };
            assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
            assert(transaction_ioctl(&rw_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
        }
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_SMN_READ, .selector = 0x03B10570 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_SMN_READ, .selector = 0x00050204 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_SMN_READ, .selector = 0x00150D6C };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_SMN_READ, .selector = 0x00C50204 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_SMN_WRITE, .selector = 0x00050204 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_SMN_WRITE, .selector = 0x03B10570 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_HSMP, .selector = 0x01 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);

        /* Cross-generation isolation */
        g_smu.codename = CODENAME_RAPHAEL;
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = 0x84 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);

        g_smu.codename = CODENAME_SHIMADAPEAK;
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = 0xA6 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_MP1, .selector = 0x01 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);

        /* Cyan Skillfish (BC-250): verified read-only Queue 3 getters allowed unprivileged */
        g_smu.codename = CODENAME_CYANSKILLFISH;
        for (size_t i = 0; i < 11; i++) {
            static const u32 ops[] = {
                0x01, 0x02, 0x36, 0x37, 0x3B, 0x40, 0x42, 0x43, 0x7F, 0x80, 0x8D,
            };
            tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = ops[i] };
            assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);
            assert(tx.status == SMU_Return_OK);
        }
        for (size_t i = 0; i < 5; i++) {
            static const u32 denied[] = { 0x50, 0x77, 0x8B, 0x8F, 0x98 };
            tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = denied[i] };
            assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
            assert(transaction_ioctl(&rw_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
        }
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_MP1, .selector = 0x01 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);

        /* Mailbox isolation on Phoenix */
        g_smu.codename = CODENAME_PHOENIX;
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = 0x14 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_MP1, .selector = 0x14 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);

        /* Unknown codename denied */
        g_smu.codename = CODENAME_UNDEFINED;
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = 0x01 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
    }
}
