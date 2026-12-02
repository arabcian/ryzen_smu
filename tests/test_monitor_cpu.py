import struct
import sys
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

    def test_unknown_version_stops_before_polling(self):
        with (patch.object(monitor, "is_root", return_value=True),
              patch.object(monitor, "driver_loaded", return_value=True),
              patch.object(monitor, "pm_table_supported", return_value=True),
              patch.object(monitor, "read_file32", return_value=0x123456),
              patch.object(monitor, "read_pm_table") as read):
            with self.assertRaisesRegex(SystemExit, "0x123456"):
                monitor.main()
            read.assert_not_called()
