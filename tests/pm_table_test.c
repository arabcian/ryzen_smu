#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <sys/types.h>

typedef long long loff_t;
struct kernfs_open_file { void *priv; };
struct seq_file { void *private; };
struct file { void *private_data; };
struct kobject { int unused; };
struct bin_attribute { int unused; };
#define BIN_ATTR_CONST const
#define PM_TABLE_MAX_SIZE 8192
#define HZ 1000
#define time_after_eq(a, b) ((a) >= (b))
#define time_before(a, b) ((a) < (b))
#define SMU_Return_OK 1
#define SMU_Return_Failed 0xFF
typedef unsigned int u32;
#define DEFINE_MUTEX(name) int name
#define PM_REFRESH_MIN_MS 50
#define msecs_to_jiffies(ms) (ms)
static unsigned long jiffies = 10;
#define mutex_lock(p) ((void)(p))
#define mutex_unlock(p) ((void)(p))
#define smu_lock_hardware() ((void)0)
#define smu_unlock_hardware() ((void)0)

static unsigned char pm_table[PM_TABLE_MAX_SIZE];
static struct {
    void *device;
    unsigned char *pm_table;
    size_t pm_table_read_size;
    u32 pm_table_version;
} g_driver = { NULL, pm_table, PM_TABLE_MAX_SIZE, 0 };
static int generation;
static unsigned int invalidations, table_reads;
static u32 firmware_version = 7;
static size_t firmware_size = PM_TABLE_MAX_SIZE;
static int firmware_status = SMU_Return_OK;

static int smu_read_pm_table(void *device, unsigned char *buf, size_t *len) {
    (void)device;
    table_reads++;
    if (firmware_status != SMU_Return_OK)
        return firmware_status;
    *len = firmware_size;
    memset(buf, 'A' + generation++, *len);
    return SMU_Return_OK;
}

static void smu_pm_invalidate(void) { invalidations++; }

static int smu_get_pm_table_version(void *device, u32 *version) {
    (void)device;
    *version = firmware_version;
    return SMU_Return_OK;
}

/* The production read callback and its state are extracted by test_userspace.py. */
#include "pm_table_callback.inc"

int main(void) {
    struct kernfs_open_file first_state = { 0 }, suffix_state = { 0 }, next_state = { 0 };
    struct seq_file first_seq = { &first_state }, suffix_seq = { &suffix_state }, next_seq = { &next_state };
    struct file first = { &first_seq }, suffix = { &suffix_seq }, next = { &next_seq };
    char prefix[4096], tail[4096], tmp[4096];
    struct kernfs_open_file late_state = { 0 };
    struct seq_file late_seq = { &late_state };
    struct file late = { &late_seq };

    /* A suffix-only reader must not finish the first reader's pass. */
    assert(pm_table_read(&first, NULL, NULL, prefix, 0, sizeof prefix) == 4096);
    assert(pm_table_read(&suffix, NULL, NULL, tmp, 4096, sizeof tmp) == 4096);
    assert(pm_table_read(&next, NULL, NULL, tmp, 0, sizeof tmp) == 4096);
    assert(pm_table_read(&first, NULL, NULL, tail, 4096, sizeof tail) == 4096);
    assert(prefix[0] == tail[0]);

    /* After another reader refreshes, the old reader must restart. */
    jiffies += HZ;
    assert(pm_table_read(&first, NULL, NULL, prefix, 0, sizeof prefix) == 4096);
    jiffies += HZ;
    assert(pm_table_read(&next, NULL, NULL, tmp, 0, sizeof tmp) == 4096);
    assert(tmp[0] != prefix[0]);
    assert(pm_table_read(&first, NULL, NULL, tail, 4096, sizeof tail) == -EAGAIN);
    assert(pm_table_read(&first, NULL, NULL, tail, 4096, sizeof tail) == -EAGAIN);
    assert(pm_table_read(&first, NULL, NULL, prefix, 0, sizeof prefix) == 4096);
    assert(pm_table_read(&first, NULL, NULL, tail, 4096, sizeof tail) == 4096);
    assert(prefix[0] == tail[0]);

    /* A new reader gets a fresh sample once the sampling interval expires. */
    assert(pm_table_read(&next, NULL, NULL, tail, 4096, sizeof tail) == 4096);
    g_driver.pm_table_read_size = sizeof prefix;
    assert(pm_table_read(&first, NULL, NULL, prefix, 0, sizeof prefix) == 4096);
    assert(pm_table_read(&next, NULL, NULL, tmp, 0, sizeof tmp) == 4096);
    assert(prefix[0] == tmp[0]);
    jiffies += PM_REFRESH_MIN_MS;
    assert(pm_table_read(&next, NULL, NULL, tmp, 0, sizeof tmp) == 4096);
    assert(prefix[0] != tmp[0]);

    /* A read that starts past offset 0 gets a fresh sample when no pass is in flight. */
    jiffies += 2 * HZ;
    g_driver.pm_table_read_size = 2 * sizeof prefix;
    table_reads = 0;
    assert(pm_table_read(&late, NULL, NULL, tmp, 4096, sizeof tmp) == 4096);
    assert(table_reads == 1);
    assert(pm_table_read(&next, NULL, NULL, prefix, 0, sizeof prefix) == 4096);
    assert(pm_table_read(&next, NULL, NULL, tail, 4096, sizeof tail) == 4096);

    /* After resume the table is re-checked before it is served again. */
    pm_table_stale = true;
    g_driver.pm_table_version = 7;
    jiffies += 2 * HZ;
    invalidations = table_reads = 0;
    firmware_version = 8;
    assert(pm_table_read(&first, NULL, NULL, prefix, 0, sizeof prefix) == -EIO);
    assert(pm_table_stale && invalidations == 2 && table_reads == 0);
    /* A failed check isn't repeated at once... */
    firmware_version = 7;
    assert(pm_table_read(&first, NULL, NULL, prefix, 0, sizeof prefix) == -EIO);
    assert(table_reads == 0);
    /* ...and a changed size is refused as well. */
    jiffies += HZ;
    firmware_size = sizeof prefix;
    assert(pm_table_read(&first, NULL, NULL, prefix, 0, sizeof prefix) == -EIO);
    assert(pm_table_stale && table_reads == 1);
    jiffies += HZ;
    firmware_size = 2 * sizeof prefix;
    assert(pm_table_read(&first, NULL, NULL, prefix, 0, sizeof prefix) == 4096);
    assert(!pm_table_stale && table_reads == 2);
}
