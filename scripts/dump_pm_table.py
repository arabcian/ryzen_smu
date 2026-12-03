#!/bin/python3

import os
import sys
import stat
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from time import sleep
from pm_table import pm_session
from processor import read_codename

FS_PATH = "/sys/kernel/ryzen_smu_drv/"
VER_PATH = FS_PATH + "version"
PM_PATH = FS_PATH + "pm_table"
PMV_PATH = FS_PATH + "pm_table_version"
CN_PATH = FS_PATH + "codename"


def is_root():
    return os.getenv("SUDO_USER") is not None or os.geteuid() == 0


def driver_loaded():
    return os.path.isfile(VER_PATH)


def pm_table_supported():
    return os.path.isfile(PM_PATH)


def dump(directory, read_sample, prefix, codename, version, idx):
    filename = f"{prefix}_{codename.replace(' ', '_').lower()}_{version:08x}_{idx}.bin"
    sample = read_sample()
    if not sample:
        raise OSError("the driver returned an empty PM table")
    target = directory / filename
    print(f"Writing file: {target} ...")
    # Stage next to the destination even when the capture name is a symlink.
    destination = Path(os.path.realpath(target))
    try:
        previous = destination.stat()
    except FileNotFoundError:
        previous = None
    if previous is not None and not stat.S_ISREG(previous.st_mode):
        destination.write_bytes(sample)
        return
    with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as temp:
        try:
            temp.write(sample)
            temp.close()
            if previous is not None:
                if os.geteuid() == 0:
                    os.chown(temp.name, previous.st_uid, previous.st_gid)
                os.chmod(temp.name, previous.st_mode & 0o777)
            os.replace(temp.name, destination)
        finally:
            Path(temp.name).unlink(missing_ok=True)


def findBenchPath():
    SEARCH_PATHS = ["/bin/", "/usr/bin/", "/sbin/", "/usr/sbin/"]
    PROGRAM_LIST = ["pigz", "gzip"]
    pathName = False
    program = False

    for SP in SEARCH_PATHS:
        for PG in PROGRAM_LIST:
            PATH = SP + PG

            if os.path.isfile(PATH):
                pathName = PATH
                program = PG
                break

        if pathName != False:
            break

    if program == False:
        print(
            "Unable to find either gzip or pigz installed on the system for stress testing. Please install one of them."
        )
        exit(6)

    return program, pathName


def dumperPreInit():
    if is_root() == False:
        print("Script must be run as root.")
        exit(1)

    if driver_loaded() == False:
        print("The driver does not seem to be loaded.")
        exit(2)

    if pm_table_supported() == False:
        print("PM Tables are not supported for this model of processor.")
        exit(3)

    return findBenchPath()


def main():
    tester, tester_path = dumperPreInit()
    with pm_session(FS_PATH) as (root, read_sample):
        codename = read_codename(root / "codename")
        try:
            version, = struct.unpack("<I", (root / "pm_table_version").read_bytes())
        except FileNotFoundError:
            version = 0
        base = Path("pm_dumps")
        base.mkdir(exist_ok=True)
        directory = Path(tempfile.mkdtemp(prefix="session-", dir=base))
        try:
            collect(directory, read_sample, codename, version, tester, tester_path)
        except OSError as error:
            print(f"Failed to save PM dumps in {directory}: {error}", file=sys.stderr)
            raise SystemExit(5) from error


def collect(directory, read_sample, codename, version, tester, testerPath):
    SAMPLES = 15
    DELAY = 1

    print("Code Name: {0}".format(codename))
    print("PM Table Version: 0x{:08X}".format(version))
    print('Tester: "{0}"'.format(tester))

    print("Dumping {:d} instances of the PM table while idle ...".format(SAMPLES))

    i = 0
    while i < SAMPLES:
        dump(directory, read_sample, "idle", codename, version, i)
        i = i + 1
        sleep(DELAY)

    print("Dumping {:d} instances of the PM table during full load ...".format(SAMPLES))
    level = "-11" if tester == "pigz" else "-9"
    with open(os.devnull, "wb") as sink, open("/dev/zero", "rb") as source:
        with subprocess.Popen([testerPath, level, "-c", "-f"], stdin=source,
                              stdout=sink, stderr=sink) as worker:
            try:
                for i in range(SAMPLES):
                    if worker.poll() is not None:
                        raise RuntimeError("Compression workload exited before sampling finished")
                    dump(directory, read_sample, "load", codename, version, i)
                    sleep(DELAY)
            finally:
                worker.terminate()
                try:
                    worker.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    worker.kill()
                    worker.wait()
    print("Done!")


if __name__ == "__main__":
    main()

