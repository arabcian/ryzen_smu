import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import monitor_cpu as monitor


class MonitorTests(unittest.TestCase):
    def test_fire_range_clock_and_voltage_offsets(self):
        table = bytearray(0x994)
        for offset, value in [(0x11C, 2067), (0x12C, 1400), (0x13C, 2800),
                              (0x40C, 0.9), (0x414, 0.95), (0x434, 1.05)]:
            struct.pack_into("<f", table, offset, value)
        lines = [" ".join(line.split()) for line in monitor.format_fire_range(table).splitlines()]
        for expected in ["FCLK 2067.000 MHz", "UCLK 1400.000 MHz", "MCLK 2800.000 MHz",
                         "cLDO VDDG IOD 0.900 V", "cLDO VDDG CCD 0.950 V", "cLDO VDDP 1.050 V"]:
            self.assertIn(expected, lines)

    def test_wrong_size(self):
        for size in (0x518, 0x993, 0x998):
            with self.assertRaises(ValueError):
                monitor.format_fire_range(bytes(size))

    def test_ccd_count_uses_per_bit_masks_and_known_families_only(self):
        zen3 = (0xA << 20) | (2 << 16) | (0xF << 8) | (1 << 4)
        zen5 = (0xB << 20) | (0xF << 8)
        # CCD 0, 1 and 2 present, CCD 0 down through bit 30 and CCD 2 down through the second fuse.
        regs = {0x5D218: (0b111 << 22) | (1 << 30), 0x5D21C: 0b000001}
        with (patch.object(monitor, "_cpuid", return_value=(zen3, 0, 0, 0), create=True),
              patch.object(monitor, "read_smn_addr", side_effect=regs.__getitem__)):
            self.assertEqual(monitor.getCCDCount(), 1)
        with (patch.object(monitor, "_cpuid", return_value=(zen5, 0, 0, 0), create=True),
              patch.object(monitor, "read_smn_addr") as read):
            self.assertEqual(monitor.getCCDCount(), 0)
            read.assert_not_called()

    def test_core_count_comes_from_the_kernel_topology(self):
        with tempfile.TemporaryDirectory() as temp:
            paths = []
            for cpu, (package, core) in enumerate([(0, 0), (0, 0), (0, 1), (0, 1)]):
                path = Path(temp, f"cpu{cpu}")
                path.mkdir()
                (path / "physical_package_id").write_text(f"{package}\n")
                (path / "core_id").write_text(f"{core}\n")
                paths.append(str(path))
            with patch.object(monitor.glob, "glob", return_value=paths):
                self.assertEqual(monitor.getCoreCount(), 2)

    def test_zero_cores_and_zero_limits_do_not_divide_by_zero(self):
        self.assertEqual(monitor.getCoreVoltage(bytes(0x400), 0), (0.0, 0.0, 0.0))
        self.assertEqual(monitor.ratio(5.0, 0.0), 0.0)
        self.assertEqual(monitor.ratio(5.0, 10.0), 0.5)

    def test_unknown_version_stops_before_polling(self):
        with (patch.object(monitor, "is_root", return_value=True),
              patch.object(monitor, "driver_loaded", return_value=True),
              patch.object(monitor, "pm_table_supported", return_value=True),
              patch.object(monitor, "read_file32", return_value=0x123456),
              patch.object(monitor, "pm_session") as session):
            root, read = Path("."), session.return_value.read
            session.return_value.__enter__.return_value = (root, read)
            with self.assertRaisesRegex(SystemExit, "0x123456"):
                monitor.main()
            read.assert_not_called()
