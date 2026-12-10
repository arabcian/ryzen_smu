"""Offline regression tests for libsmu and the kernel PM-table read callback."""

import errno
import os
import re
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
CC = shlex.split(os.environ.get("CC", "cc"))


def compile_program(output, *args):
    subprocess.run([*CC, "-o", output, *args], check=True)


class UserspaceTests(unittest.TestCase):
    def lib_case(self, test, version, omit=(), firmware="1.2.3\n", codename=22):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            source = (ROOT / "lib/libsmu.c").read_text()
            sysfs_root = '"/sys/kernel/ryzen_smu_drv/"'
            self.assertEqual(source.count(sysfs_root), 1)
            source = source.replace(sysfs_root, f'"{path}/"')
            self.assertEqual(source.count('"/dev/ryzen_smu"'), 1)
            source = source.replace('"/dev/ryzen_smu"', f'"{path}/transaction"')
            (path / "libsmu.c").write_text(source)
            files = {
                "drv_version": version,
                "version": firmware,
                "codename": f"{codename:02d}\n",
                "mp1_if_version": "4\n",
                "smn": "",
                "mp1_smu_cmd": "",
                "hsmp_smu_cmd": "",
                "smu_args": "",
            }
            for name, value in files.items():
                if name not in omit:
                    (path / name).write_text(value)
            if test in ("pm-restart", "unversioned"):
                (path / "rsmu_cmd").touch()
                if test == "pm-restart":
                    (path / "pm_table_version").write_bytes(struct.pack("<I", 1))
                (path / "pm_table_size").write_bytes(struct.pack("<I", 8192))
                (path / "pm_table").write_bytes(b"B" * 8192)
            if test == "transaction":
                (path / "transaction").touch()
            program = path / "libsmu_test"
            compile_program(
                program, "-std=c11", "-pthread", "-I", ROOT / "lib", path / "libsmu.c",
                ROOT / "tests/libsmu_test.c", "-Wl,--wrap=read", "-Wl,--wrap=ioctl",
            )
            subprocess.run([program, test], cwd=path, check=True)

    def test_driver_versions(self):
        release = re.search(r'MODULE_VERSION\("([^"]+)"\)', (ROOT / "drv.c").read_text())[1]
        self.assertIn(f'"{release}"', next(
            line for line in (ROOT / "lib/libsmu.h").read_text().splitlines()
            if line.startswith("#define LIBSMU_SUPPORTED_DRIVER_VERSION")
        ))
        for version in ("0.1.7\n", "0.2.0\n", "0.2.2\n", "0.3.0\n", "0.3.5\n", "0.4.0\n", "0.4.1\n", "0.4.2\n"):
            with self.subTest(version=version):
                self.lib_case("version", version)
        self.lib_case("unsupported", "0.5.0\n")
        self.lib_case("malformed", "0.3.0x\n")

    def test_partial_initialization_closes_descriptors(self):
        self.lib_case("incomplete", "0.1.7\n", omit=("hsmp_smu_cmd",))

    def test_driver_model_and_firmware_formats(self):
        self.lib_case("short-firmware", "0.2.2\n", firmware="5\n")
        self.lib_case("shimada", "0.2.2\n", codename=27)
        self.lib_case("chagall", "0.2.2\n", codename=19)

    def test_raw_table_without_layout_version(self):
        self.lib_case("unversioned", "0.1.7\n")

    def test_transaction_results_and_legacy_smn_write_status(self):
        self.lib_case("transaction", "0.2.2\n")
        self.lib_case("legacy-smn", "0.1.7\n")

    def test_descriptor_zero_is_valid_and_closed(self):
        self.lib_case("fd-zero", "0.1.7\n")

    def test_libsmu_restarts_full_table_after_stale_chunk(self):
        self.lib_case("pm-restart", "0.2.1\n")

    def test_python_reader_rewinds_after_stale_chunk(self):
        sys.path.insert(0, str(ROOT / "scripts"))
        try:
            from pm_table import read_pm_snapshot
        finally:
            sys.path.pop(0)

        with tempfile.TemporaryFile() as table, patch("pm_table.os.read") as read:
            read.side_effect = (
                b"A" * 4096,
                BlockingIOError(errno.EAGAIN, "stale PM snapshot"),
                b"B" * 4096,
                b"B" * 4096,
                b"",
            )
            self.assertEqual(read_pm_snapshot(table, 8192), b"B" * 8192)

    def test_chunked_reads_keep_their_snapshot(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            source = (ROOT / "drv.c").read_text()
            start = source.index("/* Serialises readers of the shared table buffer. */")
            end = source.index("static struct bin_attribute dev_battr_pm_table", start)
            (path / "pm_table_callback.inc").write_text(source[start:end])
            program = path / "pm_table_test"
            compile_program(program, "-std=c11", "-I", path, ROOT / "tests/pm_table_test.c")
            subprocess.run([program], check=True)

    def test_driver_control_and_transfer_results(self):
        smu = (ROOT / "smu.c").read_text()
        drv = (ROOT / "drv.c").read_text()
        parts = [
            smu[smu.index("static struct {"):smu.index("// Both mutexes")],
            smu[smu.index("#define SMU_C2PMSG_START"):smu.index("int smu_smn_rw_address(")],
        ]
        parts.append(drv[drv.index("struct legacy_client {"):drv.index("static ssize_t legacy_command_show")])
        for source, signature in (
            (smu, "void smu_lock_hardware("),
            (smu, "void smu_unlock_hardware("),
            (smu, "enum smu_return_val smu_read_address("),
            (smu, "static enum smu_return_val smu_write_address_raw("),
            (smu, "enum smu_return_val smu_write_address("),
            (smu, "enum smu_return_val smu_send_command("),
            (smu, "void smu_pm_invalidate("),
            (smu, "static void pm_transfer_failed("),
            (smu, "u32 smu_update_pmtable_size("),
            (smu, "static bool smu_pm_transfer_retryable("),
            (smu, "static enum smu_return_val smu_transfer_pm_table_with_retry("),
            (smu, "enum smu_return_val smu_read_pm_table("),
            (drv, "static int lockdown_check("),
            (drv, "static int raw_access_check("),
            (drv, "static bool smu_is_umc_readonly_addr("),
            (drv, "static bool smu_is_readonly_transaction("),
            (drv, "static int ryzen_smu_aod_eval_ioctl("),
            (drv, "static long transaction_ioctl("),
            (drv, "static ssize_t legacy_command_show("),
            (drv, "static ssize_t legacy_command_store("),
            (drv, "static ssize_t smu_args_show("),
            (drv, "static ssize_t smu_args_store("),
            (drv, "static ssize_t smn_store("),
            (drv, "static ssize_t smn_show("),
            (drv, "static int set_timeout_attempts("),
        ):
            start = source.index(signature)
            parts.append(source[start:source.index("\n}", start) + 2])
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            (path / "linux").mkdir()
            for name in ("pci.h", "printk.h"):
                (path / "linux" / name).touch()
            (path / "driver_control.inc").write_text("\n".join(parts))
            program = path / "driver_control"
            compile_program(program, "-pthread", "-I", path, "-I", ROOT, ROOT / "tests/driver_control_test.c")
            subprocess.run([program], check=True)

    def test_dkms_install_can_resume_after_failed_build(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            fake = path / "dkms"
            fake.write_text("""#!/bin/sh
set -eu
cd "$FIXTURE"
echo "$1" >> calls
case "$1" in
    status) [ ! -f state ] || cat state ;;
    add) [ ! -f state ]; echo 'ryzen_smu/0.2.2: added' > state ;;
    build)
        if [ ! -f first-build ]; then touch first-build; exit 1; fi
        echo 'ryzen_smu/0.2.2, test, x86_64: built' > state ;;
    install) echo 'ryzen_smu/0.2.2, test, x86_64: installed' > state ;;
    *) exit 99 ;;
esac
""")
            fake.chmod(0o700)
            env = dict(os.environ, PATH=f"{path}:/usr/bin:/bin", FIXTURE=temp)
            command = ["make", "dkms-install", "TARGET=test", "VERSION=0.2.2", f"DKMS_ROOT_PATH={path}/source"]
            preview = subprocess.run(["make", "-n", *command[1:]], cwd=ROOT, env=env, capture_output=True, check=False)
            self.assertFalse((path / "calls").exists(), "dry run invoked DKMS")
            self.assertFalse((path / "source").exists(), "dry run staged sources")
            self.assertEqual(preview.returncode, 0)
            self.assertIn(b"dkms install", preview.stdout)
            first = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, check=False)
            self.assertNotEqual(first.returncode, 0)
            self.assertEqual((path / "source/VERSION").read_text().strip(), "0.2.2")
            for _ in range(2):
                subprocess.run(command, cwd=ROOT, env=env, capture_output=True, check=True)
            calls = (path / "calls").read_text().splitlines()
            self.assertEqual((calls.count("add"), calls.count("build"), calls.count("install")), (1, 2, 1))

    def test_dkms_install_refuses_to_reuse_a_version_with_other_sources(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            source = path / "source"
            source.mkdir()
            for name in ("Makefile", "LICENSE", *(p.name for p in (*ROOT.glob("*.c"), *ROOT.glob("*.h")))):
                (source / name).write_bytes((ROOT / name).read_bytes())
            (source / "smu.c").write_text("/* older sources */\n")
            fake = path / "dkms"
            fake.write_text("""#!/bin/sh
echo "$1" >> "$FIXTURE/calls"
[ "$1" != status ] || echo 'ryzen_smu/0.3.0: added'
[ "$1" = status ] || exit 99
""")
            fake.chmod(0o700)
            env = dict(os.environ, PATH=f"{path}:/usr/bin:/bin", FIXTURE=temp)
            run = subprocess.run(
                ["make", "dkms-install", "TARGET=test", f"DKMS_ROOT_PATH={source}"],
                cwd=ROOT, env=env, capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(run.returncode, 0)
            self.assertIn("different sources", run.stderr)
            self.assertEqual((path / "calls").read_text().split(), ["status"])


if __name__ == "__main__":
    unittest.main()
