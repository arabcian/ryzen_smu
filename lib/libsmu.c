/**
 * Ryzen SMU Userspace Library
 * Copyright (C) 2020 Leonardo Gates <leogatesx9r@protonmail.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 **/

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/ioctl.h>

#include "libsmu.h"
#include "../ryzen_smu_ioctl.h"

#define DRIVER_CLASS_PATH               "/sys/kernel/ryzen_smu_drv/"
#define TRANSACTION_PATH                "/dev/ryzen_smu"

#define DRIVER_VERSION_PATH             "drv_version"
#define VERSION_PATH                    "version"
#define IF_VERSION_PATH                 "mp1_if_version"
#define CODENAME_PATH                   "codename"

#define SMN_PATH                        "smn"
#define SMU_ARG_PATH                    "smu_args"
#define RSMU_CMD_PATH                   "rsmu_cmd"
#define MP1_SMU_CMD_PATH                "mp1_smu_cmd"
#define HSMP_SMU_CMD_PATH               "hsmp_smu_cmd"

#define PM_VERSION_PATH                 "pm_table_version"
#define PM_SIZE_PATH                    "pm_table_size"
#define PM_PATH                         "pm_table"

/* Maximum driver version length defined as "255.255.255\n" */
#define LIBSMU_MAX_DRIVER_VERSION_LEN   12

/* Maximum is defined as: "255.255.255.255\n" */
#define LIBSMU_MAX_SMU_VERSION_LEN      16

static pthread_mutex_t legacy_smn_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t legacy_command_lock = PTHREAD_MUTEX_INITIALIZER;

static int try_open_path(int directory, const char* pathname, int mode, int* fd) {
    *fd = openat(directory, pathname, mode | O_CLOEXEC);
    return *fd >= 0;
}

static void close_descriptors(smu_obj_t* obj) {
    int *fds[] = {
        &obj->fd_smn, &obj->fd_rsmu_cmd, &obj->fd_mp1_smu_cmd,
        &obj->fd_hsmp_smu_cmd, &obj->fd_smu_args, &obj->fd_pm_table, &obj->fd_transaction,
    };
    int saved_errno = errno;

    for (size_t i = 0; i < sizeof(fds) / sizeof(fds[0]); ++i) {
        if (*fds[i] >= 0) {
            close(*fds[i]);
            *fds[i] = -1;
        }
    }
    errno = saved_errno;
}

static smu_return_val smu_init_parse(smu_obj_t* obj, int directory) {
    unsigned int ver_maj, ver_min, ver_rev, ver_alt;
    int len, i, c, version_end;
    char rd_buf[1024];
    int tmp_fd, ret;

    memset(rd_buf, 0, sizeof(rd_buf));

    // Verify the driver version is expected.
    if (!try_open_path(directory, DRIVER_VERSION_PATH, O_RDONLY, &tmp_fd))
        return SMU_Return_DriverNotPresent;

    ret = read(tmp_fd, rd_buf, LIBSMU_MAX_DRIVER_VERSION_LEN);
    close(tmp_fd);

    if (ret <= 0)
        return SMU_Return_RWError;

    rd_buf[ret] = '\0';
    if (sscanf(rd_buf, "%u.%u.%u%n", &ver_maj, &ver_min, &ver_rev, &version_end) != 3 ||
        strcmp(rd_buf + version_end, "\n") != 0 ||
        ver_maj != 0 || ver_rev > 255 ||
        ((ver_min < 2 || ver_min > 4) && !(ver_min == 1 && ver_rev == 7)))
        return SMU_Return_DriverVersion;

    obj->driver_version = ver_maj << 16 | ver_min << 8 | ver_rev;

    // The version of the SMU **MUST** be present.
    if (!try_open_path(directory, VERSION_PATH, O_RDONLY, &tmp_fd))
        return SMU_Return_DriverNotPresent;

    ret = read(tmp_fd, rd_buf, LIBSMU_MAX_SMU_VERSION_LEN);
    close(tmp_fd);

    if (ret <= 0)
        return SMU_Return_RWError;

    rd_buf[ret] = '\0';
    len = strlen(rd_buf);
    for (i = 0, c = 0; i < len; i++)
        if (rd_buf[i] == '.')
            c++;

    switch (c) {
        case 0:
            if (sscanf(rd_buf, "%u%n", &ver_rev, &version_end) != 1 ||
                ver_rev > 15 || strcmp(rd_buf + version_end, "\n") != 0)
                return SMU_Return_RWError;
            obj->smu_version = ver_rev;
            break;
        case 2:
            if (sscanf(rd_buf, "%u.%u.%u", &ver_maj, &ver_min, &ver_rev) != 3)
                return SMU_Return_RWError;
            obj->smu_version = ver_maj << 16 | ver_min << 8 | ver_rev;
            break;
        case 3:
            if (sscanf(rd_buf, "%u.%u.%u.%u", &ver_maj, &ver_min, &ver_rev, &ver_alt) != 4)
                return SMU_Return_RWError;
            obj->smu_version = ver_maj << 24 | ver_min << 16 | ver_rev << 8 | ver_alt;
            break;
        default:
            return SMU_Return_RWError;
    }

    // Codename must also be present.
    if (!try_open_path(directory, CODENAME_PATH, O_RDONLY, &tmp_fd))
        return SMU_Return_DriverNotPresent;

    ret = read(tmp_fd, rd_buf, 3);
    close(tmp_fd);

    if (ret <= 0)
        return SMU_Return_RWError;

    rd_buf[ret] = '\0';
    obj->codename = atoi(rd_buf);

    if (obj->codename <= CODENAME_UNDEFINED ||
        obj->codename >= CODENAME_COUNT)
        return SMU_Return_Unsupported;

    // MP1 version must also be present.
    if (!try_open_path(directory, IF_VERSION_PATH, O_RDONLY, &tmp_fd))
        return SMU_Return_DriverNotPresent;

    // This only specifies an enumeration for the IF version.
    ret = read(tmp_fd, rd_buf, sizeof(rd_buf) - 1);
    close(tmp_fd);

    if (ret <= 0)
        return SMU_Return_RWError;

    rd_buf[ret] = '\0';
    if (sscanf(rd_buf, "%u", &ver_maj) != 1)
        return SMU_Return_RWError;
    obj->smu_if_version = ver_maj;

    if (try_open_path(directory, PM_VERSION_PATH, O_RDONLY, &tmp_fd)) {
        ret = read(tmp_fd, &obj->pm_table_version, sizeof(obj->pm_table_version));
        close(tmp_fd);
        if (ret != sizeof(obj->pm_table_version))
            return SMU_Return_RWError;
    } else if (errno != ENOENT) {
        return SMU_Return_RWError;
    }

    // If the PM table contains a version, a size file MUST exist.
    if (!try_open_path(directory, PM_SIZE_PATH, O_RDONLY, &tmp_fd))
        return errno == ENOENT && !obj->pm_table_version ? SMU_Return_OK : SMU_Return_RWError;

    ret = read(tmp_fd, &obj->pm_table_size, sizeof(obj->pm_table_size));
    close(tmp_fd);

    if (ret != sizeof(obj->pm_table_size))
        return SMU_Return_RWError;

    return SMU_Return_OK;
}

static void format_fw_version(smu_obj_t* obj) {
    // Determine if this is a 24-bit or 32-bit version and show it accordingly.
    if (obj->smu_version <= 0x0F) {
        snprintf(obj->fw_version, sizeof(obj->fw_version), "%u", obj->smu_version);
    } else if (obj->smu_version & 0xff000000) {
        snprintf(obj->fw_version, sizeof(obj->fw_version), "%u.%u.%u.%u",
            (obj->smu_version >> 24) & 0xff, (obj->smu_version >> 16) & 0xff,
            (obj->smu_version >> 8) & 0xff, obj->smu_version & 0xff);
    } else {
        snprintf(obj->fw_version, sizeof(obj->fw_version), "%u.%u.%u",
            (obj->smu_version >> 16) & 0xff, (obj->smu_version >> 8) & 0xff,
            obj->smu_version & 0xff);
    }
}

smu_return_val smu_init(smu_obj_t* obj) {
    int i, ret;

    *obj = (smu_obj_t) {
        .fd_smn = -1,
        .fd_rsmu_cmd = -1,
        .fd_mp1_smu_cmd = -1,
        .fd_hsmp_smu_cmd = -1,
        .fd_smu_args = -1,
        .fd_pm_table = -1,
        .fd_transaction = -1,
    };

    // Parse constants: SMU Version, Processor Codename, PM Table Size/Version
    int directory = open(DRIVER_CLASS_PATH, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0)
        return SMU_Return_DriverNotPresent;

    obj->fd_transaction = open(TRANSACTION_PATH, O_RDWR | O_CLOEXEC);
    if (obj->fd_transaction < 0 && (errno == EACCES || errno == EPERM))
        obj->fd_transaction = open(TRANSACTION_PATH, O_RDONLY | O_CLOEXEC);
    if (obj->fd_transaction < 0 && errno != ENOENT)
        goto failed;
    ret = smu_init_parse(obj, directory);
    if (ret != SMU_Return_OK) {
        close(directory);
        close_descriptors(obj);
        return ret;
    }
    format_fw_version(obj);

    // The driver must provide access to these files.
    if (!try_open_path(directory, SMN_PATH, O_RDWR, &obj->fd_smn) ||
        !try_open_path(directory, MP1_SMU_CMD_PATH, O_RDWR, &obj->fd_mp1_smu_cmd) ||
        !try_open_path(directory, HSMP_SMU_CMD_PATH, O_RDWR, &obj->fd_hsmp_smu_cmd) ||
        !try_open_path(directory, SMU_ARG_PATH, O_RDWR, &obj->fd_smu_args))
        goto failed;

    // RSMU is optionally supported for some codenames.
    try_open_path(directory, RSMU_CMD_PATH, O_RDWR, &obj->fd_rsmu_cmd);
    if (obj->pm_table_size && !try_open_path(directory, PM_PATH, O_RDONLY, &obj->fd_pm_table))
        goto failed;

    for (i = 0; i < SMU_MUTEX_COUNT; i++) {
        ret = pthread_mutex_init(&obj->lock[i], NULL);
        if (ret != 0) {
            while (i > 0)
                pthread_mutex_destroy(&obj->lock[--i]);
            errno = ret;
            goto failed;
        }
    }

    close(directory);
    obj->init = 1;

    return SMU_Return_OK;

failed:
    close(directory);
    close_descriptors(obj);
    return SMU_Return_RWError;
}

void smu_free(smu_obj_t* obj) {
    int i;

    if (!obj->init)
        return;

    close_descriptors(obj);

    for (i = 0; i < SMU_MUTEX_COUNT; i++)
        pthread_mutex_destroy(&obj->lock[i]);

    memset(obj, 0, sizeof(*obj));
}

const char* smu_get_fw_version(smu_obj_t* obj) {
    if (!obj->init)
        return "Uninitialized";

    return obj->fw_version;
}

/* Zero means the device was absent before submission and the legacy sysfs
 * path may be used. An ioctl error is final: the command may have run. */
static int transact(smu_obj_t *obj, struct ryzen_smu_transaction *tx) {
    if (obj->fd_transaction < 0)
        return 0;
    return ioctl(obj->fd_transaction, RYZEN_SMU_TRANSACTION, tx) < 0 ? -1 : 1;
}

smu_return_val smu_read_smn_addr(smu_obj_t* obj, unsigned int address, unsigned int* result) {
    unsigned int ret;
    struct ryzen_smu_transaction tx = { .kind = RYZEN_SMU_SMN_READ, .selector = address };

    // Don't attempt to execute without initialization.
    if (!obj->init)
        return SMU_Return_Failed;

    int native = transact(obj, &tx);
    if (native < 0)
        return SMU_Return_RWError;
    if (native) {
        if (tx.status == SMU_Return_OK)
            *result = tx.args[0];
        return tx.status;
    }
    pthread_mutex_lock(&legacy_smn_lock);

    lseek(obj->fd_smn, 0, SEEK_SET);
    ret = write(obj->fd_smn, &address, sizeof(address));

    if (ret != sizeof(address))
        goto BREAK_OUT;

    lseek(obj->fd_smn, 0, SEEK_SET);
    ret = read(obj->fd_smn, result, sizeof(*result));

BREAK_OUT:
    pthread_mutex_unlock(&legacy_smn_lock);

    return ret == sizeof(unsigned int) ? SMU_Return_OK : SMU_Return_RWError;
}

smu_return_val smu_write_smn_addr(smu_obj_t* obj, unsigned int address, unsigned int value) {
    unsigned int buffer[2], status;
    smu_return_val ret = SMU_Return_RWError;
    struct ryzen_smu_transaction tx = {
        .kind = RYZEN_SMU_SMN_WRITE, .selector = address, .args = { value },
    };

    // Don't attempt to execute without initialization.
    if (!obj->init)
        return SMU_Return_Failed;

    int native = transact(obj, &tx);
    if (native)
        return native < 0 ? SMU_Return_RWError : tx.status;

    // buffer[0] contains the destination write target.
    // buffer[1] contains the value to write to the address.
    buffer[0] = address;
    buffer[1] = value;

    pthread_mutex_lock(&legacy_smn_lock);

    if (lseek(obj->fd_smn, 0, SEEK_SET) >= 0 &&
        write(obj->fd_smn, buffer, sizeof(buffer)) == sizeof(buffer) &&
        lseek(obj->fd_smn, 0, SEEK_SET) >= 0 &&
        read(obj->fd_smn, &status, sizeof(status)) == sizeof(status))
        ret = status;

    pthread_mutex_unlock(&legacy_smn_lock);

    return ret;
}

smu_return_val smu_send_command(smu_obj_t* obj, unsigned int op, smu_arg_t* args,
    enum smu_mailbox mailbox) {
    unsigned int ret, status;
    int fd_smu_cmd;

    // Don't attempt to execute without initialization.
    if (!obj->init)
        return SMU_Return_Failed;

    switch (mailbox) {
        case SMU_TYPE_RSMU:
            fd_smu_cmd = obj->fd_rsmu_cmd;
            break;
        case SMU_TYPE_MP1:
            fd_smu_cmd = obj->fd_mp1_smu_cmd;
            break;
        case SMU_TYPE_HSMP:
            fd_smu_cmd = obj->fd_hsmp_smu_cmd;
            break;
        default:
            return SMU_Return_Unsupported;
    }

    // Check if fd is valid.
    if (fd_smu_cmd < 0)
        return SMU_Return_Unsupported;

    struct ryzen_smu_transaction tx = { .kind = mailbox, .selector = op };
    memcpy(tx.args, args->args, sizeof(tx.args));
    int native = transact(obj, &tx);
    if (native < 0)
        return SMU_Return_RWError;
    if (native) {
        if (tx.status == SMU_Return_OK)
            memcpy(args->args, tx.args, sizeof(tx.args));
        return tx.status;
    }
    pthread_mutex_lock(&legacy_command_lock);

    lseek(obj->fd_smu_args, 0, SEEK_SET);
    ret = write(obj->fd_smu_args, args->args, sizeof(*args));

    if (ret != sizeof(*args)) {
        ret = SMU_Return_RWError;
        goto BREAK_OUT;
    }

    lseek(fd_smu_cmd, 0, SEEK_SET);
    ret = write(fd_smu_cmd, &op, sizeof(op));

    if (ret != sizeof(op)) {
        ret = SMU_Return_RWError;
        goto BREAK_OUT;
    }

    // Commands should be completed instantly as the driver attempts to continuously
    //  execute it till a timeout has occurred and immediately updates the result.
    // Therefore it shouldn't be necessary to apply any sort of waiting here.
    lseek(fd_smu_cmd, 0, SEEK_SET);
    ret = read(fd_smu_cmd, &status, sizeof(status));

    if (ret != sizeof(status))
        ret = SMU_Return_RWError;
    else
        ret = status;

    if (ret == SMU_Return_OK) {
        lseek(obj->fd_smu_args, 0, SEEK_SET);
        ret = read(obj->fd_smu_args, args->args, sizeof(args->args)) == sizeof(args->args)
            ? SMU_Return_OK
            : SMU_Return_RWError;
    }

BREAK_OUT:
    pthread_mutex_unlock(&legacy_command_lock);

    return ret;
}

smu_return_val smu_read_pm_table(smu_obj_t* obj, unsigned char* dst, size_t dst_len) {
    smu_return_val ret = SMU_Return_RWError;

    // Don't attempt to execute without initialization.
    if (!obj->init)
        return SMU_Return_Failed;

    if (dst_len != obj->pm_table_size)
        return SMU_Return_InsufficientSize;
    if (obj->fd_pm_table < 0)
        return SMU_Return_RWError;

    pthread_mutex_lock(&obj->lock[SMU_MUTEX_PM]);

    // EAGAIN on a continuation means the driver has replaced that snapshot.
    for (unsigned int attempt = 0; attempt < 3; ++attempt) {
        size_t total = 0;
        ssize_t n = 0;

        if (lseek(obj->fd_pm_table, 0, SEEK_SET) < 0)
            break;

        while (total < dst_len) {
            n = read(obj->fd_pm_table, dst + total, dst_len - total);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                break;
            total += n;
        }

        if (total == dst_len) {
            ret = SMU_Return_OK;
            break;
        }
        if (n >= 0 || errno != EAGAIN)
            break;
    }

    pthread_mutex_unlock(&obj->lock[SMU_MUTEX_PM]);

    return ret;
}

const char* smu_return_to_str(smu_return_val val) {
    switch (val) {
        case SMU_Return_OK:
            return "OK";
        case SMU_Return_Failed:
            return "Failed";
        case SMU_Return_UnknownCmd:
            return "Unknown Command";
        case SMU_Return_CmdRejectedPrereq:
            return "Command Rejected - Prerequisite Unmet";
        case SMU_Return_CmdRejectedBusy:
            return "Command Rejected - Busy";
        case SMU_Return_CommandTimeout:
            return "Command Timed Out";
        case SMU_Return_InvalidArgument:
            return "Invalid Argument Specified";
        case SMU_Return_Unsupported:
            return "Unsupported Platform Or Feature";
        case SMU_Return_InsufficientSize:
            return "Insufficient Buffer Size Provided";
        case SMU_Return_MappedError:
            return "Memory Mapping I/O Error";
        case SMU_Return_PCIFailed:
            return "PCIe Programming Error";
        case SMU_Return_DriverNotPresent:
            return "SMU Driver Not Present Or Fault";
        case SMU_Return_RWError:
            return "Read Or Write Error";
        case SMU_Return_DriverVersion:
            return "SMU Driver Version Incompatible With Library Version";
        default:
            return "Unspecified Error";
    }
}

const char* smu_codename_to_str(smu_obj_t* obj) {
    switch (obj->codename) {
        case CODENAME_CASTLEPEAK:
            return "CastlePeak";
        case CODENAME_COLFAX:
            return "Colfax";
        case CODENAME_MATISSE:
            return "Matisse";
        case CODENAME_PICASSO:
            return "Picasso";
        case CODENAME_PINNACLERIDGE:
            return "Pinnacle Ridge";
        case CODENAME_RAVENRIDGE2:
            return "Raven Ridge 2";
        case CODENAME_RAVENRIDGE:
            return "Raven Ridge";
        case CODENAME_RENOIR:
            return "Renoir";
        case CODENAME_SUMMITRIDGE:
            return "Summit Ridge";
        case CODENAME_THREADRIPPER:
            return "Thread Ripper";
        case CODENAME_REMBRANDT:
            return "Rembrandt";
        case CODENAME_RAPHAEL:
            return "Raphael";
        case CODENAME_GRANITERIDGE:
            return "GraniteRidge";
        case CODENAME_VERMEER:
            return "Vermeer";
        case CODENAME_VANGOGH:
            return "Van Gogh";
        case CODENAME_CEZANNE:
            return "Cezanne";
        case CODENAME_MILAN:
            return "Milan";
        case CODENAME_DALI:
            return "Dali";
        case CODENAME_LUCIENNE:
            return "Lucienne";
        case CODENAME_NAPLES:
            return "Naples";
        case CODENAME_PHOENIX:
            return "Phoenix";
        case CODENAME_STRIXPOINT:
            return "Strix Point";
        case CODENAME_STRIXHALO:
            return "Strix Halo";
        case CODENAME_HAWKPOINT:
            return "Hawk Point";
        case CODENAME_STORMPEAK:
            return "Storm Peak";
        case CODENAME_CHAGALL:
            return "Chagall";
        case CODENAME_SHIMADAPEAK:
            return "Shimada Peak";
        case CODENAME_CYANSKILLFISH:
            return "Cyan Skillfish";
        default:
            return "Undefined";
    }
}

unsigned int smu_pm_tables_supported(smu_obj_t* obj) {
    return obj->pm_table_size && obj->fd_pm_table >= 0;
}
