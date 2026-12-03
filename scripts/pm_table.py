import os
from contextlib import contextmanager
from pathlib import Path


@contextmanager
def pm_session(sysfs):
    """Pin the directory so metadata and samples belong to one driver instance."""
    directory = os.open(sysfs, os.O_DIRECTORY | os.O_RDONLY)
    try:
        root = Path(f"/proc/self/fd/{directory}")
        # The driver exposes a native size_t, which is 4 or 8 bytes on x86.
        raw_size = (root / "pm_table_size").read_bytes()
        if len(raw_size) not in (4, 8):
            raise ValueError("Invalid PM table size field")
        size = int.from_bytes(raw_size, "little")
        if not size:
            raise ValueError("Empty PM table")
        with (root / "pm_table").open("rb", buffering=0) as table:
            yield root, lambda: read_pm_snapshot(table, size)
    finally:
        os.close(directory)


def read_pm_snapshot(table, size):
    """Restart a stale sample on the same open file."""
    for attempt in range(3):
        table.seek(0)
        snapshot = bytearray()
        try:
            while len(snapshot) < size:
                chunk = os.read(table.fileno(), size - len(snapshot))
                if not chunk:
                    raise OSError("Incomplete PM table")
                snapshot.extend(chunk)
            return bytes(snapshot)
        except BlockingIOError:
            if attempt == 2:
                raise
