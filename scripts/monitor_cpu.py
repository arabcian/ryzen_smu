#!/bin/python3

import glob
import os
import sys
import struct
from time import sleep
from pm_table import pm_session
from transaction import transact
from processor import read_codename

# Hack to import local cpuid.py without installing it
sys.path.append(os.path.abspath("."))
import cpuid

_cpuid = None

FS_PATH  = '/sys/kernel/ryzen_smu_drv/'
SMN_PATH = FS_PATH + 'smn'
VER_PATH = FS_PATH + 'version'
PM_PATH  = FS_PATH + 'pm_table'
PMT_PATH = FS_PATH + 'pm_table_version'
CN_PATH  = FS_PATH + 'codename'

def is_root():
    return os.getenv("SUDO_USER") is not None or os.geteuid() == 0

def driver_loaded():
    return os.path.isfile(VER_PATH)

def read_file32(file):
    with open(file, "rb") as fp:
        result = fp.read(4)
        result = struct.unpack("<I", result)[0]
        fp.close()

    return result

def write_file32(file, value):
    with open(file, "wb") as fp:
        result = fp.write(struct.pack("<I", value))
        fp.close()

    return result == 4

def pm_table_supported():
    return os.path.isfile(PM_PATH)

def write_file64(file, value1, value2):
    with open(file, "wb") as fp:
        result = fp.write(struct.pack("<II", value1, value2))
        fp.close()

    return result == 8

def write_file192(file, v1, v2, v3, v4, v5, v6):
    with open(file, "wb") as fp:
        result = fp.write(struct.pack("<IIIIII", v1, v2, v3, v4, v5, v6))
        fp.close()

    return result == 24

def read_smn_addr(addr):
    result = transact(3, addr, [0] * 6)
    if result is not None:
        return result[0]
    if write_file32(SMN_PATH, addr) == False:
        print("Failed to read SMN address: {:08X}".format(addr))
        return 0
    
    value = read_file32(SMN_PATH)
    
    if value == False:
        print("Failed to read SMN address: {:08X}".format(addr))
        return 0
    
    return value

def read_float(buffer, offset):
    return struct.unpack("@f", buffer[offset:(offset + 4)])[0]

def read_double(buffer, offset):
    return struct.unpack("@d", buffer[offset:(offset + 8)])[0]

def read_int(buffer, offset):
    return struct.unpack("@I", buffer[offset:(offset + 4)])[0]

def _cpu_family_model():
    eax, ebx, ecx, edx = _cpuid(0x00000001)
    family = ((eax >> 8) & 0xF) + ((eax >> 20) & 0xFF)
    model = ((eax >> 12) & 0xF0) + ((eax >> 4) & 0xF)
    return family, model

def getCCDCount():
    # The CCD fuse layout is only known for families 17h and 19h. Elsewhere the count is unknown
    # and reported as 0 rather than read from registers that belong to another family.
    family, model = _cpu_family_model()
    if family not in (0x17, 0x19):
        return 0

    fuse1, fuse2 = 0x5D218, 0x5D21C
    if family == 0x17 and model != 0x71:
        fuse1 += 0x40
        fuse2 += 0x40

    value1 = read_smn_addr(fuse1)
    value2 = read_smn_addr(fuse2)

    present = (value1 >> 22) & 0xFF
    down = ((value2 & 0x3F) << 2) | ((value1 >> 30) & 0x3)

    return bin(present & ~down & 0xFF).count("1")

def _kernel_core_count():
    cores = set()
    for topology in glob.glob("/sys/devices/system/cpu/cpu[0-9]*/topology"):
        try:
            with open(topology + "/physical_package_id") as package, \
                 open(topology + "/core_id") as core:
                cores.add((package.read().strip(), core.read().strip()))
        except OSError:
            continue
    return len(cores)

def getCoreCount():
    # The kernel knows which CPUs are online and how they are grouped; CPUID is the fallback.
    cores = _kernel_core_count()
    if cores:
        return cores

    eax, ebx, ecx, edx = _cpuid(0x00000001)
    logicalCores = (ebx >> 16) & 0xFF

    eax, ebx, ecx, edx = _cpuid(0x8000001E)
    threadsPerCore = ((ebx >> 8) & 0xF) + 1

    return int(logicalCores / threadsPerCore)

def ratio(value, divisor):
    return value / divisor if divisor else 0.0

def intToStr(val):
    return '{:c}{:c}{:c}{:c}' \
        .format(val & 0xff, val >> 8 & 0xff, val >> 16 & 0xff, val >> 24 & 0xff)

def getCpuModel():
    model = ''

    eax, ebx, ecx, edx = _cpuid(0x80000002)
    model = model + intToStr(eax) + intToStr(ebx) + intToStr(ecx) + intToStr(edx)

    eax, ebx, ecx, edx = _cpuid(0x80000003)
    model = model + intToStr(eax) + intToStr(ebx) + intToStr(ecx) + intToStr(edx)

    eax, ebx, ecx, edx = _cpuid(0x80000004)
    model = model + intToStr(eax) + intToStr(ebx) + intToStr(ecx) + intToStr(edx)

    return model.rstrip(' ')

def getCoreVoltage(pm, cores):
    totalV = i = 0
    peakV = read_float(pm, 0x0A0)
    idle = read_float(pm, 0x21C)
    avgV = (peakV * (1.0 - (idle * 0.01))) + (0.002 * idle)

    while i < cores:
        if read_float(pm, 0x2EC + (i * 4)) != 0.0:
            sleepTime = read_float(pm, 0x36C + (4 * i)) / 100.0
            totalV = totalV + ((1.0 - sleepTime) * avgV) + (0.2 * sleepTime)
        i = i + 1

    avgV = ratio(totalV, cores)

    return read_float(pm, 0x02C), peakV, avgV

def parse_pm_table(root, read_pm_table):
    codename = read_codename(root / "codename")
    ccds     = getCCDCount()
    cores    = getCoreCount()
    model    = getCpuModel()

    pm       = read_pm_table()

    while True:
        print("\033c================  CPU INFO  ================")

        if codename != False:
            print("Code Name: " + codename)
        print("CCDs: {0} | Cores: {1}".format(ccds, cores))
        print("Model: " + model)

        totalA = peakFreq = i = 0
        while i < cores:
            freq = read_float(pm, 0x30C + i * 4) * 1000.0
            activity = read_float(pm, 0x32C + i * 4)
            power = read_float(pm, 0x24C + i * 4)

            if peakFreq < freq:
                peakFreq = freq

            totalA = totalA + activity

            if activity >= 6.0:
                print("Core #{:d}: {:4.0f} MHz  @ {:4.4f} W ({:4.2f} %)".format(i, freq, power, activity))
            else:
                print("Core #{:d}: Sleeping  @ {:4.4f} W ({:4.2f} %)".format(i, power, activity))
            i = i + 1

        print("Peak Frequency:  {:.0f} MHz".format(peakFreq))

        svi2V, peakV, avgV = getCoreVoltage(pm, cores)
        print("SVI2 Voltage:    {:2.6f} V".format(svi2V))
        print("Peak Voltage:    {:2.6f} V".format(peakV))
        print("Average Voltage: {:2.6f} V".format(avgV))
        
        print("============================================\n")
        print("================ PBO LIMITS ================")
        pptW  = read_float(pm, 0x000)
        pptU  = read_float(pm, 0x004)
        tdcA  = read_float(pm, 0x008)
        tdcU  = read_float(pm, 0x00C)
        tjMax = read_float(pm, 0x010)
        tempC = read_float(pm, 0x014)

        edcA  = read_float(pm, 0x020)
        edcU  = read_float(pm, 0x024) * ratio(totalA, cores) / 100

        CorP  = read_float(pm, 0x060)
        SoCP  = read_float(pm, 0x064)

        SoCV = read_float(pm, 0xB4)
        SoCC = read_float(pm, 0xB8)

        if edcU < tdcU:
            edcU = tdcU

        print("TjMax: {:4.2f} °C".format(tjMax))
        print("Temp:  {:4.2f} °C".format(tempC))
        print("Core:  {:4.4f} W".format(CorP))
        print("SoC:   {:4.2f} W / {:4.2f} A / {:4.6f} V".format(SoCP, SoCC, SoCV))
        print("PPT:   {:4.2f} W / {:4.0f} W ({:4.2f}%)".format(pptU, pptW, ratio(pptU, pptW) * 100))
        print("TDC:   {:4.2f} A / {:4.0f} A ({:4.2f}%)".format(tdcU, tdcA, ratio(tdcU, tdcA) * 100))
        print("EDC:   {:4.2f} A / {:4.0f} A ({:4.2f}%)".format(edcU, edcA, ratio(edcU, edcA) * 100))
        print("============================================\n")

        SoCV  = read_float(pm, 0x0B0)
        vddpV = read_float(pm, 0x1F4)
        vddgV = read_float(pm, 0x1F8)

        fclkMHz    = read_float(pm, 0xC0)
        fclkAvgMHz = read_float(pm, 0xC4)
        uclkMHz    = read_float(pm, 0x128)
        mclkMHz    = read_float(pm, 0x138)

        if uclkMHz == mclkMHz:
            coupledMode = "ON"
        else:
            coupledMode = "OFF"

        # TODO: Verify these?
        # 0x108 (BCLK?)
        # 0x1D0 (+5V ?)
        # 0x1F0 (MEM VTT?)
        # 0x208 (Peak Core Freq?)

        print("================   MEMORY   ================")
        print("Coupled Mode: " + coupledMode)
        print("FCLK (Avg):   {:.0f} MHz".format(fclkAvgMHz))
        print("FCLK:         {:.0f} MHz".format(fclkMHz))
        print("UCLK:         {:.0f} MHz".format(uclkMHz))
        print("MCLK:         {:.0f} MHz".format(mclkMHz))
        print("VDDCR_SoC:    {:.4f} V".format(SoCV))
        print("cLDO_VDDP:    {:.4f} V".format(vddpV))
        print("cLDO_VDDG:    {:.4f} V".format(vddgV))
        print("============================================")

        sleep(1)

        pm = read_pm_table()

# Byte offsets for PM table 0x621202 only. Clock and rail layout:
# https://github.com/irusanov/ZenStates-Core/blob/869b7e82572337e5a673e92230edc92bddf0e44b/Hardware/PowerTable.cs#L360
# PPT, TDC and Tctl: zensmu-core/src/ops/pm_table/layouts.rs (GraniteRidge).
FIRE_RANGE_FIELDS = (
    ("PPT Fast", 0x00C, "W"), ("PPT Fast limit", 0x008, "W"),
    ("TDC", 0x024, "A"), ("TDC limit", 0x020, "A"),
    ("Tctl", 0x02C, "°C"), ("Tctl limit", 0x028, "°C"),
    ("EDC limit", 0x0FC, "A"),
    ("FCLK", 0x11C, "MHz"), ("UCLK", 0x12C, "MHz"), ("MCLK", 0x13C, "MHz"),
    ("VDDCR SoC", 0x0D8, "V"), ("VDD Misc", 0x0EC, "V"),
    ("cLDO VDDP", 0x434, "V"), ("cLDO VDDG IOD", 0x40C, "V"),
    ("cLDO VDDG CCD", 0x414, "V"),
)


def format_fire_range(pm):
    if len(pm) != 0x994:
        raise ValueError(f"PM table 0x621202: expected 2452 bytes, got {len(pm)}")
    lines = []
    for label, offset, unit in FIRE_RANGE_FIELDS:
        value, = struct.unpack_from("<f", pm, offset)
        lines.append(f"{label:16} {value:9.3f} {unit}")
    # Mobile header: RyzenAdj lib/api.c. Dual-CCD candidates: Kyworn/gnr-smu,
    # docs/architectures/granite_ridge/9950X3D.md (0x620205).
    lines.append("Mobile and dual-CCD layout candidates")
    for label, offset, unit in (
        ("STAPM", 0x004, "W"), ("STAPM limit", 0x000, "W"),
        ("PPT Slow", 0x014, "W"), ("PPT Slow limit", 0x010, "W"),
        ("EDC", 0x100, "A"), ("Socket power", 0x068, "W"),
        ("CCD0 L3 temp", 0x94C, "°C"), ("CCD1 L3 temp", 0x950, "°C"),
    ):
        value, = struct.unpack_from("<f", pm, offset)
        lines.append(f"{label:16} {value:9.3f} {unit}")

    # ZenStates-Core PowerTable.cs: SVI3_RAIL stride is five floats.
    lines.append("SVI3 layout candidates      VID V   Measured V   Current A   Power W   VRM °C")
    for rail, base in (("CPU", 0x0C0), ("SoC", 0x0D4), ("Misc", 0x0E8)):
        vid, volts, amps, watts, temp = struct.unpack_from("<5f", pm, base)
        lines.append(f"{rail:25} {vid:7.3f} {volts:12.3f} {amps:11.3f} {watts:9.3f} {temp:8.2f}")

    lines.append("Per-core layout candidates")
    lines.append("SMU slot   Temp °C   Voltage V      C0 %     CC1 %     CC6 %")
    for slot in range(16):
        temp, volts, c0, cc1, cc6 = (
            struct.unpack_from("<f", pm, base + 4 * slot)[0]
            for base in (0x534, 0x4F4, 0x5F4, 0x634, 0x674)
        )
        lines.append(f"{slot:8} {temp:9.2f} {volts:11.3f} {c0:9.2f} {cc1:9.2f} {cc6:9.2f}")
    return "\n".join(lines)


def main():
    if is_root() == False:
        print("Script must be run with root privileges.")
        return

    if driver_loaded() == False:
        print("The driver doesn't seem to be loaded.")
        return

    if not pm_table_supported():
        sys.exit("PM Table: Unsupported")

    with pm_session(FS_PATH) as (root, read_pm_table):
        version = read_file32(root / "pm_table_version")
        if version == 0x621202:
            while True:
                frame = format_fire_range(read_pm_table())
                print("\033cPM table 0x621202\n" + frame, flush=True)
                sleep(1)
        elif version == 0x240903:
            global _cpuid
            _cpuid = cpuid.CPUID()
            parse_pm_table(root, read_pm_table)
        else:
            sys.exit(f"Unsupported PM table version: 0x{version:06x}")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
    except (OSError, ValueError, struct.error) as error:
        sys.exit(str(error))
