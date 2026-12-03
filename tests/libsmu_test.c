#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>
#include "libsmu.h"
#include "../ryzen_smu_ioctl.h"

static int pm_fd = -1;
static unsigned int stale_reads;
static int legacy_fail_fd = -1;

int __wrap_ioctl(int fd, unsigned long op, ...) {
    assert(fd >= 0);
    assert(op == RYZEN_SMU_TRANSACTION && sizeof(struct ryzen_smu_transaction) == 36);
    va_list ap;
    va_start(ap, op);
    struct ryzen_smu_transaction *tx = va_arg(ap, struct ryzen_smu_transaction *);
    va_end(ap);
    switch (tx->kind) {
    case RYZEN_SMU_MP1:
        assert(tx->selector == 1 && tx->args[0] == 3);
        tx->args[0]++;
        tx->status = SMU_Return_OK;
        break;
    case RYZEN_SMU_SMN_READ:
        assert(tx->selector == 8);
        tx->args[0] = 123;
        tx->status = SMU_Return_OK;
        break;
    case RYZEN_SMU_SMN_WRITE:
        assert(tx->selector == 8 && tx->args[0] == 123);
        tx->status = SMU_Return_PCIFailed;
        break;
    default:
        assert(0);
    }
    return 0;
}

ssize_t __real_read(int fd, void *buf, size_t count);

ssize_t __wrap_read(int fd, void *buf, size_t count) {
    if (fd == legacy_fail_fd) {
        unsigned int status = SMU_Return_PCIFailed;
        assert(count == sizeof(status));
        memcpy(buf, &status, count);
        return count;
    }
    if (fd != pm_fd || stale_reads == 0)
        return __real_read(fd, buf, count);

    if (lseek(fd, 0, SEEK_CUR) == 0) {
        ssize_t n = __real_read(fd, buf, count / 2);
        assert(n > 0);
        memset(buf, 'A', n);
        return n;
    }

    stale_reads--;
    errno = EAGAIN;
    return -1;
}

static int open_descriptors(void) {
    int count = 0;
    for (int fd = 0; fd < 64; ++fd)
        count += fcntl(fd, F_GETFD) != -1;
    return count;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const char *test = argv[1];
    if (strcmp(test, "fd-zero") == 0)
        close(STDIN_FILENO);

    int before = open_descriptors();
    smu_obj_t object;
    smu_return_val result = smu_init(&object);
    if (strcmp(test, "incomplete") == 0)
        assert(result == SMU_Return_RWError);
    else if (strcmp(test, "unsupported") == 0)
        assert(result == SMU_Return_DriverVersion);
    else if (strcmp(test, "malformed") == 0)
        assert(result == SMU_Return_DriverVersion);
    else
        assert(result == SMU_Return_OK);

    if (strcmp(test, "fd-zero") == 0) {
        /* The temporary directory descriptor held fd 0 during init. */
        assert(dup2(object.fd_smn, STDIN_FILENO) == STDIN_FILENO);
        close(object.fd_smn);
        object.fd_smn = STDIN_FILENO;
        assert(fcntl(object.fd_smn, F_GETFD) != -1);
    }

    if (strcmp(test, "transaction") == 0) {
        /* Replacing the pathname must not redirect the existing object. */
        assert(unlink("transaction") == 0);
        struct stat pinned;
        assert(fstat(object.fd_transaction, &pinned) == 0 && pinned.st_nlink == 0);
        smu_arg_t args = {.args = {3}};
        unsigned int value = 0;
        assert(smu_send_command(&object, 1, &args, SMU_TYPE_MP1) == SMU_Return_OK);
        assert(args.args[0] == 4);
        assert(smu_read_smn_addr(&object, 8, &value) == SMU_Return_OK && value == 123);
        assert(smu_write_smn_addr(&object, 8, value) == SMU_Return_PCIFailed);
    }
    if (strcmp(test, "legacy-smn") == 0) {
        legacy_fail_fd = object.fd_smn;
        assert(smu_write_smn_addr(&object, 8, 123) == SMU_Return_PCIFailed);
    }
    if (strcmp(test, "short-firmware") == 0) {
        /* The text lives in the object, not in storage shared between objects. */
        assert(strcmp(smu_get_fw_version(&object), "5") == 0);
        assert(smu_get_fw_version(&object) == object.fw_version);
    }
    if (strcmp(test, "shimada") == 0)
        assert(strcmp(smu_codename_to_str(&object), "Shimada Peak") == 0);
    if (strcmp(test, "chagall") == 0)
        assert(strcmp(smu_codename_to_str(&object), "Chagall") == 0);
    if (strcmp(test, "unversioned") == 0) {
        unsigned char table[8192];
        assert(smu_pm_tables_supported(&object) && object.pm_table_version == 0);
        assert(smu_read_pm_table(&object, table, sizeof table) == SMU_Return_OK);
        assert(table[sizeof table - 1] == 'B');
    }

    if (strcmp(test, "pm-restart") == 0) {
        unsigned char table[8192];
        pm_fd = object.fd_pm_table;
        assert(pm_fd >= 0);

        stale_reads = 1;
        assert(smu_read_pm_table(&object, table, sizeof table) == SMU_Return_OK);
        for (size_t i = 0; i < sizeof table; ++i)
            assert(table[i] == 'B');

        stale_reads = 4;
        assert(smu_read_pm_table(&object, table, sizeof table) == SMU_Return_RWError);
        assert(stale_reads == 1);
    }

    smu_free(&object);
    assert(open_descriptors() == before);
    return 0;
}
