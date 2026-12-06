from pathlib import Path

CODENAMES = (
    "Unspecified",
    "Colfax",
    "Renoir",
    "Picasso",
    "Matisse",
    "Threadripper",
    "Castle Peak",
    "Raven Ridge",
    "Raven Ridge 2",
    "Summit Ridge",
    "Pinnacle Ridge",
    "Rembrandt",
    "Vermeer",
    "Vangogh",
    "Cezanne",
    "Milan",
    "Dali",
    "Lucienne",
    "Naples",
    "Chagall",
    "Raphael",
    "Phoenix",
    "Strix Point",
    "Granite Ridge",
    "Hawk Point",
    "Storm Peak",
    "Strix Halo",
    "Shimada Peak",
    "Cyan Skillfish",
)


def read_codename(path):
    value = int(Path(path).read_text().strip())
    if 0 < value < len(CODENAMES):
        return CODENAMES[value]
    return f"Unknown ({value})"


def firmware_version(value):
    if value <= 15:
        return str(value)
    shifts = (24, 16, 8, 0) if value >> 24 else (16, 8, 0)
    return ".".join(str((value >> shift) & 0xFF) for shift in shifts)
