#define time_after_eq(a, b) ((a) >= (b))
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
struct pci_dev { int unused; };
struct pid { unsigned int refs; };
struct kobject;
struct kobj_attribute;
struct file { unsigned int f_mode; void *private_data; };
struct kernel_param { void *arg; };
#include "smu.h"

#define __iomem
#define __user
#define FMODE_WRITE 2
#define KERNEL_VERSION(a, b, c) (((a) << 16) | ((b) << 8) | (c))
#define LINUX_VERSION_CODE KERNEL_VERSION(6, 12, 0)
#define CAP_SYS_RAWIO 17
#define LOCKDOWN_PCI_ACCESS 1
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
#define time_before(a, b) ((a) < (b))
#define U32_MAX 0xFFFFFFFFu
#define memcpy_fromio memcpy
#define copy_from_user(dst, src, n) (memcpy(dst, src, n), 0)
#define copy_to_user(dst, src, n) (memcpy(dst, src, n), 0)
static unsigned long jiffies = 10;
static unsigned char dram[PM_TABLE_MAX_SIZE];
static unsigned int transfers, secondary_transfers;
static bool fail_secondary;
static bool fail_secondary_map;
static unsigned int unmaps;
static enum smu_return_val transfer_status = SMU_Return_OK;
static bool fail_pci;
static u32 fail_write_address;
static bool hold_response;
static u32 response = SMU_Return_OK;
static bool check_smn_lock;
static bool rawio = true, lockdown;
static unsigned int pci_accesses;
static struct pid first_process, second_process;
static struct pid *current = &first_process;
#define MAILBOX_BASE 0x03B10000
static u32 registers[16];
unsigned int smu_timeout_attempts = 8;
static pthread_mutex_t amd_smu_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t pm_table_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t transaction_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t legacy_command_mutex = PTHREAD_MUTEX_INITIALIZER;
static unsigned long transaction_generation = 1;
static bool transaction_ready = true;
static struct {
    struct pci_dev *device;
    struct pid *smn_owner;
    s64 smn_result;
    struct pid *smu_owner;
    bool smu_args_pending;
    smu_req_args_t smu_args;
    u32 smu_rsp;
} g_driver;

static bool capable(int capability) {
    assert(capability == CAP_SYS_RAWIO);
    return rawio;
}

static int security_locked_down(int reason) {
    assert(reason == LOCKDOWN_PCI_ACCESS);
    return lockdown ? -EPERM : 0;
}

static struct pid *task_pid(struct pid *pid) { return pid; }
static struct pid *get_pid(struct pid *pid) {
    if (pid)
        pid->refs++;
    return pid;
}

static void put_pid(struct pid *pid) {
    if (pid) {
        assert(pid->refs);
        pid->refs--;
    }
}

static void *ioremap_cache(u64 address, size_t size) {
    return address == 0x1000 ? dram : fail_secondary_map ? NULL : dram + 0x1000;
}

static void iounmap(void *address) {
    assert(address == dram || address == dram + 0x1000);
    unmaps++;
}

static int kstrtouint(const char *text, int base, unsigned int *out) {
    char *end;
    *out = strtoul(text, &end, base);
    return *end ? -EINVAL : 0;
}

int smu_smn_rw_address(struct pci_dev *dev, u32 addr, u32 *value, int write) {
    u32 offset = addr >= MAILBOX_BASE ? addr - MAILBOX_BASE : addr;
    pci_accesses++;
    if (!write) {
        if (fail_pci && addr == 12)
            return -EIO;
        *value = registers[offset / 4];
        return 0;
    }
    if (addr == fail_write_address || (fail_pci && addr == 40))
        return -EIO;
    if (check_smn_lock && addr >= MAILBOX_BASE)
        assert(pthread_mutex_trylock(&amd_smu_mutex) == EBUSY);
    registers[offset / 4] = *value;
    if (addr == MAILBOX_BASE + 4 && !hold_response) {
        registers[8] = response;
        registers[2]++;
    }
    return 0;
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

static void check_raw_access_denied(void) {
    struct file file = { FMODE_WRITE, (void *)1 };
    struct ryzen_smu_transaction tx = { .selector = 1 };
    unsigned int before = pci_accesses;
    u32 request[] = {12, 5};
    smu_req_args_t args = {0};
    char op = 1;

    for (tx.kind = RYZEN_SMU_RSMU; tx.kind <= RYZEN_SMU_SMN_WRITE; tx.kind++)
        assert(transaction_ioctl(&file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -EPERM);
    assert(legacy_command_store(&op, sizeof(op), MAILBOX_TYPE_MP1) == -EPERM);
    assert(legacy_command_show(NULL, NULL, (char *)request) == -EPERM);
    assert(smu_args_store(NULL, NULL, (char *)&args, sizeof(args)) == -EPERM);
    assert(smu_args_show(NULL, NULL, (char *)&args) == -EPERM);
    assert(smn_store(NULL, NULL, (char *)request, sizeof(request[0])) == -EPERM);
    assert(smn_store(NULL, NULL, (char *)request, sizeof(request)) == -EPERM);
    assert(smn_show(NULL, NULL, (char *)request) == -EPERM);
    assert(pci_accesses == before);
}

int main(void) {
    unsigned char table[PM_TABLE_MAX_SIZE];
    size_t len = sizeof(table);
    pthread_t workers[2];
    smu_req_args_t args = {.args = {3, 5}};
    unsigned int address = 12, write_pair[] = {40, 2};
    char legacy_payload[] = {0, 1, 0, 0, 0};
    u32 legacy_status;
    struct kernel_param param = {&smu_timeout_attempts};

    /* A failed transfer must not make an immediate retry look fresh, and a retry must wait out the
     * backoff without reaching the SMU again. */
    g_smu.codename = CODENAME_CASTLEPEAK;
    transfer_status = SMU_Return_Failed;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_Failed);
    assert(transfers == 1 && len == 0x518);
    transfer_status = SMU_Return_OK;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_Failed && transfers == 1);
    jiffies += 250;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK && transfers == 2);
    assert(g_smu.pm_fail_count == 0);

    /* Readers inside the refresh interval share one transfer. */
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK && transfers == 2);
    jiffies += 51;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK && transfers == 3);

    /* Consecutive failures double the wait up to the cap, and a success clears it. */
    transfer_status = SMU_Return_Failed;
    for (unsigned int wait = 250, i = 0; i < 10; i++, wait = wait * 2 > 30000 ? 30000 : wait * 2) {
        jiffies += 60;
        if (i)
            jiffies += 30000;
        assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_Failed);
        assert(g_smu.pm_retry_after == jiffies + wait);
        jiffies += wait - 1;
        assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_Failed);
    }
    assert(g_smu.pm_fail_count == 10 && transfers == 13);
    transfer_status = SMU_Return_OK;
    jiffies += 30000;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK && g_smu.pm_fail_count == 0);

    g_smu.pm_dram_map_size_alt = 4;
    g_smu.pm_dram_base_alt = 0x2000;
    g_smu.pm_table_virt_addr = NULL;
    jiffies += 60;
    fail_secondary = true;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_Failed);
    fail_secondary = false;
    jiffies += 250;
    fail_secondary_map = true;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_MappedError);
    assert(!g_smu.pm_table_virt_addr && unmaps == 1);
    fail_secondary_map = false;
    memset(dram + 0x1000, 0xa5, 4);
    secondary_transfers = 0;
    jiffies += 60;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK && secondary_transfers == 1);
    assert(memcmp(table + len - 4, dram + 0x1000, 4) == 0);
    g_smu.pm_dram_map_size_alt = g_smu.pm_dram_map_size;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_InsufficientSize);

    /* Invalidation forgets the mappings, sizes and failure history. */
    g_smu.pm_fail_count = 3;
    g_smu.pm_retry_after = jiffies + 1000;
    unmaps = 0;
    smu_pm_invalidate();
    assert(unmaps == 2 && !g_smu.pm_table_virt_addr && !g_smu.pm_table_virt_addr_alt);
    assert(!g_smu.pm_dram_base && !g_smu.pm_dram_base_alt && !g_smu.pm_dram_map_size &&
           !g_smu.pm_dram_map_size_alt && !g_smu.pm_transfer_ok);
    assert(!g_smu.pm_fail_count && !g_smu.pm_retry_after && g_smu.codename == CODENAME_CASTLEPEAK);
    len = sizeof(table);
    transfers = 0;
    assert(smu_read_pm_table(NULL, table, &len) == SMU_Return_OK && transfers == 1 && len == 0x518);

    g_smu.addr_mp1_mb_rsp = MAILBOX_BASE + 32;
    g_smu.addr_mp1_mb_cmd = MAILBOX_BASE + 4;
    g_smu.addr_mp1_mb_args = MAILBOX_BASE + 8;
    registers[8] = SMU_Return_Failed;
    fail_write_address = MAILBOX_BASE + 24;
    assert(smu_send_command(NULL, 1, &args, MAILBOX_TYPE_MP1) == SMU_Return_PCIFailed);
    assert(registers[8] == SMU_Return_Failed && registers[1] == 0);
    fail_write_address = MAILBOX_BASE + 4;
    assert(smu_send_command(NULL, 1, &args, MAILBOX_TYPE_MP1) == SMU_Return_PCIFailed);
    assert(registers[8] == SMU_Return_Failed && registers[1] == 0);
    fail_write_address = 0;
    hold_response = true;
    assert(smu_send_command(NULL, 1, &args, MAILBOX_TYPE_MP1) == SMU_Return_CommandTimeout);
    assert(registers[8] == 0 && registers[1] == 1);
    hold_response = false;

    /* All ones is a dead bus: before the command nothing is written, after it nothing is trusted. */
    registers[8] = 0xFFFFFFFFu;
    registers[1] = 0;
    assert(smu_send_command(NULL, 1, &args, MAILBOX_TYPE_MP1) == SMU_Return_PCIFailed);
    assert(registers[8] == 0xFFFFFFFFu && registers[1] == 0);
    registers[8] = SMU_Return_OK;
    response = 0xFFFFFFFFu;
    assert(smu_send_command(NULL, 1, &args, MAILBOX_TYPE_MP1) == SMU_Return_PCIFailed);
    response = SMU_Return_OK;
    registers[8] = SMU_Return_OK;
    check_smn_lock = true;
    assert(smu_write_address(NULL, MAILBOX_BASE + 32, SMU_Return_OK) == SMU_Return_OK);
    check_smn_lock = false;
    assert(args.args[0] == 3 && args.args[1] == 5);
    fail_pci = true;
    assert(smn_store(NULL, NULL, (char *)&address, sizeof(address)) == -EIO);
    assert(smn_show(NULL, NULL, (char *)&address) == -EIO);
    assert(smn_store(NULL, NULL, (char *)write_pair, sizeof(write_pair)) == -EIO);
    fail_pci = false;
    assert(legacy_command_store(legacy_payload + 1, 4, MAILBOX_TYPE_MP1) == -ENODATA);
    assert(smu_args_store(NULL, NULL, (char *)&args, sizeof(args) - 1) == -EINVAL);
    assert(smu_args_store(NULL, NULL, (char *)&args, sizeof(args)) == sizeof(args));
    assert(legacy_command_show(NULL, NULL, (char *)&legacy_status) == -ENODATA);
    current = &second_process;
    assert(smu_args_show(NULL, NULL, (char *)&args) == -EAGAIN);
    assert(smu_args_store(NULL, NULL, (char *)&args, sizeof(args)) == sizeof(args));
    assert(first_process.refs == 1 && second_process.refs == 1);
    current = &first_process;
    assert(legacy_command_store(legacy_payload + 1, 4, MAILBOX_TYPE_MP1) == -EBUSY);
    assert(smu_args_show(NULL, NULL, (char *)&args) == -EAGAIN);
    assert(smu_args_store(NULL, NULL, (char *)&args, sizeof(args)) == sizeof(args));
    assert(legacy_command_store(legacy_payload, 2, MAILBOX_TYPE_MP1) == -EINVAL);
    assert(legacy_command_store(legacy_payload + 1, 4, MAILBOX_TYPE_MP1) == 4);
    assert(legacy_command_show(NULL, NULL, (char *)&legacy_status) == sizeof(legacy_status));
    assert(legacy_status == SMU_Return_OK && g_driver.smu_args.args[0] == 4);
    assert(legacy_command_store(legacy_payload + 1, 4, MAILBOX_TYPE_MP1) == -ENODATA);
    assert(smn_store(NULL, NULL, (char *)&address, sizeof(address)) == sizeof(address));
    current = &second_process;
    assert(legacy_command_show(NULL, NULL, (char *)&legacy_status) == -EAGAIN);
    assert(smn_show(NULL, NULL, (char *)&legacy_status) == -EAGAIN);
    assert(smn_store(NULL, NULL, (char *)&address, sizeof(address)) == sizeof(address));
    assert(smn_show(NULL, NULL, (char *)&legacy_status) == sizeof(legacy_status));
    current = &first_process;
    assert(smn_show(NULL, NULL, (char *)&legacy_status) == -EAGAIN);
    lockdown = true;
    check_raw_access_denied();
    lockdown = false;
    rawio = false;
    check_raw_access_denied();
    rawio = true;
    clear_legacy_owners();
    assert(first_process.refs == 0 && second_process.refs == 0);
    assert(smn_show(NULL, NULL, (char *)&legacy_status) == -ENODATA);
    assert(legacy_command_show(NULL, NULL, (char *)&legacy_status) == -ENODATA);
    assert(smu_args_show(NULL, NULL, (char *)&args) == -ENODATA);
    assert(pthread_create(&workers[0], NULL, send_transactions, (void *)10) == 0);
    assert(pthread_create(&workers[1], NULL, send_transactions, (void *)400) == 0);
    for (int i = 0; i < 2; i++)
        assert(pthread_join(workers[i], NULL) == 0);

    assert(set_timeout_attempts("0", &param) == 0 && smu_timeout_attempts == SMU_RETRIES_MIN);
    assert(set_timeout_attempts("99999", &param) == 0 && smu_timeout_attempts == SMU_RETRIES_MAX);
    assert(set_timeout_attempts("bad", &param) == -EINVAL);
    assert(smu_timeout_attempts == SMU_RETRIES_MAX);
}
