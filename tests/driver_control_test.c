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
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
#define atomic64_set(p, v) (*(p) = (v))
#define atomic64_read(p) (*(p))
struct pci_dev { int unused; };
struct kobject;
struct kobj_attribute;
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
static bool fail_pci;
static u32 registers[16];
unsigned int smu_timeout_attempts = 8;
static pthread_mutex_t amd_smu_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t transaction_mutex = PTHREAD_MUTEX_INITIALIZER;
static unsigned long transaction_generation = 1;
static bool transaction_ready = true;
static struct { struct pci_dev *device; s64 smn_result; } g_driver;

static int kstrtouint(const char *text, int base, unsigned int *out) {
    char *end;
    *out = strtoul(text, &end, base);
    return *end ? -EINVAL : 0;
}

enum smu_return_val smu_read_address(struct pci_dev *dev, u32 addr, u32 *out) {
    if (fail_pci && addr == 12)
        return SMU_Return_PCIFailed;
    *out = registers[addr / 4];
    return SMU_Return_OK;
}

enum smu_return_val smu_write_address(struct pci_dev *dev, u32 addr, u32 value) {
    if (fail_pci && addr == 40)
        return SMU_Return_PCIFailed;
    registers[addr / 4] = value;
    if (addr == 4) {
        registers[8] = SMU_Return_OK;
        registers[2]++;
    }
    return SMU_Return_OK;
}

u64 smu_get_dram_base_address(struct pci_dev *dev) { return 0x1000; }
enum smu_return_val smu_get_pm_table_version(struct pci_dev *dev, u32 *out) {
    *out = 0x240903;
    return SMU_Return_OK;
}
enum smu_return_val smu_transfer_table_to_dram(struct pci_dev *dev) {
    transfers++;
    return transfer_status;
}
enum smu_return_val smu_transfer_2nd_table_to_dram(struct pci_dev *dev) {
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

    /* A failed transfer must not make an immediate retry look fresh. */
    g_smu.codename = CODENAME_CASTLEPEAK;
    transfer_status = SMU_Return_Failed;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_Failed);
    assert(transfers == 1 && len == 0x518);
    transfer_status = SMU_Return_OK;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK && transfers == 2);
    g_smu.pm_dram_map_size_alt = 4;
    g_smu.pm_table_virt_addr_alt = dram;
    jiffies += 10;
    fail_secondary = true;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_Failed);
    fail_secondary = false;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK && secondary_transfers == 2);

    g_smu.addr_mp1_mb_rsp = 32;
    g_smu.addr_mp1_mb_cmd = 4;
    g_smu.addr_mp1_mb_args = 8;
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

    assert(set_timeout_attempts("0", &param) == 0 && smu_timeout_attempts == SMU_RETRIES_MIN);
    assert(set_timeout_attempts("99999", &param) == 0 && smu_timeout_attempts == SMU_RETRIES_MAX);
    assert(set_timeout_attempts("bad", &param) == -EINVAL);
    assert(smu_timeout_attempts == SMU_RETRIES_MAX);

    /* Unprivileged O_RDONLY ioctl allows only verified per-codename getters. */
    {
        struct file ro_file = { FMODE_READ, (void *)1 };
        struct file rw_file = { FMODE_READ | FMODE_WRITE, (void *)1 };
        struct ryzen_smu_transaction tx;

        g_smu.addr_rsmu_mb_rsp = 32;
        g_smu.addr_rsmu_mb_cmd = 4;
        g_smu.addr_rsmu_mb_args = 8;
        is_admin = false;

        g_smu.codename = CODENAME_GRANITERIDGE;
        /* Allowed getters on Granite Ridge */
        for (size_t i = 0; i < 6; i++) {
            static const u32 ops[] = { 0x01, 0xD5, 0xD7, 0x84, 0x6D, 0x6E };
            tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = ops[i] };
            assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);
            assert(tx.status == SMU_Return_OK);
        }
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_MP1, .selector = 0x23 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);

        /* Mutating opcodes, SMN, and HSMP must be rejected with -EPERM */
        for (size_t i = 0; i < 4; i++) {
            static const u32 writes[] = { 0x06, 0x07, 0x56, 0xA6 };
            tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = writes[i] };
            assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
            /* Even with FMODE_WRITE, missing CAP_SYS_ADMIN must deny writes */
            assert(transaction_ioctl(&rw_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
        }
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_SMN_READ, .selector = 0x03B10570 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_SMN_WRITE, .selector = 0x03B10570 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_HSMP, .selector = 0x01 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);

        /* Cross-generation isolation: 0x84 denied on Raphael; 0xA6 allowed on Shimada Peak */
        g_smu.codename = CODENAME_RAPHAEL;
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = 0x84 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);

        g_smu.codename = CODENAME_SHIMADAPEAK;
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_RSMU, .selector = 0xA6 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);
        tx = (struct ryzen_smu_transaction){ .kind = RYZEN_SMU_MP1, .selector = 0x01 };
        assert(transaction_ioctl(&ro_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);

        /* Cyan Skillfish (BC-250): verified read-only Queue 3 getters allowed unprivileged;
         * mutating/high-risk RSMU opcodes and disabled MP1 denied. */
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

        /* Mailbox isolation on Phoenix: RSMU 0x14 (GetFusedApuSlow) allowed, MP1 0x14 (SetStapm) denied */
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
