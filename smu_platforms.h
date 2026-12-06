/* SPDX-License-Identifier: GPL-2.0 */
/* Declarative per-codename SMU mailbox and PM-table descriptors. */

#ifndef __SMU_PLATFORMS_H__
#define __SMU_PLATFORMS_H__

#include "smu.h"

struct smu_mailbox_addrs {
    u32 cmd;
    u32 rsp;
    u32 args;
};

struct smu_pm_size_entry {
    u32 version;
    u32 size;
};

enum smu_pm_base_class {
    PM_BASE_NONE = 0,
    PM_BASE_CLASS_1, /* Single command: arg0=1, arg1=1 -> low|high64 */
    PM_BASE_CLASS_2, /* Two-step: base_ops[0], then base_ops[1] (Colfax/Pinnacle) */
    PM_BASE_CLASS_3, /* Dual-table 6-step query (Picasso/RavenRidge/Dali) */
};

struct smu_pm_desc {
    enum smu_pm_base_class base_class;
    u32 base_ops[3];
    u32 xfer_op;
    u32 xfer_arg0;
    u32 xfer2_op;
    u32 xfer2_arg0;
    u32 ver_op;
    bool needs_version;
    u32 fixed_size;
    u32 fixed_size_alt;
    const struct smu_pm_size_entry *sizes;
    size_t num_sizes;
};

struct smu_platform_desc {
    const char *name;
    struct smu_mailbox_addrs rsmu;
    struct smu_mailbox_addrs mp1;
    enum smu_if_version mp1_if_ver;
    struct smu_mailbox_addrs hsmp;
    struct smu_pm_desc pm;
};

/* Shared mailbox register sets */
#define MB_NONE          { 0, 0, 0 }
#define MB_RSMU_ZEN1     { 0x3B1051C, 0x3B10568, 0x3B10590 }
#define MB_RSMU_DESKTOP  { 0x3B10524, 0x3B10570, 0x3B10A40 }
#define MB_RSMU_SHIMADA  { 0x3B10924, 0x3B10970, 0x3B10A40 }
#define MB_RSMU_APU      { 0x3B10A20, 0x3B10A80, 0x3B10A88 }

#define MB_MP1_V9        { 0x3B10528, 0x3B10564, 0x3B10598 }
#define MB_MP1_V10_V12   { 0x3B10528, 0x3B10564, 0x3B10998 }
#define MB_MP1_V11       { 0x3B10530, 0x3B1057C, 0x3B109C4 }
#define MB_MP1_V13       { 0x3B10528, 0x3B10578, 0x3B10998 }
#define MB_MP1_V13_STRIX { 0x3B10928, 0x3B10978, 0x3B10998 }

#define MB_HSMP_DESKTOP  { 0x3B10534, 0x3B10980, 0x3B109E0 }

/* Verified PM table (version -> byte size) mappings (Source: Ryzen Master / ZenStates-Core). */
static const struct smu_pm_size_entry pm_sizes_matisse[] = {
    { 0x240003, 0x18AC }, { 0x240503, 0x0D7C }, { 0x240603, 0x0AB0 },
    { 0x240703, 0x07E4 }, { 0x240802, 0x07E0 }, { 0x240803, 0x07E4 },
    { 0x240902, 0x0514 }, { 0x240903, 0x0518 },
};

static const struct smu_pm_size_entry pm_sizes_vermeer[] = {
    { 0x2D0803, 0x0894 }, { 0x2D0903, 0x0594 }, { 0x380005, 0x1BB0 },
    { 0x380505, 0x0F30 }, { 0x380605, 0x0C10 }, { 0x380705, 0x08F0 },
    { 0x380804, 0x08A4 }, { 0x380805, 0x08F0 }, { 0x380904, 0x05A4 },
    { 0x380905, 0x05D0 },
};

static const struct smu_pm_size_entry pm_sizes_milan[] = {
    { 0x2D0008, 0x1AB0 },
};

static const struct smu_pm_size_entry pm_sizes_renoir[] = {
    { 0x370000, 0x0794 }, { 0x370001, 0x0884 }, { 0x370002, 0x088C },
    { 0x370003, 0x08AC }, { 0x370004, 0x08AC }, { 0x370005, 0x08C8 },
};

static const struct smu_pm_size_entry pm_sizes_cezanne[] = {
    { 0x400001, 0x0910 }, { 0x400002, 0x0928 }, { 0x400003, 0x094C },
    { 0x400004, 0x0944 }, { 0x400005, 0x0944 },
};

static const struct smu_pm_size_entry pm_sizes_rembrandt[] = {
    { 0x450004, 0x0AA4 }, { 0x450005, 0x0AB0 },
};

static const struct smu_pm_size_entry pm_sizes_raphael[] = {
    { 0x000400, 0x0948 }, { 0x540000, 0x0828 }, { 0x540001, 0x082C },
    { 0x540002, 0x087C }, { 0x540003, 0x089C }, { 0x540004, 0x08BC },
    { 0x540005, 0x08C8 }, { 0x540100, 0x0618 }, { 0x540101, 0x061C },
    { 0x540102, 0x066C }, { 0x540103, 0x068C }, { 0x540104, 0x06A8 },
    { 0x540105, 0x06B4 }, { 0x540108, 0x06BC }, { 0x540208, 0x08D0 },
};

static const struct smu_pm_size_entry pm_sizes_graniteridge[] = {
    { 0x620105, 0x0724 }, { 0x621101, 0x0724 }, { 0x621102, 0x0724 },
    { 0x620205, 0x0994 }, { 0x621201, 0x0994 }, { 0x621202, 0x0994 },
};

static const struct smu_pm_size_entry pm_sizes_phoenix[] = {
    { 0x4C0003, 0x0B18 }, { 0x4C0004, 0x0B1C }, { 0x4C0005, 0x0AF8 },
    { 0x4C0006, 0x0AFC }, { 0x4C0007, 0x0B00 }, { 0x4C0008, 0x0AF0 },
    { 0x4C0009, 0x0B00 },
};

static const struct smu_pm_size_entry pm_sizes_strixpoint[] = {
    { 0x5D0008, 0x0D54 }, { 0x5D0009, 0x0D54 }, { 0x5D000B, 0x0D54 },
    { 0x650005, 0x0D54 }, { 0x650007, 0x0D54 }, { 0x650008, 0x0D54 },
};

static const struct smu_pm_size_entry pm_sizes_strixhalo[] = {
    { 0x64010C, 0x0E50 }, { 0x64020C, 0x0E50 },
};

static const struct smu_pm_size_entry pm_sizes_stormpeak[] = {
    { 0x5C0002, 0x1E3C }, { 0x5C0003, 0x1E48 }, { 0x5C0102, 0x1A14 },
    { 0x5C0103, 0x1A20 }, { 0x5C0202, 0x15EC }, { 0x5C0203, 0x15F8 },
    { 0x5C0302, 0x0D9C }, { 0x5C0303, 0x0DA8 }, { 0x5C0402, 0x0974 },
    { 0x5C0403, 0x0980 },
};

static const struct smu_pm_size_entry pm_sizes_shimadapeak[] = {
    { 0x730204, 0x0B1C }, { 0x730404, 0x1004 }, { 0x730604, 0x14EC },
    { 0x730804, 0x19D4 }, { 0x730A04, 0x1EBC }, { 0x730C04, 0x23A4 },
    { 0x730E04, 0x288C }, { 0x731004, 0x2D74 },
};

#define PM_SIZES(arr) .sizes = (arr), .num_sizes = (sizeof(arr) / sizeof((arr)[0]))

#define PM_ZEN1_NONE \
    { .base_class = PM_BASE_CLASS_1, .base_ops = { 0x0A }, .xfer_op = 0x0A }
#define PM_ZENPLUS_NONE \
    { .base_class = PM_BASE_CLASS_2, .base_ops = { 0x0B, 0x0C }, \
      .xfer_op = 0x3D, .xfer_arg0 = 3, .xfer2_op = 0x3D, .xfer2_arg0 = 5 }
#define PM_RAVEN_DUAL \
    { .base_class = PM_BASE_CLASS_3, .base_ops = { 0x0A, 0x3D, 0x0B }, \
      .xfer_op = 0x3D, .xfer_arg0 = 3, .xfer2_op = 0x3D, .xfer2_arg0 = 5, \
      .ver_op = 0x0C, .fixed_size = 0x608, .fixed_size_alt = 0xA4 }
#define PM_ZEN23_DESKTOP(tbl) \
    { .base_class = PM_BASE_CLASS_1, .base_ops = { 0x06 }, .xfer_op = 0x05, \
      .ver_op = 0x08, .needs_version = true, PM_SIZES(tbl) }
#define PM_ZEN45_DESKTOP(tbl) \
    { .base_class = PM_BASE_CLASS_1, .base_ops = { 0x04 }, .xfer_op = 0x03, \
      .ver_op = 0x05, .needs_version = true, PM_SIZES(tbl) }
#define PM_APU_TABLE(arg0_val, tbl) \
    { .base_class = PM_BASE_CLASS_1, .base_ops = { 0x66 }, \
      .xfer_op = 0x65, .xfer_arg0 = (arg0_val), .ver_op = 0x06, \
      .needs_version = true, PM_SIZES(tbl) }

static const struct smu_platform_desc smu_platforms[CODENAME_COUNT] = {
    [CODENAME_UNDEFINED] = {
        .name = "Undefined",
        .mp1_if_ver = IF_VERSION_COUNT,
    },
    [CODENAME_COLFAX] = {
        .name = "Colfax",
        .rsmu = MB_RSMU_ZEN1, .mp1 = MB_MP1_V9, .mp1_if_ver = IF_VERSION_9,
        .hsmp = MB_NONE, .pm = PM_ZENPLUS_NONE,
    },
    [CODENAME_RENOIR] = {
        .name = "Renoir",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V10_V12, .mp1_if_ver = IF_VERSION_12,
        .hsmp = MB_NONE, .pm = PM_APU_TABLE(3, pm_sizes_renoir),
    },
    [CODENAME_PICASSO] = {
        .name = "Picasso",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V10_V12, .mp1_if_ver = IF_VERSION_10,
        .hsmp = MB_NONE, .pm = PM_RAVEN_DUAL,
    },
    [CODENAME_MATISSE] = {
        .name = "Matisse",
        .rsmu = MB_RSMU_DESKTOP, .mp1 = MB_MP1_V11, .mp1_if_ver = IF_VERSION_11,
        .hsmp = MB_HSMP_DESKTOP, .pm = PM_ZEN23_DESKTOP(pm_sizes_matisse),
    },
    [CODENAME_THREADRIPPER] = {
        .name = "ThreadRipper",
        .rsmu = MB_RSMU_ZEN1, .mp1 = MB_MP1_V9, .mp1_if_ver = IF_VERSION_9,
        .hsmp = MB_NONE, .pm = PM_ZEN1_NONE,
    },
    [CODENAME_CASTLEPEAK] = {
        .name = "CastlePeak",
        .rsmu = MB_RSMU_DESKTOP, .mp1 = MB_MP1_V11, .mp1_if_ver = IF_VERSION_11,
        .hsmp = MB_HSMP_DESKTOP, .pm = PM_ZEN23_DESKTOP(pm_sizes_matisse),
    },
    [CODENAME_RAVENRIDGE] = {
        .name = "RavenRidge",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V10_V12, .mp1_if_ver = IF_VERSION_10,
        .hsmp = MB_NONE, .pm = PM_RAVEN_DUAL,
    },
    [CODENAME_RAVENRIDGE2] = {
        .name = "RavenRidge2",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V10_V12, .mp1_if_ver = IF_VERSION_10,
        .hsmp = MB_NONE, .pm = PM_RAVEN_DUAL,
    },
    [CODENAME_SUMMITRIDGE] = {
        .name = "SummitRidge",
        .rsmu = MB_RSMU_ZEN1, .mp1 = MB_MP1_V9, .mp1_if_ver = IF_VERSION_9,
        .hsmp = MB_NONE, .pm = PM_ZEN1_NONE,
    },
    [CODENAME_PINNACLERIDGE] = {
        .name = "PinnacleRidge",
        .rsmu = MB_RSMU_ZEN1, .mp1 = MB_MP1_V9, .mp1_if_ver = IF_VERSION_9,
        .hsmp = MB_NONE, .pm = PM_ZENPLUS_NONE,
    },
    [CODENAME_REMBRANDT] = {
        .name = "Rembrandt",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V13, .mp1_if_ver = IF_VERSION_13,
        .hsmp = MB_NONE, .pm = PM_APU_TABLE(3, pm_sizes_rembrandt),
    },
    [CODENAME_VERMEER] = {
        .name = "Vermeer",
        .rsmu = MB_RSMU_DESKTOP, .mp1 = MB_MP1_V11, .mp1_if_ver = IF_VERSION_11,
        .hsmp = MB_HSMP_DESKTOP, .pm = PM_ZEN23_DESKTOP(pm_sizes_vermeer),
    },
    [CODENAME_VANGOGH] = {
        .name = "VanGogh",
        .rsmu = MB_NONE, .mp1 = MB_MP1_V13, .mp1_if_ver = IF_VERSION_13,
        .hsmp = MB_NONE,
    },
    [CODENAME_CEZANNE] = {
        .name = "Cezanne",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V10_V12, .mp1_if_ver = IF_VERSION_12,
        .hsmp = MB_NONE, .pm = PM_APU_TABLE(0, pm_sizes_cezanne),
    },
    [CODENAME_MILAN] = {
        .name = "Milan",
        .rsmu = MB_RSMU_DESKTOP, .mp1 = MB_MP1_V11, .mp1_if_ver = IF_VERSION_11,
        .hsmp = MB_HSMP_DESKTOP, .pm = PM_ZEN23_DESKTOP(pm_sizes_milan),
    },
    [CODENAME_DALI] = {
        .name = "Dali",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V10_V12, .mp1_if_ver = IF_VERSION_10,
        .hsmp = MB_NONE,
        .pm = { .base_class = PM_BASE_CLASS_3, .base_ops = { 0x0A, 0x3D, 0x0B } },
    },
    [CODENAME_LUCIENNE] = {
        .name = "Lucienne",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V10_V12, .mp1_if_ver = IF_VERSION_12,
        .hsmp = MB_NONE, .pm = PM_APU_TABLE(3, pm_sizes_renoir),
    },
    [CODENAME_NAPLES] = {
        .name = "Naples",
        .rsmu = MB_RSMU_ZEN1, .mp1 = MB_MP1_V9, .mp1_if_ver = IF_VERSION_9,
        .hsmp = MB_NONE, .pm = PM_ZEN1_NONE,
    },
    [CODENAME_CHAGALL] = {
        .name = "Chagall",
        .rsmu = MB_RSMU_DESKTOP, .mp1 = MB_MP1_V11, .mp1_if_ver = IF_VERSION_11,
        .hsmp = MB_HSMP_DESKTOP, .pm = PM_ZEN23_DESKTOP(pm_sizes_vermeer),
    },
    [CODENAME_RAPHAEL] = {
        .name = "Raphael",
        .rsmu = MB_RSMU_DESKTOP, .mp1 = MB_MP1_V11, .mp1_if_ver = IF_VERSION_11,
        .hsmp = MB_HSMP_DESKTOP, .pm = PM_ZEN45_DESKTOP(pm_sizes_raphael),
    },
    [CODENAME_PHOENIX] = {
        .name = "Phoenix",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V13, .mp1_if_ver = IF_VERSION_13,
        .hsmp = MB_NONE, .pm = PM_APU_TABLE(3, pm_sizes_phoenix),
    },
    [CODENAME_STRIXPOINT] = {
        .name = "Strix Point",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V13_STRIX, .mp1_if_ver = IF_VERSION_13,
        .hsmp = MB_NONE, .pm = PM_APU_TABLE(3, pm_sizes_strixpoint),
    },
    [CODENAME_GRANITERIDGE] = {
        .name = "GraniteRidge",
        .rsmu = MB_RSMU_DESKTOP, .mp1 = MB_MP1_V11, .mp1_if_ver = IF_VERSION_11,
        .hsmp = MB_HSMP_DESKTOP, .pm = PM_ZEN45_DESKTOP(pm_sizes_graniteridge),
    },
    [CODENAME_HAWKPOINT] = {
        .name = "Hawk Point",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V13, .mp1_if_ver = IF_VERSION_13,
        .hsmp = MB_NONE, .pm = PM_APU_TABLE(3, pm_sizes_phoenix),
    },
    [CODENAME_STORMPEAK] = {
        .name = "Storm Peak",
        .rsmu = MB_RSMU_DESKTOP, .mp1 = MB_MP1_V11, .mp1_if_ver = IF_VERSION_11,
        .hsmp = MB_HSMP_DESKTOP, .pm = PM_ZEN45_DESKTOP(pm_sizes_stormpeak),
    },
    [CODENAME_STRIXHALO] = {
        .name = "Strix Halo",
        .rsmu = MB_RSMU_APU, .mp1 = MB_MP1_V13_STRIX, .mp1_if_ver = IF_VERSION_13,
        .hsmp = MB_NONE, .pm = PM_APU_TABLE(3, pm_sizes_strixhalo),
    },
    [CODENAME_SHIMADAPEAK] = {
        .name = "Shimada Peak",
        .rsmu = MB_RSMU_SHIMADA, .mp1 = MB_NONE, .mp1_if_ver = IF_VERSION_COUNT,
        .hsmp = MB_NONE, .pm = PM_ZEN45_DESKTOP(pm_sizes_shimadapeak),
    },
    [CODENAME_CYANSKILLFISH] = {
        .name = "Cyan Skillfish",
        .rsmu = MB_RSMU_APU, .mp1 = MB_NONE, .mp1_if_ver = IF_VERSION_COUNT,
        .hsmp = MB_NONE,
    },
};

static inline const struct smu_platform_desc *
smu_platform_for(enum smu_processor_codename codename) {
    if (codename <= CODENAME_UNDEFINED || codename >= CODENAME_COUNT)
        return NULL;
    return &smu_platforms[codename];
}

#endif /* __SMU_PLATFORMS_H__ */
