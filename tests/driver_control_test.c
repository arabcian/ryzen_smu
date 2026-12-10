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
typedef uint16_t umode_t;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
struct pci_dev { int unused; };
struct pid { unsigned int refs; bool exited; };
#define GFP_KERNEL 0
#define PIDTYPE_PID 0
#define rcu_read_lock() ((void)0)
#define rcu_read_unlock() ((void)0)
#define kzalloc(size, flags) calloc(1, size)
#define kfree free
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
#define KERNEL_VERSION(a, b, c) (((a) << 16) | ((b) << 8) | (c))
#define LINUX_VERSION_CODE KERNEL_VERSION(6, 12, 0)
#define CAP_SYS_RAWIO 17
#define CAP_SYS_ADMIN 21
#ifndef fallthrough
#define fallthrough do {} while (0)
#endif
#define LOCKDOWN_PCI_ACCESS 1
#define pr_debug(...)
#define pr_info(...)
#define pr_warn(...)
#define pr_err(...)
#define pr_warn_ratelimited(...)
#define udelay(n) ((void)(n))
static void mock_sleep(unsigned int ms);
#define msleep(n) mock_sleep(n)
#define lockdep_assert_held(lock) ((void)(lock))
#define mutex_lock pthread_mutex_lock
#define mutex_unlock pthread_mutex_unlock
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, x) ((v) = (x))
#define clamp(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define msecs_to_jiffies(n) (n)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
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
static const enum smu_return_val *transfer_seq;
static size_t transfer_seq_len, transfer_seq_idx;
static bool fail_pci;
static u32 fail_write_address;
static bool hold_response;
static u32 response = SMU_Return_OK;
static bool check_smn_lock;
static bool rawio = true, lockdown, is_admin = true;
static unsigned int pci_accesses;
static struct pid first_process, second_process;
static _Thread_local struct pid *current;
#define MAILBOX_BASE 0x03B10000
static u32 registers[16];
unsigned int smu_timeout_attempts = 8;
static pthread_mutex_t amd_smu_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t smu_hardware_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t transaction_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t legacy_command_mutex = PTHREAD_MUTEX_INITIALIZER;
static unsigned long transaction_generation = 1;
static bool transaction_ready = true;
static struct {
    struct pci_dev *device;
} g_driver;

static bool capable(int capability) {
    assert(capability == CAP_SYS_RAWIO || capability == CAP_SYS_ADMIN);
    return capability == CAP_SYS_ADMIN ? is_admin : rawio;
}

static int security_locked_down(int reason) {
    assert(reason == LOCKDOWN_PCI_ACCESS);
    return lockdown ? -EPERM : 0;
}

static struct pid *pid_task(struct pid *pid, int type) {
    return pid->exited ? NULL : pid;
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
        if (offset / 4 >= ARRAY_SIZE(registers)) {
            *value = addr;
            return 0;
        }
        *value = registers[offset / 4];
        return 0;
    }
    if (addr == fail_write_address || (fail_pci && addr == 40))
        return -EIO;
    if (check_smn_lock && addr >= MAILBOX_BASE)
        assert(pthread_mutex_trylock(&amd_smu_mutex) == EBUSY);
    if (offset / 4 >= ARRAY_SIZE(registers))
        return 0;
    registers[offset / 4] = *value;
    if (addr == MAILBOX_BASE + 4 && !hold_response) {
        registers[8] = response;
        registers[2]++;
    }
    return 0;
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
enum smu_processor_codename smu_get_codename(void) { return g_smu.codename; }

static unsigned int pm_retry_sleep_ms;

static void mock_sleep(unsigned int ms) {
    assert(pthread_mutex_trylock(&smu_hardware_mutex) == 0);
    pthread_mutex_unlock(&smu_hardware_mutex);
    pm_retry_sleep_ms += ms;
}

static enum smu_return_val read_pm_table(unsigned char *table, size_t *len) {
    enum smu_return_val ret;

    smu_lock_hardware();
    ret = smu_read_pm_table(NULL, table, len);
    smu_unlock_hardware();
    return ret;
}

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

static pthread_barrier_t legacy_round;

static void *send_legacy_transactions(void *arg) {
    u32 slot = (uintptr_t)arg;
    u32 op = 1;
    struct pid pid = {0};

    current = &pid;
    for (u32 i = 0; i < 40; ++i) {
        u32 input = slot * 100 + i;
        smu_req_args_t args = {.args = {input}};
        u32 status;

        assert(smu_args_store(NULL, NULL, (char *)&args, sizeof(args)) == sizeof(args));
        pthread_barrier_wait(&legacy_round);
        assert(legacy_command_store((char *)&op, sizeof(op), MAILBOX_TYPE_MP1) == sizeof(op));
        pthread_barrier_wait(&legacy_round);
        assert(legacy_command_show(NULL, NULL, (char *)&status) == sizeof(status));
        assert(status == SMU_Return_OK);
        assert(smu_args_show(NULL, NULL, (char *)&args) == sizeof(args));
        assert(args.args[0] == input + 1);
    }

    pthread_barrier_wait(&legacy_round);
    /* Keep the synthetic pid alive until both workers have finished. */
    if (slot == 0)
        clear_legacy_clients();
    pthread_barrier_wait(&legacy_round);
    assert(pid.refs == 0);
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

    current = &first_process;

    /* A failed transfer must not make an immediate retry look fresh, and a retry must wait out the
     * backoff without reaching the SMU again. */
    g_smu.codename = CODENAME_CASTLEPEAK;
    transfer_status = SMU_Return_Failed;
    assert(read_pm_table(table, &len) == SMU_Return_Failed);
    assert(transfers == 1 && len == 0x518);
    /* Undersized buffer returns SMU_Return_InsufficientSize with valid cached pm_table_version. */
    {
        size_t small_len = 16;
        assert(smu_read_pm_table(NULL, table, &small_len) == SMU_Return_InsufficientSize);
        assert(small_len == 0x518);
    }
    transfer_status = SMU_Return_OK;
    assert(read_pm_table(table, &len) == SMU_Return_Failed && transfers == 1);
    jiffies += 250;
    assert(read_pm_table(table, &len) == SMU_Return_OK && transfers == 2);
    assert(g_smu.pm_fail_count == 0);

    /* Readers inside the refresh interval share one transfer. */
    assert(read_pm_table(table, &len) == SMU_Return_OK && transfers == 2);
    jiffies += 51;
    assert(read_pm_table(table, &len) == SMU_Return_OK && transfers == 3);

    /* Consecutive failures double the wait up to the cap, and a success clears it. */
    transfer_status = SMU_Return_Failed;
    for (unsigned int wait = 250, i = 0; i < 10; i++, wait = wait * 2 > 30000 ? 30000 : wait * 2) {
        jiffies += 60;
        if (i)
            jiffies += 30000;
        assert(read_pm_table(table, &len) == SMU_Return_Failed);
        assert(g_smu.pm_retry_after == jiffies + wait);
        jiffies += wait - 1;
        assert(read_pm_table(table, &len) == SMU_Return_Failed);
    }
    assert(g_smu.pm_fail_count == 10 && transfers == 13);
    transfer_status = SMU_Return_OK;
    jiffies += 30000;
    assert(read_pm_table(table, &len) == SMU_Return_OK && g_smu.pm_fail_count == 0);

    g_smu.pm_dram_map_size_alt = 4;
    g_smu.pm_dram_base_alt = 0x2000;
    g_smu.pm_table_virt_addr = NULL;
    jiffies += 60;
    fail_secondary = true;
    assert(read_pm_table(table, &len) == SMU_Return_Failed);
    fail_secondary = false;
    jiffies += 250;
    fail_secondary_map = true;
    assert(read_pm_table(table, &len) == SMU_Return_MappedError);
    assert(!g_smu.pm_table_virt_addr && unmaps == 1);
    fail_secondary_map = false;
    memset(dram + 0x1000, 0xa5, 4);
    secondary_transfers = 0;
    jiffies += 60;
    assert(read_pm_table(table, &len) == SMU_Return_OK && secondary_transfers == 1);
    assert(memcmp(table + len - 4, dram + 0x1000, 4) == 0);
    g_smu.pm_dram_map_size_alt = g_smu.pm_dram_map_size;
    assert(read_pm_table(table, &len) == SMU_Return_InsufficientSize);

    g_smu.pm_dram_map_size_alt = 4;
    jiffies += 60;
    transfer_status = SMU_Return_CmdRejectedPrereq;
    unsigned int before_retries = transfers;
    assert(read_pm_table(table, &len) == SMU_Return_CmdRejectedPrereq);
    assert(transfers == before_retries + 5 && pm_retry_sleep_ms == 635);
    transfer_status = SMU_Return_OK;

    /* Busy, Timeout and Prereq are transient: retry all three. */
    {
        static const enum smu_return_val recover_seq[] = {
            SMU_Return_CmdRejectedBusy, SMU_Return_CommandTimeout,
            SMU_Return_CmdRejectedPrereq, SMU_Return_OK,
        };
        unsigned int before = transfers;
        g_smu.pm_dram_map_size_alt = 0;
        jiffies += 60;
        transfer_seq = recover_seq;
        transfer_seq_len = ARRAY_SIZE(recover_seq);
        transfer_seq_idx = 0;
        assert(read_pm_table(table, &len) == SMU_Return_OK);
        assert(transfers - before == 4);
        transfer_seq = NULL;
    }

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
    assert(read_pm_table(table, &len) == SMU_Return_OK && transfers == 1 && len == 0x518);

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
    assert(smu_args_show(NULL, NULL, (char *)&args) == -ENODATA);
    smu_req_args_t other_args = {.args = {30, 50}};
    assert(smu_args_store(NULL, NULL, (char *)&other_args, sizeof(other_args)) == sizeof(other_args));
    assert(first_process.refs == 1 && second_process.refs == 1);
    current = &first_process;
    assert(legacy_command_store(legacy_payload, 2, MAILBOX_TYPE_MP1) == -EINVAL);
    assert(legacy_command_store(legacy_payload + 1, 4, MAILBOX_TYPE_MP1) == 4);
    assert(legacy_command_show(NULL, NULL, (char *)&legacy_status) == sizeof(legacy_status));
    assert(legacy_status == SMU_Return_OK);
    assert(smu_args_show(NULL, NULL, (char *)&args) == sizeof(args));
    assert(args.args[0] == 4);
    assert(legacy_command_store(legacy_payload + 1, 4, MAILBOX_TYPE_MP1) == -ENODATA);

    assert(smn_store(NULL, NULL, (char *)&address, sizeof(address)) == sizeof(address));
    u32 first_result;
    assert(smn_show(NULL, NULL, (char *)&first_result) == sizeof(first_result));
    current = &second_process;
    assert(legacy_command_show(NULL, NULL, (char *)&legacy_status) == -ENODATA);
    assert(smn_show(NULL, NULL, (char *)&legacy_status) == -ENODATA);
    assert(legacy_command_store(legacy_payload + 1, 4, MAILBOX_TYPE_MP1) == 4);
    assert(smu_args_show(NULL, NULL, (char *)&other_args) == sizeof(other_args));
    assert(other_args.args[0] == 31);
    assert(smn_store(NULL, NULL, (char *)write_pair, sizeof(write_pair)) == sizeof(write_pair));
    assert(smn_show(NULL, NULL, (char *)&legacy_status) == sizeof(legacy_status));
    current = &first_process;
    assert(smn_show(NULL, NULL, (char *)&legacy_status) == sizeof(legacy_status));
    assert(legacy_status == first_result);

    second_process.exited = true;
    struct pid newcomer = {0};
    current = &newcomer;
    assert(smu_args_store(NULL, NULL, (char *)&args, sizeof(args)) == sizeof(args));
    assert(newcomer.refs == 1 && second_process.refs == 0);
    current = &first_process;
    lockdown = true;
    check_raw_access_denied();
    lockdown = false;
    rawio = false;
    check_raw_access_denied();
    rawio = true;
    clear_legacy_clients();
    assert(first_process.refs == 0 && second_process.refs == 0 && newcomer.refs == 0);
    assert(smn_show(NULL, NULL, (char *)&legacy_status) == -ENODATA);
    assert(legacy_command_show(NULL, NULL, (char *)&legacy_status) == -ENODATA);
    assert(smu_args_show(NULL, NULL, (char *)&args) == -ENODATA);
    assert(pthread_create(&workers[0], NULL, send_transactions, (void *)10) == 0);
    assert(pthread_create(&workers[1], NULL, send_transactions, (void *)400) == 0);
    for (int i = 0; i < 2; i++)
        assert(pthread_join(workers[i], NULL) == 0);

    assert(pthread_barrier_init(&legacy_round, NULL, 2) == 0);
    for (uintptr_t i = 0; i < 2; ++i)
        assert(pthread_create(&workers[i], NULL, send_legacy_transactions, (void *)i) == 0);
    for (int i = 0; i < 2; ++i)
        assert(pthread_join(workers[i], NULL) == 0);
    assert(pthread_barrier_destroy(&legacy_round) == 0);

    struct file old_file = { FMODE_WRITE, (void *)1 };
    struct ryzen_smu_transaction tx = {.kind = RYZEN_SMU_MP1, .selector = 1, .args = {23}};
    transaction_ready = false;
    assert(transaction_ioctl(&old_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -ENODEV);
    transaction_generation++;
    transaction_ready = true;
    struct file new_file = { FMODE_WRITE, (void *)transaction_generation };
    assert(transaction_ioctl(&old_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == -ENODEV);
    assert(transaction_ioctl(&new_file, RYZEN_SMU_TRANSACTION, (unsigned long)&tx) == 0);
    assert(tx.status == SMU_Return_OK && tx.args[0] == 24);

    assert(set_timeout_attempts("0", &param) == 0 && smu_timeout_attempts == SMU_RETRIES_MIN);
    assert(set_timeout_attempts("99999", &param) == 0 && smu_timeout_attempts == SMU_RETRIES_MAX);
    assert(set_timeout_attempts("bad", &param) == -EINVAL);
    assert(smu_timeout_attempts == SMU_RETRIES_MAX);

    /* Unprivileged O_RDONLY ioctl allows only verified per-codename getters. */
    {
        struct file ro_file = { FMODE_READ, (void *)transaction_generation };
        struct file rw_file = { FMODE_READ | FMODE_WRITE, (void *)transaction_generation };
        struct ryzen_smu_transaction tx;

        is_admin = false;
        g_smu.addr_rsmu_mb_rsp = g_smu.addr_mp1_mb_rsp;
        g_smu.addr_rsmu_mb_cmd = g_smu.addr_mp1_mb_cmd;
        g_smu.addr_rsmu_mb_args = g_smu.addr_mp1_mb_args;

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
