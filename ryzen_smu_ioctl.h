/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef RYZEN_SMU_IOCTL_H
#define RYZEN_SMU_IOCTL_H

#include <linux/ioctl.h>
#include <linux/types.h>

enum ryzen_smu_transaction_kind {
    RYZEN_SMU_RSMU = 0,
    RYZEN_SMU_MP1 = 1,
    RYZEN_SMU_HSMP = 2,
    RYZEN_SMU_SMN_READ = 3,
    RYZEN_SMU_SMN_WRITE = 4,
};

struct ryzen_smu_transaction {
    __u32 kind;
    __u32 selector; /* mailbox opcode or SMN address */
    __u32 status;   /* output: SMU return value */
    __u32 args[6];  /* SMN uses args[0] */
};

#define RYZEN_SMU_TRANSACTION _IOWR(0xb7, 0, struct ryzen_smu_transaction)

#define RYZEN_SMU_AOD_DATA_MAX 4096

enum ryzen_smu_aod_out_type {
    RYZEN_SMU_AOD_OUT_NONE = 0,
    RYZEN_SMU_AOD_OUT_INT = 1,
    RYZEN_SMU_AOD_OUT_BUFFER = 2,
    RYZEN_SMU_AOD_OUT_PACKAGE = 3, /* packed entries: [__u8 acpi_type (1=u64, 2=utf8, 3=buf), __le16 len, payload...] */
};

struct ryzen_smu_aod_eval {
    __u32 method_id;
    __u32 arg0;
    __u32 arg1;
    __u32 status;
    __u32 out_type;
    __u32 out_len;
    __u8 data[RYZEN_SMU_AOD_DATA_MAX];
};

#define RYZEN_SMU_AOD_EVAL _IOWR(0xb7, 1, struct ryzen_smu_aod_eval)
#endif
