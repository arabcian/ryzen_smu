"""Offline regression checks for the command-line tools."""

import errno
import importlib.util
import io
import os
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import dump_pm_table
import monitor_cpu
from pm_table import pm_session
from processor import firmware_version, read_codename
from transaction import transact

spec = importlib.util.spec_from_file_location(
    "smu_diagnostic", ROOT / "scripts/test.py"
)
diagnostic = importlib.util.module_from_spec(spec)
spec.loader.exec_module(diagnostic)


class ToolsTests(unittest.TestCase):
    def test_dump_only_replaces_an_existing_capture_with_a_complete_sample(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            target = directory / "idle_strix_point_00000042_0.bin"
            target.write_bytes(b"previous sample")
            target.chmod(0o640)
            for response in (OSError(errno.EIO, "PM read failed"), b""):
                with self.subTest(response=response):
                    with patch("dump_pm_table.os.replace") as replace:
                        def read_sample():
                            if isinstance(response, OSError):
                                raise response
                            return response

                        with self.assertRaises(OSError):
                            dump_pm_table.dump(directory, read_sample, "idle", "Strix Point", 0x42, 0)
                        replace.assert_not_called()
                    self.assertEqual(target.read_bytes(), b"previous sample")

            def read_replacement():
                return b"replacement"

            with (
                patch("os.replace", side_effect=OSError(errno.ENOSPC, "disk full")),
                self.assertRaises(OSError),
            ):
                dump_pm_table.dump(directory, read_replacement, "idle", "Strix Point", 0x42, 0)
            self.assertEqual(target.read_bytes(), b"previous sample")
            dump_pm_table.dump(directory, read_replacement, "idle", "Strix Point", 0x42, 0)
            self.assertEqual(target.read_bytes(), b"replacement")
            self.assertEqual(target.stat().st_mode & 0o777, 0o640)
            self.assertEqual(list(directory.iterdir()), [target])

    def test_dump_preserves_links_and_streams_to_existing_pipes(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp, "session")
            directory.mkdir()
            external = Path(tmp, "stored.bin")
            external.write_bytes(b"old")
            link = directory / "idle_strix_point_00000042_0.bin"
            link.symlink_to(external)

            def read_sample():
                return b"complete sample"

            dump_pm_table.dump(directory, read_sample, "idle", "Strix Point", 0x42, 0)
            self.assertTrue(link.is_symlink())
            self.assertEqual(external.read_bytes(), b"complete sample")
            external.unlink()
            os.mkfifo(external)
            reader = os.open(external, os.O_RDONLY | os.O_NONBLOCK)
            try:
                dump_pm_table.dump(directory, read_sample, "idle", "Strix Point", 0x42, 0)
                self.assertTrue(link.is_symlink() and external.is_fifo())
                self.assertEqual(os.read(reader, 100), b"complete sample")
            finally:
                os.close(reader)

    def test_driver_model_and_firmware_formats(self):
        with tempfile.TemporaryDirectory() as tmp:
            node = Path(tmp, "codename")
            for model, name in [
                (22, "Strix Point"),
                (27, "Shimada Peak"),
                (28, "Cyan Skillfish"),
                (99, "Unknown (99)"),
            ]:
                node.write_text(f"{model:02d}\n")
                self.assertEqual(read_codename(node), name)
            for raw, text in [
                (5, "5"),
                (0x123405, "18.52.5"),
                (0x041E5700, "4.30.87.0"),
            ]:
                self.assertEqual(firmware_version(raw), text)
                node.write_text(text + "\n")
                with (
                    patch.object(diagnostic, "VER_PATH", node),
                    patch.object(diagnostic, "smu_command", return_value=[raw] * 6),
                ):
                    self.assertTrue(diagnostic.test_get_version())

    def test_pm_session_pins_metadata_and_table_across_rebind(self):
        with tempfile.TemporaryDirectory() as tmp:
            node = Path(tmp, "device")

            def bind(version, sample, size_width):
                node.mkdir()
                (node / "pm_table_size").write_bytes(len(sample).to_bytes(size_width, "little"))
                (node / "pm_table_version").write_bytes(struct.pack("<I", version))
                (node / "pm_table").write_bytes(sample)

            bind(1, b"old", 4)
            with pm_session(node) as (root, sample):
                node.rename(Path(tmp, "old-device"))
                bind(2, b"new", 8)
                self.assertEqual((root / "pm_table_version").read_bytes(), struct.pack("<I", 1))
                self.assertEqual(sample(), b"old")
            with pm_session(node) as (_, sample):
                self.assertEqual(sample(), b"new")

    def test_failed_dump_preserves_complete_sample(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            dump_pm_table.dump(directory, lambda: b"complete", "idle", "Test", 1, 0)

            def disconnected():
                raise OSError(errno.ENODEV, "device removed")

            with self.assertRaises(OSError):
                dump_pm_table.dump(directory, disconnected, "idle", "Test", 1, 0)
            self.assertEqual([path.read_bytes() for path in directory.iterdir()], [b"complete"])

    def test_dump_stops_only_its_worker_on_interruption(self):
        with (
            patch.object(dump_pm_table, "sleep"),
            patch.object(
                dump_pm_table, "dump", side_effect=[None] * 15 + [KeyboardInterrupt]
            ),
            patch.object(dump_pm_table.subprocess, "Popen") as launch,
        ):
            worker = launch.return_value.__enter__.return_value
            worker.poll.return_value = None
            with self.assertRaises(KeyboardInterrupt):
                dump_pm_table.collect(None, None, "Strix Point", 1, "gzip", "/usr/bin/gzip")
            self.assertEqual(
                launch.call_args.args[0], ["/usr/bin/gzip", "-9", "-c", "-f"]
            )
            worker.terminate.assert_called_once_with()
            worker.wait.assert_called_once_with(timeout=5)

    def test_transaction_error_is_not_replayed(self):
        with (
            patch("transaction.os.open", return_value=42),
            patch("transaction.os.close"),
            patch(
                "transaction.fcntl.ioctl", side_effect=OSError(errno.EIO, "mock I/O")
            ) as ioctl,
        ):
            with self.assertRaises(OSError):
                transact(0, 1, [0] * 6)
            ioctl.assert_called_once()

    def test_python_monitor_displays_live_matisse_clocks_and_coupling(self):
        for uclk, first_uclk, first_mclk, coupled in [
            (800, 900, 900, "OFF"),
            (1600, 900, 950, "ON"),
        ]:
            with self.subTest(uclk=uclk):
                sample = bytearray(0x518)  # ryzen_smu's layout for 0x240903.
                for offset, value in [
                    (0, 65), (8, 60), (0x20, 90),  # nonzero PPT, TDC and EDC limits
                    (0xC8, uclk), (0xCC, 1600),  # live clocks in MHz
                    (0x128, first_uclk), (0x138, first_mclk),  # frequency tables
                ]:
                    struct.pack_into("<f", sample, offset, value)
                with (
                    patch.object(monitor_cpu, "read_codename", return_value="Matisse"),
                    patch.object(monitor_cpu, "getCCDCount", return_value=1),
                    patch.object(monitor_cpu, "getCoreCount", return_value=1),
                    patch.object(monitor_cpu, "getCpuModel", return_value="fixture"),
                    patch.object(monitor_cpu, "sleep", side_effect=KeyboardInterrupt),
                    patch("sys.stdout", new_callable=io.StringIO) as output,
                    self.assertRaises(KeyboardInterrupt),
                ):
                    monitor_cpu.parse_pm_table(Path("."), lambda: sample)
                text = output.getvalue()
                self.assertRegex(text, rf"(?m)^UCLK:\s+{uclk} MHz$")
                self.assertRegex(text, r"(?m)^MCLK:\s+1600 MHz$")
                self.assertIn(f"Coupled Mode: {coupled}\n", text)

    def test_monitor_bounds_and_partial_sample_failure(self):
        # Feed the production display loop a synthetic topology and a single PM sample.
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp, "monitor_case.c")
            binary = Path(tmp, "monitor_case")
            code = (ROOT / "userspace/monitor_cpu.c").read_text()
            start = code.index("{", code.index("void get_processor_topology("))
            end = code.index("\n}", start)
            code = (
                code[:start]
                + "{ *ccds = 2; *ccxs = 2; *cores_per_ccx = 8; *cores = 16;"
                + code[end:]
            )
            code = code.replace(
                "int main(int argc, char** argv)",
                "int original_main(int argc, char** argv)",
            )
            src.write_text(
                code
                + r"""
unsigned int __wrap_smu_pm_tables_supported(smu_obj_t* unused) { return 1; }
smu_return_val __wrap_smu_read_pm_table(smu_obj_t* unused, unsigned char* dst, size_t len) {
    static int calls;
    if (calls++) return SMU_Return_RWError;
    memset(dst, 0, len);
    return SMU_Return_OK;
}
int main(int argc, char **argv) {
    obj.pm_table_size = argc == 1 ? sizeof(pm_table_0x240903) : 1;
    obj.pm_table_version = PM_TABLE_SUPPORTED_VERSION;
    update_time_s = 0;
    start_pm_monitor(0);
    return 99;
}
"""
            )
            subprocess.run(
                [
                    *shlex.split(os.environ.get("CC", "cc")),
                    "-I",
                    ROOT / "lib",
                    src,
                    ROOT / "lib/libsmu.c",
                    "-pthread",
                    "-lm",
                    "-Wl,--wrap=smu_pm_tables_supported,--wrap=smu_read_pm_table",
                    "-o",
                    binary,
                ],
                check=True,
            )
            small = subprocess.run(
                [binary, "short"],
                check=False,
                capture_output=True,
                text=True,
                timeout=5,
            )
            self.assertEqual(small.returncode, 1)
            self.assertIn("too small", small.stderr)
            frame = subprocess.run(
                [binary], check=False, capture_output=True, text=True, timeout=5
            )
            self.assertEqual(frame.returncode, 1)
            self.assertIn("Cannot read PM table", frame.stderr)
            self.assertIn("\x1b[?25l", frame.stdout)
            self.assertTrue(frame.stdout.endswith("\x1b[?25h"))
            sleeping = [
                line for line in frame.stdout.splitlines() if "Sleeping" in line
            ]
            self.assertEqual(len(sleeping), 8)
            self.assertTrue(all("-- V" in line for line in sleeping))

    def test_monitor_signal_stops_loop_and_pbo_scalar_is_bounded(self):
        # Drive the real main() with a stubbed library: a termination signal must end the display
        # loop normally (cursor restored), and the firmware's scalar must never overflow its text.
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp, "monitor_signal.c")
            binary = Path(tmp, "monitor_signal")
            code = (ROOT / "userspace/monitor_cpu.c").read_text()
            start = code.index("{", code.index("void get_processor_topology("))
            end = code.index("\n}", start)
            code = (
                code[:start]
                + "{ *ccds = 2; *ccxs = 2; *cores_per_ccx = 8; *cores = 16;"
                + code[end:]
            )
            src.write_text(
                code
                + r"""
#include <stdlib.h>
uid_t __wrap_geteuid(void) { return 0; }
smu_return_val __wrap_smu_init(smu_obj_t* o) {
    memset(o, 0, sizeof(*o));
    o->codename = CODENAME_MATISSE;
    o->pm_table_size = sizeof(pm_table_0x240903);
    o->pm_table_version = PM_TABLE_SUPPORTED_VERSION;
    return SMU_Return_OK;
}
unsigned int __wrap_smu_pm_tables_supported(smu_obj_t* unused) { return 1; }
smu_return_val __wrap_smu_send_command(smu_obj_t* o, unsigned int op, smu_arg_t* args,
    enum smu_mailbox mailbox) {
    if (op == 0x6C)
        args->args_f[0] = strtof(getenv("PBO"), NULL);
    return SMU_Return_OK;
}
smu_return_val __wrap_smu_read_pm_table(smu_obj_t* unused, unsigned char* dst, size_t len) {
    static int calls;
    memset(dst, 0, len);
    if (++calls == 2)
        raise(SIGTERM);
    return SMU_Return_OK;
}
"""
            )
            subprocess.run(
                [
                    *shlex.split(os.environ.get("CC", "cc")),
                    "-I",
                    ROOT / "lib",
                    src,
                    ROOT / "lib/libsmu.c",
                    "-pthread",
                    "-lm",
                    "-Wl,--wrap=geteuid,--wrap=smu_init,--wrap=smu_send_command",
                    "-Wl,--wrap=smu_pm_tables_supported,--wrap=smu_read_pm_table",
                    "-o",
                    binary,
                ],
                check=True,
            )
            for value, shown in (("8", "8x"), ("nan", "?"), ("1e30", "?")):
                with self.subTest(scalar=value):
                    run = subprocess.run(
                        [binary, "-u", "1"], check=False, capture_output=True, text=True,
                        timeout=10, env=dict(os.environ, PBO=value),
                    )
                    self.assertEqual(run.returncode, 0, run.stderr)
                    self.assertTrue(run.stdout.endswith("\x1b[?25h"))
                    line = next(l for l in run.stdout.splitlines() if "Overdrive Scalar" in l)
                    self.assertIn(shown, line.split("│")[2].split())

    def test_monitor_cli_preserves_arguments_and_exit_status(self):
        with tempfile.TemporaryDirectory() as tmp:
            shim = Path(tmp, "wrap.c")
            binary = Path(tmp, "monitor")
            shim.write_text("""
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
uid_t __wrap_geteuid(void) { return 1000; }
int __wrap_system(const char *cmd) { (void)cmd; _exit(70); }
int __wrap_execv(const char *path, char *const argv[]) {
    if (strcmp(path, "/usr/bin/sudo") || !argv[3] || strcmp(argv[3], "/proc/self/exe") == 0
        || !argv[4] || strcmp(argv[4], "-u") || !argv[5] || strcmp(argv[5], "2") || argv[6])
        _exit(71);
    puts("would exec sudo");
    errno = EACCES;
    return -1;
}
""")
            subprocess.run(
                [
                    *shlex.split(os.environ.get("CC", "cc")),
                    "-I",
                    ROOT / "lib",
                    ROOT / "userspace/monitor_cpu.c",
                    ROOT / "lib/libsmu.c",
                    shim,
                    "-pthread",
                    "-lm",
                    "-Wl,--wrap=geteuid,--wrap=execv,--wrap=system",
                    "-o",
                    binary,
                ],
                check=True,
            )
            help_output = subprocess.check_output([binary, "-h"], text=True)
            self.assertIn("Usage:", help_output)
            self.assertIn(
                "SMU Monitor", subprocess.check_output([binary, "-v"], text=True)
            )
            for value in ("0", "-1", "abc", "100000000000000000000"):
                run = subprocess.run(
                    [binary, "-u", value], check=False, capture_output=True, text=True
                )
                self.assertNotEqual(run.returncode, 0)
                self.assertIn("Invalid update interval", run.stderr)
            denied = subprocess.run(
                [binary, "-u", "2"], check=False, capture_output=True, text=True
            )
            self.assertEqual(denied.returncode, 1)
            self.assertIn("would exec sudo", denied.stdout)


if __name__ == "__main__":
    unittest.main()
